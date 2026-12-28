#pragma once
#include <cstdint>
#include "bus_timing.h"

namespace esphome {
namespace avenli_bus_v4 {

// Original measured wire timings. The RMT route is inverted to ensure its
// zero power-on/idle/EOT level means release (physical high, open drain).
static constexpr uint8_t RMT_FRAME_SYMBOLS = 33;
static constexpr uint8_t RMT_FRAME_EDGES = RMT_FRAME_SYMBOLS * 2;
static constexpr uint16_t TX_HEADER_LOW = 2883;
static constexpr uint16_t TX_HEADER_HIGH = 6025;
static constexpr uint16_t TX_SHORT_LOW = 440;
static constexpr uint16_t TX_LONG_LOW = 1320;
static constexpr uint16_t TX_HIGH_AFTER_SHORT = 503;
static constexpr uint16_t TX_HIGH_AFTER_LONG = 375;
static constexpr uint32_t TX_READBACK_TOLERANCE_US = 150;

struct TxWireSymbol {
  uint16_t low_us;
  uint16_t high_us;
};

inline uint32_t build_tx_waveform(const uint8_t *packet, TxWireSymbol *symbols) {
  symbols[0] = {TX_HEADER_LOW, TX_HEADER_HIGH};
  uint32_t duration = TX_HEADER_LOW + TX_HEADER_HIGH;
  for (uint8_t i = 0; i < 32; ++i) {
    const bool one = (packet[i / 8] >> (7 - (i % 8))) & 1U;
    symbols[i + 1] = {one ? TX_LONG_LOW : TX_SHORT_LOW,
                      one ? TX_HIGH_AFTER_LONG : TX_HIGH_AFTER_SHORT};
    duration += symbols[i + 1].low_us + symbols[i + 1].high_us;
  }
  return duration;
}

// Verification of physical readback edges, NOT an acknowledgement from the
// mainboard. The first edge must be falling, then all subsequent edges must
// alternate and have the expected elapsed pulse width.
inline bool tx_readback_edge_valid(const TxWireSymbol *symbols, uint8_t index,
                                   uint8_t level, uint32_t elapsed_us) {
  if (index >= RMT_FRAME_EDGES || level != (index & 1U)) return false;
  if (index == 0) return true;
  const uint8_t prior = index - 1;
  const uint32_t expected = (prior & 1U) ? symbols[prior / 2].high_us
                                        : symbols[prior / 2].low_us;
  if (elapsed_us + TX_READBACK_TOLERANCE_US < expected ||
      elapsed_us > expected + TX_READBACK_TOLERANCE_US) return false;
  if (prior == 0) return in_range(elapsed_us, HEADER_LOW_MIN, HEADER_LOW_MAX);
  if (prior == 1) return in_range(elapsed_us, HEADER_HIGH_MIN, HEADER_HIGH_MAX);
  if (prior & 1U) return in_range(elapsed_us, BIT_HIGH_MIN, BIT_HIGH_MAX);
  return expected == TX_SHORT_LOW ?
      in_range(elapsed_us, BIT_LOW_MIN, SHORT_LOW_MAX) :
      in_range(elapsed_us, LONG_LOW_MIN, BIT_LOW_MAX);
}

}  // namespace avenli_bus_v4
}  // namespace esphome
