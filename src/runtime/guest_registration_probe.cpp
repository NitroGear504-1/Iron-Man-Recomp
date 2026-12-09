// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#include "simulation_trace.h"
#include <rex/ppc/hook.h>
#include <unordered_map>
#include <windows.h>

namespace {
struct Record {
  uint64_t calls = 0, nanos = 0, maximum = 0;
};
struct Totals {
  std::unordered_map<uint64_t, Record> values;
  ~Totals() {
    if (values.empty())
      return;
    const auto name =
        "registration-totals-" + std::to_string(GetCurrentThreadId()) + ".csv";
    auto out = ironman_sim::Open(name.c_str());
    out << "callee,callsite,calls,total_ms,max_ms\n";
    for (const auto &[key, r] : values)
      out << std::hex << uint32_t(key) << ',' << uint32_t(key >> 32) << std::dec
          << ',' << r.calls << ',' << r.nanos * 1e-6 << ',' << r.maximum * 1e-6
          << '\n';
  }
};
struct Scope {
  std::chrono::steady_clock::time_point start{};
  uint64_t key = 0;
  Scope(uint32_t pc, uint32_t lr) {
    static const bool enabled =
        rex::platform::GetEnvironmentValue("IRONMAN_REGISTRATION_PROFILE")
            .value_or("0") == "1";
    const auto tick =
        ironman_tick::sequence.load(std::memory_order_relaxed) / 2;
    if (enabled && tick >= 1800 && tick <= 3100) {
      key = (uint64_t(lr) << 32) | pc;
      start = std::chrono::steady_clock::now();
    }
  }
  ~Scope() {
    if (!key)
      return;
    const uint64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now() - start)
                            .count();
    static thread_local Totals totals;
    auto &r = totals.values[key];
    ++r.calls;
    r.nanos += ns;
    r.maximum = std::max(r.maximum, ns);
  }
};
} // namespace
#define REGISTRATION_PROBE(symbol, pc)                                         \
  extern "C" REX_FUNC(__imp__##symbol);                                        \
  REX_HOOK_RAW(symbol) {                                                       \
    Scope timing(pc, uint32_t(ctx.lr));                                        \
    __imp__##symbol(ctx, base);                                                \
  }
REGISTRATION_PROBE(sub_8253E160, 0x8253E160)
REGISTRATION_PROBE(sub_8253D9C0, 0x8253D9C0)
REGISTRATION_PROBE(sub_825574D8, 0x825574D8)
REGISTRATION_PROBE(sub_825598B0, 0x825598B0)
REGISTRATION_PROBE(sub_82598F58, 0x82598F58)
REGISTRATION_PROBE(sub_8255DC80, 0x8255DC80)
REGISTRATION_PROBE(sub_8262B808, 0x8262B808)
REGISTRATION_PROBE(sub_82555B48, 0x82555B48)
REGISTRATION_PROBE(sub_82554FD8, 0x82554FD8)
REGISTRATION_PROBE(sub_8254FFC8, 0x8254FFC8)
REGISTRATION_PROBE(sub_826203E8, 0x826203E8)
REGISTRATION_PROBE(sub_8254F9D8, 0x8254F9D8)
#undef REGISTRATION_PROBE
