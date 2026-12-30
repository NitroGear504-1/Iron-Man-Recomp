#include "native_mouse_camera.h"

#include "runtime/gameplay_replay.h"
#include "generated/default/IronMan_funcs.h"
#include "native_camera_probe.h"

#include <rex/hid/input_system.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace {

// The guest stores the current frame step in this writable title global.
constexpr uint32_t kFrameDeltaAddress = 0x8282BBF8;
// The player device exposes the filtered right stick through these axis
// indices of the virtual getter.
constexpr uint32_t kRightStickXIndex = 20;
constexpr uint32_t kRightStickYIndex = 21;
// The shared mouse mapping uses 200 stick units per pixel, which is the
// reference the native path keeps for the same mouse speed.
constexpr float kStickUnitsPerPixel = 200.0f;
constexpr float kStickRange = 32768.0f;
constexpr float kNominalFrameSeconds = 1.0f / 60.0f;
// A camera update that never delivers its second axis must not hold the
// sample open forever.
constexpr auto kSampleTimeout = std::chrono::milliseconds(100);

struct Sample {
  float motion_x = 0.0f;
  float motion_y = 0.0f;
  float axis_x = 0.0f;
  float axis_y = 0.0f;
  bool open = false;
  bool delivered_x = false;
  bool delivered_y = false;
  std::chrono::steady_clock::time_point started{};
};

struct AxisDelivery {
  float value = 0.0f;
  float native = 0.0f;
  float motion_x = 0.0f;
  float motion_y = 0.0f;
  bool opened = false;
};

struct State {
  std::mutex mutex;
  rex::hid::IInputSystem* input = nullptr;
  float sensitivity = 1.0f;
  bool invert_y = false;
  Sample sample;
  float guest_axis_x = 0.0f;
  float guest_axis_y = 0.0f;
  float travel_x = 0.0f;
  float travel_y = 0.0f;
  float total_motion_x = 0.0f;
  float total_motion_y = 0.0f;
  float last_delta = kNominalFrameSeconds;
  bool mouse_active = false;
  uint64_t samples = 0;
  uint64_t axis_reads = 0;
  uint64_t repeats = 0;
  uint64_t foreign_reads = 0;
  uint32_t device = 0;
  uint32_t caller = 0;
};

State g_state;
std::atomic<bool> g_enabled{false};
bool g_trace_samples = false;

float GuestFrameDelta(const uint8_t* base) {
  uint32_t bits;
  std::memcpy(&bits, base + kFrameDeltaAddress, sizeof(bits));
  const float delta = std::bit_cast<float>(std::byteswap(bits));
  return (std::isfinite(delta) && delta > 0.0f) ? delta : kNominalFrameSeconds;
}

// Starts a camera sample. The SDK motion accumulator is destructive and the
// native path is its only reader, so the pointer motion is taken here, once
// per camera update, with its sign intact.
void OpenSample(State& state, const uint8_t* base) {
  float dx = 0.0f;
  float dy = 0.0f;
  if (state.input) {
    const auto motion = ironman::replay::Motion(state.input, 11);
    dx = motion.dx;
    dy = motion.dy;
  }
  const float delta = GuestFrameDelta(base);
  // The axis is a velocity: the pixels of this sample divided by the frame
  // step, so the camera turns by the travelled distance and not by the time
  // the mouse needed for it.
  const float scale =
      (kStickUnitsPerPixel / kStickRange) * kNominalFrameSeconds * state.sensitivity / delta;
  state.sample.motion_x = dx;
  state.sample.motion_y = dy;
  state.total_motion_x += dx;
  state.total_motion_y += dy;
  state.sample.axis_x = std::clamp(dx * scale, -1.0f, 1.0f);
  state.sample.axis_y = std::clamp(dy * scale * (state.invert_y ? 1.0f : -1.0f), -1.0f, 1.0f);
  state.sample.open = true;
  state.sample.delivered_x = false;
  state.sample.delivered_y = false;
  state.sample.started = std::chrono::steady_clock::now();
  state.mouse_active = dx != 0.0f || dy != 0.0f;
  // The travelled axis is the integral of the axis velocity over the frame
  // step. It is the axis the camera would follow, not a measured camera
  // angle.
  state.travel_x += state.sample.axis_x * delta;
  state.travel_y += state.sample.axis_y * delta;
  state.last_delta = delta;
  ++state.samples;
}

// Returns the axis the camera receives for one read.
AxisDelivery ServeAxis(const uint8_t* base, uint32_t device, uint32_t index, uint32_t caller,
                        float guest) {
  State& state = g_state;
  if (index != kRightStickXIndex && index != kRightStickYIndex) {
    // Every other axis of the device belongs to the title input and keeps
    // its guest value.
    return AxisDelivery{.value = guest};
  }
  float native = 0.0f;
  float result = guest;
  float motion_x = 0.0f;
  float motion_y = 0.0f;
  float travel_x = 0.0f;
  float travel_y = 0.0f;
  float delta = kNominalFrameSeconds;
  bool opened = false;
  {
    std::lock_guard lock(state.mutex);
    if (state.device == 0) {
      // The first device that reads the right stick axes is the camera. The
      // title reads the camera axes from one device and one caller only, so
      // another device never receives the native axis.
      state.device = device;
    } else if (state.device != device) {
      ++state.foreign_reads;
      return AxisDelivery{.value = guest};
    }
    state.caller = caller;
    ++state.axis_reads;
    const bool repeated = index == kRightStickXIndex ? state.sample.delivered_x
                                                      : state.sample.delivered_y;
    if (!state.sample.open) {
      OpenSample(state, base);
      opened = true;
    } else if (repeated) {
      // The axis was already delivered in this sample. A complete sample means
      // the guest started a new camera update, an open one means it read the
      // same axis twice inside the update. The open sample is kept in that
      // case, so no motion is taken twice and none is lost.
      const bool complete = state.sample.delivered_x && state.sample.delivered_y;
      const bool stale = std::chrono::steady_clock::now() - state.sample.started > kSampleTimeout;
      if (complete || stale) {
        OpenSample(state, base);
        opened = true;
      } else {
        ++state.repeats;
      }
    }
    if (index == kRightStickXIndex) {
      native = state.sample.axis_x;
      state.sample.delivered_x = true;
      state.guest_axis_x = guest;
    } else {
      native = state.sample.axis_y;
      state.sample.delivered_y = true;
      state.guest_axis_y = guest;
    }
    // The guest value is the physical controller, because the mouse never
    // reaches the title stick in this mode. The mouse axis is added to it.
    result = std::clamp(guest + native, -1.0f, 1.0f);
    motion_x = state.sample.motion_x;
    motion_y = state.sample.motion_y;
    travel_x = state.travel_x;
    travel_y = state.travel_y;
    delta = state.last_delta;
  }
  if (g_trace_samples) {
    REXLOG_INFO(
        "IronMan: native mouse sample axis={} device={:08x} caller={:08x} guest={:.6f} "
        "native={:.6f} result={:.6f} motion={:.2f}/{:.2f} dt={:.5f} travel_x={:.6f} "
        "travel_y={:.6f} opened={}",
        index, device, caller, static_cast<double>(guest), static_cast<double>(native),
        static_cast<double>(result), static_cast<double>(motion_x), static_cast<double>(motion_y),
        static_cast<double>(delta), static_cast<double>(travel_x), static_cast<double>(travel_y),
        opened ? "true" : "false");
  }
  return AxisDelivery{.value = result,
                      .native = native,
                      .motion_x = motion_x,
                      .motion_y = motion_y,
                      .opened = opened};
}

}  // namespace

namespace ironman::native_mouse {

// Keep the active camera and its accumulated orientation intact.
void SetPcLook(float sensitivity, bool invert_y) {
  std::lock_guard lock(g_state.mutex);
  g_state.sensitivity = sensitivity;
  g_state.invert_y = invert_y;
}

void Enable(rex::hid::IInputSystem* input, float sensitivity, bool invert_y) {
  State& state = g_state;
  g_trace_samples =
      rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_MOUSE_TRACE").value_or("") == "1";
  {
    std::lock_guard lock(state.mutex);
    state.input = input;
    state.sensitivity = sensitivity > 0.0f ? sensitivity : 1.0f;
    state.invert_y = invert_y;
    state.sample = Sample{};
    state.guest_axis_x = state.guest_axis_y = 0.0f;
    state.travel_x = state.travel_y = 0.0f;
    state.mouse_active = false;
  }
  g_enabled.store(input != nullptr, std::memory_order_release);
  REXLOG_INFO("IronMan: native mouse camera path on; sensitivity={:.3f} invert_y={}",
              static_cast<double>(sensitivity), invert_y ? "true" : "false");
}

void Disable() {
  g_enabled.store(false, std::memory_order_release);
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  if (state.input) {
    // Drop the pointer motion that arrived so far.
    const auto motion = ironman::replay::Motion(state.input, 12);
    (void)motion;
  }
  state.input = nullptr;
  state.sample = Sample{};
  state.guest_axis_x = state.guest_axis_y = 0.0f;
  state.travel_x = state.travel_y = 0.0f;
  state.mouse_active = false;
}

void Reset() {
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  if (state.input) {
    // Drop the pointer motion that arrived so far, so a capture change or a
    // focus loss never hands the camera a jump.
    const auto motion = ironman::replay::Motion(state.input, 13);
    (void)motion;
  }
  state.sample = Sample{};
  state.guest_axis_x = state.guest_axis_y = 0.0f;
  state.travel_x = state.travel_y = 0.0f;
  state.mouse_active = false;
}

void DrainPendingMotion() {
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  if (!state.input) {
    return;
  }
  const auto motion = ironman::replay::Motion(state.input, 14);
  (void)motion;
}

bool Enabled() {
  return g_enabled.load(std::memory_order_acquire);
}

float LastAxisX() {
  std::lock_guard lock(g_state.mutex);
  return g_state.sample.axis_x;
}

float LastAxisY() {
  std::lock_guard lock(g_state.mutex);
  return g_state.sample.axis_y;
}

float LastGuestAxisX() {
  std::lock_guard lock(g_state.mutex);
  return g_state.guest_axis_x;
}

float LastGuestAxisY() {
  std::lock_guard lock(g_state.mutex);
  return g_state.guest_axis_y;
}

float LastMotionX() {
  std::lock_guard lock(g_state.mutex);
  return g_state.sample.motion_x;
}

float LastMotionY() {
  std::lock_guard lock(g_state.mutex);
  return g_state.sample.motion_y;
}

float TotalMotionX() {
  std::lock_guard lock(g_state.mutex);
  return g_state.total_motion_x;
}

float TotalMotionY() {
  std::lock_guard lock(g_state.mutex);
  return g_state.total_motion_y;
}

uint64_t SampleCount() {
  std::lock_guard lock(g_state.mutex);
  return g_state.samples;
}

uint64_t AxisReadCount() {
  std::lock_guard lock(g_state.mutex);
  return g_state.axis_reads;
}

uint64_t RepeatCount() {
  std::lock_guard lock(g_state.mutex);
  return g_state.repeats;
}

}  // namespace ironman::native_mouse

// The guest reads every controller axis through this virtual getter. The hook
// adds the native mouse axis to the filtered right stick that the camera
// consumes, after the guest computed its own value for the controller.
extern "C" REX_FUNC(__imp__sub_82279BB8);
REX_HOOK_RAW(sub_82279BB8) {
  // The arguments are read before the original runs: the original is free to
  // change the registers, and the device decides whether this read belongs to
  // the camera at all.
  const uint32_t device = ctx.r3.u32;
  const uint32_t index = ctx.r4.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  __imp__sub_82279BB8(ctx, base);
  const float guest = static_cast<float>(ctx.f1.f64);
  // The axis trace reports what the title reads, with or without the native
  // mouse path, so the guest stick and the native path can be compared.
  static const bool trace_axes =
      rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_MOUSE_TRACE_AXES").value_or("") == "1";
  if (trace_axes) {
    // The device is the title input device in guest memory. The getter reads
    // the axis of the index at the same offset the guest uses.
    const uint8_t* device_data = base + device;
    uint32_t bits = 0;
    std::memcpy(&bits, device_data + 12 + 4 * index, sizeof(bits));
    const float axis_value = std::bit_cast<float>(std::byteswap(bits));
    REXLOG_INFO(
        "IronMan: native axis read index={} device={:08x} caller={:08x} "
        "guest={:.6f} axis={:.6f}",
        index, device, caller, static_cast<double>(guest),
        static_cast<double>(axis_value));
  }
  if (index != kRightStickXIndex && index != kRightStickYIndex) {
    return;
  }
  AxisDelivery delivery;
  if (ironman::native_mouse::Enabled()) {
    delivery = ServeAxis(base, device, index, caller, guest);
  } else {
    delivery.value = guest;
  }
  const uint64_t time_us = ironman::camera_probe::NowMicroseconds();
  ironman::camera_probe::AxisEvent event;
  event.time_us = time_us;
  event.index = index;
  event.device = device;
  event.caller = caller;
  event.guest = guest;
  event.native = delivery.native;
  event.result = delivery.value;
  event.motion_x = delivery.motion_x;
  event.motion_y = delivery.motion_y;
  event.opened = delivery.opened;
  ironman::camera_probe::RecordAxis(event);
  ironman::camera_probe::RecordDeliveredLookAxis(index, delivery.value, time_us);
  ctx.f1.f64 = static_cast<double>(delivery.value);
}
