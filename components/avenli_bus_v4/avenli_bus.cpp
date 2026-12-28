#include "avenli_bus.h"

#include <cstring>
#include <cstdio>
#include <cmath>
#include "soc/gpio_struct.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

namespace esphome {
namespace avenli_bus_v4 {

static const char *const TAG = "avenli_bus_v4";

// ---------------------------------------------------------------------------
// Protocol timing
// ---------------------------------------------------------------------------
// Header: LOW ~2.88 ms followed by HIGH ~6.02 ms. Detected on the HIGH part.
static constexpr uint16_t HEADER_HIGH_MIN = 5000;
static constexpr uint16_t HEADER_HIGH_MAX = 7000;
// Data is carried by the LOW pulse length on both sides (long LOW = bit 1).
static constexpr uint16_t BIT_LOW_MIN = 250;
static constexpr uint16_t BIT_LOW_MAX = 1700;
static constexpr uint16_t LOW_THRESHOLD = 900;
static constexpr uint16_t BIT_HIGH_MIN = 250;
static constexpr uint16_t BIT_HIGH_MAX = 700;
static constexpr uint32_t MIRROR_SUPPRESS_US = 50;

// Transmit timing towards the mainboard, copied from the measured display.
static constexpr uint16_t TX_HEADER_LOW = 2883;
static constexpr uint16_t TX_HEADER_HIGH = 6025;
static constexpr uint16_t TX_SHORT_LOW = 440;
static constexpr uint16_t TX_LONG_LOW = 1320;
static constexpr uint16_t TX_HIGH_AFTER_SHORT = 503;
static constexpr uint16_t TX_HIGH_AFTER_LONG = 375;

// Bus must have been quiet this long before we start sending (header HIGH is ~6 ms).
static constexpr uint32_t IDLE_BEFORE_TX_US = 8000;
// A display telegram not sent within this time is dropped (next one is ~210 ms later).
static constexpr uint32_t TX_PENDING_TIMEOUT_US = 150000;

// Fallback to pure pass-through
static constexpr uint8_t FALLBACK_BAD_DISPLAY = 5;   // consecutive checksum errors
static constexpr uint8_t FALLBACK_COLLISIONS = 5;    // consecutive TX collisions
static constexpr uint32_t FALLBACK_NO_TX_US = 2000000;

// TOGGLE mode
static constexpr uint8_t TOGGLE_PRESS_FRAMES = 2;
static constexpr uint32_t TOGGLE_RETRY_MS = 3000;
static constexpr uint8_t TOGGLE_MAX_ATTEMPTS = 3;

// Bits in byte 1
static constexpr uint8_t BIT_BUBBLES = 0;
static constexpr uint8_t BIT_PUMP = 1;
static constexpr uint8_t BIT_HEATER = 2;
static constexpr uint8_t CONTROL_MASK = 0x07;
static constexpr uint8_t DISPLAY_FAHRENHEIT_BIT = 0x10;  // display byte 1, bit 4

// Rounded integer conversions
static inline uint8_t c_to_f_(uint8_t c) { return static_cast<uint8_t>((c * 9 + 2) / 5 + 32); }
static inline uint8_t f_to_c_(uint8_t f) { return static_cast<uint8_t>(((f - 32) * 5 + 4) / 9); }

static inline uint32_t IRAM_ATTR now_us32() {
  return static_cast<uint32_t>(esp_timer_get_time());
}

static inline uint8_t IRAM_ATTR gpio_get_level_fast(gpio_num_t gpio) {
  return (GPIO.in >> static_cast<uint32_t>(gpio)) & 1U;
}

static inline void IRAM_ATTR gpio_set_level_fast(gpio_num_t gpio, uint8_t level) {
  const uint32_t mask = 1UL << static_cast<uint32_t>(gpio);
  if (level != 0)
    GPIO.out_w1ts = mask;  // release open-drain output
  else
    GPIO.out_w1tc = mask;  // pull bus LOW
}

static uint8_t function_to_bit(uint8_t f) {
  if (f == FN_BUBBLES) return BIT_BUBBLES;
  if (f == FN_PUMP) return BIT_PUMP;
  return BIT_HEATER;
}

static const char *bit_name(uint8_t bit) {
  if (bit == BIT_BUBBLES) return "bobler";
  if (bit == BIT_PUMP) return "pumpe";
  return "varme";
}

// ---------------------------------------------------------------------------
// Entities
// ---------------------------------------------------------------------------
void AvenliControlSwitchV4::write_state(bool state) {
  if (parent_ != nullptr) parent_->set_control_state(function_, state);
}

void AvenliSetpointNumberV4::control(float value) {
  if (parent_ != nullptr) parent_->set_setpoint_request(value);
}

void AvenliBusV4::set_control_switch(uint8_t f, AvenliControlSwitchV4 *s) {
  if (f == FN_PUMP) pump_switch_ = s;
  else if (f == FN_BUBBLES) bubbles_switch_ = s;
  else if (f == FN_HEATER) heater_switch_ = s;
  else if (f == FN_CONTROL) control_switch_ = s;
}

// ---------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------
void AvenliBusV4::setup() {
  display_pin_->setup();
  main_pin_->setup();
  display_gpio_ = static_cast<gpio_num_t>(display_pin_->get_pin());
  main_gpio_ = static_cast<gpio_num_t>(main_pin_->get_pin());

  if (display_gpio_ < 0 || display_gpio_ > 31 || main_gpio_ < 0 || main_gpio_ > 31) {
    ESP_LOGE(TAG, "GPIO pins must be in range 0..31 on classic ESP32");
    mark_failed();
    return;
  }
  if (max_setpoint_ > 42) max_setpoint_ = 42;  // hard ceiling, independent of YAML
  if (min_setpoint_ > max_setpoint_) min_setpoint_ = max_setpoint_;

  gpio_set_direction(display_gpio_, GPIO_MODE_INPUT_OUTPUT_OD);
  gpio_set_direction(main_gpio_, GPIO_MODE_INPUT_OUTPUT_OD);
  gpio_set_pull_mode(display_gpio_, GPIO_FLOATING);
  gpio_set_pull_mode(main_gpio_, GPIO_FLOATING);
  gpio_set_level(display_gpio_, 1);
  gpio_set_level(main_gpio_, 1);

  const uint32_t now = now_us32();
  display_.last_edge_us = now;
  main_.last_edge_us = now;
  last_tx_ok_us_ = now;

  esp_timer_create_args_t targs{};
  targs.callback = &AvenliBusV4::tx_timer_cb_;
  targs.arg = this;
  targs.dispatch_method = ESP_TIMER_TASK;
  targs.name = "avenli_tx";
  if (esp_timer_create(&targs, &tx_timer_) != ESP_OK) {
    ESP_LOGE(TAG, "Could not create TX timer");
    mark_failed();
    return;
  }

  if (experimental_panel_alarm_test_) {
    esp_timer_create_args_t test_args{};
    test_args.callback = &AvenliBusV4::panel_test_timer_cb_;
    test_args.arg = this;
    test_args.dispatch_method = ESP_TIMER_TASK;
    test_args.name = "avenli_panel_test";
    if (esp_timer_create(&test_args, &panel_test_timer_) != ESP_OK) {
      ESP_LOGW(TAG, "Panel alarm test unavailable: timer creation failed");
      experimental_panel_alarm_test_ = false;
    }
  }

  packet_queue_ = xQueueCreate(32, sizeof(PacketEvent));
  if (packet_queue_ == nullptr) {
    ESP_LOGE(TAG, "Could not create packet queue");
    mark_failed();
    return;
  }

  BaseType_t task_ok = xTaskCreatePinnedToCore(
      decoder_task_entry_, "avenli_decode", 4096, this, 12,
      &decoder_task_handle_, 0);
  if (task_ok != pdPASS) {
    ESP_LOGE(TAG, "Could not create decoder task on core 0");
    mark_failed();
    return;
  }

  display_pin_->attach_interrupt(display_isr_, this, gpio::INTERRUPT_ANY_EDGE);
  main_pin_->attach_interrupt(main_isr_, this, gpio::INTERRUPT_ANY_EDGE);

  // Control always starts OFF after boot: pure pass-through.
  if (control_switch_ != nullptr) control_switch_->publish_state(false);

  ESP_LOGI(TAG, "V1.9.7 bridge started: display=GPIO%d main=GPIO%d, control OFF, max setpoint %u C",
           static_cast<int>(display_gpio_), static_cast<int>(main_gpio_), max_setpoint_);
}

void AvenliBusV4::dump_config() {
  ESP_LOGCONFIG(TAG, "Avenli bus V4 - bridge V1.9.7 (LOW decoder + HA control, C/F setpoint)");
  LOG_PIN("  Display bus: ", display_pin_);
  LOG_PIN("  Mainboard bus: ", main_pin_);
  ESP_LOGCONFIG(TAG, "  Command mode: %s",
                command_mode_ == COMMAND_MODE_TOGGLE ? "toggle (key press)" : "level (state)");
  ESP_LOGCONFIG(TAG, "  Setpoint range from HA: %u-%u C", min_setpoint_, max_setpoint_);
  ESP_LOGCONFIG(TAG, "  Protocol variant: %s", protocol_variant_name(configured_protocol_variant_));
  ESP_LOGCONFIG(TAG, "  Debug: %u", debug_level_);
}

// ---------------------------------------------------------------------------
// ISR: edge forwarding + timing capture
// ---------------------------------------------------------------------------
void AvenliBusV4::display_isr_(AvenliBusV4 *self) {
  if (self != nullptr)
    self->edge_isr_(self->display_, self->main_, self->display_gpio_, self->main_gpio_, true);
}

void AvenliBusV4::main_isr_(AvenliBusV4 *self) {
  if (self != nullptr)
    self->edge_isr_(self->main_, self->display_, self->main_gpio_, self->display_gpio_, false);
}

void AvenliBusV4::edge_isr_(Side &src, Side &dst, gpio_num_t src_gpio,
                            gpio_num_t dst_gpio, bool from_display) {
  const uint32_t now = now_us32();

  // While we transmit to the mainboard, our own edges appear on the main GPIO.
  // Never mirror or decode them.
  if (!from_display && tx_active_) {
    src.last_edge_us = now;
    main_edges_ignored_++;
    return;
  }

  const uint8_t level = gpio_get_level_fast(src_gpio);

  const int8_t expected = src.suppress_level;
  if (expected == static_cast<int8_t>(level) &&
      static_cast<int32_t>(src.suppress_until_us - now) >= 0) {
    src.suppress_level = -1;
    if (from_display) suppressed_display_edges_++;
    else suppressed_main_edges_++;
    return;
  }
  if (expected >= 0 && static_cast<int32_t>(now - src.suppress_until_us) > 0)
    src.suppress_level = -1;

  // Genuine MAIN edges always retain priority. While the brief synthetic TX
  // is active, never mirror a panel-side edge to MAIN, even if an interrupt
  // was delayed and missed the usual 50 us self-edge suppression window.
  if (panel_test_active_) {
    portENTER_CRITICAL_ISR(&panel_test_mux_);
    if (panel_test_active_) {
      panel_test_interrupted_ = true;
      // Do not keep the panel driven LOW against an original panel edge.
      // For a real mainboard edge, the normal mirror below owns the level.
      if (from_display) gpio_set_level_fast(display_gpio_, 1);
    }
    portEXIT_CRITICAL_ISR(&panel_test_mux_);
    if (from_display) {
      src.last_edge_us = now;
      return;
    }
  }

  const bool direction_enabled = from_display ? bridge_display_to_mainboard_
                                              : bridge_mainboard_to_display_;
  if (bridge_enabled_ && direction_enabled) {
    dst.suppress_level = static_cast<int8_t>(level);
    dst.suppress_until_us = now + MIRROR_SUPPRESS_US;
    gpio_set_level_fast(dst_gpio, level);
    if (from_display) forwarded_display_edges_++;
    else forwarded_main_edges_++;
  }

  const uint32_t elapsed = now - src.last_edge_us;
  src.last_edge_us = now;
  src.edges++;
  const uint16_t next = (src.head + 1) & BUF_MASK;
  if (next == src.tail) {
    src.dropped++;
    return;
  }
  const uint16_t head = src.head;
  src.buf[head].us = static_cast<uint16_t>(elapsed > 65535 ? 65535 : elapsed);
  src.buf[head].level = level;
  src.head = next;
}

// ---------------------------------------------------------------------------
// Decoder task (core 0)
// ---------------------------------------------------------------------------
void AvenliBusV4::decoder_task_entry_(void *arg) {
  static_cast<AvenliBusV4 *>(arg)->decoder_task_();
}

void AvenliBusV4::decoder_task_() {
  while (true) {
    drain_(display_, true);
    drain_(main_, false);
    manage_mode_();
    try_start_tx_();
    if (experimental_panel_alarm_test_) try_start_panel_alarm_test_();
    vTaskDelay(1);
  }
}

bool AvenliBusV4::pop_(Side &s, Edge &e) {
  const uint16_t tail = s.tail;
  if (tail == s.head) return false;
  e.us = s.buf[tail].us;
  e.level = s.buf[tail].level;
  s.tail = (tail + 1) & BUF_MASK;
  return true;
}

void AvenliBusV4::drain_(Side &s, bool from_display) {
  Edge e;
  while (pop_(s, e)) process_edge_(s, e, from_display);
}

void AvenliBusV4::process_edge_(Side &s, Edge e, bool from_display) {
  if (e.level != 0) {
    // Rising edge: e.us is the LOW pulse that just ended (carries the bit).
    if (!s.header) {
      s.pending_low_us = e.us;
      return;
    }
    if (e.us < BIT_LOW_MIN || e.us > BIT_LOW_MAX) {
      if (s.n > 0) s.aborted++;
      s.header = false;
      s.n = 0;
      return;
    }
    if (e.us > LOW_THRESHOLD) {
      if (e.us < s.long_low_min) s.long_low_min = e.us;
      if (e.us > s.long_low_max) s.long_low_max = e.us;
    } else {
      if (e.us < s.short_low_min) s.short_low_min = e.us;
      if (e.us > s.short_low_max) s.short_low_max = e.us;
    }
    s.lows[s.n++] = e.us;
    if (s.n < 32) return;

    s.header = false;
    s.n = 0;
    s.candidates++;
    s.frame_end_us = now_us32();
    decode_(s);

    const bool poll = is_poll_(s.packet);
    const bool ok = checksum_(s.packet);
    if (ok) s.valid++;
    else if (!poll) s.bad++;

    if (experimental_panel_alarm_test_) {
      if (from_display) {
        panel_test_gate_.observe_display(s.packet, ok && !poll, s.frame_end_us);
      } else {
        const uint32_t gap = s.frame_start_us - display_.frame_end_us;
        panel_test_gate_.observe_main(s.packet, ok && !poll, s.frame_end_us, gap);
      }
    }

    uint8_t sent[4];
    bool patched = false;
    if (from_display) on_display_frame_(s.packet, ok, sent, patched);
    else memcpy(sent, s.packet, 4);
    enqueue_packet_(s.packet, sent, from_display, ok, poll, patched);
    return;
  }

  // Falling edge: e.us is the HIGH pulse that just ended.
  if (e.us >= HEADER_HIGH_MIN && e.us <= HEADER_HIGH_MAX) {
    if (s.header && s.n > 0) s.aborted++;
    s.header = true;
    s.n = 0;
    s.headers++;
    s.last_header_low_us = s.pending_low_us;
    s.last_header_high_us = e.us;

    // Approximate frame start (decoder runs up to ~1-2 ms behind the bus).
    s.frame_start_us = now_us32() - e.us - s.pending_low_us;
    Side &other = from_display ? main_ : display_;
    if (other.frame_end_us != 0) {
      const uint32_t gap = s.frame_start_us - other.frame_end_us;
      if (gap < 1000000) {
        if (from_display) {
          if (gap < gap_m2d_min_) gap_m2d_min_ = gap;
          if (gap > gap_m2d_max_) gap_m2d_max_ = gap;
        } else {
          if (gap < gap_d2m_min_) gap_d2m_min_ = gap;
          if (gap > gap_d2m_max_) gap_d2m_max_ = gap;
        }
      }
    }
    return;
  }

  if (!s.header || s.n == 0) return;
  if (e.us < BIT_HIGH_MIN || e.us > BIT_HIGH_MAX) {
    s.aborted++;
    s.header = false;
    s.n = 0;
    return;
  }
  if (e.us < s.high_min) s.high_min = e.us;
  if (e.us > s.high_max) s.high_max = e.us;
}

void AvenliBusV4::decode_(Side &s) {
  memset(s.packet, 0, sizeof(s.packet));
  for (uint8_t i = 0; i < 32; i++) {
    s.packet[i / 8] <<= 1;
    if (s.lows[i] > LOW_THRESHOLD) s.packet[i / 8] |= 1;
  }
}

// A complete telegram from the display has been decoded.
void AvenliBusV4::on_display_frame_(const uint8_t *p, bool ok, uint8_t *sent, bool &patched) {
  memcpy(sent, p, 4);
  patched = false;

  if (!control_active_ && configured_protocol_variant_ == ProtocolVariant::AUTO &&
      protocol_variant_ == ProtocolVariant::AUTO) {
    protocol_variant_ = protocol_detector_.observe(p, ok);
  }

  if (!ok) {
    // Never forward or patch a telegram we could not read.
    if (consecutive_display_bad_ < 255) consecutive_display_bad_++;
    if (control_active_ && consecutive_display_bad_ >= FALLBACK_BAD_DISPLAY) enter_fallback_(1);
    return;
  }
  consecutive_display_bad_ = 0;

  if (!control_active_) {
    // Pass-through: just track the panel so a later switch-over starts clean.
    if (panel_command_frame(protocol_variant_, p)) {
      last_display_byte0_ = p[0];
      last_display_byte1_ = p[1];
      have_last_display_ = true;
    }
    return;
  }

  build_patched_(p, sent);
  patched = memcmp(p, sent, 4) != 0;

  // Hand over to the transmitter. A newer telegram replaces an unsent one.
  memcpy(tx_pending_packet_, sent, 4);
  tx_pending_since_us_ = now_us32();
  tx_pending_ = true;
}

void AvenliBusV4::build_patched_(const uint8_t *in, uint8_t *out) {
  memcpy(out, in, 4);
  // Only the known command telegram is modified. Anything else is forwarded as is.
  if (!panel_command_frame(protocol_variant_, in)) return;

  // Panel activity cancels Home Assistant overrides ("last change wins").
  if (have_last_display_) {
    const uint8_t changed = static_cast<uint8_t>((in[1] ^ last_display_byte1_) & CONTROL_MASK);
    if (changed != 0 && command_mode_ == COMMAND_MODE_LEVEL) {
      const uint16_t w = override_word_;
      const uint8_t mask = static_cast<uint8_t>((w >> 8) & ~changed);
      const uint8_t val = static_cast<uint8_t>(w & mask);
      override_word_ = static_cast<uint16_t>((mask << 8) | val);
    }
    if (in[0] != last_display_byte0_) setpoint_override_ = -1;
  }
  last_display_byte0_ = in[0];
  last_display_byte1_ = in[1];
  have_last_display_ = true;

  uint8_t b1 = in[1];
  if (command_mode_ == COMMAND_MODE_LEVEL) {
    const uint16_t w = override_word_;
    const uint8_t mask = static_cast<uint8_t>((w >> 8) & CONTROL_MASK);
    const uint8_t val = static_cast<uint8_t>(w & CONTROL_MASK);
    b1 = static_cast<uint8_t>((b1 & ~mask) | (val & mask));
  } else {
    for (uint8_t i = 0; i < 3; i++) {
      if (press_frames_[i] > 0) {
        b1 |= static_cast<uint8_t>(1U << i);
        press_frames_[i] = static_cast<uint8_t>(press_frames_[i] - 1);
      }
    }
  }
  out[1] = b1;

  // Setpoint. HA always works in Celsius. Display byte1 bit 4 = 1 means the panel
  // sends its setpoint in Fahrenheit (observed 62 10 55 C7 = 98 F = 37 C).
  const int16_t sp = setpoint_override_;
  if (sp >= min_setpoint_ && sp <= max_setpoint_) {
    if (in[1] & DISPLAY_FAHRENHEIT_BIT) {
      if (in[0] >= 50 && in[0] <= 113) out[0] = c_to_f_(static_cast<uint8_t>(sp));
    } else {
      if (in[0] >= 10 && in[0] <= 45) out[0] = static_cast<uint8_t>(sp);
    }
  }

  out[3] = frame_checksum(out);
}

// Switch between pass-through and control only while the display bus is idle.
void AvenliBusV4::manage_mode_() {
  const uint32_t now = now_us32();

  if (control_active_) {
    if (consecutive_collisions_ >= FALLBACK_COLLISIONS) enter_fallback_(3);
    else if (static_cast<int32_t>(now - last_tx_ok_us_) > static_cast<int32_t>(FALLBACK_NO_TX_US))
      enter_fallback_(2);
  }

  if (panel_test_active_) return;
  if (control_requested_ == control_active_) return;
  if (tx_active_) return;
  if (gpio_get_level_fast(display_gpio_) == 0) return;
  if (now - display_.last_edge_us < IDLE_BEFORE_TX_US) return;

  if (control_requested_) {
    if (protocol_variant_ == ProtocolVariant::AUTO) return;  // passive until identified
    bridge_display_to_mainboard_ = false;
    gpio_set_level_fast(main_gpio_, 1);
    last_tx_ok_us_ = now;
    consecutive_collisions_ = 0;
    consecutive_display_bad_ = 0;
    control_active_ = true;
  } else {
    tx_pending_ = false;
    gpio_set_level_fast(main_gpio_, 1);
    override_word_ = 0;
    setpoint_override_ = -1;
    for (uint8_t i = 0; i < 3; i++) press_frames_[i] = 0;
    bridge_display_to_mainboard_ = bridge_d2m_cfg_;
    control_active_ = false;
  }
}

void AvenliBusV4::enter_fallback_(uint8_t reason) {
  if (!control_requested_) return;  // already on its way out
  control_requested_ = false;
  fallback_reason_ = reason;
}

// ---------------------------------------------------------------------------
// Transmitter (display -> mainboard)
// ---------------------------------------------------------------------------
void AvenliBusV4::try_start_tx_() {
  if (!tx_pending_ || tx_active_ || !control_active_) return;
  const uint32_t now = now_us32();
  if (now - tx_pending_since_us_ > TX_PENDING_TIMEOUT_US) {
    tx_pending_ = false;
    tx_dropped_busy_++;
    return;
  }
  // Mainboard bus must be released and quiet (not in the middle of its own telegram).
  if (gpio_get_level_fast(main_gpio_) == 0) return;
  if (now - main_.last_edge_us < IDLE_BEFORE_TX_US) return;

  uint8_t n = 0;
  tx_lvl_[n] = 0; tx_dur_[n++] = TX_HEADER_LOW;
  tx_lvl_[n] = 1; tx_dur_[n++] = TX_HEADER_HIGH;
  for (uint8_t i = 0; i < 32; i++) {
    const bool one = (tx_pending_packet_[i / 8] >> (7 - (i % 8))) & 1U;
    tx_lvl_[n] = 0; tx_dur_[n++] = one ? TX_LONG_LOW : TX_SHORT_LOW;
    tx_lvl_[n] = 1; tx_dur_[n++] = one ? TX_HIGH_AFTER_LONG : TX_HIGH_AFTER_SHORT;
  }
  tx_count_ = n;
  tx_idx_ = 0;
  tx_pending_ = false;
  tx_active_ = true;
  tx_step_();
}

void AvenliBusV4::tx_timer_cb_(void *arg) { static_cast<AvenliBusV4 *>(arg)->tx_step_(); }

void AvenliBusV4::tx_step_() {
  const uint8_t i = tx_idx_;
  if (i >= tx_count_) {
    gpio_set_level_fast(main_gpio_, 1);
    tx_sent_++;
    last_tx_ok_us_ = now_us32();
    consecutive_collisions_ = 0;
    tx_active_ = false;
    return;
  }
  const uint8_t lvl = tx_lvl_[i];
  if (lvl == 0 && gpio_get_level_fast(main_gpio_) == 0) {
    // Someone else (the mainboard) holds the bus LOW: back off immediately.
    gpio_set_level_fast(main_gpio_, 1);
    tx_collisions_++;
    if (consecutive_collisions_ < 255) consecutive_collisions_++;
    tx_active_ = false;
    return;
  }
  gpio_set_level_fast(main_gpio_, lvl);
  tx_idx_ = static_cast<uint8_t>(i + 1);
  if (esp_timer_start_once(tx_timer_, tx_dur_[i]) != ESP_OK) {
    gpio_set_level_fast(main_gpio_, 1);
    tx_collisions_++;
    if (consecutive_collisions_ < 255) consecutive_collisions_++;
    tx_active_ = false;
  }
}

// ---------------------------------------------------------------------------
// Experimental test: one additional alarm on the panel bus in a known quiet
// window. Never block or replace ordinary mainboard traffic. Test pulses are
// suppressed from the panel-to-mainboard mirror and RX decoder.
// ---------------------------------------------------------------------------
void AvenliBusV4::request_panel_alarm_test(int raw) {
  if (!experimental_panel_alarm_test_ || panel_test_timer_ == nullptr ||
      raw < 1 || raw > 7 || protocol_variant_ != ProtocolVariant::ALTERNATE ||
      control_active_ || control_requested_ || panel_test_active_ ||
      panel_test_request_ != 0 || !bridge_enabled_ ||
      !bridge_display_to_mainboard_ || !bridge_mainboard_to_display_) {
    ESP_LOGW(TAG, "Panel test refused: requires alternate protocol, raw 1-7, idle pass-through");
    return;
  }
  panel_test_requested_us_ = now_us32();
  panel_test_request_ = static_cast<uint8_t>(raw);
  ESP_LOGI(TAG, "TEST ONLY: requested panel alarm byte 0x%02X", raw);
}

void AvenliBusV4::try_start_panel_alarm_test_() {
  const uint8_t code = panel_test_request_;
  if (code == 0 || panel_test_active_) return;
  const uint32_t now = now_us32();
  if (now - panel_test_requested_us_ > 2000000 || control_requested_ ||
      control_active_ || tx_active_ || protocol_variant_ != ProtocolVariant::ALTERNATE ||
      !bridge_enabled_ || !bridge_display_to_mainboard_ || !bridge_mainboard_to_display_) {
    panel_test_request_ = 0;
    panel_test_result_ = 1;
    return;
  }
  uint8_t frame[4];
  if (!panel_test_gate_.build(code, now, frame)) return;
  if (gpio_get_level_fast(display_gpio_) == 0 || gpio_get_level_fast(main_gpio_) == 0 ||
      now - display_.last_edge_us < 8000 || now - main_.last_edge_us < 8000)
    return;

  panel_test_durations_[0] = 2890;
  panel_test_durations_[1] = 6040;
  for (uint8_t i = 0; i < 32; ++i) {
    const bool one = (frame[i / 8] >> (7 - i % 8)) & 1U;
    panel_test_durations_[2 + i * 2] = one ? 1385 : 450;
    panel_test_durations_[3 + i * 2] = 375;
  }

  portENTER_CRITICAL(&panel_test_mux_);
  // Recheck the physical line and timing immediately before arming.
  const uint32_t start = now_us32();
  if (gpio_get_level_fast(display_gpio_) == 0 || gpio_get_level_fast(main_gpio_) == 0 ||
      start - display_.last_edge_us < 8000 || start - display_.last_edge_us > 18000 ||
      start - main_.last_edge_us < 8000 || control_requested_ || control_active_) {
    portEXIT_CRITICAL(&panel_test_mux_);
    return;
  }
  panel_test_code_ = code;
  panel_test_index_ = 0;
  panel_test_interrupted_ = false;
  panel_test_started_us_ = start;
  panel_test_active_ = true;
  panel_test_request_ = 0;
  portEXIT_CRITICAL(&panel_test_mux_);
  panel_test_step_();
}

void AvenliBusV4::panel_test_timer_cb_(void *arg) {
  static_cast<AvenliBusV4 *>(arg)->panel_test_step_();
}

void AvenliBusV4::panel_test_finish_locked_(bool sent) {
  // If a real edge interrupted the test, the normal mirror owns the pin.
  if (!panel_test_interrupted_) {
    display_.suppress_level = 1;
    display_.suppress_until_us = now_us32() + 500;
    gpio_set_level_fast(display_gpio_, 1);
  }
  panel_test_active_ = false;
  panel_test_result_ = sent ? 2 : 3;
}

void AvenliBusV4::panel_test_step_() {
  portENTER_CRITICAL(&panel_test_mux_);
  if (!panel_test_active_) {
    portEXIT_CRITICAL(&panel_test_mux_);
    return;
  }
  const uint32_t now = now_us32();
  if (panel_test_interrupted_ || now - panel_test_started_us_ > 75000) {
    panel_test_finish_locked_(false);
    portEXIT_CRITICAL(&panel_test_mux_);
    return;
  }
  const uint8_t i = panel_test_index_;
  if (i >= 66) {
    panel_test_finish_locked_(true);
    portEXIT_CRITICAL(&panel_test_mux_);
    return;
  }
  const uint8_t level = i & 1U;
  // Do not try to drive an already busy line; leave open-drain released.
  if (level == 0 && (gpio_get_level_fast(display_gpio_) == 0 ||
                     gpio_get_level_fast(main_gpio_) == 0)) {
    panel_test_finish_locked_(false);
    portEXIT_CRITICAL(&panel_test_mux_);
    return;
  }
  display_.suppress_level = level;
  display_.suppress_until_us = now + MIRROR_SUPPRESS_US;
  gpio_set_level_fast(display_gpio_, level);
  const uint16_t duration = panel_test_durations_[i];
  panel_test_index_ = i + 1;
  portEXIT_CRITICAL(&panel_test_mux_);

  if (esp_timer_start_once(panel_test_timer_, duration) != ESP_OK) {
    portENTER_CRITICAL(&panel_test_mux_);
    panel_test_finish_locked_(false);
    portEXIT_CRITICAL(&panel_test_mux_);
  }
}

void AvenliBusV4::enqueue_packet_(const uint8_t *p, const uint8_t *sent, bool from_display,
                                  bool checksum_ok, bool poll, bool patched) {
  PacketEvent event{};
  memcpy(event.packet, p, 4);
  memcpy(event.sent, sent, 4);
  event.from_display = from_display ? 1 : 0;
  event.checksum_ok = checksum_ok ? 1 : 0;
  event.is_poll = poll ? 1 : 0;
  event.patched = patched ? 1 : 0;
  event.t_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
  if (xQueueSend(packet_queue_, &event, 0) != pdTRUE) packet_queue_dropped_++;
}

bool AvenliBusV4::checksum_(const uint8_t *p) const {
  return frame_checksum(p) == p[3];
}

bool AvenliBusV4::is_poll_(const uint8_t *p) const {
  return p[0] == 0xFF && p[1] == 0xFF && p[2] == 0xFF && p[3] == 0xFF;
}

// ---------------------------------------------------------------------------
// Home Assistant side (core 1)
// ---------------------------------------------------------------------------
void AvenliBusV4::set_control_state(uint8_t f, bool state) {
  if (f == FN_CONTROL) {
    if (state && (panel_test_active_ || panel_test_request_ != 0)) {
      ESP_LOGW(TAG, "HA control refused during a pending panel test; try again afterwards");
      if (control_switch_ != nullptr) control_switch_->publish_state(false);
      return;
    }
    if (state && protocol_variant_ == ProtocolVariant::AUTO) {
      ESP_LOGW(TAG, "HA control unavailable: waiting for protocol detection");
      if (control_switch_ != nullptr) control_switch_->publish_state(false);
      return;
    }
    control_requested_ = state;
    if (!state) {
      for (uint8_t i = 0; i < 3; i++) toggle_pending_[i] = false;
    }
    if (control_switch_ != nullptr) control_switch_->publish_state(state);
    ESP_LOGI(TAG, "HA-styring %s anmodet", state ? "TIL" : "FRA");
    return;
  }

  AvenliControlSwitchV4 *sw = f == FN_PUMP ? pump_switch_ : (f == FN_BUBBLES ? bubbles_switch_ : heater_switch_);
  const uint8_t bit = function_to_bit(f);
  const bool actual = have_main_status_ && ((main_status_ >> bit) & 1U);

  if (!control_requested_) {
    ESP_LOGW(TAG, "%s: slå 'HA-styring aktiv' til først", bit_name(bit));
    if (sw != nullptr) sw->publish_state(actual);
    return;
  }

  if (command_mode_ == COMMAND_MODE_LEVEL) {
    uint16_t w = override_word_;
    uint8_t mask = static_cast<uint8_t>(w >> 8);
    uint8_t val = static_cast<uint8_t>(w & 0xFF);
    mask |= static_cast<uint8_t>(1U << bit);
    if (state) val |= static_cast<uint8_t>(1U << bit);
    else val &= static_cast<uint8_t>(~(1U << bit));
    override_word_ = static_cast<uint16_t>((mask << 8) | (val & mask));
  } else {
    toggle_pending_[bit] = true;
    toggle_target_[bit] = state;
    toggle_attempts_[bit] = 0;
    toggle_last_press_ms_[bit] = millis() - TOGGLE_RETRY_MS;  // press at once
  }
  ESP_LOGI(TAG, "HA: %s -> %s", bit_name(bit), state ? "TIL" : "FRA");
  if (sw != nullptr) sw->publish_state(state);
  last_switch_sync_ms_ = millis();  // give the mainboard time before re-syncing
}

void AvenliBusV4::set_setpoint_request(float value) {
  int v = static_cast<int>(value + 0.5f);
  if (v > max_setpoint_) v = max_setpoint_;
  if (v < min_setpoint_) v = min_setpoint_;

  if (!control_requested_) {
    ESP_LOGW(TAG, "Setpunkt: slå 'HA-styring aktiv' til først");
    if (setpoint_number_ != nullptr && display_setpoint_ != 0)
      setpoint_number_->publish_state(display_setpoint_);
    return;
  }
  setpoint_override_ = static_cast<int16_t>(v);
  ESP_LOGI(TAG, "HA: setpunkt -> %d C", v);
  if (setpoint_number_ != nullptr) setpoint_number_->publish_state(v);
}

void AvenliBusV4::handle_toggle_mode_() {
  if (command_mode_ != COMMAND_MODE_TOGGLE) return;
  const uint32_t now = millis();
  for (uint8_t bit = 0; bit < 3; bit++) {
    if (!toggle_pending_[bit]) continue;
    if (!control_active_) {
      if (!control_requested_) toggle_pending_[bit] = false;
      continue;
    }
    if (!have_main_status_) continue;
    const bool actual = (main_status_ >> bit) & 1U;
    if (actual == toggle_target_[bit]) {
      toggle_pending_[bit] = false;
      ESP_LOGI(TAG, "Toggle %s bekræftet af mainboard", bit_name(bit));
      continue;
    }
    if (now - toggle_last_press_ms_[bit] < TOGGLE_RETRY_MS) continue;
    if (toggle_attempts_[bit] >= TOGGLE_MAX_ATTEMPTS) {
      toggle_pending_[bit] = false;
      ESP_LOGW(TAG, "Toggle %s: mainboard reagerede ikke efter %u forsøg", bit_name(bit),
               TOGGLE_MAX_ATTEMPTS);
      continue;
    }
    press_frames_[bit] = TOGGLE_PRESS_FRAMES;
    toggle_attempts_[bit]++;
    toggle_last_press_ms_[bit] = now;
    ESP_LOGI(TAG, "Toggle %s: tryk %u", bit_name(bit), toggle_attempts_[bit]);
  }
}

void AvenliBusV4::process_packet_(const PacketEvent &event) {
  const uint8_t *p = event.packet;
  const bool from_display = event.from_display != 0;
  const bool ok = event.checksum_ok != 0;
  const bool poll = event.is_poll != 0;

  if (poll) {
    if (!from_display) main_polls_++;
    if (debug_level_ >= 3)
      ESP_LOGI(TAG, "t=%u %s POLL: FF FF FF FF", static_cast<unsigned>(event.t_ms),
               from_display ? "DISP" : "MAIN");
    return;
  }

  if (!ok) {
    log_packet_(event, false, nullptr);
    return;
  }

  const uint8_t idx = from_display ? 0 : ((p[1] & 0x08) ? 2 : 1);
  bool changed = !have_last_[idx] || memcmp(last_seen_[idx], p, 4) != 0;
  if (from_display && memcmp(last_sent_display_, event.sent, 4) != 0) changed = true;
  uint8_t prev[4];
  memcpy(prev, last_seen_[idx], 4);
  const bool had_prev = have_last_[idx];
  memcpy(last_seen_[idx], p, 4);
  if (from_display) memcpy(last_sent_display_, event.sent, 4);
  have_last_[idx] = true;

  if (changed) changes_logged_++;
  log_packet_(event, changed, had_prev ? prev : nullptr);

  // Raw diagnostics are original RX bytes, not patched TX. Publish only changes.
  for (uint8_t i = 0; i < 4; i++) {
    auto *s = raw_byte_sensors_[idx][i];
    if (s != nullptr && (!s->has_state() || s->state != p[i])) s->publish_state(p[i]);
  }

  // Observe original MAIN RX before normal temperature/status classification.
  // Never apply fault hypotheses to bus transmission or control.
  if (!from_display) {
    const bool byte2_changed = mainboard_diagnostics_.observe(p, ok, poll, event.t_ms);
    if (byte2_changed && (p[2] != 0 || (had_prev && prev[2] != 0))) {
      ESP_LOGI(TAG, "MAIN diagnostic t=%u %s: %02X %02X %02X %02X (byte2 unmapped)",
               static_cast<unsigned>(event.t_ms), (p[1] & 0x08) ? "F" : "C",
               p[0], p[1], p[2], p[3]);
    }
  }

  if (from_display && panel_command_frame(protocol_variant_, p))
    publish_display_(p);
  else if (!from_display && mainboard_status_frame(protocol_variant_, p))
    publish_main_(p);
}

void AvenliBusV4::publish_mainboard_diagnostics_(uint32_t now) {
  mainboard_diagnostics_.expire(now);
  char value[64];
  for (uint8_t i = 0; i < 2; i++) {
    auto *s = mainboard_frame_sensors_[i];
    if (s == nullptr) continue;
    const auto &f = mainboard_diagnostics_.frame(i);
    if (f.valid) {
      snprintf(value, sizeof(value), "%02X %02X %02X %02X",
               f.bytes[0], f.bytes[1], f.bytes[2], f.bytes[3]);
    } else {
      snprintf(value, sizeof(value), "No recent mainboard data");
    }
    if (!s->has_state() || s->state != value) s->publish_state(value);
  }

  const auto &c = mainboard_diagnostics_.frame(0);
  const auto &f = mainboard_diagnostics_.frame(1);
  const int code = mainboard_diagnostics_.matching_byte2();
  auto *raw = mainboard_fault_raw_sensor_;
  if (raw != nullptr) {
    if (code >= 0) {
      if (!raw->has_state() || raw->state != code) raw->publish_state(code);
    } else if (!raw->has_state() || !std::isnan(raw->state)) {
      raw->publish_state(NAN);
    }
  }

  auto *fault = mainboard_fault_code_sensor_;
  const char *confirmed = confirmed_fault_code(protocol_variant_, code);
  char fault_value[64];
  if (confirmed != nullptr) {
    snprintf(fault_value, sizeof(fault_value), "%s", confirmed);
  } else if (code >= 0) {
    snprintf(fault_value, sizeof(fault_value), "Unknown (0x%02X)", static_cast<unsigned>(code));
  } else {
    snprintf(fault_value, sizeof(fault_value), "Unknown (mainboard data incomplete)");
  }
  if (fault != nullptr && (!fault->has_state() || fault->state != fault_value))
    fault->publish_state(fault_value);

  auto *s = mainboard_fault_candidate_sensor_;
  if (s == nullptr) return;
  if (confirmed != nullptr && code > 0) {
    snprintf(value, sizeof(value), "%s (0x%02X, verified panel code)",
             confirmed, static_cast<unsigned>(code));
  } else if (code >= 1 && code <= 7) {
    snprintf(value, sizeof(value), "E%u? (0x%02X, unverified on this variant)",
             static_cast<unsigned>(code), static_cast<unsigned>(code));
  } else if (code == 0) {
    snprintf(value, sizeof(value), "0x00 (no candidate; not a safety signal)");
  } else if (code >= 0) {
    snprintf(value, sizeof(value), "0x%02X (unmapped)", static_cast<unsigned>(code));
  } else if (c.valid && f.valid) {
    snprintf(value, sizeof(value), "C=0x%02X F=0x%02X (unmapped)", c.bytes[2], f.bytes[2]);
  } else if (c.valid || f.valid) {
    snprintf(value, sizeof(value), "%s=0x%02X (other frame missing)",
             c.valid ? "C" : "F", c.valid ? c.bytes[2] : f.bytes[2]);
  } else {
    snprintf(value, sizeof(value), "No recent mainboard data");
  }
  if (!s->has_state() || s->state != value) {
    ESP_LOGI(TAG, "MAIN fault candidate: %s", value);
    s->publish_state(value);
  }
}

void AvenliBusV4::publish_display_(const uint8_t *p) {
  uint8_t c;
  if (p[1] & DISPLAY_FAHRENHEIT_BIT) {
    if (p[0] < 50 || p[0] > 113) return;
    c = f_to_c_(p[0]);
  } else {
    if (p[0] < 1 || p[0] > 60) return;
    c = p[0];
  }
  const float sp = c;
  {
    display_setpoint_ = c;
    if (setpoint_sensor_ != nullptr &&
        (!setpoint_sensor_->has_state() || setpoint_sensor_->state != sp))
      setpoint_sensor_->publish_state(sp);
    // The slider follows the panel unless HA has an active override.
    if (setpoint_number_ != nullptr && setpoint_override_ < 0 &&
        (!setpoint_number_->has_state() || setpoint_number_->state != sp))
      setpoint_number_->publish_state(sp);
  }
}

void AvenliBusV4::publish_main_(const uint8_t *p) {
  // bit 3 = 1 marks the Fahrenheit telegram. Only the Celsius one is used.
  if ((p[1] & 0x08) != 0) return;

  const float t = p[0];
  if (t >= 1 && t <= 60 && temp_sensor_ != nullptr &&
      (!temp_sensor_->has_state() || temp_sensor_->state != t))
    temp_sensor_->publish_state(t);

  main_status_ = p[1];
  have_main_status_ = true;

  const bool bubbles = (p[1] >> BIT_BUBBLES) & 1U;
  const bool pump = (p[1] >> BIT_PUMP) & 1U;
  const bool heater = (p[1] >> BIT_HEATER) & 1U;
  if (bubbles_sensor_ != nullptr &&
      (!bubbles_sensor_->has_state() || bubbles_sensor_->state != bubbles))
    bubbles_sensor_->publish_state(bubbles);
  if (pump_sensor_ != nullptr &&
      (!pump_sensor_->has_state() || pump_sensor_->state != pump))
    pump_sensor_->publish_state(pump);
  if (heater_sensor_ != nullptr &&
      (!heater_sensor_->has_state() || heater_sensor_->state != heater))
    heater_sensor_->publish_state(heater);
}

void AvenliBusV4::loop() {
  if (packet_queue_ == nullptr) return;

  if (!protocol_detection_logged_ && protocol_variant_ != ProtocolVariant::AUTO) {
    protocol_detection_logged_ = true;
    ESP_LOGI(TAG, "Protocol %s: %s", configured_protocol_variant_ == ProtocolVariant::AUTO ?
             "detected" : "configured", protocol_variant_name(protocol_variant_));
  }

  PacketEvent event{};
  uint8_t handled = 0;
  while (handled++ < 12 && xQueueReceive(packet_queue_, &event, 0) == pdTRUE)
    process_packet_(event);

  // Diagnostics run on the application loop, never the interrupt/decoder task.
  // Use the same monotonic clock as PacketEvent::t_ms.
  const uint32_t diagnostic_now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
  if (handled > 1 || diagnostic_now - last_diagnostics_update_ms_ >= 500) {
    last_diagnostics_update_ms_ = diagnostic_now;
    publish_mainboard_diagnostics_(diagnostic_now);
  }

  // Report the experimental test separately; never publish it as a real fault.
  const uint8_t test_result = panel_test_result_;
  if (test_result != 0) {
    panel_test_result_ = 0;
    if (test_result == 1) ESP_LOGW(TAG, "TEST ONLY: no eligible idle window; nothing sent");
    else if (test_result == 2) ESP_LOGI(TAG, "TEST ONLY: panel byte 0x%02X sent (panel response not verified)", panel_test_code_);
    else ESP_LOGW(TAG, "TEST ONLY: interrupted by bus activity or timing");
  }

  // Fallback reported by the decoder task
  const uint8_t reason = fallback_reason_;
  if (reason != 0) {
    fallback_reason_ = 0;
    const char *txt = reason == 1 ? "for mange checksumfejl fra display"
                      : reason == 2 ? "ingen telegrammer sendt til mainboard i 2 sek."
                                    : "gentagne kollisioner på mainboard-bussen";
    ESP_LOGW(TAG, "FALLBACK til ren gennemkobling: %s", txt);
    for (uint8_t i = 0; i < 3; i++) toggle_pending_[i] = false;
    if (control_switch_ != nullptr) control_switch_->publish_state(false);
  }

  if (control_active_ != last_control_active_published_) {
    last_control_active_published_ = control_active_;
    ESP_LOGI(TAG, "Tilstand: %s", control_active_ ? "HA-STYRING AKTIV (store-and-forward)"
                                                  : "ren gennemkobling");
  }

  handle_toggle_mode_();

  // Keep the HA switches showing what the mainboard actually does.
  const uint32_t now_ms = millis();
  if (have_main_status_ && now_ms - last_switch_sync_ms_ >= 3000) {
    last_switch_sync_ms_ = now_ms;
    const bool bubbles = (main_status_ >> BIT_BUBBLES) & 1U;
    const bool pump = (main_status_ >> BIT_PUMP) & 1U;
    const bool heater = (main_status_ >> BIT_HEATER) & 1U;
    if (bubbles_switch_ != nullptr && bubbles_switch_->state != bubbles && !toggle_pending_[BIT_BUBBLES])
      bubbles_switch_->publish_state(bubbles);
    if (pump_switch_ != nullptr && pump_switch_->state != pump && !toggle_pending_[BIT_PUMP])
      pump_switch_->publish_state(pump);
    if (heater_switch_ != nullptr && heater_switch_->state != heater && !toggle_pending_[BIT_HEATER])
      heater_switch_->publish_state(heater);
  }

  if (debug_level_ >= 1 && now_ms - last_stats_ms_ >= 5000) {
    last_stats_ms_ = now_ms;
    log_stats_();
  }
}

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------
static void bits8_(uint8_t v, char *out) {
  for (int bit = 7; bit >= 0; bit--) *out++ = ((v >> bit) & 1U) ? '1' : '0';
  *out = 0;
}

// debug_level 2: changed telegrams, checksum failures, patches
// debug_level 3: every telegram
void AvenliBusV4::log_packet_(const PacketEvent &event, bool changed, const uint8_t *prev) {
  const bool ok = event.checksum_ok != 0;
  if (debug_level_ < 2) return;
  if (debug_level_ == 2 && ok && !changed) return;

  const uint8_t *p = event.packet;
  const char *src;
  if (event.from_display) src = "DISP  ";
  else src = (p[1] & 0x08) ? "MAIN-F" : "MAIN-C";

  char b1[9], x1[9];
  bits8_(p[1], b1);
  if (prev != nullptr) bits8_(static_cast<uint8_t>(p[1] ^ prev[1]), x1);
  else strcpy(x1, "--------");

  const char *tag = !ok ? "CSFAIL" : (changed ? "CHANGE" : "same  ");
  ESP_LOGI(TAG, "%s t=%u %s %02X %02X %02X %02X  b0=%3u b1=%s xor=%s", tag,
           static_cast<unsigned>(event.t_ms), src, p[0], p[1], p[2], p[3], p[0], b1, x1);
  if (event.from_display && event.patched) {
    const uint8_t *s = event.sent;
    char sb[9];
    bits8_(s[1], sb);
    ESP_LOGI(TAG, "PATCH  t=%u -> MAIN %02X %02X %02X %02X  b0=%3u b1=%s",
             static_cast<unsigned>(event.t_ms), s[0], s[1], s[2], s[3], s[0], sb);
  }
}

static unsigned fix_min_(uint16_t v) { return v == 0xFFFF ? 0U : static_cast<unsigned>(v); }
static unsigned fix_min32_(uint32_t v) { return v == 0xFFFFFFFF ? 0U : static_cast<unsigned>(v); }

void AvenliBusV4::log_stats_() {
  ESP_LOGI(TAG,
           "STATS DISP pk=%u ok=%u bad=%u abort=%u drop=%u | MAIN pk=%u ok=%u bad=%u abort=%u "
           "drop=%u | fwd D->M=%u M->D=%u | qdrop=%u changes=%u",
           static_cast<unsigned>(display_.candidates), static_cast<unsigned>(display_.valid),
           static_cast<unsigned>(display_.bad), static_cast<unsigned>(display_.aborted),
           static_cast<unsigned>(display_.dropped), static_cast<unsigned>(main_.candidates),
           static_cast<unsigned>(main_.valid), static_cast<unsigned>(main_.bad),
           static_cast<unsigned>(main_.aborted), static_cast<unsigned>(main_.dropped),
           static_cast<unsigned>(forwarded_display_edges_),
           static_cast<unsigned>(forwarded_main_edges_),
           static_cast<unsigned>(packet_queue_dropped_), static_cast<unsigned>(changes_logged_));

  const uint16_t w = override_word_;
  ESP_LOGI(TAG,
           "CTRL %s | tx sent=%u coll=%u busydrop=%u ignored=%u | override mask=%02X val=%02X sp=%d | "
           "gap D->M=%u-%u ms M->D=%u-%u ms",
           control_active_ ? "AKTIV" : "fra", static_cast<unsigned>(tx_sent_),
           static_cast<unsigned>(tx_collisions_), static_cast<unsigned>(tx_dropped_busy_),
           static_cast<unsigned>(main_edges_ignored_), static_cast<unsigned>(w >> 8),
           static_cast<unsigned>(w & 0xFF), static_cast<int>(setpoint_override_),
           fix_min32_(gap_d2m_min_) / 1000U, static_cast<unsigned>(gap_d2m_max_) / 1000U,
           fix_min32_(gap_m2d_min_) / 1000U, static_cast<unsigned>(gap_m2d_max_) / 1000U);
  // Gap window restarts every stats period so it tracks the current mode.
  gap_d2m_min_ = gap_m2d_min_ = 0xFFFFFFFF;
  gap_d2m_max_ = gap_m2d_max_ = 0;

  if (debug_level_ >= 2) {
    ESP_LOGI(TAG,
             "TIMING DISP hdr L=%u H=%u short=%u-%u long=%u-%u high=%u-%u | "
             "MAIN hdr L=%u H=%u short=%u-%u long=%u-%u high=%u-%u",
             static_cast<unsigned>(display_.last_header_low_us),
             static_cast<unsigned>(display_.last_header_high_us), fix_min_(display_.short_low_min),
             static_cast<unsigned>(display_.short_low_max), fix_min_(display_.long_low_min),
             static_cast<unsigned>(display_.long_low_max), fix_min_(display_.high_min),
             static_cast<unsigned>(display_.high_max),
             static_cast<unsigned>(main_.last_header_low_us),
             static_cast<unsigned>(main_.last_header_high_us), fix_min_(main_.short_low_min),
             static_cast<unsigned>(main_.short_low_max), fix_min_(main_.long_low_min),
             static_cast<unsigned>(main_.long_low_max), fix_min_(main_.high_min),
             static_cast<unsigned>(main_.high_max));
  }
}

}  // namespace avenli_bus_v4
}  // namespace esphome
