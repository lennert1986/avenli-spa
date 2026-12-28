#pragma once
#include <cstdint>

namespace esphome {
namespace avenli_bus_v4 {

enum class ProtocolVariant : uint8_t { LEGACY = 0, ALTERNATE = 1, AUTO = 2 };

inline const char *protocol_variant_name(ProtocolVariant v) {
  return v == ProtocolVariant::LEGACY ? "legacy" :
         v == ProtocolVariant::ALTERNATE ? "alternate" : "auto (detecting)";
}

inline uint8_t frame_checksum(const uint8_t *p) {
  return static_cast<uint8_t>(p[0] + p[1] + p[2]);
}

// Passive diagnostics, independent of the selected protocol variant.
// Byte 2 is NOT a verified fault field. Preserve both original frame classes.
class MainboardDiagnostics {
 public:
  static constexpr uint32_t FRESH_MS = 5000;
  struct Frame {
    uint8_t bytes[4]{};
    uint32_t received_ms{0};
    bool valid{false};
  };

  bool observe(const uint8_t *p, bool checksum_ok, bool poll, uint32_t now) {
    if (!checksum_ok || poll || frame_checksum(p) != p[3]) return false;
    Frame &frame = frames_[(p[1] & 0x08) ? 1 : 0];
    const bool code_changed = !frame.valid || frame.bytes[2] != p[2];
    for (uint8_t i = 0; i < 4; i++) frame.bytes[i] = p[i];
    frame.received_ms = now;
    frame.valid = true;
    return code_changed;
  }

  void expire(uint32_t now) {
    for (auto &frame : frames_)
      if (frame.valid && now - frame.received_ms >= FRESH_MS) frame.valid = false;
  }

  const Frame &frame(uint8_t index) const { return frames_[index]; }

  // Matching values across both classes are evidence, not proof of an error.
  int matching_byte2() const {
    return frames_[0].valid && frames_[1].valid &&
                   frames_[0].bytes[2] == frames_[1].bytes[2]
               ? frames_[0].bytes[2] : -1;
  }

 private:
  Frame frames_[2]{};
};

// On the author's alternate-protocol spa, a real E6 was captured and
// cleared; the user subsequently verified display decoding for bytes 1–7.
// This confirms panel labels, not the physical trigger conditions of all
// mainboard faults or any other hardware/legacy variant.
inline const char *confirmed_fault_code(ProtocolVariant variant, int matching_byte2) {
  if (variant != ProtocolVariant::ALTERNATE) return nullptr;
  switch (matching_byte2) {
    case 0x00: return "No reported fault code";
    case 0x01: return "E1";
    case 0x02: return "E2";
    case 0x03: return "E3";
    case 0x04: return "E4";
    case 0x05: return "E5";
    case 0x06: return "E6";
    case 0x07: return "E7";
    default: return nullptr;
  }
}

// Experimental connected-panel test. A single additional nonzero alarm frame
// is permitted only with the exact idling pattern and cadence observed on
// the author's alternate pump. Genuine mainboard telegrams are not edited.
class PanelAlarmTestGate {
 public:
  void observe_display(const uint8_t *p, bool valid, uint32_t now) {
    panel_idle_ = valid && frame_checksum(p) == p[3] && p[2] == 0 &&
                  (p[1] == 0 || p[1] == 0x10) &&
                  ((p[1] & 0x10) ? (p[0] >= 50 && p[0] <= 113)
                                 : (p[0] >= 10 && p[0] <= 45));
    panel_end_ = now;
    if (!panel_idle_) reset_main_();
  }

  void observe_main(const uint8_t *p, bool valid, uint32_t now, uint32_t gap_us) {
    const bool f = (p[1] & 8) != 0;
    const bool idle = valid && frame_checksum(p) == p[3] && p[2] == 0 &&
                      p[1] == (f ? 0x98 : 0x90) &&
                      (f ? (p[0] >= 36 && p[0] <= 104)
                         : (p[0] >= 2 && p[0] <= 40));
    // Do not infer safety from an idle telegram. Only this known capture shape
    // and a consistent measured quiet window are eligible for the test.
    if (!idle || !panel_idle_ || gap_us < 98000 || gap_us > 140000) {
      reset_main_();
      return;
    }
    const uint8_t idx = f ? 1 : 0;
    for (uint8_t i = 0; i < 4; ++i) frames_[idx][i] = p[i];
    received_[idx] = now;
    seen_[idx] = true;
    if (good_ < 3) ++good_;
    last_class_ = idx;
  }

  bool build(uint8_t raw, uint32_t now, uint8_t *out) const {
    // Only documented alarm candidates, never a synthetic no-fault code.
    if (raw < 1 || raw > 7 || !panel_idle_ || good_ < 3 ||
        !seen_[0] || !seen_[1] ||
        now - received_[0] > 750000 || now - received_[1] > 750000 ||
        now - panel_end_ < 8000 || now - panel_end_ > 18000)
      return false;
    const auto &last = frames_[last_class_];
    for (uint8_t i = 0; i < 4; ++i) out[i] = last[i];
    out[2] = raw;
    out[3] = frame_checksum(out);
    return true;
  }
 private:
  void reset_main_() {
    good_ = 0;
    seen_[0] = seen_[1] = false;
  }
  bool panel_idle_{false};
  uint32_t panel_end_{0};
  uint8_t frames_[2][4]{};
  uint32_t received_[2]{};
  bool seen_[2]{};
  uint8_t good_{0};
  uint8_t last_class_{0};
};

inline bool plausible_panel_setpoint(const uint8_t *p) {
  return (p[1] & 0x10) ? (p[0] >= 50 && p[0] <= 113)
                        : (p[0] >= 10 && p[0] <= 45);
}

// Only called on original display RX frames. Three consecutive checksum-valid,
// plausible frames of the same type are required. No TX or mainboard inference.
class AutoProtocolDetector {
 public:
  ProtocolVariant observe(const uint8_t *p, bool checksum_ok) {
    if (locked_ != ProtocolVariant::AUTO) return locked_;
    ProtocolVariant candidate = ProtocolVariant::AUTO;
    if (checksum_ok && plausible_panel_setpoint(p)) {
      if (p[2] == 0x55) candidate = ProtocolVariant::LEGACY;
      else if (p[2] == 0x00) candidate = ProtocolVariant::ALTERNATE;
    }
    if (candidate == ProtocolVariant::AUTO) {
      candidate_ = ProtocolVariant::AUTO;
      count_ = 0;
    } else if (candidate != candidate_) {
      candidate_ = candidate;
      count_ = 1;
    } else if (++count_ >= 3) {
      locked_ = candidate_;
    }
    return locked_;
  }
 private:
  ProtocolVariant candidate_{ProtocolVariant::AUTO};
  ProtocolVariant locked_{ProtocolVariant::AUTO};
  uint8_t count_{0};
};

inline bool panel_command_frame(ProtocolVariant variant, const uint8_t *p) {
  if (variant == ProtocolVariant::LEGACY) return p[2] == 0x55;
  // Alternate panel: only observed command identifier and plausible setpoint.
  // C/F flag follows legacy provisionally; do not patch unknown frame shapes.
  if (variant != ProtocolVariant::ALTERNATE || p[2] != 0x00) return false;
  return plausible_panel_setpoint(p);
}

inline bool mainboard_status_frame(ProtocolVariant variant, const uint8_t *p) {
  if (variant == ProtocolVariant::LEGACY) return p[2] == 0x00;
  // Byte 2 varies on alternate mainboard. Its meaning is not known.
  // Accept plausible Celsius temperature frames only; do not infer status from byte 2.
  return variant == ProtocolVariant::ALTERNATE && (p[1] & 0x08) == 0 &&
         p[0] >= 1 && p[0] <= 60;
}

}  // namespace avenli_bus_v4
}  // namespace esphome
