#pragma once
#include <array>
#include <cstdint>
#include <vector>
#ifdef USE_ESP32
#include "driver/gpio.h"
#endif

// DISPLAY-ONLY bench utility. No production bridge or mainboard commands.
// Never attach the test firmware to an assembled or operating spa.
namespace avenli_display_bench {
using Frame = std::array<uint8_t, 4>;

inline Frame make_frame(uint8_t raw, bool fahrenheit) {
  Frame f{{static_cast<uint8_t>(fahrenheit ? 0x38 : 0x0E),
           static_cast<uint8_t>(fahrenheit ? 0x98 : 0x90), raw, 0}};
  // Known captured status bytes, with pump/heater/bubbles bits all zero.
  f[3] = static_cast<uint8_t>(f[0] + f[1] + f[2]);
  return f;
}

// Measured mainboard pulse lengths, microseconds, MSB first.
// ESPHome raw TX: negative = LOW, positive = HIGH (open-drain release).
inline std::vector<int32_t> waveform(const Frame &f) {
  std::vector<int32_t> result;
  result.reserve(66);
  result.push_back(-2890);
  result.push_back(6040);
  for (uint8_t b : f) {
    for (int bit = 7; bit >= 0; --bit) {
      result.push_back((b & (1U << bit)) ? -1385 : -450);
      result.push_back(375);
    }
  }
  return result;
}

// Only answer a plausible checksum-valid panel request. Accept the two possible
// RX polarities and an optional final HIGH pulse. Reject our own replies
// (bit 7 is always set in the fixed simulated mainboard status byte).
template<typename T>
inline bool valid_panel_request(const std::vector<T> &pulses) {
  if (pulses.size() < 65 || pulses.size() > 66) return false;
  const int polarity = pulses[0] > 0 ? 1 : -1;
  auto low = [&](size_t i) { return static_cast<int64_t>(pulses[i]) * polarity; };
  if (low(0) < 2300 || low(0) > 3700 || low(1) > -5000 || low(1) < -7000)
    return false;
  Frame frame{};
  for (size_t i = 0; i < 32; ++i) {
    const auto lo = low(2 + 2 * i);
    if (lo < 250 || lo > 1700) return false;
    if (i < 31) {
      const auto hi = low(3 + 2 * i);
      if (hi < -800 || hi > -250) return false;
    }
    frame[i / 8] = static_cast<uint8_t>((frame[i / 8] << 1) | (lo > 900));
  }
  if (frame[1] & 0x80) return false;  // never answer our own fixed reply
  if (frame[2] != 0x55 && frame[2] != 0x00) return false;
  if (static_cast<uint8_t>(frame[0] + frame[1] + frame[2]) != frame[3]) return false;
  if (frame[1] & 0x10) return frame[0] >= 50 && frame[0] <= 113;
  return frame[0] >= 10 && frame[0] <= 45;
}
}  // namespace avenli_display_bench
