// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once
#include "simulation_trace.h"
#include <immintrin.h>
#include <windows.h>
namespace ironman_wait {
struct Gpu {
  uint32_t object;
  uint64_t polls = 0, yields = 0;
  bool trace = ironman_sim::TraceEnabled();
  std::chrono::steady_clock::time_point start;
  Gpu(const uint8_t *, uint32_t device) : object(device) {
    if (trace)
      start = std::chrono::steady_clock::now();
  }
  void Poll() {
    _mm_pause();
    if (!(++polls & 255)) {
      SwitchToThread();
      ++yields;
    }
  }
  ~Gpu() {
    if (!trace || !polls)
      return;
    const auto ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - start)
                        .count();
    if (ms < 1)
      return;
    static thread_local auto out = ironman_sim::Open("gpu-guest-waits.csv");
    out << ironman_tick::sequence.load(std::memory_order_relaxed) / 2 << ','
        << std::hex << object << std::dec << ',' << ms << ',' << polls << ','
        << yields << '\n';
  }
};
} // namespace ironman_wait
