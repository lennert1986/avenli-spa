#include "../components/avenli_bus_v4/bus_timing.h"
#include "../components/avenli_bus_v4/rmt_waveform.h"
#include "../components/avenli_bus_v4/protocol.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace esphome::avenli_bus_v4;

struct Bus {
  TimingDecoder d;
  uint32_t now;
  explicit Bus(uint32_t t = 0) : now(t) {}
  TimingDecoder::Result edge(uint16_t dt, uint8_t lvl) {
    now += dt;
    return d.consume(now, dt, lvl);
  }
  bool header(uint16_t low = 2883, uint16_t high = 6025) {
    edge(20000, 0);
    edge(low, 1);
    return edge(high, 0).header;
  }
  bool bits(const uint8_t *p) {
    for (unsigned i = 0; i < 32; ++i) {
      auto r = edge((p[i/8] & (0x80 >> (i%8))) ? 1320 : 440, 1);
      if (r.frame) return i == 31;
      if (i < 31) edge(430, 0);
    }
    return false;
  }
};

int main() {
  const uint8_t p[] = {33, 2, 0, 35};
  Bus good;
  assert(good.header());
  assert(good.bits(p));
  assert(std::memcmp(good.d.packet(), p, 4) == 0);
  assert(frame_checksum(good.d.packet()) == good.d.packet()[3]);

  // Header HIGH alone, bad header LOW, and bad header HIGH.
  for (uint16_t l : {uint16_t(200), uint16_t(400), uint16_t(1500), uint16_t(4000)}) {
    Bus b;
    assert(!b.header(l));
    assert(!b.bits(p));
    assert(b.header());
    assert(b.bits(p));
  }
  Bus bad_high;
  assert(!bad_high.header(2883, 4000));
  assert(!bad_high.bits(p));

  // Ambiguous widths, too-short or too-long pulse, then resynchronize.
  for (uint16_t l : {uint16_t(100), uint16_t(900), uint16_t(2000)}) {
    Bus b;
    assert(b.header());
    const auto r = b.edge(l, 1);
    assert(r.aborted && r.timing_error && !r.frame);
    assert(b.header());
    assert(b.bits(p));
  }
  Bus corrupted;
  assert(corrupted.header());
  assert(corrupted.edge(440, 1).low_bit);
  assert(corrupted.edge(1000, 0).aborted);
  assert(corrupted.edge(440, 1).frame == false);
  assert(corrupted.header());
  assert(corrupted.edge(440, 1).low_bit);
  assert(corrupted.edge(440, 1).aborted);
  // A falling edge and then rising edge form the next new header.
  assert(corrupted.header());
  assert(corrupted.bits(p));

  // Disconnected/stuck line: incomplete frame expires without another edge.
  Bus timeout;
  assert(timeout.header());
  assert(timeout.edge(440, 1).low_bit);
  assert(!timeout.d.expire(timeout.now + RX_IDLE_TIMEOUT_US - 1));
  assert(timeout.d.expire(timeout.now + RX_IDLE_TIMEOUT_US));
  assert(!timeout.d.expire(timeout.now + RX_IDLE_TIMEOUT_US + 1));
  timeout.now += RX_IDLE_TIMEOUT_US + 1;
  assert(timeout.header());
  assert(timeout.bits(p));

  // A complete waveform and timeout calculations across the 32-bit clock wrap.
  Bus wrap(0xffffb000u);
  assert(wrap.header());
  assert(wrap.bits(p));
  assert(std::memcmp(wrap.d.packet(), p, 4) == 0);
  assert(elapsed_at_least(20, 0xfffffff0u, 36));
  assert(!elapsed_at_least(99, 100, 1));
  assert(tx_timing_valid(0x20, 0xfffffff0u));
  assert(tx_timing_valid(1000 + TX_MAX_LATE_US, 1000));
  assert(!tx_timing_valid(1001 + TX_MAX_LATE_US, 1000));
  assert(!tx_timing_valid(979, 1000));
  assert(!tx_timed_out(9999, 0, 0));
  assert(tx_timed_out(10000, 0, 0));
  assert(tx_timed_out(100000, 0, 99999));
  assert(tx_timed_out(10000, 0xfffffff0u, 0xfffffff0u));

  // Regression for V1.9.9: healthy watchdog polls must never claim the
  // one-shot timer callback guard. An overdue frame may claim it, then the
  // caller rechecks under ownership in case callback progress raced the poll.
  TxProgress progress;
  std::atomic_flag guard = ATOMIC_FLAG_INIT;
  uint32_t now = 0xfffff000u;
  progress.begin(now);
  for (unsigned step = 0; step < 66; ++step) {
    now += 500;
    assert(!progress.try_lock_expired(now, guard));
    assert(!guard.test_and_set(std::memory_order_acquire));
    progress.advance(now);
    guard.clear(std::memory_order_release);
  }
  assert(!progress.try_lock_expired(now + TX_STEP_TIMEOUT_US - 1, guard));
  assert(progress.try_lock_expired(now + TX_STEP_TIMEOUT_US, guard));
  assert(progress.due(now + TX_STEP_TIMEOUT_US));
  assert(!progress.try_lock_expired(now + TX_STEP_TIMEOUT_US, guard));
  // Simulate fresh progress between initial check and guarded recheck.
  progress.advance(now + TX_STEP_TIMEOUT_US);
  assert(!progress.due(now + TX_STEP_TIMEOUT_US));
  guard.clear(std::memory_order_release);
  progress.advance(0xfffff000u + TX_FRAME_TIMEOUT_US - 1);
  assert(progress.try_lock_expired(0xfffff000u + TX_FRAME_TIMEOUT_US, guard));
  guard.clear(std::memory_order_release);

  // Hardware TX: full 33-symbol packet (header + 32 bits) and physical
  // echo verification, for all possible data-byte values.
  for (unsigned value = 0; value < 256; ++value) {
    uint8_t bytes[4] = {static_cast<uint8_t>(value), 0x55, 0xAA, 0};
    bytes[3] = frame_checksum(bytes);
    TxWireSymbol symbols[RMT_FRAME_SYMBOLS];
    const uint32_t duration = build_tx_waveform(bytes, symbols);
    assert(duration >= 39084 && duration <= 63148);
    assert(symbols[0].low_us == 2883 && symbols[0].high_us == 6025);
    assert(tx_readback_edge_valid(symbols, 0, 0, 0));
    for (uint8_t e = 1; e < RMT_FRAME_EDGES; ++e) {
      const auto prior = e - 1;
      const uint32_t pulse = prior & 1 ? symbols[prior / 2].high_us : symbols[prior / 2].low_us;
      assert(tx_readback_edge_valid(symbols, e, e & 1, pulse));
      assert(!tx_readback_edge_valid(symbols, e, !(e & 1), pulse));
      assert(!tx_readback_edge_valid(symbols, e, e & 1, pulse + 151));
    }
    assert(!tx_readback_edge_valid(symbols, RMT_FRAME_EDGES, 0, 0));
    for (uint8_t bit = 0; bit < 32; ++bit) {
      const bool one = (bytes[bit / 8] >> (7 - (bit % 8))) & 1;
      assert(symbols[bit + 1].low_us == (one ? 1320 : 440));
      assert(symbols[bit + 1].high_us == (one ? 375 : 503));
    }
    Bus echo;
    echo.edge(20000, 0);
    for (uint8_t symbol = 0; symbol < RMT_FRAME_SYMBOLS; ++symbol) {
      const auto r = echo.edge(symbols[symbol].low_us, 1);
      assert(r.frame == (symbol == RMT_FRAME_SYMBOLS - 1));
      if (symbol < RMT_FRAME_SYMBOLS - 1)
        echo.edge(symbols[symbol].high_us, 0);
    }
    assert(std::memcmp(echo.d.packet(), bytes, 4) == 0);
  }

  // IRQ storm detector runs before mirroring and RMT readback. A legal
  // telegram and sporadic short edges must not trip it; 16 consecutive
  // too-fast intervals must trip (including across timer wrap).
  RapidEdgeGuard irq;
  uint32_t t = 0xfffffff0u;
  assert(!irq.observe(t));
  for (unsigned i = 0; i < 1000; ++i) {
    t += 250;
    assert(!irq.observe(t));
  }
  for (unsigned i = 0; i < 15; ++i) {
    t += 50;
    assert(!irq.observe(t));
  }
  t += 250;
  assert(!irq.observe(t));
  for (unsigned i = 0; i < 15; ++i) {
    t += 50;
    assert(!irq.observe(t));
  }
  t += 50;
  assert(irq.observe(t));
  irq.reset();
  assert(!irq.observe(t));
  assert(!irq.observe(t + 250));

  // Many short, noisy edges must never become a valid frame.
  Bus noise;
  for (unsigned i = 0; i < 100000; ++i)
    assert(!noise.edge(50, i & 1).frame);
  assert(noise.header());
  assert(noise.bits(p));
  std::puts("bus timing tests passed");
}
