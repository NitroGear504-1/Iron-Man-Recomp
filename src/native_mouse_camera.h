// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once

#include <cstdint>

namespace rex::hid {
class IInputSystem;
}

// Native-style mouse camera path (INPUT-01C).
//
// The guest camera samples the player device axes through the virtual getter
// sub_82279BB8: index 20 is the filtered right-stick X and index 21 the
// filtered right-stick Y. The guest applies a 26.5% per-axis deadzone and a
// radial hold-last filter to those axes, so a small mouse movement that only
// reaches the title stick is discarded.
//
// This path adds the mouse at the same boundary. The pointer pixel delta is
// taken from the SDK motion accumulator exactly once per camera update and
// converted into a camera axis, so the camera follows the mouse distance and
// a small flick is never lost in the title deadzone. The mouse never reaches
// the title stick in this mode, so the guest value of the axis is the
// physical controller alone and the controller path stays intact.
namespace ironman::native_mouse {

// Enables the native mouse camera path for the given input system.
// `sensitivity` scales the mouse axis like the shared MouseSensitivity value,
// `invert_y` matches the guest's inverted-Y option.
void Enable(rex::hid::IInputSystem* input, float sensitivity, bool invert_y);

// Disables the native path and restores the guest's original axis handling.
void Disable();

// Reports whether the native path is currently active.
bool Enabled();

// Drops the pointer motion that arrived so far and clears the cached camera
// axis. Used when the pointer capture changes, when the window loses the
// focus and when the path is disabled, so no motion survives a capture
// change and the camera stops at once.
void Reset();

// Drops the pointer motion that arrived so far without touching the camera
// axis. The native path owns the destructive motion accumulator, so a caller
// that wants to keep the accumulator empty uses this instead of taking the
// motion itself.
void DrainPendingMotion();

// Last camera-axis sample, for diagnostics and tests.
float LastAxisX();
float LastAxisY();
float LastGuestAxisX();
float LastGuestAxisY();
uint64_t SampleCount();

// Number of reads of the camera axes. It grows as soon as the title samples
// the right stick, which is the moment the camera path is live.
uint64_t AxisReadCount();

// Number of axis reads that repeated an axis inside one camera update. The
// camera update keeps its sample in that case, so the motion is neither lost
// nor used twice.
uint64_t RepeatCount();

// Pointer motion the last camera sample consumed. The SDK motion accumulator
// is destructive and the native path owns it, so other readers use these
// values.
float LastMotionX();
float LastMotionY();

// Pointer motion the path consumed since it was enabled. The totals show the
// displacement that reached the camera path, even when the motion was spread
// over many camera samples.
float TotalMotionX();
float TotalMotionY();

}  // namespace ironman::native_mouse
