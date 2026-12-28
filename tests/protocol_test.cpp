#include <cassert>
#include <cstring>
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
  MainboardDiagnostics diagnostics;
  assert(diagnostics.matching_byte2() == -1);
  assert(diagnostics.observe(main_c2, true, false, 100));
  assert(diagnostics.matching_byte2() == -1);
  assert(!diagnostics.observe(main_f, false, false, 200));
  assert(!diagnostics.observe(main_f, true, true, 200));
  const uint8_t invalid[] = {0x38,0x08,0x06,0x45};
  assert(!diagnostics.observe(invalid, true, false, 200));
  assert(diagnostics.observe(main_f, true, false, 200));
  assert(diagnostics.matching_byte2() == 0x06);
  assert(diagnostics.frame(1).bytes[0] == 0x38);
  assert(!diagnostics.observe(main_f, true, false, 300));
  assert(diagnostics.observe(main_c, true, false, 400));
  assert(diagnostics.matching_byte2() == -1);
  diagnostics.expire(5300);
  assert(diagnostics.frame(0).valid && !diagnostics.frame(1).valid);
  diagnostics.expire(5400);
  assert(!diagnostics.frame(0).valid);
  const uint8_t main_f_zero[] = {0x38,0x0E,0x00,0x46};
  assert(diagnostics.observe(main_c, true, false, 0xFFFFFF00));
  assert(diagnostics.observe(main_f_zero, true, false, 0xFFFFFF10));
  diagnostics.expire(100);
  assert(diagnostics.matching_byte2() == 0);
  diagnostics.expire(5000);
  assert(diagnostics.matching_byte2() == -1);
  const char *expected_codes[] = {
    "No reported fault code", "E1", "E2", "E3", "E4", "E5", "E6", "E7"
  };
  for (int value = 0; value < 256; ++value) {
    const char *code = confirmed_fault_code(ProtocolVariant::ALTERNATE, value);
    if (value <= 7) assert(code && std::strcmp(code, expected_codes[value]) == 0);
    else assert(code == nullptr);
    assert(confirmed_fault_code(ProtocolVariant::LEGACY, value) == nullptr);
    assert(confirmed_fault_code(ProtocolVariant::AUTO, value) == nullptr);

    // Check end-to-end parsing from two valid original-style C/F frames.
    MainboardDiagnostics fault_rx;
    uint8_t c[] = {0x0E, 0x90, static_cast<uint8_t>(value), 0};
    uint8_t f[] = {0x38, 0x98, static_cast<uint8_t>(value), 0};
    c[3] = frame_checksum(c);
    f[3] = frame_checksum(f);
    assert(fault_rx.observe(c, true, false, 100));
    assert(fault_rx.matching_byte2() == -1);
    assert(fault_rx.observe(f, true, false, 200));
    assert(fault_rx.matching_byte2() == value);
    assert(confirmed_fault_code(ProtocolVariant::ALTERNATE, fault_rx.matching_byte2()) == code);
    fault_rx.expire(5200);
    assert(fault_rx.matching_byte2() == -1);
  }
  assert(confirmed_fault_code(ProtocolVariant::ALTERNATE, -1) == nullptr);
  uint8_t patched[] = {0x25,0x06,0x00,0};
  patched[3] = frame_checksum(patched);
  assert(patched[2] == alternate[2] && patched[3] == 0x2B);
}
