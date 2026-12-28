#pragma once
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <rex/platform/process.h>

#include "frame_rate.h"

namespace ironman_tick {
inline bool SafeSimulation() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_SAFE_SIMULATION")
          .value_or("1") != "0";
  return enabled;
}
inline std::atomic<uint64_t> sequence{0};
inline std::atomic<uint32_t> published_bits{0};
inline std::atomic<uint64_t> checks{0}, mismatches{0};
// How far the game goes on with a frame that came `raw` seconds after the last one.
// It follows real time, so frames that are lost or a lower frame rate make the steps
// longer and not the game slower.
class FrameClock {
 public:
  double Step(double raw, double interval) {
    // Loading or another window. This must not become one large step.
    if (raw > kGap) {
      debt_ = 0;
      return interval;
    }
    raw = std::clamp(raw, 0.0, kLongest);
    double step = raw;
    // A frame that comes a little late at a high rate is not a lost one.
    const bool late = raw > average_ * 1.5 && raw > average_ + 0.003;
    if (late || raw * 1.5 < average_ - 0.003) {
      // A lost frame counts for as long as it was. When more follow, this is the new rate.
      if (++unusual_ > 3) {
        average_ = raw;
        steady_ = false;
      }
    } else {
      unusual_ = 0;
      average_ += 0.1 * (raw - average_);
      // At the chosen rate all steps are the same, to the last digit. The title compares
      // what moved in one frame with the frame before, see camera_motion.h. A slower
      // computer gets the average.
      steady_ = std::abs(average_ - interval) < (steady_ ? 0.05 : 0.02) * interval;
      step = steady_ ? interval : average_;
      // What the even steps leave out or add goes into later ones, but only little by
      // little. All of it at once makes everything that moves jump ahead: the hero in
      // flight, whenever the frame rate dipped. At the chosen rate it waits until it is
      // more than two frames.
      if (!steady_ || std::abs(debt_) > 2 * interval)
        step += std::clamp(0.05 * debt_, -kRepay * step, kRepay * step);
    }
    debt_ = std::clamp(debt_ + raw - step, -kLongest, kLongest);
    return std::min(step, kLongest);
  }

 private:
  static constexpr double kGap = 0.25;
  // The title has a 20 FPS mode of its own, and no longer steps than that.
  static constexpr double kLongest = 1.0 / 20;
  // The most that a step makes up for others, as a part of it.
  static constexpr double kRepay = 0.04;
  double average_ = 1.0 / 60, debt_ = 0;
  int unusual_ = 0;
  bool steady_ = true;
};

inline double Step(double raw, bool first) {
  struct State {
    FrameClock clock;
    double raw_sum = 0, out_sum = 0;
    uint64_t tick = 0;
    std::ofstream trace;
  };
  static thread_local State state;
  static const bool profile =
      rex::platform::GetEnvironmentValue("IRONMAN_GPU_PROFILE").value_or("") ==
      "1";
  if (profile && !state.trace.is_open()) {
    const auto path =
        rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_OUTPUT")
            .value_or(".");
    state.trace.open(std::filesystem::path(path) / "tick-clock.csv");
    state.trace << "tick,raw_ms,step_ms,raw_sum_s,step_sum_s,consumer_checks,"
                   "mismatches\n";
  }
  const double interval = ironman::FrameSeconds();
  const double step = state.clock.Step(first ? interval : raw, interval);
  state.raw_sum += raw;
  state.out_sum += step;
  ++state.tick;
  if (profile)
    state.trace << state.tick << ',' << raw * 1000 << ',' << step * 1000 << ','
                << state.raw_sum << ',' << state.out_sum << ','
                << checks.load(std::memory_order_relaxed) << ','
                << mismatches.load(std::memory_order_relaxed) << '\n';
  return step;
}
// The title keeps the length of a frame and how many there are in a second. It gives
// bodies that follow an animation their speed with the second one.
inline void Publish(uint8_t *base, float delta) {
  if (delta > 0) {
    const uint32_t rate = std::byteswap(std::bit_cast<uint32_t>(1.0f / delta));
    std::memcpy(base + 0x8282BBF0, &rate, 4);
  }
  sequence.fetch_add(1, std::memory_order_acq_rel);
  const uint32_t bits = std::bit_cast<uint32_t>(delta);
  published_bits.store(bits, std::memory_order_relaxed);
  const uint32_t guest = std::byteswap(bits);
  std::memcpy(base + 0x8282BBF8, &guest, 4);
  sequence.fetch_add(1, std::memory_order_release);
}
inline void Check(const uint8_t *base, uint32_t pc) {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_GPU_PROFILE").value_or("") ==
      "1";
  if (!enabled)
    return;
  const auto before = sequence.load(std::memory_order_acquire);
  if (!before || (before & 1))
    return;
  uint32_t guest;
  std::memcpy(&guest, base + 0x8282BBF8, 4);
  const uint32_t expected = published_bits.load(std::memory_order_relaxed);
  const auto after = sequence.load(std::memory_order_acquire);
  if (before != after)
    return;
  checks.fetch_add(1, std::memory_order_relaxed);
  if (std::byteswap(guest) != expected &&
      mismatches.fetch_add(1, std::memory_order_relaxed) < 16)
    std::fprintf(stderr,
                 "IRONMAN_DT_MISMATCH pc=%08x expected=%08x actual=%08x\n", pc,
                 expected, std::byteswap(guest));
}
} // namespace ironman_tick
