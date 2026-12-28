#include "avenli_bus.h"

#include <cstring>
#include <cstdio>
#include <cmath>
#include <initializer_list>
#include "soc/gpio_struct.h"
#include "esp_system.h"
#include "esp_idf_version.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"
#include "soc/soc_caps.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

namespace esphome {
namespace avenli_bus_v4 {

static const char *const TAG = "avenli_bus_v4";

// ---------------------------------------------------------------------------
// Protocol timing
// ---------------------------------------------------------------------------
// Receiver timing and deadlines are shared with the host-tested decoder.

static constexpr uint32_t MIRROR_SUPPRESS_US = 50;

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

static const char *reset_name_(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON: return "power_on";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt_watchdog";
    case ESP_RST_TASK_WDT: return "task_watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    default: return "other_or_unknown";
  }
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

  // RMT failure must not disable the original bridge.
  if (!setup_rmt_())
    ESP_LOGW(TAG, "RMT unavailable; original panel pass-through only");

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

  ESP_LOGI(TAG, "V1.9.13-RMT bridge started: display=GPIO%d main=GPIO%d, control OFF, max setpoint %u C",
           static_cast<int>(display_gpio_), static_cast<int>(main_gpio_), max_setpoint_);
}

void AvenliBusV4::dump_config() {
  ESP_LOGCONFIG(TAG, "Avenli bus V4 - bridge V1.9.13-RMT (LOW decoder + HA control, C/F setpoint)");
  LOG_PIN("  Display bus: ", display_pin_);
  LOG_PIN("  Mainboard bus: ", main_pin_);
  ESP_LOGCONFIG(TAG, "  Command mode: %s",
                command_mode_ == COMMAND_MODE_TOGGLE ? "toggle (key press)" : "level (state)");
  ESP_LOGCONFIG(TAG, "  Setpoint range from HA: %u-%u C", min_setpoint_, max_setpoint_);
  ESP_LOGCONFIG(TAG, "  Protocol variant: %s", protocol_variant_name(configured_protocol_variant_));
  ESP_LOGCONFIG(TAG, "  Debug: %u; transmitter: RMT, ready=%s", debug_level_, tx_rmt_ready_.load() ? "yes" : "no");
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
  if (irq_gate_.load(std::memory_order_acquire) != 0) return;
  const uint32_t now = now_us32();
  // Count every raw IRQ, including self-echo and mirrored edges, before
  // touching the other pin. On a sustained storm mask both IRQs so the
  // watchdog/timer tasks can run; discard the partial telegram.
  const bool storm = src.irq_guard.observe(now);
  if (src.irq_guard.rapid) ++src.rapid_edges;
  if (storm) {
    trip_irq_guard_();
    return;
  }

  // During RMT TX the physical pin is still an input. Record actual
  // transitions, but do not mirror our own transmission to the panel.
  if (!from_display && tx_active_.load(std::memory_order_acquire)) {
    src.last_edge_us = now;
    main_edges_ignored_++;
    const uint32_t i = tx_readback_count_.load(std::memory_order_relaxed);
    if (i < RMT_FRAME_EDGES) {
      tx_readback_[i].t_us = now;
      tx_readback_[i].level = gpio_get_level_fast(src_gpio);
      tx_readback_count_.store(i + 1, std::memory_order_release);
    } else {
      tx_readback_overflow_.store(true, std::memory_order_release);
    }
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
  const uint32_t head = src.head.load(std::memory_order_relaxed);
  const uint32_t next = (head + 1) & BUF_MASK;
  if (next == src.tail.load(std::memory_order_acquire)) {
    src.dropped++;
    return;
  }
  src.buf[head].t_us = now;
  src.buf[head].us = static_cast<uint16_t>(elapsed > 65535 ? 65535 : elapsed);
  src.buf[head].level = level;
  src.head.store(next, std::memory_order_release);


}

// ---------------------------------------------------------------------------
// Decoder task (core 0)
// ---------------------------------------------------------------------------
void AvenliBusV4::decoder_task_entry_(void *arg) {
  static_cast<AvenliBusV4 *>(arg)->decoder_task_();
}

void AvenliBusV4::decoder_task_() {
  while (true) {
    if (recover_irq_guard_()) {
      vTaskDelay(1);
      continue;
    }
    drain_(display_, true);
    drain_(main_, false);
    if (irq_gate_.load(std::memory_order_acquire) != 0) continue;
    poll_tx_();
    manage_mode_();
    try_start_tx_();
    vTaskDelay(1);
  }
}

// This callback is in the GPIO ISR. Do not log, wait, allocate, decode
// or touch the RMT driver here. GPIO control functions are built in IRAM.
void AvenliBusV4::trip_irq_guard_() {
  uint32_t expected = 0;
  if (!irq_gate_.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) return;
  gpio_intr_disable(display_gpio_);
  gpio_intr_disable(main_gpio_);
  gpio_set_level_fast(display_gpio_, 1);
  gpio_set_level_fast(main_gpio_, 1);
  irq_storms_.fetch_add(1, std::memory_order_relaxed);
  irq_gate_.store(2, std::memory_order_release);
}

// Decoder-task recovery only. Masked wire is NOT a transparent bridge:
// a damaged frame is intentionally lost, no invented commands are emitted.
// Restore passive bridging only after both pins have sampled high for a
// quiet interval. Never automatically re-enable HA after an IRQ storm.
bool AvenliBusV4::recover_irq_guard_() {
  const uint32_t gate = irq_gate_.load(std::memory_order_acquire);
  if (gate == 0) return false;
  if (gate == 1) return true;
  if (gate == 2) {
    disconnect_rmt_();
    tx_active_.store(false, std::memory_order_release);
    tx_rmt_ready_.store(false, std::memory_order_release);
    tx_fault_pending_.store(false);
    tx_pending_ = false;
    control_requested_ = false;
    control_active_ = false;
    fallback_pending_ = false;
    bridge_display_to_mainboard_ = bridge_d2m_cfg_;
    override_word_ = 0;
    setpoint_override_ = -1;
    for (uint8_t i = 0; i < 3; ++i) press_frames_[i] = 0;
    for (Side *side : {&display_, &main_}) {
      side->tail.store(side->head.load(std::memory_order_acquire), std::memory_order_release);
      side->decoder.reset();
      side->suppress_level = -1;
      side->have_good = false;
      ++side->resyncs;
      ++side->aborted;
      side->irq_guard.reset();
    }
    xQueueReset(packet_queue_);
    irq_quiet_tracking_ = false;
    fallback_reason_.store(9, std::memory_order_release);
    irq_gate_.store(3, std::memory_order_release);
  }
  const uint32_t now = now_us32();
  if (gpio_get_level_fast(display_gpio_) == 0 || gpio_get_level_fast(main_gpio_) == 0) {
    irq_quiet_tracking_ = false;
    return true;
  }
  if (!irq_quiet_tracking_) {
    irq_quiet_since_ = now;
    irq_quiet_tracking_ = true;
    return true;
  }
  if (!elapsed_at_least(now, irq_quiet_since_, IDLE_BEFORE_TX_US)) return true;

  // Clear stale pending GPIO IRQs before restoring the original handlers.
  // Both bus pins are constrained to GPIO0..31.
  GPIO.status_w1tc = (1UL << static_cast<uint32_t>(display_gpio_)) |
                    (1UL << static_cast<uint32_t>(main_gpio_));
  display_.last_edge_us = main_.last_edge_us = now;
  const esp_err_t d = gpio_intr_enable(display_gpio_);
  const esp_err_t m = gpio_intr_enable(main_gpio_);
  if (d != ESP_OK || m != ESP_OK) {
    gpio_intr_disable(display_gpio_);
    gpio_intr_disable(main_gpio_);
    irq_quiet_tracking_ = false;
    return true;
  }
  irq_gate_.store(0, std::memory_order_release);
  return true;
}

bool AvenliBusV4::pop_(Side &s, Edge &e) {
  const uint32_t tail = s.tail.load(std::memory_order_relaxed);
  if (tail == s.head.load(std::memory_order_acquire)) return false;
  e.t_us = s.buf[tail].t_us;
  e.us = s.buf[tail].us;
  e.level = s.buf[tail].level;
  s.tail.store((tail + 1) & BUF_MASK, std::memory_order_release);
  return true;
}

void AvenliBusV4::rx_abort_(Side &s, bool from_display) {
  s.aborted++;
  if (from_display) {
    if (consecutive_display_bad_ < 255) consecutive_display_bad_++;
    if (control_active_ && consecutive_display_bad_ >= FALLBACK_BAD_DISPLAY)
      enter_fallback_(1);
  }
}

void AvenliBusV4::drain_(Side &s, bool from_display) {
  // A dropped edge invalidates the entire in-flight telegram. Never splice
  // together bits from opposite sides of a ring-buffer overflow.
  const uint32_t dropped = s.dropped;
  if (dropped != s.observed_drops) {
    s.observed_drops = dropped;
    s.tail.store(s.head.load(std::memory_order_acquire), std::memory_order_release);
    s.decoder.reset();
    s.resyncs++;
    rx_abort_(s, from_display);
    if (control_active_) enter_fallback_(4);
    return;
  }
  Edge e;
  // Give the other side and timer task a chance even on a noisy bus.
  for (uint16_t i = 0; i < 192; i++) {
    if (!pop_(s, e)) {
      if (s.decoder.expire(now_us32())) {
        s.rx_timeouts++;
        rx_abort_(s, from_display);
      }
      break;
    }
    if (s.dropped != s.observed_drops) break;
    process_edge_(s, e, from_display);
  }
}

void AvenliBusV4::process_edge_(Side &s, Edge e, bool from_display) {
  const auto r = s.decoder.consume(e.t_us, e.us, e.level);
  if (r.timing_error) s.timing_errors++;
  if (r.aborted) rx_abort_(s, from_display);
  if (r.header) {
    s.headers++;
    s.last_header_low_us = r.header_low;
    s.last_header_high_us = e.us;
    s.frame_start_us = e.t_us - e.us - r.header_low;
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
  }
  if (r.low_bit) {
    uint16_t &lo = e.us > LOW_THRESHOLD ? s.long_low_min : s.short_low_min;
    uint16_t &hi = e.us > LOW_THRESHOLD ? s.long_low_max : s.short_low_max;
    if (e.us < lo) lo = e.us;
    if (e.us > hi) hi = e.us;
  }
  if (r.high_bit) {
    if (e.us < s.high_min) s.high_min = e.us;
    if (e.us > s.high_max) s.high_max = e.us;
  }
  if (!r.frame || s.dropped != s.observed_drops) return;
  s.candidates++;
  s.frame_end_us = e.t_us;
  const uint8_t *p = s.decoder.packet();
  const bool poll = is_poll_(p);
  const bool ok = checksum_(p);
  if (ok) s.valid++;
  else if (!poll) s.bad++;

  // Do not revive communications by decoding old buffered telegrams.
  if (elapsed_at_least(now_us32(), e.t_us, TX_PENDING_TIMEOUT_US)) {
    rx_abort_(s, from_display);
    return;
  }
  uint8_t sent[4];
  bool patched = false;
  if (from_display) {
    on_display_frame_(p, ok, sent, patched);
    if (ok && panel_command_frame(protocol_variant_, p) && plausible_panel_setpoint(p)) {
      s.have_good = true;
      s.last_good_us = e.t_us;
    }
  } else {
    memcpy(sent, p, 4);
    if (ok && !poll && mainboard_status_frame(protocol_variant_, p) &&
        (p[1] & 0x08) == 0 && p[0] >= 1 && p[0] <= 60) {
      s.have_good = true;
      s.last_good_us = e.t_us;
    }
  }
  enqueue_packet_(p, sent, from_display, ok, poll, patched, e.t_us);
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

  if (!control_active_ || !control_requested_) {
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
  tx_pending_since_us_ = display_.frame_end_us;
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

// Only take over on a healthy bus. On loss of communication, release the
// transmitter and return to the original bridge, not an invented status.
void AvenliBusV4::manage_mode_() {
  const uint32_t now = now_us32();
  const bool display_fresh = display_.have_good &&
      !elapsed_at_least(now, display_.last_good_us, MAIN_STATUS_TIMEOUT_US);
  const bool main_fresh = main_.have_good &&
      !elapsed_at_least(now, main_.last_good_us, MAIN_STATUS_TIMEOUT_US);

  if (!display_fresh) display_.have_good = false;
  if (!main_fresh) main_.have_good = false;

  if (control_active_) {
    if (tx_fault_pending_.exchange(false)) enter_fallback_(7);
    else if (!display_fresh) enter_fallback_(5);
    else if (!main_fresh) enter_fallback_(6);
    else if (consecutive_collisions_ >= FALLBACK_COLLISIONS) enter_fallback_(3);
    else if (elapsed_at_least(now, last_tx_ok_us_, FALLBACK_NO_TX_US)) enter_fallback_(2);
  }

  if (fallback_pending_) control_requested_ = false;
  if (control_requested_ == control_active_) {
    fallback_pending_ = false;
    return;
  }
  if (tx_active_) return;
  const bool display_idle = gpio_get_level_fast(display_gpio_) != 0 &&
      elapsed_at_least(now, display_.last_edge_us, IDLE_BEFORE_TX_US);
  if (control_requested_) {
    if (!tx_rmt_ready_.load()) {
      enter_fallback_(8);
      return;
    }
    if (!display_fresh || !main_fresh || protocol_variant_ == ProtocolVariant::AUTO) {
      enter_fallback_(!display_fresh ? 5 : 6);
      return;
    }
    if (!display_idle) return;
    bridge_display_to_mainboard_ = false;
    gpio_set_level_fast(main_gpio_, 1);
    last_tx_ok_us_ = now;
    consecutive_collisions_ = 0;
    consecutive_display_bad_ = 0;
    control_active_ = true;
  } else {
    // An error must not strand the bridge indefinitely waiting for an idle edge.
    if (!display_idle && !(fallback_pending_ &&
        elapsed_at_least(now, fallback_requested_us_, 250000))) return;
    tx_pending_ = false;
    gpio_set_level_fast(main_gpio_, 1);
    override_word_ = 0;
    setpoint_override_ = -1;
    for (uint8_t i = 0; i < 3; i++) press_frames_[i] = 0;
    bridge_display_to_mainboard_ = bridge_d2m_cfg_;
    control_active_ = false;
    fallback_pending_ = false;
  }
}

void AvenliBusV4::enter_fallback_(uint8_t reason) {
  if (fallback_pending_ || (!control_requested_ && !control_active_)) return;
  control_requested_ = false;
  fallback_pending_ = true;
  fallback_requested_us_ = now_us32();
  fallback_reason_ = reason;
  tx_pending_ = false;
}

// ---------------------------------------------------------------------------
// Transmitter (display -> mainboard)
// ---------------------------------------------------------------------------
// Keep the GPIO matrix on its original software output except while a
// finite RMT transaction is in progress. Setting the output latch high before
// routing it restores open-drain release even if the RMT hardware is stuck.
void AvenliBusV4::disconnect_rmt_() {
  gpio_set_level_fast(main_gpio_, 1);
  esp_rom_gpio_connect_out_signal(main_gpio_, SIG_GPIO_OUT_IDX, false, false);
}

void AvenliBusV4::log_rmt_init_() {
  ESP_LOGI(TAG, "RMTINIT stage=%s err=%d(%s) signal=%u od=%u ie=%u oe=%u before_od=%u before_ie=%u",
           tx_rmt_init_stage_, static_cast<int>(tx_rmt_init_error_),
           esp_err_to_name(static_cast<esp_err_t>(tx_rmt_init_error_)),
           static_cast<unsigned>(tx_rmt_init_signal_), static_cast<unsigned>(tx_rmt_init_od_),
           static_cast<unsigned>(tx_rmt_init_ie_), static_cast<unsigned>(tx_rmt_init_oe_),
           static_cast<unsigned>(tx_rmt_before_od_), static_cast<unsigned>(tx_rmt_before_ie_));
}

bool AvenliBusV4::setup_rmt_() {
  static_assert(SOC_RMT_MEM_WORDS_PER_CHANNEL >= RMT_FRAME_SYMBOLS + 1,
                "Entire telegram and EOF must fit in one hardware RMT block");
  // Regardless of the failure stage, return to the original GPIO route.
  // Never authorize HA control unless the actual hardware pad is verified.
  auto fail = [&](const char *stage, esp_err_t error) {
    tx_rmt_init_stage_ = stage;
    tx_rmt_init_error_ = static_cast<int32_t>(error);
    disconnect_rmt_();
    gpio_set_direction(main_gpio_, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_pull_mode(main_gpio_, GPIO_FLOATING);
    // No transaction has been queued during setup. Free failed allocations
    // while the GPIO bridge owns the wire (do not starve the RGB LED).
    if (tx_encoder_ != nullptr) {
      rmt_del_encoder(tx_encoder_);
      tx_encoder_ = nullptr;
    }
    if (tx_rmt_ != nullptr) {
      rmt_del_channel(tx_rmt_);
      tx_rmt_ = nullptr;
      // RMT teardown can reset/disconnect its GPIO; explicitly restore it.
      disconnect_rmt_();
      gpio_set_direction(main_gpio_, GPIO_MODE_INPUT_OUTPUT_OD);
      gpio_set_pull_mode(main_gpio_, GPIO_FLOATING);
    }
    log_rmt_init_();
    return false;
  };
  rmt_tx_channel_config_t cfg{};
  cfg.gpio_num = main_gpio_;
  cfg.clk_src = RMT_CLK_SRC_DEFAULT;
  cfg.resolution_hz = 1000000;
  cfg.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL;
  cfg.trans_queue_depth = 1;
  cfg.flags.invert_out = true; // default peripheral idle zero => wire released
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
  cfg.flags.io_loop_back = true;
  cfg.flags.io_od_mode = true;
#else
  // IDF 6 makes pad configuration the application's responsibility.
  esp_err_t pre = gpio_od_enable(main_gpio_);
  if (pre != ESP_OK) return fail("pre_open_drain", pre);
  pre = gpio_input_enable(main_gpio_);
  if (pre != ESP_OK) return fail("pre_input", pre);
#endif
  const esp_err_t channel_result = rmt_new_tx_channel(&cfg, &tx_rmt_);
  if (channel_result != ESP_OK) return fail("channel_allocate", channel_result);

  // The RMT driver connected its signal while creating the channel.
  // Capture the route, immediately disconnect it, and restore the GPIO pad.
  // A driver may configure the IO itself, so the first OD/IE snapshot is
  // diagnostic only; enforce and verify those settings after configuration.
  gpio_io_config_t before{};
  const esp_err_t before_result = gpio_get_io_config(main_gpio_, &before);
  tx_rmt_init_signal_ = before.sig_out;
  tx_rmt_before_od_ = before.od;
  tx_rmt_before_ie_ = before.ie;
  disconnect_rmt_();
  if (before_result != ESP_OK) return fail("read_route", before_result);
  if (before.sig_out == SIG_GPIO_OUT_IDX) return fail("no_rmt_route", ESP_ERR_INVALID_STATE);
  tx_rmt_signal_ = before.sig_out;

  // gpio_set_direction() is used only while the normal GPIO route owns the
  // wire; its output-enable routine resets the peripheral matrix route.
  esp_err_t pad = gpio_set_direction(main_gpio_, GPIO_MODE_INPUT_OUTPUT_OD);
  if (pad != ESP_OK) return fail("pad_direction", pad);
  pad = gpio_set_pull_mode(main_gpio_, GPIO_FLOATING);
  if (pad != ESP_OK) return fail("pad_pull", pad);

  // Recheck the passive pad and then the intended RMT route. Do not send a
  // pulse: RMT zero/idle is inverted, so it remains released.
  gpio_io_config_t passive{};
  const esp_err_t passive_result = gpio_get_io_config(main_gpio_, &passive);
  tx_rmt_init_od_ = passive.od;
  tx_rmt_init_ie_ = passive.ie;
  tx_rmt_init_oe_ = passive.oe;
  if (passive_result != ESP_OK) return fail("read_passive_pad", passive_result);
  if (!passive.od || !passive.ie || !passive.oe) return fail("passive_pad_check", ESP_ERR_INVALID_STATE);
  // No gpio_set_direction() while the peripheral is routed; it would
  // silently reset the matrix back to ordinary GPIO.
  esp_rom_gpio_connect_out_signal(main_gpio_, tx_rmt_signal_, true, false);
  gpio_io_config_t routed{};
  const esp_err_t routed_result = gpio_get_io_config(main_gpio_, &routed);
  tx_rmt_init_od_ = routed.od;
  tx_rmt_init_ie_ = routed.ie;
  tx_rmt_init_oe_ = routed.oe;
  disconnect_rmt_();
  if (routed_result != ESP_OK) return fail("read_rmt_pad", routed_result);
  if (!routed.od || !routed.ie || routed.sig_out != tx_rmt_signal_)
    return fail("rmt_pad_check", ESP_ERR_INVALID_STATE);

  rmt_copy_encoder_config_t encoder_config{};
  const esp_err_t encoder_result = rmt_new_copy_encoder(&encoder_config, &tx_encoder_);
  if (encoder_result != ESP_OK) return fail("encoder_allocate", encoder_result);
  rmt_tx_event_callbacks_t callbacks{};
  callbacks.on_trans_done = tx_done_isr_;
  const esp_err_t callback_result = rmt_tx_register_event_callbacks(tx_rmt_, &callbacks, this);
  if (callback_result != ESP_OK) return fail("callback_register", callback_result);
  const esp_err_t enable_result = rmt_enable(tx_rmt_);
  if (enable_result != ESP_OK) return fail("channel_enable", enable_result);
  disconnect_rmt_();
  tx_rmt_init_stage_ = "ready";
  tx_rmt_init_error_ = ESP_OK;
  tx_rmt_ready_.store(true);
  log_rmt_init_();
  return true;
}

bool AvenliBusV4::tx_done_isr_(rmt_channel_handle_t,
                               const rmt_tx_done_event_data_t *, void *arg) {
  static_cast<AvenliBusV4 *>(arg)->tx_done_.store(true, std::memory_order_release);
  return false;
}

void AvenliBusV4::try_start_tx_() {
  if (irq_gate_.load(std::memory_order_acquire) != 0 ||
      !tx_rmt_ready_.load() || !tx_pending_ || tx_active_ ||
      !control_active_ || !control_requested_) return;
  const uint32_t now = now_us32();
  if (elapsed_at_least(now, tx_pending_since_us_, TX_PENDING_TIMEOUT_US)) {
    tx_pending_ = false;
    tx_dropped_busy_++;
    return;
  }
  if (gpio_get_level_fast(main_gpio_) == 0 ||
      !elapsed_at_least(now, main_.last_edge_us, IDLE_BEFORE_TX_US)) return;

  // Prepare all 33 symbols before taking ownership of the wire.
  tx_duration_us_ = build_tx_waveform(tx_pending_packet_, tx_wire_);
  for (uint8_t i = 0; i < RMT_FRAME_SYMBOLS; ++i) {
    tx_symbols_[i].duration0 = tx_wire_[i].low_us;
    tx_symbols_[i].level0 = 1; // inverted -> physical LOW
    tx_symbols_[i].duration1 = tx_wire_[i].high_us;
    tx_symbols_[i].level1 = 0; // inverted -> physical HIGH (released)
  }
  tx_pending_ = false;
  tx_checked_edges_ = 0;
  tx_readback_count_.store(0, std::memory_order_relaxed);
  tx_readback_overflow_.store(false, std::memory_order_relaxed);
  tx_done_.store(false, std::memory_order_relaxed);
  tx_started_us_ = tx_readback_last_us_ = now_us32();
  tx_active_.store(true, std::memory_order_release);
  esp_rom_gpio_connect_out_signal(main_gpio_, tx_rmt_signal_, true, false);
  gpio_io_config_t io{};
  if (gpio_get_io_config(main_gpio_, &io) != ESP_OK || !io.od || !io.ie ||
      io.sig_out != tx_rmt_signal_) {
    fail_tx_(TX_RMT_START);
    return;
  }
  if (gpio_get_level_fast(main_gpio_) == 0) {
    fail_tx_(TX_READBACK);
    return;
  }
  rmt_transmit_config_t cfg{};
  cfg.loop_count = 0; // finite, exactly one telegram
  cfg.flags.eot_level = 0; // inverted -> release open drain
  cfg.flags.queue_nonblocking = true;
  if (irq_gate_.load(std::memory_order_acquire) != 0) {
    fail_tx_(TX_READBACK);
    return;
  }
  const esp_err_t result = rmt_transmit(tx_rmt_, tx_encoder_, tx_symbols_, sizeof(tx_symbols_), &cfg);
  if (result != ESP_OK) fail_tx_(TX_RMT_START, 0, static_cast<int32_t>(result));
}

void AvenliBusV4::fail_tx_(TxFailure reason, uint32_t pulse_us, int32_t driver_error) {
  // Detach first; never wait for the peripheral or disable it with the bus
  // connected. A finite transaction may complete on the disconnected output.
  // Do not reuse the RMT channel after any fault until the ESP32 is restarted.
  disconnect_rmt_();
  tx_active_.store(false, std::memory_order_release);
  tx_rmt_ready_.store(false);
  tx_last_failure_ = reason;
  tx_last_error_us_ = pulse_us;
  tx_last_arm_error_ = driver_error;
  tx_last_failed_step_ = tx_checked_edges_;
  if (reason == TX_READBACK) tx_collisions_++;
  if (reason == TX_DEADLINE) tx_timeouts_++;
  tx_timing_errors_++;
  tx_fault_pending_.store(true);
}

void AvenliBusV4::poll_tx_() {
  if (!tx_active_.load()) return;
  if (tx_readback_overflow_.load(std::memory_order_acquire)) {
    fail_tx_(TX_READBACK);
    return;
  }

  // Verify the actual GPIO echo; a missing, unexpected or stretched pulse
  // may be a bus collision or missed capture, so never report it as sent.
  const uint32_t captured = tx_readback_count_.load(std::memory_order_acquire);
  while (tx_checked_edges_ < captured) {
    const uint32_t time = tx_readback_[tx_checked_edges_].t_us;
    const uint8_t level = tx_readback_[tx_checked_edges_].level;
    const uint32_t pulse = time - tx_readback_last_us_;
    if (!tx_readback_edge_valid(tx_wire_, tx_checked_edges_, level, pulse)) {
      fail_tx_(TX_READBACK, pulse);
      return;
    }
    tx_readback_last_us_ = time;
    tx_checked_edges_++;
  }
  const uint32_t now = now_us32();
  if (elapsed_at_least(now, tx_started_us_, TX_FRAME_TIMEOUT_US)) {
    fail_tx_(TX_DEADLINE, now - tx_started_us_);
    return;
  }
  if (tx_checked_edges_ < RMT_FRAME_EDGES &&
      elapsed_at_least(now, tx_readback_last_us_, TX_STEP_TIMEOUT_US)) {
    fail_tx_(TX_DEADLINE, now - tx_readback_last_us_);
    return;
  }
  // Driver completion is an ISR notification, not a blocking/polling API.
  // If it never arrives the independent frame deadline above detaches TX.
  if (!elapsed_at_least(now, tx_started_us_, tx_duration_us_) ||
      !tx_done_.load(std::memory_order_acquire)) return;
  // A completion from the RMT peripheral is not proof of correct wire output.
  // Require all physical edges and a released bus before counting completion.
  if (tx_checked_edges_ != RMT_FRAME_EDGES || gpio_get_level_fast(main_gpio_) == 0 ||
      tx_readback_overflow_.load(std::memory_order_acquire)) {
    fail_tx_(TX_READBACK);
    return;
  }
  disconnect_rmt_();
  tx_active_.store(false, std::memory_order_release);
  tx_sent_++;
  last_tx_ok_us_ = now;
  consecutive_collisions_ = 0;
}

void AvenliBusV4::enqueue_packet_(const uint8_t *p, const uint8_t *sent, bool from_display,
                                  bool checksum_ok, bool poll, bool patched, uint32_t rx_us) {
  PacketEvent event{};
  memcpy(event.packet, p, 4);
  memcpy(event.sent, sent, 4);
  event.from_display = from_display ? 1 : 0;
  event.checksum_ok = checksum_ok ? 1 : 0;
  event.is_poll = poll ? 1 : 0;
  event.patched = patched ? 1 : 0;
  const uint64_t now = esp_timer_get_time();
  const uint32_t age = static_cast<uint32_t>(now) - rx_us;
  event.t_ms = static_cast<uint32_t>((now - age) / 1000);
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
    expire_feedback_(static_cast<uint32_t>(esp_timer_get_time() / 1000));
    if (state && (!tx_rmt_ready_.load() || irq_gate_.load() != 0)) {
      ESP_LOGW(TAG, "HA control unavailable: RMT not ready or GPIO storm lockout");
      if (strcmp(tx_rmt_init_stage_, "ready") != 0) log_rmt_init_();
      if (control_switch_ != nullptr) control_switch_->publish_state(false);
      return;
    }
    if (state && (protocol_variant_ == ProtocolVariant::AUTO ||
                  !have_main_status_ || !have_panel_setpoint_)) {
      ESP_LOGW(TAG, "HA control unavailable: waiting for fresh panel and mainboard data");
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
  expire_feedback_(static_cast<uint32_t>(esp_timer_get_time() / 1000));
  const bool actual = have_main_status_ && ((main_status_ >> bit) & 1U);

  if (!control_requested_ || !control_active_ || !tx_rmt_ready_.load() ||
      irq_gate_.load() != 0 || (state && !have_main_status_)) {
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
  if (!std::isfinite(value)) return;
  const int v = value > max_setpoint_ ? max_setpoint_ :
                value < min_setpoint_ ? min_setpoint_ : static_cast<int>(value + 0.5f);

  if (!control_requested_ || !control_active_ || !tx_rmt_ready_.load() || irq_gate_.load() != 0) {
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
  const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
  if (elapsed_at_least(now, event.t_ms, MAIN_STATUS_TIMEOUT_MS)) return;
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
    publish_display_(p, event.t_ms);
  else if (!from_display && mainboard_status_frame(protocol_variant_, p))
    publish_main_(p, event.t_ms);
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

void AvenliBusV4::publish_display_(const uint8_t *p, uint32_t rx_ms) {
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
    have_panel_setpoint_ = true;
    last_panel_setpoint_ms_ = rx_ms;
    if (setpoint_sensor_ != nullptr &&
        (!setpoint_sensor_->has_state() || setpoint_sensor_->state != sp))
      setpoint_sensor_->publish_state(sp);
    // The slider follows the panel unless HA has an active override.
    if (setpoint_number_ != nullptr && setpoint_override_ < 0 &&
        (!setpoint_number_->has_state() || setpoint_number_->state != sp))
      setpoint_number_->publish_state(sp);
  }
}

void AvenliBusV4::publish_main_(const uint8_t *p, uint32_t rx_ms) {
  // bit 3 = 1 marks the Fahrenheit telegram. Only the Celsius one is used.
  if ((p[1] & 0x08) != 0) return;

  const float t = p[0];
  if (t < 1 || t > 60) return;
  if (temp_sensor_ != nullptr &&
      (!temp_sensor_->has_state() || temp_sensor_->state != t))
    temp_sensor_->publish_state(t);

  main_status_ = p[1];
  have_main_status_ = true;
  last_main_status_ms_ = rx_ms;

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

void AvenliBusV4::expire_feedback_(uint32_t now_ms) {
  if (have_main_status_ && elapsed_at_least(now_ms, last_main_status_ms_, MAIN_STATUS_TIMEOUT_MS)) {
    have_main_status_ = false;
    main_status_ = 0;
    // Unknown, not a fabricated OFF measurement. HA must require fresh positive flow feedback.
    if (temp_sensor_ != nullptr) temp_sensor_->publish_state(NAN);
    if (pump_sensor_ != nullptr) pump_sensor_->invalidate_state();
    if (bubbles_sensor_ != nullptr) bubbles_sensor_->invalidate_state();
    if (heater_sensor_ != nullptr) heater_sensor_->invalidate_state();
    for (uint8_t i = 0; i < 3; i++) toggle_pending_[i] = false;
    ESP_LOGW(TAG, "Mainboard feedback expired");
  }
  if (have_panel_setpoint_ && elapsed_at_least(now_ms, last_panel_setpoint_ms_, MAIN_STATUS_TIMEOUT_MS)) {
    have_panel_setpoint_ = false;
    display_setpoint_ = 0;
    if (setpoint_sensor_ != nullptr) setpoint_sensor_->publish_state(NAN);
    ESP_LOGW(TAG, "Panel setpoint expired");
  }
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
  expire_feedback_(diagnostic_now);
  if (handled > 1 || diagnostic_now - last_diagnostics_update_ms_ >= 500) {
    last_diagnostics_update_ms_ = diagnostic_now;
    publish_mainboard_diagnostics_(diagnostic_now);
  }

  // Fallback reported by the decoder task
  const uint8_t reason = fallback_reason_.exchange(0);
  if (reason != 0) {
    const char *txt = reason == 1 ? "gentagne struktur-/checksumfejl fra display"
                      : reason == 2 ? "ingen telegrammer sendt til mainboard i 2 sek."
                                    : reason == 3 ? "gentagne kollisioner på mainboard-bussen"
                      : reason == 4 ? "tabte bus-edges / overbelastning"
                      : reason == 5 ? "ingen friske displaytelegrammer"
                      : reason == 6 ? "ingen frisk mainboard-feedback"
                      : reason == 7 ? "RMT TX timingfejl eller timeout"
                      : reason == 9 ? "GPIO interrupt storm; afventer rolig bus, HA-styring låst indtil genstart"
                                    : "RMT transmitter ikke klar";
    ESP_LOGW(TAG, "FALLBACK: %s", txt);
    if (reason == 7) {
      const auto failure = tx_last_failure_;
      const char *failure_name = failure == TX_RMT_START ? "rmt_start" :
          failure == TX_RMT_WAIT ? "rmt_wait" :
          failure == TX_READBACK ? "readback_mismatch" :
          failure == TX_DEADLINE ? "watchdog_deadline" : "unknown";
      ESP_LOGW(TAG, "TXFAULT reason=%s edge=%u pulse_or_elapsed=%u us driver_error=%d; RMT disabled until restart",
               failure_name, static_cast<unsigned>(tx_last_failed_step_),
               static_cast<unsigned>(tx_last_error_us_), static_cast<int>(tx_last_arm_error_));
    }
    if (reason == 9) {
      // Do not let HA keep stale positive flow/temperature feedback from
      // before a storm. The next valid fresh telegram will restore it.
      last_main_status_ms_ = diagnostic_now - MAIN_STATUS_TIMEOUT_MS;
      last_panel_setpoint_ms_ = diagnostic_now - MAIN_STATUS_TIMEOUT_MS;
      expire_feedback_(diagnostic_now);
    }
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

  ESP_LOGI(TAG, "HEALTH DISP timing=%u timeout=%u resync=%u rapid=%u | MAIN timing=%u timeout=%u resync=%u rapid=%u | TX RMT ready=%s timing=%u timeout=%u readback=%u/66 | feedback=%s | boot=%s(%d)",
           static_cast<unsigned>(display_.timing_errors), static_cast<unsigned>(display_.rx_timeouts),
           static_cast<unsigned>(display_.resyncs), static_cast<unsigned>(display_.rapid_edges),
           static_cast<unsigned>(main_.timing_errors), static_cast<unsigned>(main_.rx_timeouts),
           static_cast<unsigned>(main_.resyncs), static_cast<unsigned>(main_.rapid_edges),
           tx_rmt_ready_.load() ? "yes" : "no",
           static_cast<unsigned>(tx_timing_errors_), static_cast<unsigned>(tx_timeouts_),
           static_cast<unsigned>(tx_readback_count_.load()), have_main_status_ ? "fresh" : "unknown",
           reset_name_(esp_reset_reason()), static_cast<int>(esp_reset_reason()));
  if (!tx_rmt_ready_.load() && strcmp(tx_rmt_init_stage_, "ready") != 0) log_rmt_init_();
  ESP_LOGI(TAG, "IRQGUARD storms=%u gate=%u TX done=%u",
           static_cast<unsigned>(irq_storms_.load()), static_cast<unsigned>(irq_gate_.load()),
           static_cast<unsigned>(tx_done_.load()));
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
