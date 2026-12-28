#pragma once
#include "simulation_trace.h"
#include <stdexcept>
#include <unordered_map>

namespace ironman_load {
struct StringCursor {
  uint32_t file, table, done, remaining, strings, total;
};
inline thread_local std::unordered_map<uint32_t, StringCursor> string_tasks;
struct Strings {
  const uint8_t *base;
  uint32_t object;
  bool pending = false;
  std::chrono::steady_clock::time_point start =
      std::chrono::steady_clock::now();
  Strings(const uint8_t *b, uint32_t o) : base(b), object(o) {}
  template <class Context> bool Resume(Context &ctx) {
    auto it = string_tasks.find(object);
    if (it == string_tasks.end())
      return false;
    const auto &s = it->second;
    if (s.file != ironman_sim::U32(base, object + 8) ||
        s.table != ironman_sim::U32(base, object + 36)) {
      string_tasks.erase(it);
      return false;
    }
    if (s.done != ironman_sim::U32(base, object + 32))
      throw std::runtime_error("Loading string cursor changed before resume");
    ctx.r29.u64 = s.remaining;
    ctx.r30.u64 = object + 28;
    ctx.r31.u64 = s.strings;
    return true;
  }
  template <class Context> bool Yield(const Context &ctx) {
    static const bool paced =
        rex::platform::GetEnvironmentValue("IRONMAN_PACED_LOADING")
            .value_or("1") != "0";
    if (!paced ||
        std::chrono::steady_clock::now() - start < std::chrono::milliseconds(1))
      return false;
    const auto done = ironman_sim::U32(base, object + 32);
    string_tasks[object] = {ironman_sim::U32(base, object + 8),
                            ironman_sim::U32(base, object + 36),
                            done,
                            ctx.r29.u32,
                            ctx.r31.u32,
                            done + ctx.r29.u32};
    pending = true;
    return true;
  }
  uint32_t Result() {
    if (pending)
      return 2;
    if (auto it = string_tasks.find(object); it != string_tasks.end()) {
      if (ironman_sim::U32(base, object + 32) != it->second.total)
        throw std::runtime_error(
            "Loading string table finished with a missing entry");
      string_tasks.erase(it);
    }
    return 1;
  }
};
struct Chunk {
  bool enabled = ironman_sim::TraceEnabled();
  uint32_t site, target;
  std::chrono::steady_clock::time_point start;
  Chunk(uint32_t callsite, uint32_t callee) : site(callsite), target(callee) {
    if (enabled)
      start = std::chrono::steady_clock::now();
  }
  ~Chunk() {
    if (!enabled)
      return;
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    if (ms < 2)
      return;
    static thread_local auto out = ironman_sim::Open("loading-chunks.csv");
    out << ironman_tick::sequence.load(std::memory_order_relaxed) / 2 << ','
        << std::hex << site << ',' << target << std::dec << ',' << ms << '\n';
  }
};
// Loading works for a moment in each frame. With fewer frames it gets more of each.
inline double Slice() {
  return 0.001 * std::clamp(ironman::FrameSeconds() * 60, 1.0, 2.0);
}
inline bool Paced() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_PACED_LOADING")
          .value_or("1") != "0";
  return enabled;
}
inline double Budget(double original) {
  // Return to the original main/render loop between state-machine work slices.
  // A single indivisible task can still exceed this cooperative budget.
  return Paced() ? std::min(original, Slice()) : original;
}
struct Scope {
  const uint8_t *base;
  uint32_t loader, before;
  bool enabled = ironman_sim::TraceEnabled();
  std::chrono::steady_clock::time_point start;
  Scope(const uint8_t *memory, uint32_t object) : base(memory), loader(object) {
    start = std::chrono::steady_clock::now();
    if (enabled) {
      before = ironman_sim::U32(base, loader + 1172);
    }
  }
  bool Expired() const {
    return Paced() && std::chrono::duration<double>(
                          std::chrono::steady_clock::now() - start)
                              .count() >= Slice();
  }
  ~Scope() {
    if (!enabled || !before)
      return;
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    static thread_local auto out = ironman_sim::Open("loading-slices.csv");
    out << ironman_tick::sequence.load(std::memory_order_relaxed) / 2 << ','
        << before << ',' << ironman_sim::U32(base, loader + 1172) << ',' << ms
        << '\n';
  }
};
} // namespace ironman_load
