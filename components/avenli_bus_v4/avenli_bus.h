#pragma once

#include <cstdint>
#include <atomic>
#include "bus_timing.h"
#include "rmt_waveform.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "protocol.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/number/number.h"

namespace esphome {
namespace avenli_bus_v4 {

class AvenliBusV4;

// Function ids for switches
enum : uint8_t {
  FN_PUMP = 0,
  FN_BUBBLES = 1,
  FN_HEATER = 2,
  FN_CONTROL = 10,  // master switch "HA-styring aktiv"
};

enum CommandMode : uint8_t {
  COMMAND_MODE_LEVEL = 0,   // display sends a steady state bit
  COMMAND_MODE_TOGGLE = 1,  // display sends a short key press
};

class AvenliControlSwitchV4 : public switch_::Switch {
 public:
  void set_parent(AvenliBusV4 *p) { parent_ = p; }
  void set_function(uint8_t f) { function_ = f; }

 protected:
  void write_state(bool state) override;
  AvenliBusV4 *parent_{nullptr};
  uint8_t function_{0};
};

class AvenliSetpointNumberV4 : public number::Number {
 public:
  void set_parent(AvenliBusV4 *p) { parent_ = p; }

 protected:
  void control(float value) override;
  AvenliBusV4 *parent_{nullptr};
};

class AvenliBusV4 : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE + 1.0f; }

  void set_display_bus_pin(InternalGPIOPin *p) { display_pin_ = p; }
  void set_mainboard_bus_pin(InternalGPIOPin *p) { main_pin_ = p; }
  void set_bridge_enabled(bool v) { bridge_enabled_ = v; }
  void set_bridge_display_to_mainboard(bool v) {
    bridge_display_to_mainboard_ = v;
    bridge_d2m_cfg_ = v;
  }
  void set_bridge_mainboard_to_display(bool v) { bridge_mainboard_to_display_ = v; }
  void set_debug_level(uint8_t v) { debug_level_ = v; }
  void set_max_setpoint(uint8_t v) { max_setpoint_ = v; }
  void set_min_setpoint(uint8_t v) { min_setpoint_ = v; }
  void set_command_mode(uint8_t v) { command_mode_ = v; }
  void set_protocol_variant(uint8_t v) {
    configured_protocol_variant_ = static_cast<ProtocolVariant>(v);
    protocol_variant_ = configured_protocol_variant_;
  }
  void set_raw_byte_sensor(uint8_t frame, uint8_t byte, sensor::Sensor *s) {
    if (frame < 3 && byte < 4) raw_byte_sensors_[frame][byte] = s;
  }
  void set_mainboard_frame_sensor(uint8_t index, text_sensor::TextSensor *s) {
    if (index < 2) mainboard_frame_sensors_[index] = s;
  }
  void set_mainboard_fault_candidate_sensor(text_sensor::TextSensor *s) {
    mainboard_fault_candidate_sensor_ = s;
  }
  void set_mainboard_fault_code_sensor(text_sensor::TextSensor *s) {
    mainboard_fault_code_sensor_ = s;
  }
  void set_mainboard_fault_raw_sensor(sensor::Sensor *s) {
    mainboard_fault_raw_sensor_ = s;
  }
  void set_current_temperature_sensor(sensor::Sensor *s) { temp_sensor_ = s; }
  void set_setpoint_sensor(sensor::Sensor *s) { setpoint_sensor_ = s; }
  void set_pump_sensor(binary_sensor::BinarySensor *s) { pump_sensor_ = s; }
  void set_bubbles_sensor(binary_sensor::BinarySensor *s) { bubbles_sensor_ = s; }
  void set_heater_sensor(binary_sensor::BinarySensor *s) { heater_sensor_ = s; }
  void set_control_switch(uint8_t f, AvenliControlSwitchV4 *s);
  void set_setpoint_number(AvenliSetpointNumberV4 *n) { setpoint_number_ = n; }

  // Called from Home Assistant (core 1)
  void set_control_state(uint8_t function, bool state);
  void set_setpoint_request(float value);

 protected:
  static constexpr uint16_t BUF_SIZE = 1024;
  static constexpr uint16_t BUF_MASK = BUF_SIZE - 1;

  struct Edge {
    uint32_t t_us;
    uint16_t us;
    uint8_t level;
  };

  struct Side {
    volatile Edge buf[BUF_SIZE]{};
    std::atomic<uint32_t> head{0};
    std::atomic<uint32_t> tail{0};
    volatile uint32_t last_edge_us{0};
    volatile uint32_t edges{0};
    volatile uint32_t dropped{0};

    // Prevent the edge mirrored to the opposite GPIO from being mirrored back.
    volatile int8_t suppress_level{-1};
    volatile uint32_t suppress_until_us{0};

    TimingDecoder decoder{};
    uint32_t observed_drops{0};
    RapidEdgeGuard irq_guard{};  // ISR only, reset while both interrupts are masked
    volatile uint32_t rapid_edges{0};
    uint32_t timing_errors{0};
    uint32_t rx_timeouts{0};
    uint32_t resyncs{0};
    uint32_t last_good_us{0};
    bool have_good{false};
    uint32_t headers{0};
    uint32_t candidates{0};
    uint32_t valid{0};
    uint32_t bad{0};
    uint32_t aborted{0};
    uint16_t last_header_low_us{0};
    uint16_t last_header_high_us{0};
    uint16_t short_low_min{0xFFFF};
    uint16_t short_low_max{0};
    uint16_t long_low_min{0xFFFF};
    uint16_t long_low_max{0};
    uint16_t high_min{0xFFFF};
    uint16_t high_max{0};

    // Frame timing (actual captured edge timestamps, written by decoder task)
    uint32_t frame_start_us{0};
    uint32_t frame_end_us{0};
  };

  struct PacketEvent {
    uint8_t packet[4];
    uint8_t sent[4];  // display only: what was actually sent to mainboard
    uint8_t from_display;
    uint8_t checksum_ok;
    uint8_t is_poll;
    uint8_t patched;  // display only: sent != packet
    uint32_t t_ms;
  };

  // ---- pins / bridge ----
  InternalGPIOPin *display_pin_{nullptr};
  InternalGPIOPin *main_pin_{nullptr};
  gpio_num_t display_gpio_{GPIO_NUM_NC};
  gpio_num_t main_gpio_{GPIO_NUM_NC};
  Side display_{};
  Side main_{};

  volatile bool bridge_enabled_{true};
  volatile bool bridge_display_to_mainboard_{true};
  volatile bool bridge_mainboard_to_display_{true};
  bool bridge_d2m_cfg_{true};
  uint8_t debug_level_{2};

  // ---- control configuration ----
  uint8_t max_setpoint_{40};
  uint8_t min_setpoint_{20};
  uint8_t command_mode_{COMMAND_MODE_LEVEL};
  ProtocolVariant configured_protocol_variant_{ProtocolVariant::AUTO};
  volatile ProtocolVariant protocol_variant_{ProtocolVariant::AUTO};  // decoder writes once per boot
  AutoProtocolDetector protocol_detector_{};  // decoder task only
  bool protocol_detection_logged_{false};     // application loop only

  // ---- control state (shared core 0 / core 1) ----
  volatile bool control_requested_{false};  // set by HA
  volatile bool control_active_{false};     // actual mode, set by decoder task
  std::atomic<uint8_t> fallback_reason_{0};     // set by decoder task, read+cleared by loop
  // LEVEL mode: one 16-bit word = (mask << 8) | value, so one write is atomic.
  volatile uint16_t override_word_{0};
  // Setpoint override, -1 = none (follow display)
  volatile int16_t setpoint_override_{-1};
  // TOGGLE mode: frames left to hold the "pressed" bit, per bit 0..2
  volatile uint8_t press_frames_[3]{0, 0, 0};

  // decoder-task-only
  uint8_t last_display_byte0_{0};
  uint8_t last_display_byte1_{0};
  bool have_last_display_{false};
  uint8_t consecutive_display_bad_{0};

  // ---- transmitter (display -> mainboard, store-and-forward) ----
  rmt_channel_handle_t tx_rmt_{nullptr};
  rmt_encoder_handle_t tx_encoder_{nullptr};
  std::atomic<bool> tx_rmt_ready_{false};
  uint32_t tx_rmt_signal_{0};
  // Persist boot diagnostics; API logging often connects after setup().
  const char *tx_rmt_init_stage_{"not_started"};
  int32_t tx_rmt_init_error_{0};
  uint32_t tx_rmt_init_signal_{0};
  uint8_t tx_rmt_init_od_{0};
  uint8_t tx_rmt_init_ie_{0};
  uint8_t tx_rmt_init_oe_{0};
  uint8_t tx_rmt_before_od_{0};
  uint8_t tx_rmt_before_ie_{0};
  void log_rmt_init_();
  TxWireSymbol tx_wire_[RMT_FRAME_SYMBOLS]{};
  rmt_symbol_word_t tx_symbols_[RMT_FRAME_SYMBOLS]{};
  struct TxReadbackEdge { uint32_t t_us; uint8_t level; };
  // ISR is the only writer during an active transfer. Publish each captured
  // edge after writing it. Decoder only reads published entries.
  volatile TxReadbackEdge tx_readback_[RMT_FRAME_EDGES]{};
  std::atomic<uint32_t> tx_readback_count_{0};
  std::atomic<bool> tx_readback_overflow_{false};
  uint8_t tx_checked_edges_{0};
  uint32_t tx_readback_last_us_{0};
  uint32_t tx_started_us_{0};
  uint32_t tx_duration_us_{0};
  std::atomic<bool> tx_active_{false};
  std::atomic<bool> tx_done_{false};  // RMT driver completion ISR
  volatile bool tx_pending_{false};
  enum TxFailure : uint8_t { TX_NONE, TX_RMT_START, TX_RMT_WAIT, TX_READBACK, TX_DEADLINE };
  volatile TxFailure tx_last_failure_{TX_NONE};
  volatile uint32_t tx_last_error_us_{0};
  volatile int32_t tx_last_arm_error_{0};
  volatile uint8_t tx_last_failed_step_{0};
  volatile uint32_t tx_timing_errors_{0};
  volatile uint32_t tx_timeouts_{0};
  std::atomic<bool> tx_fault_pending_{false};
  uint32_t fallback_requested_us_{0};
  bool fallback_pending_{false};
  uint8_t tx_pending_packet_[4]{};
  uint32_t tx_pending_since_us_{0};
  volatile uint32_t tx_sent_{0};
  volatile uint32_t tx_collisions_{0};
  volatile uint32_t tx_dropped_busy_{0};
  volatile uint8_t consecutive_collisions_{0};
  volatile uint32_t last_tx_ok_us_{0};
  volatile uint32_t main_edges_ignored_{0};

  // ---- gap statistics (decoder task) ----
  uint32_t gap_d2m_min_{0xFFFFFFFF};
  uint32_t gap_d2m_max_{0};
  uint32_t gap_m2d_min_{0xFFFFFFFF};
  uint32_t gap_m2d_max_{0};

  // ---- interrupt storm gate ----
  // 0=running, 1=ISR masking, 2=masked/new, 3=waiting for quiet.
  std::atomic<uint32_t> irq_gate_{0};
  std::atomic<uint32_t> irq_storms_{0};
  uint32_t irq_quiet_since_{0};
  bool irq_quiet_tracking_{false};
  void IRAM_ATTR trip_irq_guard_();
  bool recover_irq_guard_();
  static bool IRAM_ATTR tx_done_isr_(rmt_channel_handle_t channel,
      const rmt_tx_done_event_data_t *edata, void *arg);

  // ---- tasks / queue ----
  TaskHandle_t decoder_task_handle_{nullptr};
  QueueHandle_t packet_queue_{nullptr};
  volatile uint32_t packet_queue_dropped_{0};
  uint32_t last_stats_ms_{0};
  uint32_t main_polls_{0};
  volatile uint32_t forwarded_display_edges_{0};
  volatile uint32_t forwarded_main_edges_{0};
  volatile uint32_t suppressed_display_edges_{0};
  volatile uint32_t suppressed_main_edges_{0};

  // ---- change detection for log (core 1) ----
  uint8_t last_seen_[3][4]{};
  bool have_last_[3]{false, false, false};
  uint32_t changes_logged_{0};

  // ---- entities ----
  sensor::Sensor *raw_byte_sensors_[3][4]{};  // panel, main-C, main-F
  MainboardDiagnostics mainboard_diagnostics_{};
  uint32_t last_diagnostics_update_ms_{0};
  text_sensor::TextSensor *mainboard_frame_sensors_[2]{};
  text_sensor::TextSensor *mainboard_fault_candidate_sensor_{nullptr};
  text_sensor::TextSensor *mainboard_fault_code_sensor_{nullptr};
  sensor::Sensor *mainboard_fault_raw_sensor_{nullptr};
  sensor::Sensor *temp_sensor_{nullptr};
  sensor::Sensor *setpoint_sensor_{nullptr};
  binary_sensor::BinarySensor *pump_sensor_{nullptr};
  binary_sensor::BinarySensor *bubbles_sensor_{nullptr};
  binary_sensor::BinarySensor *heater_sensor_{nullptr};
  AvenliControlSwitchV4 *pump_switch_{nullptr};
  AvenliControlSwitchV4 *bubbles_switch_{nullptr};
  AvenliControlSwitchV4 *heater_switch_{nullptr};
  AvenliControlSwitchV4 *control_switch_{nullptr};
  AvenliSetpointNumberV4 *setpoint_number_{nullptr};

  // ---- core 1 state ----
  uint8_t display_setpoint_{0};      // last setpoint seen from display
  bool have_main_status_{false};
  bool have_panel_setpoint_{false};
  uint32_t last_main_status_ms_{0};
  uint32_t last_panel_setpoint_ms_{0};
  uint8_t main_status_{0};           // last byte1 from mainboard (C telegram)
  // TOGGLE mode closed loop
  bool toggle_pending_[3]{false, false, false};
  bool toggle_target_[3]{false, false, false};
  uint8_t toggle_attempts_[3]{0, 0, 0};
  uint32_t toggle_last_press_ms_[3]{0, 0, 0};
  bool last_control_active_published_{false};
  uint8_t last_sent_display_[4]{};
  uint32_t last_switch_sync_ms_{0};

  // ---- ISR / tasks ----
  static void IRAM_ATTR display_isr_(AvenliBusV4 *self);
  static void IRAM_ATTR main_isr_(AvenliBusV4 *self);
  void IRAM_ATTR edge_isr_(Side &src, Side &dst, gpio_num_t src_gpio,
                           gpio_num_t dst_gpio, bool from_display);

  static void decoder_task_entry_(void *arg);
  void decoder_task_();
  bool pop_(Side &s, Edge &e);
  void drain_(Side &s, bool from_display);
  void process_edge_(Side &s, Edge e, bool from_display);
  void rx_abort_(Side &s, bool from_display);
  void expire_feedback_(uint32_t now_ms);
  void poll_tx_();
  bool setup_rmt_();
  void disconnect_rmt_();
  void fail_tx_(TxFailure reason, uint32_t pulse_us = 0, int32_t driver_error = 0);
  void on_display_frame_(const uint8_t *p, bool ok, uint8_t *sent, bool &patched);
  void build_patched_(const uint8_t *in, uint8_t *out);
  void enqueue_packet_(const uint8_t *p, const uint8_t *sent, bool from_display,
                       bool checksum_ok, bool poll, bool patched, uint32_t rx_us);
  void manage_mode_();
  void try_start_tx_();
  void enter_fallback_(uint8_t reason);

  bool checksum_(const uint8_t *p) const;
  bool is_poll_(const uint8_t *p) const;
  void log_packet_(const PacketEvent &event, bool changed, const uint8_t *prev);
  void process_packet_(const PacketEvent &event);
  void publish_main_(const uint8_t *p, uint32_t rx_ms);
  void publish_mainboard_diagnostics_(uint32_t now);
  void publish_display_(const uint8_t *p, uint32_t rx_ms);
  void handle_toggle_mode_();
  void log_stats_();
};

}  // namespace avenli_bus_v4
}  // namespace esphome
