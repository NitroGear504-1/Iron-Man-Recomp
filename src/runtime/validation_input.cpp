#include "bridge.h"
#include "gameplay_replay.h"
#include "held_direction.h"
#include "tick_clock.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <rex/logging/log_category.h>
#include <rex/platform/process.h>
#include <rex/ppc/hook.h>
#include <rex/xam/input.h>
#include <windows.h>

#include "src/keyboard_mouse_input.h"
#include "src/pc_menu_wake.h"

#include "src/pc_scene.h"
#include <bit>
#include <cstring>

namespace {
// Observe the title's own movie streams via the same rexkernel import path
// as XamInputGetState. Never touch the host file system or modify the call.
void ObserveMovieOpen(const uint8_t* base,uint32_t out,uint32_t attrs) {
  if(!ironman::controls::scene::enabled.load(std::memory_order_relaxed)) return;
  // Only inspect the descriptor following a successful title open.
  // X_OBJECT_ATTRIBUTES.name_ptr -> X_ANSI_STRING {length, capacity, pointer}.
  auto word=[base](uint32_t address) {
    uint32_t value;
    std::memcpy(&value,base+address,sizeof(value));
    return std::byteswap(value);
  };
  if(!out || !attrs || out>UINT32_MAX-3 || attrs>UINT32_MAX-7) return;
  const auto name=word(attrs+4);
  if(!name || name>UINT32_MAX-7) return;
  const auto size=word(name)>>16, address=word(name+4);
  if(!address || size<10 || size>512 || address>UINT32_MAX-size) return;
  const std::string_view path(reinterpret_cast<const char*>(base+address),size);
  using namespace ironman::controls;
  const auto clip=scene::Classify(path);
  if(clip==scene::Clip::None) return;
  const auto handle=word(out);
  scene::Open(handle,clip);
  REXLOG_INFO("IronMan: KBM11 video open {} {}",clip==scene::Clip::Hub?"hub":"intro",handle);
}

PPCFunc* MovieImport(const char* name) {
  auto fn=reinterpret_cast<PPCFunc*>(GetProcAddress(GetModuleHandleW(L"rexkernel.dll"),name));
  if(!fn) std::fprintf(stderr,"IronMan: missing rexkernel export %s\n",name);
  return fn;
}
} // namespace

REX_HOOK_RAW(__imp__NtCreateFile) {
  static auto* original=MovieImport("__imp__NtCreateFile");
  if(!original) { ctx.r3.u64=0xC0000002u; return; }
  const auto out=ctx.r3.u32, attrs=ctx.r5.u32;
  original(ctx,base);
  if(!ctx.r3.u32) ObserveMovieOpen(base,out,attrs);
}

REX_HOOK_RAW(__imp__NtOpenFile) {
  static auto* original=MovieImport("__imp__NtOpenFile");
  if(!original) { ctx.r3.u64=0xC0000002u; return; }
  const auto out=ctx.r3.u32, attrs=ctx.r5.u32;
  original(ctx,base);
  if(!ctx.r3.u32) ObserveMovieOpen(base,out,attrs);
}

namespace {
void ReadMovieStream(PPCContext& ctx,uint8_t* base,PPCFunc* original) {
  if(!original) { ctx.r3.u64=0xC0000002u; return; }
  const auto handle=ctx.r3.u32, length=ctx.r9.u32;
  original(ctx,base);
  if((ctx.r3.u32==0 || ctx.r3.u32==0x103) && ironman::controls::scene::Read(handle,length))
    REXLOG_INFO("IronMan: KBM11 video streaming {}",handle);
}

} // namespace

REX_HOOK_RAW(__imp__NtReadFile) {
  static auto* original=MovieImport("__imp__NtReadFile");
  ReadMovieStream(ctx,base,original);
}

REX_HOOK_RAW(__imp__NtReadFileScatter) {
  static auto* original=MovieImport("__imp__NtReadFileScatter");
  ReadMovieStream(ctx,base,original);
}

REX_HOOK_RAW(__imp__NtClose) {
  static auto* original=MovieImport("__imp__NtClose");
  if(!original) { ctx.r3.u64=0xC0000002u; return; }
  const auto handle=ctx.r3.u32;
  original(ctx,base);
  if(!ctx.r3.u32 && ironman::controls::scene::Close(handle))
    REXLOG_INFO("IronMan: KBM11 video close {}",handle);
}

// Optional deterministic guest-input fixture. This bypasses OS input injection
// and is disabled for ordinary launches. Both native and oracle test hosts link
// this exact wrapper so scene comparisons can include the other camera angles.
REX_HOOK_RAW(__imp__XamInputGetState) {
  const auto user = ctx.r3.u32, output = ctx.r5.u32;
  static auto *original = reinterpret_cast<PPCFunc *>(GetProcAddress(
      GetModuleHandleW(L"rexkernel.dll"), "__imp__XamInputGetState"));
  if (!original) {
    std::fprintf(stderr,
                 "NATIVE_FATAL test input: original XAM forward unavailable\n");
    ctx.r3.u32 = 1167;
    return;
  }
  original(ctx, base);
  const bool replay_active = ironman::replay::Active();
  auto* guest_state = output ? reinterpret_cast<rex::xam::X_INPUT_STATE*>(base + output) : nullptr;
  if (replay_active && ironman::replay::Playback()) {
    ctx.r3.u64 = ironman::replay::Poll(user, ctx.r3.u32, guest_state);
    return;
  }
  if (guest_state && ctx.r3.u32 == 0)
    ironman::held_direction::Apply(user > 3 ? 0 : user, *guest_state,
                                   ironman::held_direction::Now());
  // Record the state the caller actually receives, including test fixtures.
  struct RecordOnExit {
    bool active;
    uint32_t user;
    PPCContext& ctx;
    rex::xam::X_INPUT_STATE* state;
    ~RecordOnExit() {
      if (active)
        ironman::replay::Poll(user, ctx.r3.u32, state);
    }
  } record{replay_active, user, ctx, guest_state};
  // Report a nearly full left-trigger pull as full, so uneven triggers reach
  // full hover. IRONMAN_TRIGGER_FULL_AT changes the point; 0 turns it off.
  static const int full_at = std::atoi(
      rex::platform::GetEnvironmentValue("IRONMAN_TRIGGER_FULL_AT")
          .value_or("200")
          .c_str());
  if (full_at > 128 && guest_state && ctx.r3.u32 == 0 &&
      guest_state->gamepad.left_trigger >= full_at)
    guest_state->gamepad.left_trigger = 255;
  static const bool mouse_probe =
      rex::platform::GetEnvironmentValue("IRONMAN_KEYBOARD_MOUSE_PROBE")
          .value_or("0") == "1";
  if (mouse_probe && output && ctx.r3.u32 == 0 && (user == 0 || user == 255)) {
    const auto *state = reinterpret_cast<const rex::xam::X_INPUT_STATE *>(base + output);
    const int rx = state->gamepad.thumb_rx;
    const int ry = state->gamepad.thumb_ry;
    ironman::g_mouse_probe.guest_polls.fetch_add(1, std::memory_order_relaxed);
    ironman::g_mouse_probe.last_guest_rx.store(rx, std::memory_order_relaxed);
    ironman::g_mouse_probe.last_guest_ry.store(ry, std::memory_order_relaxed);
    if (rx != 0 || ry != 0) {
      ironman::g_mouse_probe.guest_motion_polls.fetch_add(1, std::memory_order_relaxed);
    }
    static auto last_log = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last_log >= std::chrono::milliseconds(250)) {
      last_log = now;
      REXLOG_INFO("IronMan: guest input probe polls={} motion_polls={} thumb_rx={} thumb_ry={}",
                  ironman::g_mouse_probe.guest_polls.load(std::memory_order_relaxed),
                  ironman::g_mouse_probe.guest_motion_polls.load(std::memory_order_relaxed),
                  rx, ry);
    }
  }
  // Manual telemetry always preserves the original controller/keyboard state,
  // even if an old shell inherited a scripted-fixture environment variable.
  static const bool manual =
      rex::platform::GetEnvironmentValue("IRONMAN_MANUAL_TELEMETRY")
          .value_or("0") == "1";
  if (manual)
    return;
  static const bool sweep =
      rex::platform::GetEnvironmentValue("IRONMAN_TEST_CAMERA_SWEEP")
          .value_or("") == "1";
  static const bool combat =
      rex::platform::GetEnvironmentValue("IRONMAN_TEST_COMBAT").value_or("") ==
      "1";
  static const bool movement =
      rex::platform::GetEnvironmentValue("IRONMAN_TEST_MOVEMENT_ONLY")
          .value_or("") == "1";
  // Camera probe fixture: a constant right-stick push turns the guest camera at
  // a steady rate, which makes the uploaded view matrix identifiable in the
  // recorded constant-bank uploads. Diagnostic only.
  static const bool camera_probe =
      rex::platform::GetEnvironmentValue("IRONMAN_CAMERA_PROBE").value_or("0") ==
      "1";
  if (!replay_active && !sweep && !combat && !movement && !camera_probe &&
      (user == 0 || user == 255) && guest_state && ctx.r3.u32 == 0) {
    const auto before = std::uint16_t(guest_state->gamepad.buttons);
    ironman::controls::PollEditorWake(*guest_state);
    const auto after = std::uint16_t(guest_state->gamepad.buttons);
    // Log only a new synthetic prompt edge actually returned to the title.
    static thread_local std::uint16_t lastPrompt = 0;
    const bool prompt = !before && (after == 0x10 || after == 0x1000 || after == 0x2000);
    if (prompt && lastPrompt != after)
      REXLOG_INFO("IronMan: KBM09 guest button {}", after == 0x10 ? "Start" : after == 0x1000 ? "A" : "B");
    lastPrompt = prompt ? after : 0;
  }
  if ((!sweep && !combat && !movement && !camera_probe) ||
      (user != 0 && user != 255) || !output)
    return;
  static const auto start = std::chrono::steady_clock::now();
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  // Controller-only revision: attack before the old long idle fixture dies.
  // The original 45-55s movement and 55-58s turn windows remain unchanged.
  const bool primary = combat && ((seconds >= 49 && seconds < 58) ||
                                  (seconds >= 60 && seconds < 67) ||
                                  (seconds >= 100 && seconds < 106));
  const bool secondary = combat && seconds >= 90 && seconds < 93;
  const uint32_t phase = (seconds >= 45 && seconds < 55 ? 1u : 0u) |
                         (seconds >= 55 && seconds < 58 ? 2u : 0u) |
                         (primary ? 4u : 0u) | (secondary ? 8u : 0u);
  IronManTestInput(seconds, phase,
                  ironman_tick::sequence.load(std::memory_order_relaxed) / 2);
  auto *state = reinterpret_cast<rex::xam::X_INPUT_STATE *>(base + output);
  if (ctx.r3.u32)
    *state = {};
  state->gamepad = {};
  const int16_t rx = sweep && (seconds >= 60 && seconds < 100) ? 18000 : 0;
  state->gamepad.thumb_rx = rx;
  if (camera_probe && seconds >= 10.0 && seconds < 40.0)
    state->gamepad.thumb_rx = 18000;
  if (seconds >= 65 && seconds < 67)
    state->gamepad.right_trigger = 255;
  if (combat || movement) {
    state->gamepad.thumb_ly = (seconds >= 45 && seconds < 55) ? 24000 : 0;
    // Turn toward the encampment/barrels after the forward movement segment.
    // Ordinary launches never enable this opt-in guest-input fixture.
    if (seconds >= 55 && seconds < 57)
      state->gamepad.thumb_rx = -14000;
    if (seconds >= 57 && seconds < 58)
      state->gamepad.thumb_ry = -6000;
    state->gamepad.right_trigger = primary ? 255 : 0;
    state->gamepad.left_trigger = secondary ? 255 : 0;
  }
  static uint32_t packet = 0;
  state->packet_number = ++packet;
  ctx.r3.u64 = 0;
  static int last = -1;
  const int current = int(seconds);
  if (current != last && current % 5 == 0) {
    last = current;
    std::fprintf(stderr, "IRONMAN_CAMERA_SWEEP seconds=%.3f right_x=%d\n",
                 seconds, int(rx));
  }
}
