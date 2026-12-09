// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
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
inline double Smooth(double raw, bool first) {
  struct State {
    double filtered = 1.0 / 60, previous = 1.0 / 60, debt = 0, raw_sum = 0,
           out_sum = 0;
    uint64_t tick = 0;
    std::ofstream trace;
  };
  static thread_local State state;
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_SMOOTH_DELTA")
          .value_or("1") != "0";
  static const bool profile =
      rex::platform::GetEnvironmentValue("IRONMAN_GPU_PROFILE").value_or("") ==
      "1";
  if (profile && !state.trace.is_open()) {
    const auto path =
        rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_OUTPUT")
            .value_or(".");
    state.trace.open(std::filesystem::path(path) / "tick-clock.csv");
    state.trace << "tick,raw_ms,step_ms,debt_ms,raw_sum_s,step_sum_s,consumer_"
                   "checks,mismatches\n";
  }
  double step = raw;
  if (SafeSimulation()) {
    // Use the title's original tick on its 60 Hz VBlank timeline. A loading
    // gap must never become one large collision/impulse solver step.
    step = 1.0 / 60;
  } else if (!enabled || first) {
    // Preserve pause/loading clamps and high-refresh semantics. Carry prior
    // bounded smoothing debt through ordinary ticks instead of losing time.
    state.filtered = raw;
    state.previous = raw;
  } else if (raw > 1.0 / 30) {
    // A loading/focus hitch consumes the existing safe clamp without feeding
    // a long artificial acceleration tail into the following normal ticks.
  } else {
    state.filtered += 0.25 * (raw - state.filtered);
    // A normalized EMA redistributes timing impulses without accumulating
    // a rate error. Track its bounded phase debt; don't add a second feedback
    // loop that would make the camera velocity oscillate while repaying it.
    step = std::clamp(state.filtered, 0.0, 0.05);
    state.previous = step;
  }
  state.debt += raw - step;
  state.raw_sum += raw;
  state.out_sum += step;
  ++state.tick;
  if (profile)
    state.trace << state.tick << ',' << raw * 1000 << ',' << step * 1000 << ','
                << state.debt * 1000 << ',' << state.raw_sum << ','
                << state.out_sum << ','
                << checks.load(std::memory_order_relaxed) << ','
                << mismatches.load(std::memory_order_relaxed) << '\n';
  return step;
}
inline void Publish(uint8_t *base, float delta) {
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
