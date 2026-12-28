#include "../components/avenli_bus_v4/bus_timing.h"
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

  // Many short, noisy edges must never become a valid frame.
  Bus noise;
  for (unsigned i = 0; i < 100000; ++i)
    assert(!noise.edge(50, i & 1).frame);
  assert(noise.header());
  assert(noise.bits(p));
  std::puts("bus timing tests passed");
}
