// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once

#include <cstdint>

namespace rex::hid {
class IInputSystem;
}

namespace rex::ui {
class IUISystem;
}

namespace ironman::mouse_probe {

// One motion event of the window backend, before the SDK decides what to do
// with it.
struct BackendEvent {
  uint64_t time_us = 0;
  float dx = 0.0f;
  float dy = 0.0f;
  float x = 0.0f;
  float y = 0.0f;
};

// One motion event that the host injected into the input system.
struct InjectedEvent {
  uint64_t time_us = 0;
  float dx = 0.0f;
  float dy = 0.0f;
};

// The state of the input path at one moment.
struct StateEvent {  uint64_t time_us = 0;
  int pointer_mode = 0;
  bool focused = false;
  bool captured = false;
  float accum_dx = 0.0f;
  float accum_dy = 0.0f;
  float axis_x = 0.0f;
  float axis_y = 0.0f;
  float guest_axis_x = 0.0f;
  float guest_axis_y = 0.0f;
  float consumed_dx = 0.0f;
  float consumed_dy = 0.0f;
  uint64_t camera_updates = 0;
  uint64_t backend_events = 0;
  // The pointer events that reached the input system and were not consumed
  // yet, and the age of the oldest of them.
  uint64_t pending_events = 0;
  uint64_t pending_oldest_age_us = 0;
  // The guest stick is at its limit, so the camera cannot turn faster.
  bool stick_saturated = false;
};

// Reports whether the diagnostic writes its output files.
bool Enabled();

// Microseconds of the monotonic clock that every record of every probe uses.
uint64_t NowMicroseconds();

// Starts the diagnostic. The listener sees the motion of the window backend
// before the input system branches on the pointer mode, the sampler reads the
// state of the input path.
void Start(rex::hid::IInputSystem* input, rex::ui::IUISystem* ui);

// Stops the sampler and removes the listener.
void Stop();

// Records one motion event of the window backend.
void RecordBackend(const BackendEvent& event);

// Records one motion event that the host injected into the input system.
void RecordInjected(const InjectedEvent& event);

// Records the state of the input path.
void RecordState(const StateEvent& event);

}  // namespace ironman::mouse_probe
