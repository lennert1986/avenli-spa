#pragma once
#include <cstdint>

namespace esphome {
namespace avenli_bus_v4 {

enum class ProtocolVariant : uint8_t { LEGACY = 0, ALTERNATE = 1 };

inline uint8_t frame_checksum(const uint8_t *p) {
  return static_cast<uint8_t>(p[0] + p[1] + p[2]);
}

inline bool panel_command_frame(ProtocolVariant variant, const uint8_t *p) {
  if (variant == ProtocolVariant::LEGACY) return p[2] == 0x55;
  // Alternate panel: only observed command identifier and plausible setpoint.
  // C/F flag follows legacy provisionally; do not patch unknown frame shapes.
  if (variant != ProtocolVariant::ALTERNATE || p[2] != 0x00) return false;
  return (p[1] & 0x10) ? (p[0] >= 50 && p[0] <= 113)
                        : (p[0] >= 10 && p[0] <= 45);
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
