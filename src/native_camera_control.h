// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once

#include <cstdint>
#include <functional>

namespace rex::hid {
class IInputSystem;
}

// Native mouse camera path (INPUT-01D).
//
// The title composes the player camera in the camera update sub_822EEC88. The
// camera entity holds the camera transform as a row major matrix at the
// offset of its camera class: the title camera keeps it at entity+20, the
// gameplay camera at entity+8. Row 0 is the camera right vector, row 1 the up
// vector, row 2 the negative forward vector and row 3 the world position. The
// builder of the entity copies that matrix into the camera matrix the
// renderer uses, so a rotation written into the camera transform becomes the
// camera of the same frame.
//
// The gameplay camera is composed by the guest itself. Its solver sub_822F3550
// reads the camera frame of the camera controller, turns it with the look
// input of the player and computes the camera position, the camera target and
// the camera constraints of the player from it. The pointer rotation is
// applied to that frame before the solver runs, so the guest computes the
// camera of a frame that the pointer turned: the camera keeps the distance and
// the collision of the game and the player stays in frame. The guest rebuilds
// that frame in every camera update from the state of the player, so the path
// keeps the pointer rotation itself and applies the whole rotation to the
// frame in every camera update.
//
// The title camera has no solver of its own, so its transform is written
// directly there and the pointer rotation is kept in this path as an offset.
//
// This path takes the pointer pixel delta from the SDK motion accumulator
// once per camera update and turns the camera with it. The title stick curve,
// its acceleration ramp and its stick sampling rate are not part of this path,
// so the camera follows the pointer inside the same camera update and stops
// with the pointer.
namespace ironman::camera_control {

// Enables the native mouse camera path for the given input system.
// `sensitivity` scales the pointer rotation, `invert_y` matches the guest's
// inverted-Y option.
void Enable(rex::hid::IInputSystem* input, float sensitivity, bool invert_y);

// Disables the native path and drops the pointer motion that arrived so far.
void Disable();

// Drops the pointer motion that arrived so far and clears the stored camera
// rotation. Used when the pointer capture changes and when the window loses
// the focus, so no motion survives a capture change.
void Reset(const char* reason = "explicit_reset");

// Drops the pointer motion that arrived so far without touching the stored
// camera rotation.
void DrainPendingMotion();

// Camera input ownership: which input device currently drives the camera.
// The experiment is gated behind IRONMAN_NATIVE_CHARACTER_SYNC=1.
enum class CameraOwnership {
  kMouse,      // The pointer/mouse drives the camera (default).
  kController, // The physical right stick drives the camera.
};

// Reports whether the native camera path is currently active.
bool Enabled();

// Returns the current camera input ownership. Thread-safe, read-only.
CameraOwnership Ownership();

// Applies the pointer rotation to the camera transform. It runs before the
// title composes the camera matrix of the frame.
void Apply(const uint8_t* base, uint32_t main_object);

// Resolves the camera entity of a camera update, the same way the title does.
uint32_t ResolveCameraEntity(const uint8_t* base, uint32_t main_object);

// Resolves the camera entity beside the active one. The camera update falls
// back to it when the active camera does not update itself.
uint32_t ResolveOtherCameraEntity(const uint8_t* base, uint32_t main_object);

// Applies the pointer rotation to the camera transform of the entity. The
// guest recomputes that transform in every camera update, so the transform
// that is read here is the camera of the guest without the pointer rotation
// and the stored pointer offset is applied to it.
void ApplyToEntity(const uint8_t* base, uint32_t entity, uint32_t transform_offset);

// Turns the camera frame of the camera controller with the pointer rotation.
// The guest reads that frame in its camera solver and composes the camera of
// the gameplay from it, so the camera position, the camera target and the
// camera constraints of the player follow the pointer rotation.
//
// It returns the pointer rotation of the frame in radians.
float ApplyToControllerFrame(const uint8_t* base, uint32_t controller, uint32_t caller = 0);

// Default-off contextual return experiment. Native reference/consumer changes
// only; the original desiredFacing writer and contextual camera stay guest-owned.
bool ContextReferenceEnabled();
// INPUT-02C.3: default-off fail-closed camera authority experiment.
bool CameraAuthorityEnabled();
// Independent default-off stages; each requires camera authority.
bool HoverSyncEnabled();
bool FlightLookEnabled();
bool AirborneSyncEnabled();
bool LandingSyncEnabled();
bool ChestBeamSyncEnabled();
bool BoostSyncEnabled();
bool BoostSourceValid(const uint8_t* base, uint32_t actor);
// Data half of the exact landing source qualification; the hook separately
// proves its C1640 stack/caller scope and live arguments.
bool LandingSourceValid(const uint8_t* base, uint32_t actor, uint32_t caller);
uint64_t BeginAuthorityActorUpdate(const uint8_t* base, uint32_t actor);
// Before the original normal helper: invalidate old pending intent on a source
// change/loss, including ground <-> airborne changes within actor state 0.
void PrepareAuthorityNormalSink(const uint8_t* base, uint32_t actor, uint32_t caller,
    uint32_t mode, double dt, double scale, uint32_t flags, bool source_qualified);
void ObserveAuthorityGroundSink(const uint8_t* base, uint32_t actor, uint32_t caller,
    uint32_t mode, double dt, double scale, uint32_t flags, bool source_qualified);
void EndAuthorityActorUpdate(uint32_t actor, uint64_t epoch);
void ObserveAuthorityFlightSink(const uint8_t* base, uint32_t actor,
                                uint32_t caller, double dt, double scale);
struct FlightLookInput {
  float x = 0, z = 0; // Normalized stick domain BEFORE guest scale/inversion.
  uint64_t generation = 0, epoch = 0, age_us = 0;
};
// Single-use, serialized with reset/ownership; visitor must not reenter camera
// control or take probe locks. No motion sampling or guest writes in this API.
void WithFlightLookInput(const uint8_t* base, uint32_t actor, double dt,
                         const std::function<void(const FlightLookInput&)>& visitor);
void ObserveContextStateTransition(const uint8_t* base, uint32_t actor,
                                   uint32_t before, uint32_t after);
void ObserveContextFacingWrite(const uint8_t* base, uint32_t actor,
                               uint64_t identity_revision, uint64_t generation);

// Number of camera updates that carried a pointer rotation.
uint64_t AppliedCount();

// Number of camera updates in which the title replaced the camera transform
// with its own. The stored rotation is applied again in that case.
uint64_t GuestOverwriteCount();

// Pointer rotation of the last applied frame, in degrees.
float LastYawDegrees();
float LastPitchDegrees();

// Pointer motion of the last camera update, in pixels.
float LastMotionX();
float LastMotionY();

// Pointer motion the path consumed since it was enabled.
float TotalMotionX();
float TotalMotionY();

// Stored pointer rotation of the path, in degrees.
float OffsetYawDegrees();
float OffsetPitchDegrees();

struct NativeYawIntent {
  float yaw = 0.0f;
  uint64_t sample = 0;
  uint64_t generation = 0;
  CameraOwnership ownership = CameraOwnership::kMouse;
};

NativeYawIntent GetNativeYawIntent();

// Read-only INPUT-02A snapshot, requested only by opt-in movement diagnostics.
struct NativeCameraDiagnosticState {
  NativeYawIntent intent;
  float look_yaw = 0.0f, reference_yaw = 0.0f;
  uint32_t reference_actor = 0, reference_controller = 0;
  bool has_reference = false;
  bool authority_enabled = false, authority_active = false, authority_lockout = false;
  uint32_t authority_reason = 0;
  uint64_t authority_epoch = 0, sink_epoch = 0, authority_drops = 0, authority_returns = 0;
  bool sink_ready = false;
  uint64_t sink_time_us = 0;
  uint32_t sink_holder = 0;
  bool sink_updating = false;
  bool airborne_enabled = false;
  uint32_t normal_sink_caller = 0;
};
NativeCameraDiagnosticState GetNativeCameraDiagnosticState();

// R2F-2B experiment, sampled once at startup and disabled by default.
bool ExperimentalPitchSyncEnabled();

struct NativePitchTarget {
  float pitch = 0.0f;  // Existing absolute camera target; guest look uses -pitch.
  uint64_t time_us = 0, sample = 0, generation = 0;
  uint32_t actor = 0;
  CameraOwnership ownership = CameraOwnership::kMouse;
  bool valid = false;
};

// Read-only target visit serialized with reset/handoff. The visitor must not
// reenter camera control or acquire a probe/output mutex. Camera -> consumer
// is the existing lock order. This adds no input sample or camera transform.
void WithNativePitchTarget(const std::function<void(const NativePitchTarget&)>& visitor);

}  // namespace ironman::camera_control
