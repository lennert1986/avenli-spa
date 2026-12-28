#pragma once
#include <cstdint>
#include <atomic>

namespace esphome {
namespace avenli_bus_v4 {

// Limits from captured V1.9.x telegrams. Deliberately include measurement margin.
static constexpr uint32_t HEADER_LOW_MIN = 2200;
static constexpr uint32_t HEADER_LOW_MAX = 3600;
static constexpr uint32_t HEADER_HIGH_MIN = 5000;
static constexpr uint32_t HEADER_HIGH_MAX = 7000;
static constexpr uint32_t BIT_LOW_MIN = 250;
static constexpr uint32_t BIT_LOW_MAX = 1700;
static constexpr uint32_t LOW_THRESHOLD = 900;
static constexpr uint32_t SHORT_LOW_MAX = 700;
static constexpr uint32_t LONG_LOW_MIN = 1050;
static constexpr uint32_t BIT_HIGH_MIN = 250;
static constexpr uint32_t BIT_HIGH_MAX = 700;
static constexpr uint32_t RX_IDLE_TIMEOUT_US = 4000;
static constexpr uint32_t RX_FRAME_TIMEOUT_US = 100000;
static constexpr uint32_t MAIN_STATUS_TIMEOUT_US = 2000000;
static constexpr uint32_t MAIN_STATUS_TIMEOUT_MS = MAIN_STATUS_TIMEOUT_US / 1000;
static constexpr uint32_t TX_FRAME_TIMEOUT_US = 100000;
static constexpr uint32_t TX_STEP_TIMEOUT_US = 10000;
static constexpr int32_t TX_MAX_LATE_US = 150;
static constexpr int32_t TX_MAX_EARLY_US = 20;

inline bool elapsed_at_least(uint32_t now, uint32_t then, uint32_t interval) {
  return static_cast<int32_t>(now - then) >= static_cast<int32_t>(interval);
}
inline bool in_range(uint32_t value, uint32_t low, uint32_t high) {
  return value >= low && value <= high;
}
inline bool tx_timing_valid(uint32_t now, uint32_t expected) {
  const int32_t error = static_cast<int32_t>(now - expected);
  return error >= -TX_MAX_EARLY_US && error <= TX_MAX_LATE_US;
}
inline bool tx_timed_out(uint32_t now, uint32_t started, uint32_t progress) {
  return elapsed_at_least(now, started, TX_FRAME_TIMEOUT_US) ||
         elapsed_at_least(now, progress, TX_STEP_TIMEOUT_US);
}

// The ESP timer task has higher priority than the decoder. Never take the
// sender lock on routine watchdog polls: a single skipped one-shot callback
// would otherwise strand a healthy transmission until the watchdog expires.
class TxProgress {
 public:
  void begin(uint32_t now) {
    started_.store(now, std::memory_order_relaxed);
    progress_.store(now, std::memory_order_release);
  }
  void advance(uint32_t now) { progress_.store(now, std::memory_order_release); }
  bool due(uint32_t now) const {
    const uint32_t progress = progress_.load(std::memory_order_acquire);
    const uint32_t started = started_.load(std::memory_order_relaxed);
    return tx_timed_out(now, started, progress);
  }
  bool try_lock_expired(uint32_t now, std::atomic_flag &guard) const {
    if (!due(now)) return false;
    return !guard.test_and_set(std::memory_order_acquire);
  }

 private:
  std::atomic<uint32_t> started_{0};
  std::atomic<uint32_t> progress_{0};
};

// Consecutive raw GPIO IRQs faster than any legal pulse (250 us minimum).
// Include suppressed mirror echoes and RMT readback in this gate; a noisy
// line must not monopolize the CPU before the decoder can see it.
struct RapidEdgeGuard {
  uint32_t last{0};
  uint8_t streak{0};
  bool precise{false};
  bool rapid{false};
  inline __attribute__((always_inline)) bool observe(uint32_t now) {
    rapid = precise && (now - last < 120U);
    last = now;
    precise = true;
    if (!rapid) streak = 0;
    else if (streak < 16U) ++streak;
    return streak >= 16U;
  }
  void reset() { last = 0; streak = 0; precise = false; rapid = false; }
};

// Pure decoder: accepts an edge with its ISR-captured timestamp and preceding
// pulse duration. No waits, dynamic allocation, GPIO, or ESPHome dependencies.
class TimingDecoder {
 public:
  struct Result {
    bool header{false};
    bool low_bit{false};
    bool high_bit{false};
    bool frame{false};
    bool aborted{false};
    bool timing_error{false};
    uint16_t header_low{0};
  };

  Result consume(uint32_t now, uint16_t us, uint8_t level) {
    Result r{};
    if (active_ && (elapsed_at_least(now, last_edge_, RX_IDLE_TIMEOUT_US) ||
                    elapsed_at_least(now, frame_start_, RX_FRAME_TIMEOUT_US))) {
      reset();
      r.aborted = r.timing_error = true;
    }
    if (have_edge_ && level == last_level_) {
      r.aborted = r.aborted || active_;
      r.timing_error = true;
      reset();
      last_level_ = level;
      have_edge_ = true;
      last_edge_ = now;
      return r;
    }
    const bool preceded_by_falling = have_edge_ && last_level_ == 0;
    have_edge_ = true;
    last_level_ = level;
    last_edge_ = now;
    if (level != 0) {
      low_valid_ = preceded_by_falling;
      last_low_ = us;
      if (!active_) return r;
      if (!preceded_by_falling ||
          !(in_range(us, BIT_LOW_MIN, SHORT_LOW_MAX) ||
            in_range(us, LONG_LOW_MIN, BIT_LOW_MAX))) {
        // A new header LOW can immediately resynchronize a partial frame.
        active_ = false;
        bits_ = 0;
        r.aborted = r.timing_error = true;
        return r;
      }
      r.low_bit = true;
      const uint8_t byte = bits_ / 8;
      packet_[byte] = static_cast<uint8_t>((packet_[byte] << 1) | (us > LOW_THRESHOLD));
      if (++bits_ == 32) {
        active_ = false;
        bits_ = 0;
        r.frame = true;
      }
      return r;
    }
    // Header is recognized only if both physical LOW and HIGH are plausible.
    if (in_range(us, HEADER_HIGH_MIN, HEADER_HIGH_MAX)) {
      if (active_) r.aborted = true;
      if (low_valid_ && in_range(last_low_, HEADER_LOW_MIN, HEADER_LOW_MAX)) {
        active_ = true;
        bits_ = 0;
        for (auto &b : packet_) b = 0;
        frame_start_ = now - us - last_low_;
        r.header = true;
        r.header_low = last_low_;
      } else {
        active_ = false;
        bits_ = 0;
        r.timing_error = true;
      }
      low_valid_ = false;
      return r;
    }
    low_valid_ = false;
    if (active_ && bits_ != 0) {
      if (!in_range(us, BIT_HIGH_MIN, BIT_HIGH_MAX)) {
        reset();
        r.aborted = r.timing_error = true;
      } else {
        r.high_bit = true;
      }
    }
    return r;
  }
  bool expire(uint32_t now) {
    if (!active_ || (!elapsed_at_least(now, last_edge_, RX_IDLE_TIMEOUT_US) &&
                     !elapsed_at_least(now, frame_start_, RX_FRAME_TIMEOUT_US))) return false;
    reset();
    return true;
  }
  void reset() {
    active_ = false;
    bits_ = 0;
    low_valid_ = false;
    have_edge_ = false;
  }
  const uint8_t *packet() const { return packet_; }
 private:
  bool have_edge_{false};
  uint8_t last_level_{0};
  bool active_{false};
  bool low_valid_{false};
  uint8_t bits_{0};
  uint16_t last_low_{0};
  uint32_t last_edge_{0};
  uint32_t frame_start_{0};
  uint8_t packet_[4]{};
};

} // namespace avenli_bus_v4
} // namespace esphome
