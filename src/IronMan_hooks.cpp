// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
// IronMan - ReXGlue Recompiled Project

#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>
#include <rex/platform/process.h>
#include <rex/platform/thread.h>
#include <chrono>
#include <algorithm>
#include <bit>
#include <cmath>
#include <charconv>
#include <thread>

// XDK GPU fence/ring-buffer polling helper. The original contains db16cyc
// instructions that codegen emits as comments. Yield periodically to the native
// GPU worker, and check the SDK stop flag at entry during title unload.
// All guest comparisons, watchdog behavior and return values stay in the original.
extern "C" REX_FUNC(__imp__sub_82321138);
REX_HOOK_RAW(sub_82321138) {
  if (ctx.stop_requested && ctx.stop_requested->load(std::memory_order_acquire))
    throw rex::ThreadStop{};
  __imp__sub_82321138(ctx, base);
  static thread_local unsigned polls = 0;
  static const bool backoff = rex::platform::GetEnvironmentValue("IRONMAN_POLL_BACKOFF").value_or("1") != "0";
  if (backoff && ctx.r3.u32 == 1 && (++polls & 63u) == 0)
    rex::platform::SleepFor(std::chrono::milliseconds(1));
}

// Called once by the title's render-device constructor, after mode selection
// and before any surface allocation. Scale the presentation dimensions and the
// matching title viewport/scene dimensions together, retaining MSAA/layout mode.
extern "C" REX_FUNC(__imp__sub_82321210);
REX_HOOK_RAW(sub_82321210) {
  const auto option = rex::platform::GetEnvironmentValue("IRONMAN_RENDER_SCALE").value_or("1.0");
  double scale = 1.0;
  const auto parsed = std::from_chars(option.data(), option.data() + option.size(), scale);
  if (parsed.ec != std::errc{} || parsed.ptr != option.data() + option.size() ||
      (scale != 1.0 && scale != 0.85 && scale != 0.75)) scale = 1.0;
  if (ctx.lr == 0x8225024C && scale != 1.0) {
    const uint32_t params = ctx.r7.u32;
    const uint32_t renderer = params - 12;
    auto load = [base](uint32_t a) { uint32_t v; std::memcpy(&v, base + a, 4); return std::byteswap(v); };
    auto store = [base](uint32_t a, uint32_t v) { v = std::byteswap(v); std::memcpy(base + a, &v, 4); };
    // Alternate tiled/MSAA modes require their tile/scissor tables to be scaled
    // as well. Reject those until validated rather than creating mismatched RTs.
    if (load(renderer + 4) == 1280 && load(renderer + 8) == 720 &&
        load(renderer + 140) == 1280 && load(renderer + 144) == 720 &&
        load(renderer + 148) == 0 && load(renderer + 216) == 0) {
      const uint32_t width = static_cast<uint32_t>(std::lround(1280 * scale));
      const uint32_t height = static_cast<uint32_t>(std::lround(720 * scale));
      for (const auto offset : {4, 12, 140}) store(renderer + offset, width);
      for (const auto offset : {8, 16, 144}) store(renderer + offset, height);
      REXGPU_INFO("IRONMAN_RENDER_SCALE scale={:.2f} surfaces={}x{} presentation={}x{}", scale, width, height, load(params), load(params + 4));
    } else {
      REXGPU_WARN("IRONMAN_RENDER_SCALE rejected: unsupported title surface/tile mode");
    }
  }
  __imp__sub_82321210(ctx, base);
}

namespace {
using FrameClock = std::chrono::steady_clock;
constexpr uint32_t kFrameDelta = 0x8282BBF8;
float GuestFloat(const uint8_t* base, uint32_t address) {
  uint32_t bits;
  std::memcpy(&bits, base + address, sizeof(bits));
  return std::bit_cast<float>(std::byteswap(bits));
}
void StoreGuestFloat(uint8_t* base, uint32_t address, float value) {
  auto bits = std::byteswap(std::bit_cast<uint32_t>(value));
  std::memcpy(base + address, &bits, sizeof(bits));
}
bool TimingDiagnostics() {
  static const bool enabled = rex::platform::GetEnvironmentValue("IRONMAN_GPU_PROFILE").value_or("") == "1";
  return enabled;
}
}

// Main's virtual update (+12 at vtable 0x820B518C) receives the fixed step
// stored by the title's startup FPS option parser. Update both the argument and
// the writable .data global: movement/weapon helpers also load it directly.
// Do not patch shared .rdata constants, host clocks, audio clocks or pause flags.
extern "C" REX_FUNC(__imp__sub_822EDB20);
REX_HOOK_RAW(sub_822EDB20) {
  static const bool realtime = rex::platform::GetEnvironmentValue("IRONMAN_REALTIME_DELTA").value_or("1") != "0";
  struct State {
    FrameClock::time_point last{}, report{};
    float nominal = 1.0f / 60.0f, written = 0;
    double supplied = 0, original = 0, clipped = 0;
    unsigned frames = 0;
  };
  static thread_local State state;
  const auto now = FrameClock::now();
  const float incoming = static_cast<float>(ctx.f1.f64);
  const bool first = state.last == FrameClock::time_point{};
  if (first || incoming != state.written) state.nominal = incoming;
  const double elapsed = first ? 1.0 / 60.0 : std::chrono::duration<double>(now - state.last).count();
  state.last = now;
  // No minimum clamp: increasing tiny deltas would accelerate gameplay above
  // 120 FPS. The maximum discards long loading/focus hitches rather than making
  // physics integrate a huge step. Existing intentional time scaling survives.
  const double bounded = std::clamp(elapsed, 0.0, 1.0 / 20.0);
  const float delta = realtime && std::isfinite(state.nominal)
      ? static_cast<float>(bounded * (state.nominal * 60.0)) : state.nominal;
  state.written = delta;
  ctx.f1.f64 = delta;
  StoreGuestFloat(base, kFrameDelta, delta);
  if (TimingDiagnostics()) {
    if (first) state.report = now;
    else {
      state.supplied += delta;
      state.original += state.nominal;
      state.clipped += std::max(0.0, elapsed - bounded);
      ++state.frames;
      const double wall = std::chrono::duration<double>(now - state.report).count();
      if (wall >= 1.0) {
        REXGPU_INFO("IRONMAN_TIMESTEP realtime={} frames={} wall_s={:.6f} supplied_s={:.6f} ratio={:.6f} fixed_step_ratio={:.6f} dt_ms={:.3f} clipped_s={:.6f}",
            realtime, state.frames, wall, state.supplied, state.supplied / wall,
            state.original / wall, delta * 1000.0, state.clipped);
        state.report = now; state.supplied = state.original = state.clipped = 0; state.frames = 0;
      }
    }
  }
  __imp__sub_822EDB20(ctx, base);
}

// Observe actual Havok integration, not merely the delta supplied to the title.
// The live simulation vtable at 0x8205A1AC resolves integration to this function;
// its successful branch accumulates the step at object +20.
extern "C" REX_FUNC(__imp__sub_82551218);
REX_HOOK_RAW(sub_82551218) {
  if (!TimingDiagnostics()) { __imp__sub_82551218(ctx, base); return; }
  const uint32_t simulation = ctx.r3.u32;
  const float before = GuestFloat(base, simulation + 20);
  __imp__sub_82551218(ctx, base);
  const double change = GuestFloat(base, simulation + 20) - before;
  static thread_local auto last = FrameClock::now();
  static thread_local double consumed = 0;
  static thread_local unsigned steps = 0;
  if (change >= 0 && change <= 0.2) { consumed += change; ++steps; }
  const auto now = FrameClock::now();
  const double wall = std::chrono::duration<double>(now - last).count();
  if (wall >= 1) {
    REXGPU_INFO("IRONMAN_PHYSICS steps={} wall_s={:.6f} integrated_s={:.6f} speed={:.6f}",
        steps, wall, consumed, consumed / wall);
    last = now; consumed = 0; steps = 0;
  }
}
