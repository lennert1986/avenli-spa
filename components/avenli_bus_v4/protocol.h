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
