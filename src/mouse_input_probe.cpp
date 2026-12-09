// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#include "mouse_input_probe.h"

#include "native_camera_control.h"
#include "native_camera_probe.h"
#include "native_mouse_camera.h"

#include <rex/hid/input_system.h>
#include <rex/logging/log_category.h>
#include <rex/platform.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/ui_system.h>
#include <rex/utility.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

namespace {

constexpr size_t kMaxBackendRows = 400000;
constexpr size_t kMaxStateRows = 200000;
constexpr auto kMaxDuration = std::chrono::seconds(600);
constexpr auto kSampleInterval = std::chrono::microseconds(500);

uint64_t NowMicroseconds() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()
                                                                 .time_since_epoch())
          .count());
}

std::chrono::steady_clock::time_point Origin() {
  static const std::chrono::steady_clock::time_point origin = std::chrono::steady_clock::now();
  return origin;
}

struct Probe {
  std::mutex mutex;
  std::ofstream backend;
  std::ofstream injected;
  std::ofstream state;
  size_t backend_rows = 0;
  size_t injected_rows = 0;
  size_t state_rows = 0;
  uint64_t backend_events = 0;
  bool ready = false;
  bool expired = false;
};

Probe& Global() {
  static Probe probe;
  return probe;
}

void OpenFiles(Probe& probe) {
  const auto path = rex::platform::GetEnvironmentValue("IRONMAN_MOUSE_PROBE_FILE");
  if (!path || path->empty()) {
    return;
  }
  const std::string base = *path;
  probe.backend.open(base + ".mouse.csv", std::ios::binary | std::ios::trunc);
  probe.injected.open(base + ".injected.csv", std::ios::binary | std::ios::trunc);
  probe.state.open(base + ".mouse_state.csv", std::ios::binary | std::ios::trunc);
  if (!probe.backend.is_open() || !probe.injected.is_open() || !probe.state.is_open()) {
    REXLOG_INFO("IronMan: mouse probe could not open its output files.");
    return;
  }
  probe.backend << "time_us,dx,dy,x,y\n";
  probe.injected << "time_us,dx,dy\n";
  probe.state << "time_us,pointer_mode,focused,captured,accum_dx,accum_dy,axis_x,axis_y,"
                 "guest_axis_x,guest_axis_y,consumed_dx,consumed_dy,camera_updates,"
                 "backend_events\n";
  probe.backend.flush();
  probe.injected.flush();
  probe.state.flush();
  probe.ready = true;
  REXLOG_INFO("IronMan: mouse probe writing {}", base);
}

// The window backend delivers the motion to the UI thread. The listener sees
// every motion event before the input system decides whether the pointer is
// locked, so a motion that the input system drops is still visible here.
class BackendListener final : public rex::ui::IUIEventListener {
 public:
  void OnUIEvent(const rex::ui::UIEvent& event) override {
    (void)event;
  }

  void OnInputEvent(rex::InputEvent& event) override {
    if (event.type != rex::InputEvent::Type::kMotion) {
      return;
    }
    ironman::mouse_probe::BackendEvent record;
    record.time_us = NowMicroseconds();
    record.dx = event.dx;
    record.dy = event.dy;
    record.x = event.x;
    record.y = event.y;
    ironman::mouse_probe::RecordBackend(record);
  }
};

BackendListener g_listener;

}  // namespace

namespace ironman::mouse_probe {

uint64_t NowMicroseconds() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()
                                                                 .time_since_epoch())
          .count());
}

bool Enabled() {
  static std::once_flag flag;
  Probe& probe = Global();
  std::call_once(flag, [&probe] { OpenFiles(probe); });
  std::lock_guard lock(probe.mutex);
  if (!probe.ready) {
    return false;
  }
  if (std::chrono::steady_clock::now() - Origin() > kMaxDuration) {
    probe.expired = true;
    return false;
  }
  return true;
}

void RecordBackend(const BackendEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.backend_rows >= kMaxBackendRows) {
    return;
  }
  probe.backend << event.time_us << ',' << event.dx << ',' << event.dy << ',' << event.x << ','
                << event.y << '\n';
  ++probe.backend_rows;
  ++probe.backend_events;
  if ((probe.backend_rows % 64) == 0) {
    probe.backend.flush();
  }
}

void RecordInjected(const InjectedEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.injected_rows >= kMaxBackendRows) {
    return;
  }
  probe.injected << event.time_us << ',' << event.dx << ',' << event.dy << '\n';
  ++probe.injected_rows;
  if ((probe.injected_rows % 64) == 0) {
    probe.injected.flush();
  }
}

void RecordState(const StateEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.state_rows >= kMaxStateRows) {
    return;
  }
  probe.state << event.time_us << ',' << event.pointer_mode << ',' << (event.focused ? 1 : 0) << ','
              << (event.captured ? 1 : 0) << ',' << event.accum_dx << ',' << event.accum_dy << ','
              << event.axis_x << ',' << event.axis_y << ',' << event.guest_axis_x << ','
              << event.guest_axis_y << ',' << event.consumed_dx << ',' << event.consumed_dy << ','
              << event.camera_updates << ',' << event.backend_events << '\n';
  ++probe.state_rows;
  if ((probe.state_rows % 32) == 0) {
    probe.state.flush();
  }
}

void Start(rex::hid::IInputSystem* input, rex::ui::IUISystem* ui) {
  if (!Enabled() || !input || !ui) {
    return;
  }
  // The guard removes the listener when it is destroyed, so it has to outlive
  // the diagnostic.
  static rex::ScopeGuard g_listener_guard = ui->AddEventListener(g_listener);
  std::thread([input, ui] {
    while (Enabled()) {
      StateEvent event;
      event.time_us = NowMicroseconds();
      event.pointer_mode = static_cast<int>(input->GetPointerModeToApply());
      event.focused = ui->IsFocused();
      event.captured = input->GetSettings().mnk_mouse.Get();
      const auto motion = input->PeekMotion();
      event.accum_dx = motion.dx;
      event.accum_dy = motion.dy;
      event.axis_x = ironman::native_mouse::LastAxisX();
      event.axis_y = ironman::native_mouse::LastAxisY();
      event.guest_axis_x = ironman::native_mouse::LastGuestAxisX();
      event.guest_axis_y = ironman::native_mouse::LastGuestAxisY();
      if (ironman::camera_control::Enabled()) {
        event.consumed_dx = ironman::camera_control::TotalMotionX();
        event.consumed_dy = ironman::camera_control::TotalMotionY();
      } else {
        event.consumed_dx = ironman::native_mouse::TotalMotionX();
        event.consumed_dy = ironman::native_mouse::TotalMotionY();
      }
      event.camera_updates = ironman::camera_probe::CameraUpdateCount();
      {
        Probe& probe = Global();
        std::lock_guard lock(probe.mutex);
        event.backend_events = probe.backend_events;
      }
      RecordState(event);
      std::this_thread::sleep_for(kSampleInterval);
    }
  }).detach();
  REXLOG_INFO("IronMan: mouse probe started; the pointer motion of the window backend is recorded.");
}

}  // namespace ironman::mouse_probe
