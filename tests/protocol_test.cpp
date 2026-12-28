#include <cassert>
#include "../components/avenli_bus_v4/protocol.h"
using namespace esphome::avenli_bus_v4;
int main() {
  const uint8_t legacy[] = {0x62,0x10,0x55,0xC7};
  const uint8_t alternate[] = {0x28,0x06,0x00,0x2E};
  const uint8_t unknown[] = {0,0,0,0};
  const uint8_t main_c[] = {0x0E,0x06,0x00,0x14};
  const uint8_t main_c2[] = {0x0E,0x00,0x06,0x14};
  const uint8_t main_f[] = {0x38,0x08,0x06,0x46};
  assert(frame_checksum(legacy) == legacy[3]);
  assert(frame_checksum(alternate) == alternate[3]);
  assert(frame_checksum(main_c2) == main_c2[3]);
  assert(panel_command_frame(ProtocolVariant::LEGACY, legacy));
  assert(!panel_command_frame(ProtocolVariant::LEGACY, alternate));
  assert(panel_command_frame(ProtocolVariant::ALTERNATE, alternate));
  assert(!panel_command_frame(ProtocolVariant::ALTERNATE, legacy));
  assert(!panel_command_frame(ProtocolVariant::ALTERNATE, unknown));
  assert(mainboard_status_frame(ProtocolVariant::LEGACY, main_c));
  assert(!mainboard_status_frame(ProtocolVariant::LEGACY, main_c2));
  assert(mainboard_status_frame(ProtocolVariant::ALTERNATE, main_c));
  assert(mainboard_status_frame(ProtocolVariant::ALTERNATE, main_c2));
  assert(!mainboard_status_frame(ProtocolVariant::ALTERNATE, main_f));
  const uint8_t alternate_f[] = {0x68,0x10,0x00,0x78};
  const uint8_t alternate_c[] = {0x26,0x00,0x00,0x26};
  assert(panel_command_frame(ProtocolVariant::ALTERNATE, alternate_f));
  assert(panel_command_frame(ProtocolVariant::ALTERNATE, alternate_c));
  assert(!panel_command_frame(ProtocolVariant::AUTO, alternate));
  assert(!mainboard_status_frame(ProtocolVariant::AUTO, main_c));
  AutoProtocolDetector det;
  assert(det.observe(alternate, true) == ProtocolVariant::AUTO);
  assert(det.observe(alternate, true) == ProtocolVariant::AUTO);
  assert(det.observe(alternate, false) == ProtocolVariant::AUTO); // reset
  assert(det.observe(alternate, true) == ProtocolVariant::AUTO);
  assert(det.observe(legacy, true) == ProtocolVariant::AUTO); // candidate change
  assert(det.observe(alternate_f, true) == ProtocolVariant::AUTO);
  assert(det.observe(alternate_c, true) == ProtocolVariant::AUTO);
  assert(det.observe(alternate, true) == ProtocolVariant::ALTERNATE);
  assert(det.observe(legacy, true) == ProtocolVariant::ALTERNATE); // locked
  AutoProtocolDetector legacy_detector;
  assert(legacy_detector.observe(legacy, true) == ProtocolVariant::AUTO);
  assert(legacy_detector.observe(unknown, true) == ProtocolVariant::AUTO);
  assert(legacy_detector.observe(legacy, true) == ProtocolVariant::AUTO);
  assert(legacy_detector.observe(legacy, true) == ProtocolVariant::AUTO);
  assert(legacy_detector.observe(legacy, true) == ProtocolVariant::LEGACY);
  uint8_t patched[] = {0x25,0x06,0x00,0};
  patched[3] = frame_checksum(patched);
  assert(patched[2] == alternate[2] && patched[3] == 0x2B);
}
