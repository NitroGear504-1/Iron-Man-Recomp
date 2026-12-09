// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once
#include "bridge.h"
#include "tick_clock.h"
#include <array>
#include <chrono>
#include <windows.h>
namespace ironman_probe {
inline bool Enabled() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_GUEST_PROBE").value_or("0") ==
      "1";
  return enabled;
}
// Fixed per-tick storage avoids per-call kernel queries and heap allocations.
struct Profiler {
  struct Record {
    uint64_t key = 0, epoch = 0, calls = 0, nanos = 0, maximum = 0;
    uint32_t depth = 0;
  };
  std::array<Record, 4096> records{};
  std::array<uint16_t, 4096> active{};
  uint64_t tick = 0, epoch = 1;
  size_t count = 0;
  std::ofstream out;
  void Flush() {
    if (!count)
      return;
    if (!out.is_open()) {
      auto root = std::filesystem::path(
          rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_OUTPUT")
              .value_or("."));
      out.open(root / ("guest-calls-" + std::to_string(GetCurrentThreadId()) +
                       ".csv"));
      out << "tick,site,target,depth,calls,total_ms,max_ms\n";
    }
    for (size_t i = 0; i < count; ++i) {
      const auto &r = records[active[i]];
      if (r.nanos < 50000)
        continue;
      out << tick << ',' << std::hex << uint32_t(r.key >> 32) << ','
          << uint32_t(r.key) << std::dec << ',' << r.depth << ',' << r.calls
          << ',' << r.nanos * 1e-6 << ',' << r.maximum * 1e-6 << '\n';
    }
    count = 0;
    ++epoch;
  }
  void Add(uint64_t frame, uint32_t site, uint32_t target, uint32_t level,
           uint64_t ns) {
    if (frame != tick) {
      Flush();
      tick = frame;
    }
    const uint64_t key = (uint64_t(site) << 32) | target;
    size_t at = ((key ^ (key >> 29)) * 0x9e3779b97f4a7c15ull) >> 52;
    for (size_t probe = 0; probe < records.size();
         ++probe, at = (at + 1) & 4095) {
      auto &r = records[at];
      if (r.epoch != epoch) {
        r = {key, epoch, 0, 0, 0, level};
        active[count++] = uint16_t(at);
      }
      if (r.key == key) {
        ++r.calls;
        r.nanos += ns;
        r.maximum = std::max(r.maximum, ns);
        return;
      }
    }
  }
  ~Profiler() { Flush(); }
};
inline thread_local uint32_t depth = 0;
struct Call {
  uint32_t site, target, level, object;
  bool manual = IronManManualTelemetryActive();
  uint64_t tick = ironman_tick::sequence.load(std::memory_order_relaxed) / 2;
  std::chrono::steady_clock::time_point start =
      std::chrono::steady_clock::now();
  Call(uint32_t s, uint32_t t, uint32_t o = 0)
      : site(s), target(t), level(depth++), object(o) {}
  ~Call() {
    --depth;
    if (manual) {
      IronManManualCall(site, target, object, level,
                       std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - start)
                           .count());
      return;
    }
    if (!Enabled())
      return;
    static thread_local Profiler profiler;
    profiler.Add(tick, site, target, level,
                 std::chrono::duration_cast<std::chrono::nanoseconds>(
                     std::chrono::steady_clock::now() - start)
                     .count());
  }
};
} // namespace ironman_probe
