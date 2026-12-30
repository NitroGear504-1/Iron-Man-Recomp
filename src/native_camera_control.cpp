#include "native_camera_control.h"
#include "pc_scene.h"

#include "runtime/gameplay_replay.h"
#include "runtime/stick_freshness.h"
#include "camera_guard.h"
#include "camera_motion.h"
#include "camera_player_identity.h"
#include "generated/default/IronMan_funcs.h"
#include "native_camera_probe.h"

#include <rex/hid/input_system.h>
#include <rex/chrono.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/platform.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>

namespace {

using ironman::camera_control::CameraOwnership;

// The camera transform of a camera entity starts at the offset of its camera
// class. It is a row major matrix: row 0 is the camera right vector, row 1 the
// up vector, row 2 the negative forward vector and row 3 the world position.
// The title camera keeps its transform at entity+20, the gameplay camera at
// entity+8.
constexpr uint32_t kTitleTransformOffset = 20;
constexpr uint32_t kGameplayTransformOffset = 8;
// The vtables of the camera classes of the guest.
constexpr uint32_t kTitleCameraVtable = 0x820B5544;
constexpr uint32_t kGameplayCameraVtable = 0x820B53DC;
// The camera state of the gameplay camera. In this state the guest composes
// the camera in its own solver and the pointer rotation belongs into the
// camera state of the guest, not into the transform of the camera entity.
constexpr uint32_t kGameplayCameraState = 1;
// The camera controller of the guest keeps the camera orientation in a frame
// of its own. The first row of that frame is the movement of the camera, the
// three rows after it are the right, the up and the forward vector of the
// camera. The camera solver reads the frame, turns it with the look input of
// the player and composes the camera position, the camera target and the
// camera constraints of the player from it.
constexpr uint32_t kControllerCameraFrameOffset = 496;
// Default pointer rotation per pixel, in radians.
constexpr float kRadiansPerPixel = 0.004f;
// The camera must not look straight up or down.
constexpr float kPitchLimit = 1.45f;
// The stored rotation that the title removed from the camera transform.
constexpr float kGuestBasisEpsilon = 1e-4f;
// Experimental camera input ownership (R2E-2B).
// Radial magnitude of the physical right stick, normalized to [0, 1] by
// dividing by 32767.0f. Activation takes priority over mouse; release requires
// the stick to go neutral and genuine mouse motion to arrive.
constexpr float kOwnershipActivationRadial = 0.20f;
constexpr float kOwnershipReleaseRadial = 0.12f;
// Maximum age of a right-stick snapshot, in milliseconds. Snapshots older than
// this are treated as stale and do not drive ownership changes.

// Reports whether a right-stick snapshot is fresh enough to trust.
//
// Handles invalid, expired, and future timestamps:
//   - invalid (!valid or timestamp == 0)      -> not fresh
//   - expired (age > max age)                  -> not fresh
//   - future (timestamp > now)                 -> not fresh
bool IsSnapshotFresh(const rex::hid::RightStickSnapshot& snap) {
  if (!snap.valid || snap.timestamp == 0) {
    return false;
  }
  const uint64_t now = rex::Clock::QueryHostUptimeMillis();
  if (snap.timestamp > now) {
    return false;
  }
  const uint64_t age = now - snap.timestamp;
  return ironman::FreshStickAge(age);
}

struct Vec3 {
  float x = 0.0f;
  float y = 0.0f;
  float z = 0.0f;
};

Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(const Vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }

float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

Vec3 Cross(const Vec3& a, const Vec3& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 Normalize(const Vec3& v) {
  const float length = std::sqrt(Dot(v, v));
  if (!(length > 1e-6f)) {
    return {0.0f, 1.0f, 0.0f};
  }
  return v * (1.0f / length);
}

// Rotates a vector about a unit axis, counter clockwise for a right handed
// coordinate system.
Vec3 Rotate(const Vec3& axis, float angle, const Vec3& v) {
  const Vec3 k = Normalize(axis);
  const float cosine = std::cos(angle);
  const float sine = std::sin(angle);
  const Vec3 crossed = Cross(k, v);
  const float projected = Dot(k, v);
  return v * cosine + crossed * sine + k * (projected * (1.0f - cosine));
}

float AngleBetween(const Vec3& a, const Vec3& b) {
  const float denominator = std::sqrt(Dot(a, a) * Dot(b, b));
  if (!(denominator > 1e-9f)) {
    return 0.0f;
  }
  float cosine = Dot(a, b) / denominator;
  cosine = std::clamp(cosine, -1.0f, 1.0f);
  return std::acos(cosine);
}

// Reports whether the camera input ownership experiment is enabled.
bool OwnershipExperimentEnabled() {
  return rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_CHARACTER_SYNC")
      .value_or("") == "1";
}

// Evaluates the camera input ownership based on the physical right-stick
// snapshot and the mouse motion taken this frame.
//
// Reuses the existing TakeMotion sample: dx/dy are the motion values already
// consumed by the caller, not a new input consumer. The snapshot is read-only
// (GetRightStickSnapshot does not poll devices).
//
// Returns the new ownership state.
CameraOwnership EvaluateOwnership(CameraOwnership current,
                                  const rex::hid::RightStickSnapshot& snap,
                                  float dx, float dy) {
  if (!OwnershipExperimentEnabled()) {
    return CameraOwnership::kMouse;
  }
  const float stick_scale = 1.0f / 32767.0f;
  const float rx = static_cast<float>(snap.thumb_rx) * stick_scale;
  const float ry = static_cast<float>(snap.thumb_ry) * stick_scale;
  const float radial = std::sqrt(rx * rx + ry * ry);
  // valid + available + fresh means a current physical controller answered this sample.
  const bool stick_active =
      snap.valid && snap.available && IsSnapshotFresh(snap) && radial > kOwnershipActivationRadial;
  const bool stick_neutral =
      !(snap.valid && snap.available && IsSnapshotFresh(snap)) || radial < kOwnershipReleaseRadial;
  const bool mouse_motion = dx != 0.0f || dy != 0.0f;
  switch (current) {
    case CameraOwnership::kMouse:
      // Physical right-stick activity takes priority during simultaneous input.
      if (stick_active) {
        return CameraOwnership::kController;
      }
      break;
    case CameraOwnership::kController:
      // Return to Mouse only after the stick is neutral and mouse motion arrives.
      if (stick_neutral && mouse_motion) {
        return CameraOwnership::kMouse;
      }
      break;
  }
  return current;
}

struct Basis {
  Vec3 right;
  Vec3 up;
  Vec3 forward;
};

// Returns the largest difference of the two bases.
float BasisDifference(const Basis& a, const Basis& b) {
  float difference = 0.0f;
  const Vec3* left[3] = {&a.right, &a.up, &a.forward};
  const Vec3* right[3] = {&b.right, &b.up, &b.forward};
  for (size_t index = 0; index < 3; ++index) {
    const Vec3& x = *left[index];
    const Vec3& y = *right[index];
    difference = std::max(difference, std::abs(x.x - y.x));
    difference = std::max(difference, std::abs(x.y - y.y));
    difference = std::max(difference, std::abs(x.z - y.z));
  }
  return difference;
}

struct State {
  std::mutex mutex;
  rex::hid::IInputSystem* input = nullptr;
  float sensitivity = 1.0f;
  bool invert_y = false;
  float radians_per_pixel = kRadiansPerPixel;
  float offset_yaw = 0.0f;
  float offset_pitch = 0.0f;
  float last_yaw = 0.0f;
  float last_pitch = 0.0f;
  float last_motion_x = 0.0f;
  float last_motion_y = 0.0f;
  float total_motion_x = 0.0f;
  float total_motion_y = 0.0f;
  float look_yaw = 0.0f;
  float look_pitch = 0.0f;
  // Experimental absolute gameplay camera pitch (R2E-3B.3).
  // Absolute target pitch initialized from the first valid guest frame after
  // enable, reset or ownership handoff; mouse pitch accumulates into it.
  float absolute_pitch_target = 0.0f;
  bool has_absolute_pitch_target = false;
  uint64_t pitch_target_time_us = 0;
  Basis guest;
  bool has_guest = false;
  Basis written;
  bool has_written = false;
  uint64_t applied = 0;
  uint64_t guest_overwrites = 0;
  float intent_yaw = 0.0f;
  uint64_t intent_sample = 0;
  uint64_t intent_generation = 0;
  // Experimental camera yaw compensation (R2C-2A.3).
  // Reference heading for the heading-lock prototype, only used when
  // IRONMAN_NATIVE_CHARACTER_SYNC=1 and the player identity is ready.
  float compensation_reference_yaw = 0.0f;
  bool compensation_has_reference = false;
  uint32_t compensation_controller = 0;
  uint32_t compensation_actor = 0;

  struct ContextReturn {
    bool armed = false, pending = false;
    uint32_t actor = 0, manager = 0, entity = 0, controller = 0;
    uint64_t generation = 0, revision = 0, time_us = 0;
  } context_return;

  struct Authority {
    bool bound = false, active = false, lockout = false, sink_ready = false, updating = false;
    bool identity_lockout = false;
    struct Replacement {
      uint32_t actor = 0, manager = 0, entity = 0, controller = 0, target = 0, secondary = 0;
      uint64_t revision = 0, sink_epoch = 0, camera_epoch = 0, time = 0, generation = 0;
    } replacement;
    uint32_t actor = 0, manager = 0, entity = 0, controller = 0, target = 0, secondary = 0;
    uint32_t sink_actor = 0, sink_manager = 0, sink_entity = 0, sink_holder = 0;
    uint32_t reason = 0;
    uint64_t revision = 0, sink_revision = 0, epoch = 0, sink_epoch = 0;
    uint64_t sink_time = 0, consumed_epoch = 0, camera_epoch = 0, camera_time = 0, drops = 0, returns = 0;
    uint32_t sink_state = UINT32_MAX, main = 0, sink_caller = 0;
    bool flight_active = false, flight_pending = false;
    float flight_dx = 0, flight_dy = 0;
    uint64_t flight_generation = 0, flight_epoch = 0, flight_time = 0;
  } authority;

  // Experimental camera input ownership (R2E-2B).
  // Defaults to Mouse; switches to Controller on physical right-stick activity
  // and returns to Mouse once the stick is neutral and mouse motion arrives.
  CameraOwnership ownership = CameraOwnership::kMouse;
  CameraOwnership ownership_previous = CameraOwnership::kMouse;
};

State g_state;

void ObserveReferenceLifecycle(const State& state, const char* event, const char* phase) {
  if (!ironman::camera_probe::ReferenceLifecycleEnabled()) return;
  const ironman::camera_control::NativeCameraDiagnosticState camera{
      {state.intent_yaw, state.intent_sample, state.intent_generation, state.ownership},
      state.look_yaw, state.compensation_reference_yaw, state.compensation_actor,
      state.compensation_controller, state.compensation_has_reference,
      ironman::camera_control::CameraAuthorityEnabled(), state.authority.active,
      state.authority.lockout, state.authority.reason, state.authority.camera_epoch,
      state.authority.sink_epoch, state.authority.drops, state.authority.returns,
      state.authority.sink_ready, state.authority.sink_time, state.authority.sink_holder,
      state.authority.updating, ironman::camera_control::AirborneSyncEnabled(),
      state.authority.sink_caller};
  ironman::camera_probe::RecordCameraLifecycle(event, phase, camera);
}

std::atomic<bool> g_enabled{false};
bool g_trace = false;
uint32_t g_camera_entity = 0;
uint32_t g_camera_entity_other = 0;
bool g_update_active = false;
bool g_applied = false;

uint32_t LoadGuestU32(const uint8_t* base, uint32_t address) {
  uint32_t bits;
  std::memcpy(&bits, base + address, sizeof(bits));
  return __builtin_bswap32(bits);
}

float LoadGuestFloat(const uint8_t* base, uint32_t address) {
  uint32_t bits;
  std::memcpy(&bits, base + address, sizeof(bits));
  return std::bit_cast<float>(std::byteswap(bits));
}

void StoreGuestFloat(const uint8_t* base, uint32_t address, float value) {
  uint32_t bits = __builtin_bswap32(std::bit_cast<uint32_t>(value));
  std::memcpy(const_cast<uint8_t*>(base + address), &bits, sizeof(bits));
}

// Resolves the camera entity exactly like the title does in the camera update.
uint32_t ResolveCameraEntityInternal(const uint8_t* base, uint32_t main_object) {
  if (main_object == 0) {
    return 0;
  }
  const uint32_t handle = LoadGuestU32(base, main_object + 16);
  if (handle == 0) {
    return 0;
  }
  const bool alternative = LoadGuestU32(base, main_object + 20) != 0;
  const uint32_t parent = LoadGuestU32(base, handle + (alternative ? 112 : 116));
  if (parent == 0) {
    return 0;
  }
  return parent + (alternative ? 104 : 108);
}

// Resolves the camera entity beside the active one. The camera update falls
// back to it when the active camera does not update itself.
uint32_t ResolveOtherCameraEntityInternal(const uint8_t* base, uint32_t main_object) {
  if (main_object == 0) {
    return 0;
  }
  const uint32_t handle = LoadGuestU32(base, main_object + 16);
  if (handle == 0) {
    return 0;
  }
  const bool alternative = LoadGuestU32(base, main_object + 20) != 0;
  const uint32_t parent = LoadGuestU32(base, handle + (alternative ? 116 : 112));
  if (parent == 0) {
    return 0;
  }
  return parent + (alternative ? 108 : 104);
}

// Returns the offset of the camera transform of the entity. Every camera
// class keeps its transform at its own offset.
uint32_t TransformOffsetForEntity(const uint8_t* base, uint32_t entity) {
  if (LoadGuestU32(base, entity) == kGameplayCameraVtable) {
    return kGameplayTransformOffset;
  }
  return kTitleTransformOffset;
}

bool ReadBasis(const uint8_t* base, uint32_t entity, uint32_t transform_offset, Basis& basis) {
  const uint32_t right_offset = transform_offset;
  const uint32_t up_offset = transform_offset + 16;
  const uint32_t forward_offset = transform_offset + 32;
  basis.right = {LoadGuestFloat(base, entity + right_offset),
                 LoadGuestFloat(base, entity + right_offset + 4),
                 LoadGuestFloat(base, entity + right_offset + 8)};
  basis.up = {LoadGuestFloat(base, entity + up_offset),
              LoadGuestFloat(base, entity + up_offset + 4),
              LoadGuestFloat(base, entity + up_offset + 8)};
  const Vec3 row = {LoadGuestFloat(base, entity + forward_offset),
                    LoadGuestFloat(base, entity + forward_offset + 4),
                    LoadGuestFloat(base, entity + forward_offset + 8)};
  basis.forward = row * -1.0f;
  if (!std::isfinite(basis.right.x) || !std::isfinite(basis.up.y) || !std::isfinite(basis.forward.z)) {
    return false;
  }
  return Dot(basis.right, basis.right) > 0.5f && Dot(basis.up, basis.up) > 0.5f;
}

void WriteBasis(const uint8_t* base, uint32_t entity, uint32_t transform_offset, const Basis& basis) {
  const uint32_t right_offset = transform_offset;
  const uint32_t up_offset = transform_offset + 16;
  const uint32_t forward_offset = transform_offset + 32;
  StoreGuestFloat(base, entity + right_offset, basis.right.x);
  StoreGuestFloat(base, entity + right_offset + 4, basis.right.y);
  StoreGuestFloat(base, entity + right_offset + 8, basis.right.z);
  StoreGuestFloat(base, entity + up_offset, basis.up.x);
  StoreGuestFloat(base, entity + up_offset + 4, basis.up.y);
  StoreGuestFloat(base, entity + up_offset + 8, basis.up.z);
  StoreGuestFloat(base, entity + forward_offset, -basis.forward.x);
  StoreGuestFloat(base, entity + forward_offset + 4, -basis.forward.y);
  StoreGuestFloat(base, entity + forward_offset + 8, -basis.forward.z);
}

// Rotates a camera basis by a yaw and a pitch. A positive yaw turns the
// camera to the right, a positive pitch lifts it.
Basis RotateBasis(const Basis& basis, float yaw, float pitch) {
  Basis result = basis;
  // The yaw turns the camera about its own up axis.
  result.right = Rotate(basis.up, -yaw, basis.right);
  result.forward = Rotate(basis.up, -yaw, basis.forward);
  // The pitch turns the camera about the right axis of the yawed camera.
  result.up = Normalize(Rotate(result.right, pitch, basis.up));
  result.forward = Normalize(Rotate(result.right, pitch, result.forward));
  result.right = Normalize(Cross(result.forward, result.up));
  return result;
}

// Reads the camera orientation of a frame of the camera controller.
bool ReadControllerFrame(const uint8_t* base, uint32_t controller, uint32_t frame_offset, Vec3& right,
                         Vec3& up, Vec3& forward) {
  right = {LoadGuestFloat(base, controller + frame_offset + 16),
           LoadGuestFloat(base, controller + frame_offset + 20),
           LoadGuestFloat(base, controller + frame_offset + 24)};
  up = {LoadGuestFloat(base, controller + frame_offset + 32), LoadGuestFloat(base, controller + frame_offset + 36),
        LoadGuestFloat(base, controller + frame_offset + 40)};
  forward = {LoadGuestFloat(base, controller + frame_offset + 48),
             LoadGuestFloat(base, controller + frame_offset + 52),
             LoadGuestFloat(base, controller + frame_offset + 56)};
  if (!std::isfinite(right.x) || !std::isfinite(up.y) || !std::isfinite(forward.z)) {
    return false;
  }
  return Dot(right, right) > 0.5f && Dot(up, up) > 0.5f && Dot(forward, forward) > 0.5f;
}

// Extra validation belongs only to the contextual experiment, not camera math.
bool ContextBasisValid(const Vec3& right, const Vec3& up, const Vec3& forward) {
  for (const Vec3& v : {right, up, forward}) {
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) ||
        std::abs(Dot(v, v) - 1.0f) > 0.05f) return false;
  }
  return std::abs(Dot(right, up)) <= 0.05f &&
      std::abs(Dot(right, forward)) <= 0.05f &&
      std::abs(Dot(up, forward)) <= 0.05f &&
      std::abs(std::abs(Dot(Cross(right, up), forward)) - 1.0f) <= 0.05f;
}

// Turns the camera orientation of a frame of the camera controller. The
// rotation is the rotation of the title: the yaw turns the camera about its
// own up axis, the pitch about its right axis.
void WriteControllerFrame(const uint8_t* base, uint32_t controller, uint32_t frame_offset, const Vec3& right,
                          const Vec3& up, const Vec3& forward) {
  StoreGuestFloat(base, controller + frame_offset + 16, right.x);
  StoreGuestFloat(base, controller + frame_offset + 20, right.y);
  StoreGuestFloat(base, controller + frame_offset + 24, right.z);
  StoreGuestFloat(base, controller + frame_offset + 32, up.x);
  StoreGuestFloat(base, controller + frame_offset + 36, up.y);
  StoreGuestFloat(base, controller + frame_offset + 40, up.z);
  StoreGuestFloat(base, controller + frame_offset + 48, forward.x);
  StoreGuestFloat(base, controller + frame_offset + 52, forward.y);
  StoreGuestFloat(base, controller + frame_offset + 56, forward.z);
}

bool UpdateOwnership(State& state, float dx, float dy) {
  state.ownership = EvaluateOwnership(state.ownership,
      OwnershipExperimentEnabled() ? ironman::replay::Stick(state.input)
                                   : rex::hid::RightStickSnapshot{}, dx, dy);
  const bool changed = state.ownership != state.ownership_previous;
  if (changed) {
    state.authority.flight_active = false;
    state.authority.flight_pending = false;
    state.context_return = {};
    ObserveReferenceLifecycle(state, "ownership_change", "before_clear");
    state.look_yaw = 0.0f;
    state.look_pitch = 0.0f;
    state.compensation_reference_yaw = 0.0f;
    state.compensation_has_reference = false;
    state.compensation_controller = 0;
    state.compensation_actor = 0;
    if (!ironman::camera_control::CameraAuthorityEnabled() || state.intent_generation != UINT64_MAX)
      ++state.intent_generation;
    else state.authority.lockout = true;
    ironman::camera_probe::CharacterSyncConsumerInvalidate(state.intent_generation);
    state.ownership_previous = state.ownership;
    state.has_absolute_pitch_target = false;
    ObserveReferenceLifecycle(state, "ownership_change", "after_clear");
  }
  return changed;
}

// Reason codes are diagnostic policy outcomes, not guest camera mode numbers.
enum AuthorityReason : uint32_t { kGround = 0, kNoUpdate = 1, kNoIdentity = 2,
  kUnknownClass = 3, kNotSelected = 4, kGuestMode = 5, kInhibited = 6,
  kNoGroundSink = 7, kTargetMismatch = 8, kIdentityChanged = 9,
  kControllerOwned = 10, kNoSolver = 11, kWrongDispatch = 12,
  kDuplicate = 13, kInvalidBasis = 14, kInactiveGap = 15, kGenerationLimit = 16 };

void SuspendAuthority(State& state, uint32_t reason) {
  auto& a = state.authority;
  a.reason = reason;
  if (!a.active) return;
  a.active = false;
  state.has_absolute_pitch_target = false;
  state.pitch_target_time_us = 0;
  // Reserve the NEXT generation as the consumer floor, without changing the
  // current generation of a valid contextual-release ticket. Old snapshots are
  // rejected until the qualified return/handoff/reset publishes that generation.
  if (state.intent_generation != UINT64_MAX)
    ironman::camera_probe::CharacterSyncConsumerInvalidate(state.intent_generation + 1);
  else { a.lockout = true; a.reason = kGenerationLimit; }
  ObserveReferenceLifecycle(state, "authority_suspend", "after");
}

// The grabbed launcher (actor state 10) calls the ordinary camera
// helper from its own site.
bool GrabCameraEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_GRAB_CAMERA").value_or("1") != "0";
  return enabled;
}

bool NormalAuthorityState(uint32_t state) {
  return state == 0 || (state == 1 && ironman::camera_control::HoverSyncEnabled()) ||
      (state == 10 && GrabCameraEnabled()) ||
      (state == 4 && ironman::camera_control::ChestBeamSyncEnabled()) ||
      (state == 3 && ironman::camera_control::BoostSyncEnabled());
}

bool AdmittedAuthorityState(uint32_t state) {
  return NormalAuthorityState(state) ||
      (state == 2 && ironman::camera_control::FlightLookEnabled());
}

// The ordinary BD9A8 airborne branch uses this exact guest support predicate.
// Check its implementation as well as its data; no extra virtual call, physics
// query or inferred state-number permission is introduced.
bool AirborneSupportValid(const uint8_t* base, uint32_t actor) {
  if (LoadGuestU32(base, actor + 16) != 0 || LoadGuestU32(base, actor + 20) != 2 ||
      LoadGuestU32(base, actor + 460) != UINT32_MAX) return false;
  const uint32_t manager = LoadGuestU32(base, actor + 4);
  if (!manager || LoadGuestU32(base, manager + 12) != 1 ||
      LoadGuestU32(base, manager + 104) != actor) return false;
  const uint32_t entity = LoadGuestU32(base, manager + 28);
  if (!entity) return false;
  const uint32_t vtable = LoadGuestU32(base, entity);
  return vtable && LoadGuestU32(base, vtable + 232) == 0x82218CB8 &&
      base[entity + 460] == 0 && LoadGuestU32(base, entity + 500) >= 12;
}

bool NormalSinkValid(const uint8_t* base, uint32_t actor, uint32_t caller, uint32_t mode,
                     double dt, double scale, uint32_t flags, bool source_qualified) {
  if (caller == 0x822BE828)
    return ironman::camera_control::BoostSyncEnabled() && source_qualified &&
        ironman::camera_control::BoostSourceValid(base, actor) &&
        mode == 2 && flags == 0 && scale == 1.0 && std::isfinite(dt) && dt > 0 && dt <= 0.05;
  if (caller == 0x822C1048)
    return GrabCameraEnabled() && LoadGuestU32(base, actor + 16) == 10 &&
        std::isfinite(dt) && dt > 0 && dt <= 0.05;
  if (caller == 0x822BEB50 && ironman::camera_control::ChestBeamSyncEnabled() &&
      LoadGuestU32(base, actor + 16) == 4)
    return source_qualified && ironman::camera_probe::ChestBeamChargeSource(base, actor) &&
        mode == 2 && flags == 0 && scale == 1.0 && std::isfinite(dt) && dt > 0 && dt <= 0.05;
  if (ironman::camera_control::LandingSyncEnabled() &&
      (caller == 0x822BEB50 || caller == 0x822C1864))
    return source_qualified && ironman::camera_control::LandingSourceValid(base, actor, caller) &&
        mode == 1 && flags == 0 && scale == 1.0 && std::isfinite(dt) && dt > 0 && dt <= 0.05;
  const bool hover = caller == 0x822BE404 && ironman::camera_control::HoverSyncEnabled();
  const bool airborne = caller == 0x822BCE48 && ironman::camera_control::AirborneSyncEnabled() &&
      source_qualified && mode == 2 && AirborneSupportValid(base, actor);
  if ((caller != 0x822BDE3C && !hover && !airborne) || mode < 1 || mode > 4 ||
      !std::isfinite(dt) || dt <= 0 || dt > 0.05 ||
      LoadGuestU32(base, actor + 16) != (hover ? 1u : 0u) ||
      LoadGuestU32(base, actor + 460) != UINT32_MAX) return false;
  // The extra stage verifies exact live normal-helper arguments. Its disabled
  // path retains the previously validated ground/hover predicate unchanged.
  return !ironman::camera_control::AirborneSyncEnabled() ||
      (scale == 1.0 && flags == 0 && LoadGuestU32(base, actor + 20) == mode);
}

bool NormalReferenceValid(const uint8_t* base, uint32_t actor, uint32_t caller) {
  if (caller == 0x822BE828)
    return ironman::camera_control::BoostSyncEnabled() && ironman::camera_control::BoostSourceValid(base, actor);
  if (caller == 0x822C1048)
    return GrabCameraEnabled() && LoadGuestU32(base, actor + 16) == 10;
  if (ironman::camera_control::ChestBeamSyncEnabled() && LoadGuestU32(base, actor + 16) == 4)
    return caller == 0x822BEB50 && ironman::camera_probe::ChestBeamChargeSource(base, actor);
  if (caller == 0x822BEB50 || caller == 0x822C1864)
    return ironman::camera_control::LandingSyncEnabled() &&
        ironman::camera_control::LandingSourceValid(base, actor, caller);
  return LoadGuestU32(base, actor + 460) == UINT32_MAX &&
      (caller != 0x822BCE48 || (ironman::camera_control::AirborneSyncEnabled() && AirborneSupportValid(base, actor)));
}

uint32_t IdentityCameraReason(const uint8_t* base, State& state, uint32_t entity,
                              uint32_t controller, bool replacement_check = false,
                              ironman::camera_control::CameraPlayerIdentity* identity_out = nullptr) {
  auto& a = state.authority;
  if (a.lockout && !replacement_check) return kIdentityChanged;
  const auto lock_identity = [&] {
    if (a.bound && !a.lockout) {
      a.lockout = a.identity_lockout = true;
      ObserveReferenceLifecycle(state, "replacement_identity_lockout", "after");
    }
  };
  if (!OwnershipExperimentEnabled() || !ironman::camera_probe::PlayerIdentityReady()) {
    lock_identity();
    return kNoIdentity;
  }
  const uint32_t actor = ironman::camera_probe::PlayerActor();
  if (!actor || actor != ironman::camera_probe::ActorPointer()) {
    lock_identity();
    return kNoIdentity;
  }
  const auto identity = ironman::camera_control::ReadCameraPlayerIdentity(base, actor);
  if (!identity) {
    lock_identity();
    return kNoIdentity;
  }
  const uint64_t revision = ironman::camera_probe::PlayerIdentityRevision();
  if (!replacement_check && a.bound && (a.actor != actor || a.manager != identity->manager || a.entity != identity->entity ||
      a.revision != revision || (controller && a.controller != controller))) {
    lock_identity();
    return kIdentityChanged;
  }
  if (!entity || LoadGuestU32(base, entity) != kTitleCameraVtable || entity < 108 ||
      controller != entity - 108) return kUnknownClass;
  if (LoadGuestU32(base, controller + 112) != 1 ||
      LoadGuestU32(base, controller + 856) != 0 || LoadGuestU32(base, controller + 860) != 0)
    return kGuestMode;
  if (base[controller + 116] || base[controller + 945]) return kInhibited;
  // The type-1 target is the same player object used by the guest's normal
  // character configuration accessor (manager+16). Never guess from type alone.
  const uint32_t target = LoadGuestU32(base, controller + 644);
  const uint32_t secondary = LoadGuestU32(base, controller + 648);
  if (!target || target != identity->holder || !secondary ||
      (!replacement_check && a.bound && (target != a.target || secondary != a.secondary))) return kTargetMismatch;
  if (identity_out) *identity_out = *identity;
  return kGround;
}

uint32_t GroundAuthorityReason(const uint8_t* base, State& state, uint32_t entity,
                               uint32_t controller, bool replacement_check = false) {
  ironman::camera_control::CameraPlayerIdentity identity{};
  const auto reason = IdentityCameraReason(base, state, entity, controller, replacement_check, &identity);
  if (reason != kGround) return reason;
  const auto& a = state.authority;
  const uint32_t actor = ironman::camera_probe::PlayerActor();
  const uint64_t now = ironman::camera_probe::NowMicroseconds();
  if (a.updating || !a.sink_ready || a.sink_epoch != a.epoch || a.sink_actor != actor ||
      a.sink_manager != identity.manager || a.sink_entity != identity.entity ||
      a.sink_holder != LoadGuestU32(base, controller + 644) ||
      a.sink_revision != ironman::camera_probe::PlayerIdentityRevision() ||
      now < a.sink_time || now - a.sink_time > 100000 ||
      !AdmittedAuthorityState(a.sink_state) || LoadGuestU32(base, actor + 16) != a.sink_state ||
      !NormalReferenceValid(base, actor, a.sink_caller))
    return kNoGroundSink;
  return kGround;
}

// Called only at the selected ordinary solver under the camera lock. An old
// binding survives the mixed window; a newer publication AND changed player
// tuple are required. A camera pointer change or revision alone is insufficient.
bool ReplacementRebindEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_REPLACEMENT_REBIND").value_or("") == "1";
  return enabled;
}

void ObserveReplacement(const uint8_t* base, State& state, uint32_t entity, uint32_t controller) {
  auto& a = state.authority;
  if (!ReplacementRebindEnabled() || !a.bound || !a.lockout || !a.identity_lockout ||
      state.intent_generation >= UINT64_MAX - 1) return;
  const auto old = std::exchange(a.replacement, {});
  if (state.ownership != CameraOwnership::kMouse ||
      GroundAuthorityReason(base, state, entity, controller, true) != kGround ||
      a.sink_revision <= a.revision || !a.sink_entity ||
      (a.sink_actor == a.actor && a.sink_manager == a.manager && a.sink_entity == a.entity)) return;
  Vec3 right, up, forward;
  Basis actor_basis;
  if (!ReadControllerFrame(base, controller, kControllerCameraFrameOffset, right, up, forward) ||
      !ContextBasisValid(right, up, forward) || !ReadBasis(base, a.sink_actor, 160, actor_basis) ||
      !ContextBasisValid(actor_basis.right, actor_basis.up, actor_basis.forward) ||
      actor_basis.forward.x*actor_basis.forward.x + actor_basis.forward.z*actor_basis.forward.z < 0.0001f)
    return;
  const auto now = ironman::camera_probe::NowMicroseconds();
  const State::Authority::Replacement next{a.sink_actor, a.sink_manager, a.sink_entity, controller,
      a.sink_holder, LoadGuestU32(base, controller + 648), a.sink_revision, a.sink_epoch,
      a.camera_epoch, now, state.intent_generation};
  if (next.actor != old.actor || next.manager != old.manager || next.entity != old.entity ||
      next.controller != old.controller || next.target != old.target || next.secondary != old.secondary ||
      next.revision != old.revision || next.generation != old.generation ||
      next.sink_epoch <= old.sink_epoch || next.camera_epoch != old.camera_epoch + 1 ||
      now < old.time || now - old.time > 100000) {
    a.replacement = next;
    ObserveReferenceLifecycle(state, "replacement_candidate", "after");
    return;
  }
  if (GroundAuthorityReason(base, state, entity, controller, true) != kGround ||
      LoadGuestU32(base, controller + 648) != next.secondary) return;

  // This solver remains guest-owned. Require another fresh actor update
  // before the existing first-return transaction seeds the new reference.
  state.look_yaw = state.look_pitch = state.intent_yaw = 0;
  state.offset_yaw = state.offset_pitch = state.last_yaw = state.last_pitch = 0;
  state.intent_sample = 0;
  ++state.intent_generation;
  state.absolute_pitch_target = 0;
  state.has_absolute_pitch_target = false;
  state.pitch_target_time_us = 0;
  state.compensation_has_reference = false;
  state.compensation_reference_yaw = 0;
  state.compensation_actor = state.compensation_controller = 0;
  state.has_guest = state.has_written = false;
  state.context_return = {};
  a.flight_active = a.flight_pending = false;
  a.flight_dx = a.flight_dy = 0;
  a.flight_generation = a.flight_epoch = a.flight_time = 0;
  a.active = a.sink_ready = false;
  a.consumed_epoch = a.sink_epoch;
  a.actor = next.actor; a.manager = next.manager; a.entity = next.entity;
  a.controller = next.controller; a.target = next.target; a.secondary = next.secondary;
  a.revision = next.revision;
  ironman::camera_probe::CharacterSyncConsumerInvalidate(state.intent_generation);
  a.lockout = a.identity_lockout = false;
  a.reason = kNoGroundSink;
  ObserveReferenceLifecycle(state, "replacement_binding_ready", "after");
}

void BlockAuthority(const uint8_t* base, State& state, uint32_t reason) {
  auto& a = state.authority;
  // Camera work can occur while an ordinary ground update is still running.
  // Drop that sample/write, but retain its reference during this short verified
  // ground scheduling gap. Do not create a rebase on every extra render update.
  if (reason == kNoGroundSink && (a.active || a.flight_active) && a.sink_actor &&
      AdmittedAuthorityState(LoadGuestU32(base, a.sink_actor + 16)) &&
      LoadGuestU32(base, a.sink_actor + 16) == a.sink_state &&
      NormalReferenceValid(base, a.sink_actor, a.sink_caller)) {
    const uint64_t now = ironman::camera_probe::NowMicroseconds();
    if (now >= a.sink_time && now - a.sink_time <= 100000) { a.reason = reason; return; }
  }
  a.flight_active = false;
  a.flight_pending = false;
  SuspendAuthority(state, reason);
}

class AuthorityCameraUpdate;
thread_local AuthorityCameraUpdate* authority_update = nullptr;
class AuthorityCameraUpdate {
 public:
  AuthorityCameraUpdate(const uint8_t* memory, uint32_t main) : base(memory), previous(authority_update) {
    authority_update = this;
    if (previous || !ironman::camera_control::Enabled()) return;
    std::lock_guard lock(g_state.mutex);
    auto& state = g_state;
    if (!state.input) return;
    sampled = true;
    entity = ResolveCameraEntityInternal(base, main);
    const auto motion = ironman::replay::Motion(state.input, 1);
    dx = motion.dx; dy = motion.dy;
    changed = UpdateOwnership(state, dx, dy);
    state.last_motion_x = dx; state.last_motion_y = dy;
    state.total_motion_x += dx; state.total_motion_y += dy;
    state.last_yaw = 0; state.last_pitch = 0;
    auto& a = state.authority;
    a.main = main;
    ++a.camera_epoch;
    epoch = a.camera_epoch; generation = state.intent_generation; sink_epoch = a.epoch;
    const uint64_t now = ironman::camera_probe::NowMicroseconds();
    const bool gap = a.camera_time && (now < a.camera_time || now - a.camera_time > 250000);
    a.camera_time = now;
    const uint32_t controller = entity >= 108 && LoadGuestU32(base, entity) == kTitleCameraVtable
        ? entity - 108 : 0;
    const auto reason = GroundAuthorityReason(base, state, entity, controller);
    if (reason != kGround || gap || state.ownership == CameraOwnership::kController)
      BlockAuthority(base, state, reason != kGround ? reason : gap ? kInactiveGap : kControllerOwned);
  }
  ~AuthorityCameraUpdate() {
    if (sampled) {
      std::lock_guard lock(g_state.mutex);
      if (generation == g_state.intent_generation && epoch == g_state.authority.camera_epoch) {
        if (!admitted) BlockAuthority(base, g_state, g_state.authority.reason == kGround
            ? kNoSolver : g_state.authority.reason);
        if (!accepted_motion && (dx != 0 || dy != 0)) ++g_state.authority.drops;
      }
    }
    authority_update = previous;
  }
  const uint8_t* base;
  AuthorityCameraUpdate* previous;
  uint32_t entity = 0;
  uint64_t epoch = 0, generation = 0, sink_epoch = 0;
  float dx = 0, dy = 0;
  bool sampled = false, changed = false, handled = false, admitted = false, accepted_motion = false;
};

}  // namespace

namespace ironman::camera_control {

bool CameraAuthorityEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_CAMERA_AUTHORITY").value_or("") == "1";
  return enabled;
}

bool HoverSyncEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_HOVER_SYNC").value_or("") == "1";
  return enabled && CameraAuthorityEnabled();
}

bool FlightLookEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_FLIGHT_LOOK").value_or("") == "1";
  return enabled && CameraAuthorityEnabled();
}

bool AirborneSyncEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_AIRBORNE_SYNC").value_or("") == "1";
  return enabled && CameraAuthorityEnabled();
}

bool BoostSyncEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_BOOST_SYNC").value_or("") == "1";
  return enabled && CameraAuthorityEnabled();
}

bool BoostSourceValid(const uint8_t* base, uint32_t actor) {
  if (!actor || !camera_probe::PlayerIdentityReady() || actor != camera_probe::PlayerActor() ||
      actor != camera_probe::ActorPointer() || LoadGuestU32(base, actor + 16) != 3 ||
      LoadGuestU32(base, actor + 20) != 2 || LoadGuestU32(base, actor + 460) != UINT32_MAX) return false;
  const uint32_t manager = LoadGuestU32(base, actor + 4);
  return manager && LoadGuestU32(base, manager + 12) == 1 &&
      LoadGuestU32(base, manager + 104) == actor && LoadGuestU32(base, manager + 28);
}

bool ChestBeamSyncEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_CHEST_BEAM_SYNC").value_or("") == "1";
  return enabled && CameraAuthorityEnabled();
}

bool LandingSyncEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_LANDING_SYNC").value_or("") == "1";
  return enabled && CameraAuthorityEnabled();
}

bool LandingSourceValid(const uint8_t* base, uint32_t actor, uint32_t caller) {
  if (!actor || (caller != 0x822BEB50 && caller != 0x822C1864) ||
      LoadGuestU32(base, actor + 16) != 0 || LoadGuestU32(base, actor + 20) != 1 ||
      LoadGuestU32(base, actor + 460) != 0) return false;
  const uint32_t manager = LoadGuestU32(base, actor + 4);
  if (!manager || LoadGuestU32(base, manager + 12) != 1 ||
      LoadGuestU32(base, manager + 104) != actor) return false;
  const uint32_t entity = LoadGuestU32(base, manager + 28);
  const uint32_t vt = entity ? LoadGuestU32(base, entity) : 0;
  if (!vt || LoadGuestU32(base, vt + 232) != 0x82218CB8) return false;
  const bool support = base[entity + 460] != 0 || LoadGuestU32(base, entity + 500) < 12;
  return caller == 0x822C1864 ? support : !support;
}

uint64_t BeginAuthorityActorUpdate(const uint8_t* base, uint32_t actor) {
  if (!CameraAuthorityEnabled() || !Enabled() || !actor ||
      actor != camera_probe::PlayerActor()) return 0;
  std::lock_guard lock(g_state.mutex);
  auto& a = g_state.authority;
  if (ReplacementRebindEnabled() && a.bound) {
    // Check the published player before the new actor can consume old
    // intent. The camera update independently checks the selected controller.
    const auto identity = IdentityCameraReason(base, g_state, 0, 0);
    if (identity == kNoIdentity || identity == kIdentityChanged) {
      a.flight_active = a.flight_pending = false;
      SuspendAuthority(g_state, identity);
    }
  }
  // Stop old pending synchronization before an override/flight/context update,
  // including direct override writes that did not change the actor state.
  const uint32_t actor_state = LoadGuestU32(base, actor + 16);
  const uint32_t actor_mode = LoadGuestU32(base, actor + 20);
  if (!NormalAuthorityState(actor_state) || (a.active && actor_state != a.sink_state) ||
      (actor_state == 1 && (actor_mode < 1 || actor_mode > 4)) ||
      !NormalReferenceValid(base, actor, a.sink_caller))
    SuspendAuthority(g_state, kNoGroundSink);
  if (actor_state != 2 || LoadGuestU32(base, actor + 460) != UINT32_MAX) {
    a.flight_active = false;
    a.flight_pending = false;
  }
  a.sink_ready = false;
  a.updating = true;
  a.sink_actor = actor;
  return ++a.epoch;
}

void PrepareAuthorityNormalSink(const uint8_t* base, uint32_t actor, uint32_t caller,
    uint32_t mode, double dt, double scale, uint32_t flags, bool source_qualified) {
  if ((!AirborneSyncEnabled() && !LandingSyncEnabled() && !ChestBeamSyncEnabled() && !BoostSyncEnabled()) || !Enabled() || !actor || actor != camera_probe::PlayerActor()) return;
  std::lock_guard lock(g_state.mutex);
  auto& a = g_state.authority;
  if (!a.updating || a.sink_actor != actor) return;
  const bool valid = camera_probe::PlayerIdentityReady() &&
      NormalSinkValid(base, actor, caller, mode, dt, scale, flags, source_qualified);
  if (!valid || (a.active && a.sink_caller != caller)) {
    a.sink_ready = false;
    SuspendAuthority(g_state, kNoGroundSink);
  } else if (a.active) {
    // A script/quick camera can change without an actor-state transition.
    // Reject its old pending normal intent before executing the guest helper.
    const auto reason = IdentityCameraReason(base, g_state, a.controller + 108, a.controller);
    if (!a.main || ResolveCameraEntityInternal(base, a.main) != a.controller + 108 || reason != kGround) {
      a.sink_ready = false;
      SuspendAuthority(g_state, reason != kGround ? reason : kNotSelected);
    }
  }
}

void ObserveAuthorityGroundSink(const uint8_t* base, uint32_t actor, uint32_t caller,
    uint32_t mode, double dt, double scale, uint32_t flags, bool source_qualified) {
  if (!CameraAuthorityEnabled() || !Enabled() ||
      !camera_probe::PlayerIdentityReady() || actor != camera_probe::PlayerActor()) return;
  std::lock_guard lock(g_state.mutex);
  auto& a = g_state.authority;
  if (!a.updating || a.sink_actor != actor ||
      !NormalSinkValid(base, actor, caller, mode, dt, scale, flags, source_qualified)) return;
  const uint32_t manager = LoadGuestU32(base, actor + 4);
  if (!manager || LoadGuestU32(base, manager + 12) != 1 ||
      LoadGuestU32(base, manager + 104) != actor) return;
  a.sink_manager = manager;
  a.sink_entity = LoadGuestU32(base, manager + 28);
  a.sink_holder = LoadGuestU32(base, manager + 16);
  a.sink_revision = camera_probe::PlayerIdentityRevision();
  a.sink_epoch = a.epoch;
  a.sink_time = camera_probe::NowMicroseconds();
  a.sink_ready = true;
  a.sink_state = caller == 0x822C1048 ? 10 : caller == 0x822BE828 ? 3 : caller == 0x822BE404 ? 1 :
      (caller == 0x822BEB50 && LoadGuestU32(base, actor + 16) == 4 ? 4 : 0);
  a.sink_caller = caller;
}

void ObserveAuthorityFlightSink(const uint8_t* base, uint32_t actor,
                                uint32_t caller, double dt, double scale) {
  if (!FlightLookEnabled() || !Enabled() || caller != 0x822C1220 ||
      !std::isfinite(dt) || dt <= 0 || dt > 0.05 || !std::isfinite(scale) ||
      scale <= 0 || scale > 1 || !camera_probe::PlayerIdentityReady() ||
      actor != camera_probe::PlayerActor()) return;
  std::lock_guard lock(g_state.mutex);
  auto& a = g_state.authority;
  if (!a.updating || a.sink_actor != actor || LoadGuestU32(base, actor + 16) != 2 ||
      LoadGuestU32(base, actor + 460) != UINT32_MAX) return;
  const uint32_t manager = LoadGuestU32(base, actor + 4);
  if (!manager || LoadGuestU32(base, manager + 12) != 1 ||
      LoadGuestU32(base, manager + 104) != actor) return;
  a.sink_manager = manager;
  a.sink_entity = LoadGuestU32(base, manager + 28);
  a.sink_holder = LoadGuestU32(base, manager + 16);
  a.sink_revision = camera_probe::PlayerIdentityRevision();
  a.sink_epoch = a.epoch;
  a.sink_time = camera_probe::NowMicroseconds();
  a.sink_ready = true;
  a.sink_state = 2;
  a.sink_caller = caller;
}

void WithFlightLookInput(const uint8_t* base, uint32_t actor, double dt,
                         const std::function<void(const FlightLookInput&)>& visitor) {
  if (!FlightLookEnabled() || !Enabled()) return;
  std::lock_guard lock(g_state.mutex);
  auto& s = g_state;
  auto& a = s.authority;
  if (!a.flight_pending) return;
  a.flight_pending = false; // Never replay a rejected/old request.
  if (!s.input || UpdateOwnership(s, 0, 0) || s.ownership != CameraOwnership::kMouse ||
      !a.flight_active || a.flight_generation != s.intent_generation || actor != a.sink_actor ||
      actor != a.actor || !a.updating || LoadGuestU32(base, actor + 16) != 2 ||
      LoadGuestU32(base, actor + 460) != UINT32_MAX || !a.main ||
      ResolveCameraEntityInternal(base, a.main) != a.controller + 108 ||
      IdentityCameraReason(base, s, a.controller + 108, a.controller) != kGround ||
      !std::isfinite(dt) || dt <= 0 || dt > 0.05) return;
  const uint64_t now = camera_probe::NowMicroseconds();
  if (now < a.flight_time || now - a.flight_time > 100000) return;
  const double gain = double(s.radians_per_pixel) * s.sensitivity;
  double x = a.flight_dx * gain / dt;
  double z = (s.invert_y ? 1.0 : -1.0) * a.flight_dy * gain / dt;
  if (!std::isfinite(gain) || gain <= 0 || !std::isfinite(x) || !std::isfinite(z)) return;
  // Mouse velocity -> the guest's normalized stick domain, not an angle clamp.
  const double length = std::hypot(x, z);
  if (length > 1) { x /= length; z /= length; }
  visitor({float(x), float(z), s.intent_generation, a.flight_epoch, now - a.flight_time});
}

void EndAuthorityActorUpdate(uint32_t actor, uint64_t epoch) {
  if (!epoch) return;
  std::lock_guard lock(g_state.mutex);
  auto& a = g_state.authority;
  if (a.epoch == epoch && a.sink_actor == actor) a.updating = false;
}

bool ContextReferenceEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_NATIVE_CONTEXT_REFERENCE").value_or("") == "1";
  return enabled;
}

void ObserveContextStateTransition(const uint8_t* base, uint32_t actor,
                                   uint32_t before, uint32_t after) {
  if (CameraAuthorityEnabled() && Enabled() && before != after) {
    std::lock_guard lock(g_state.mutex);
    auto& a = g_state.authority;
    if (actor == ironman::camera_probe::PlayerActor()) {
      a.sink_ready = false;
      // Losing the ordinary sink is a negative eligibility condition, never
      // authorization of a camera mode. Observe it even between camera updates.
      // Even normal ground/hover transitions require their new exact sink.
      SuspendAuthority(g_state, kNoGroundSink);
      a.flight_active = false;
      a.flight_pending = false;
    }
  }
  if (!ContextReferenceEnabled() || !Enabled() || !OwnershipExperimentEnabled()) return;
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  if (before == 8 && after == UINT32_MAX &&
      state.ownership == CameraOwnership::kMouse && state.compensation_has_reference &&
      state.compensation_actor == actor && state.compensation_controller != 0 &&
      ironman::camera_probe::PlayerIdentityReady() &&
      actor == ironman::camera_probe::PlayerActor() &&
      actor == ironman::camera_probe::ActorPointer()) {
    const uint32_t manager = LoadGuestU32(base, actor + 4);
    if (!manager || LoadGuestU32(base, manager + 104) != actor) return;
    const uint32_t entity = LoadGuestU32(base, manager + 28);
    if (!entity) return;
    state.context_return = {true, false, actor, manager, entity,
        state.compensation_controller, state.intent_generation,
        ironman::camera_probe::PlayerIdentityRevision(), ironman::camera_probe::NowMicroseconds()};
    ObserveReferenceLifecycle(state, "context_return_arm", "after");
  } else if (state.context_return.armed && after != UINT32_MAX && after != 0) {
    ObserveReferenceLifecycle(state, "context_return_state_cancel", "after");
    state.context_return = {};
  }
}

void ObserveContextFacingWrite(const uint8_t* base, uint32_t actor,
                               uint64_t revision, uint64_t generation) {
  if (!ContextReferenceEnabled()) return;
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  auto& ticket = state.context_return;
  if (!ticket.armed || ticket.pending || ticket.actor != actor ||
      ticket.revision != revision || ticket.generation != generation ||
      state.intent_generation != generation ||
      revision != ironman::camera_probe::PlayerIdentityRevision() ||
      !ironman::camera_probe::PlayerIdentityReady() ||
      actor != ironman::camera_probe::PlayerActor() ||
      LoadGuestU32(base, actor + 16) != UINT32_MAX ||
      LoadGuestU32(base, actor + 4) != ticket.manager ||
      LoadGuestU32(base, ticket.manager + 104) != actor ||
      LoadGuestU32(base, ticket.manager + 28) != ticket.entity) return;
  ticket.pending = true;
  ObserveReferenceLifecycle(state, "context_facing_verified", "after");
}

// Keep the active camera and its accumulated orientation intact.
void SetPcLook(float sensitivity, bool invert_y) {
  std::lock_guard lock(g_state.mutex);
  g_state.sensitivity = sensitivity;
  g_state.invert_y = invert_y;
}

void Enable(rex::hid::IInputSystem* input, float sensitivity, bool invert_y) {
  State& state = g_state;
  g_trace = rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_CAMERA_TRACE").value_or("") == "1";
  const auto radians = rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_CAMERA_RADIANS_PER_PIXEL");
  float radians_per_pixel = kRadiansPerPixel;
  if (radians.value_or("").empty()) {
    // The default stays in use.
  } else {
    const float parsed = std::strtof(radians->c_str(), nullptr);
    if (std::isfinite(parsed) && parsed > 0.0f) {
      radians_per_pixel = parsed;
    }
  }
  {
    std::lock_guard lock(state.mutex);
    state.input = input;
    state.sensitivity = sensitivity > 0.0f ? sensitivity : 1.0f;
    state.invert_y = invert_y;
    state.radians_per_pixel = radians_per_pixel;
    state.offset_yaw = 0.0f;
    state.offset_pitch = 0.0f;
    state.look_yaw = 0.0f;
    state.look_pitch = 0.0f;
    state.last_yaw = 0.0f;
    state.last_pitch = 0.0f;
    state.guest = Basis{};
    state.has_guest = false;
    state.written = Basis{};
    state.has_written = false;
    state.applied = 0;
    state.guest_overwrites = 0;
    state.intent_yaw = 0.0f;
    state.intent_sample = 0;
    ++state.intent_generation;
    state.absolute_pitch_target = 0.0f;
    state.has_absolute_pitch_target = false;
    state.compensation_reference_yaw = 0.0f;
    state.compensation_has_reference = false;
    state.compensation_controller = 0;
    state.compensation_actor = 0;
    state.ownership = CameraOwnership::kMouse;
    state.ownership_previous = CameraOwnership::kMouse;
    state.context_return = {};
    state.authority = {};
    ObserveReferenceLifecycle(state, "enable", "after");
  }
  g_enabled.store(input != nullptr, std::memory_order_release);
  REXLOG_INFO("IronMan: native camera path on; sensitivity={:.3f} invert_y={} radians_per_pixel={:.6f}",
              static_cast<double>(sensitivity), invert_y ? "true" : "false",
              static_cast<double>(radians_per_pixel));
  REXLOG_INFO("IronMan: contextual reference experiment {} (requires character sync and player identity)",
              ContextReferenceEnabled() ? "on" : "off");
  REXLOG_INFO("IronMan: camera authority experiment {} (verified normal sinks; relative flight stage separate)",
              CameraAuthorityEnabled() ? "on" : "off");
  REXLOG_INFO("IronMan: hover sync {} / relative flight look {} (independent default-off stages)",
              HoverSyncEnabled() ? "on" : "off", FlightLookEnabled() ? "on" : "off");
  REXLOG_INFO("IronMan: airborne sync {} (ordinary BD9A8/BCDF8 mode-2 source only)",
              AirborneSyncEnabled() ? "on" : "off");
  REXLOG_INFO("IronMan: landing sync {} (verified C1640 override-0 mode-1 landing sources only)",
              LandingSyncEnabled() ? "on" : "off");
  REXLOG_INFO("IronMan: boost sync {} (verified BE770 mode-2 source only)",
              BoostSyncEnabled() ? "on" : "off");
  REXLOG_INFO("IronMan: ChestBeam sync {} (verified charge tick or completed-charge Stop)",
              ChestBeamSyncEnabled() ? "on" : "off");
}

void Disable() {
  g_enabled.store(false, std::memory_order_release);
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  ObserveReferenceLifecycle(state, "disable", "before");
  if (state.input) {
    const auto motion = ironman::replay::Motion(state.input, 2);
    (void)motion;
  }
  state.input = nullptr;
  state.offset_yaw = 0.0f;
  state.offset_pitch = 0.0f;
  state.look_yaw = 0.0f;
  state.look_pitch = 0.0f;
  state.has_guest = false;
  state.has_written = false;
  state.intent_yaw = 0.0f;
  state.intent_sample = 0;
  ++state.intent_generation;
  state.absolute_pitch_target = 0.0f;
  state.has_absolute_pitch_target = false;
  state.compensation_reference_yaw = 0.0f;
  state.compensation_has_reference = false;
  state.compensation_controller = 0;
  state.compensation_actor = 0;
  state.ownership = CameraOwnership::kMouse;
  state.ownership_previous = CameraOwnership::kMouse;
  state.context_return = {};
  state.authority = {};
  ObserveReferenceLifecycle(state, "disable", "after");
}

void Reset(const char* reason) {
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  ObserveReferenceLifecycle(state, reason, "before");
  if (state.input) {
    const auto motion = ironman::replay::Motion(state.input, 3);
    (void)motion;
  }
  state.offset_yaw = 0.0f;
  state.offset_pitch = 0.0f;
  state.look_yaw = 0.0f;
  state.look_pitch = 0.0f;
  state.last_yaw = 0.0f;
  state.last_pitch = 0.0f;
  state.guest = Basis{};
  state.has_guest = false;
  state.has_written = false;
  state.intent_yaw = 0.0f;
  state.intent_sample = 0;
  ++state.intent_generation;
  state.absolute_pitch_target = 0.0f;
  state.has_absolute_pitch_target = false;
  state.compensation_reference_yaw = 0.0f;
  state.compensation_has_reference = false;
  state.compensation_controller = 0;
  state.compensation_actor = 0;
  state.ownership = CameraOwnership::kMouse;
  state.ownership_previous = CameraOwnership::kMouse;
  state.context_return = {};
  state.authority = {};
  ObserveReferenceLifecycle(state, reason, "after");
}

bool Enabled() { return g_enabled.load(std::memory_order_acquire); }

uint32_t ResolveCameraEntity(const uint8_t* base, uint32_t main_object) {
  if (!Enabled()) {
    return 0;
  }
  return ResolveCameraEntityInternal(base, main_object);
}

uint32_t ResolveOtherCameraEntity(const uint8_t* base, uint32_t main_object) {
  if (!Enabled()) {
    return 0;
  }
  return ResolveOtherCameraEntityInternal(base, main_object);
}

void DrainPendingMotion() {
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  if (!state.input) {
    return;
  }
  const auto motion = ironman::replay::Motion(state.input, 4);
  (void)motion;
}

void Apply(const uint8_t* base, uint32_t main_object) {
  if (!Enabled()) {
    return;
  }
  const uint32_t entity = ResolveCameraEntityInternal(base, main_object);
  if (entity == 0) {
    return;
  }
  ApplyToEntity(base, entity, TransformOffsetForEntity(base, entity));
}

void ApplyToEntity(const uint8_t* base, uint32_t entity, uint32_t transform_offset) {
  if (!Enabled()) {
    return;
  }
  // Only the selected, verified normal solver is admitted by the experiment.
  if (CameraAuthorityEnabled()) return;
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  if (!state.input || entity == 0) {
    return;
  }
  float dx = 0.0f;
  float dy = 0.0f;
  const auto motion = ironman::replay::Motion(state.input, 5);
  dx = motion.dx;
  dy = motion.dy;
  const float scale = state.radians_per_pixel * state.sensitivity;
  // A pointer movement to the right turns the camera to the right, a pointer
  // movement down looks down.
  const float yaw_delta = dx * scale;
  const float pitch_delta = (state.invert_y ? 1.0f : -1.0f) * dy * scale;

  // The guest keeps the camera transform of the entity and adds its own
  // camera movement to it, so the pointer rotation is added to the transform
  // that is read here. The guest rebuilds that transform in every camera
  // update, so the whole pointer rotation is applied to it again. The stored
  // rotation is the sum of the pointer movement, the guest transform never
  // carries it.
  Basis guest;
  if (!ReadBasis(base, entity, transform_offset, guest)) {
    return;
  }
  const float yaw = state.offset_yaw + yaw_delta;
  const float pitch = std::clamp(state.offset_pitch + pitch_delta, -kPitchLimit, kPitchLimit);
  // The guest rebuilds the transform of the camera in every camera update, so
  // the transform that is read here does not carry the pointer rotation and
  // the whole pointer rotation is applied to it. If the guest kept the
  // transform of the last frame, the pointer rotation is already in it and
  // only the pointer movement of this frame is added.
  const bool guest_kept = state.has_written && BasisDifference(state.written, guest) <= kGuestBasisEpsilon;
  const Basis rotated = RotateBasis(guest, guest_kept ? yaw_delta : yaw, guest_kept ? pitch_delta : pitch);
  WriteBasis(base, entity, transform_offset, rotated);
  if (!guest_kept) {
    ++state.guest_overwrites;
  }
  if (ironman::camera_probe::Enabled()) {
    ironman::camera_probe::GuestEvent guest_event;
    guest_event.time_us = ironman::camera_probe::NowMicroseconds();
    guest_event.yaw = std::atan2(guest.forward.x, guest.forward.z);
    guest_event.pitch = std::asin(std::clamp(guest.forward.y, -1.0f, 1.0f));
    guest_event.written_yaw = std::atan2(rotated.forward.x, rotated.forward.z);
    guest_event.written_pitch = std::asin(std::clamp(rotated.forward.y, -1.0f, 1.0f));
    guest_event.dx = dx;
    guest_event.dy = dy;
    ironman::camera_probe::RecordGuest(guest_event);
  }

  if (g_trace) {
    REXLOG_INFO(
        "IronMan: native camera apply dx={:.2f} dy={:.2f} yaw_delta={:.4f} pitch_delta={:.4f} "
        "offset_yaw={:.4f} offset_pitch={:.4f} forward=({:.4f},{:.4f},{:.4f})",
        static_cast<double>(dx), static_cast<double>(dy), static_cast<double>(yaw_delta),
        static_cast<double>(pitch_delta), static_cast<double>(yaw), static_cast<double>(pitch),
        static_cast<double>(rotated.forward.x), static_cast<double>(rotated.forward.y),
        static_cast<double>(rotated.forward.z));
  }

  state.offset_yaw = yaw;
  state.offset_pitch = pitch;
  state.last_yaw = yaw_delta;
  state.last_pitch = pitch_delta;
  state.last_motion_x = dx;
  state.last_motion_y = dy;
  state.total_motion_x += dx;
  state.total_motion_y += dy;
  state.guest = guest;
  state.has_guest = true;
  state.written = rotated;
  state.has_written = true;
  ++state.applied;
}

// Turns the camera orientation of the camera frame of the camera controller.
//
// The guest keeps the orientation of its camera in that frame, reads it in its
// camera solver, turns it with the look input of the player and composes the
// camera position, the camera target and the camera constraints of the player
// from it. The guest rebuilds that frame in every camera update from the state
// of the player, so the pointer rotation is kept in this path and applied to
// the frame of the guest as a whole: the camera holds the direction the
// pointer turned it to and the player stays in frame. The camera keeps the
// distance and the collision of the game.
float ApplyToControllerFrame(const uint8_t* base, uint32_t controller, uint32_t caller) {
  if (!Enabled()) {
    return 0.0f;
  }
  State& state = g_state;
  std::lock_guard lock(state.mutex);
  if (!state.input || controller == 0) {
    return 0.0f;
  }
  AuthorityCameraUpdate* authority = CameraAuthorityEnabled() ? authority_update : nullptr;
  bool authority_return = false;
  bool fresh_sink = true;
  float dx = 0, dy = 0;
  bool ownership_changed = false;
  if (CameraAuthorityEnabled()) {
    if (!authority || !authority->sampled || authority->base != base ||
        authority->generation != state.intent_generation ||
        authority->epoch != state.authority.camera_epoch ||
        authority->sink_epoch != state.authority.epoch) return 0;
    if (authority->handled) { state.authority.reason = kDuplicate; return 0; }
    authority->handled = true;
    if (state.authority.lockout && controller + 108 == authority->entity && caller == 0x822F299C) {
      ObserveReplacement(base, state, authority->entity, controller);
      return 0;
    }
    uint32_t reason = controller + 108 == authority->entity
        ? GroundAuthorityReason(base, state, authority->entity, controller) : kNotSelected;
    if (reason == kGround && caller != 0x822F299C) reason = kWrongDispatch;
    if (reason == kGround && state.ownership == CameraOwnership::kController) reason = kControllerOwned;
    if (reason == kGround && state.authority.sink_state == 2) {
      auto& a = state.authority;
      if (!std::isfinite(authority->dx) || !std::isfinite(authority->dy)) {
        BlockAuthority(base, state, kInvalidBasis);
        return 0;
      }
      // Flight never receives the absolute normal-camera transform. Deliver a
      // bounded, single-use relative input to the NEXT verified C0370 update.
      authority->admitted = true;
      const bool fresh = a.sink_epoch != a.consumed_epoch;
      if (fresh) {
        a.flight_pending = a.flight_active && !authority->changed;
        a.flight_dx = authority->dx; a.flight_dy = authority->dy;
        a.flight_generation = state.intent_generation;
        a.flight_epoch = authority->epoch;
        a.flight_time = camera_probe::NowMicroseconds();
        authority->accepted_motion = a.flight_pending;
        a.consumed_epoch = a.sink_epoch;
      }
      a.actor = a.sink_actor; a.manager = a.sink_manager; a.entity = a.sink_entity;
      a.revision = a.sink_revision; a.controller = controller;
      a.target = LoadGuestU32(base, controller + 644);
      a.secondary = LoadGuestU32(base, controller + 648);
      a.bound = true; a.flight_active = true; a.reason = kGround;
      return 0;
    }
    Vec3 r, u, f;
    Basis actor_basis;
    if (reason == kGround && (!ReadControllerFrame(base, controller, kControllerCameraFrameOffset, r, u, f) ||
        !ContextBasisValid(r, u, f) || !ReadBasis(base, state.authority.sink_actor, 160, actor_basis) ||
        !ContextBasisValid(actor_basis.right, actor_basis.up, actor_basis.forward) ||
        actor_basis.forward.x*actor_basis.forward.x + actor_basis.forward.z*actor_basis.forward.z < 0.0001f ||
        !std::isfinite(authority->dx) || !std::isfinite(authority->dy) ||
        !std::isfinite(state.radians_per_pixel * state.sensitivity) ||
        state.radians_per_pixel * state.sensitivity <= 0 ||
        !std::isfinite(state.look_yaw + authority->dx * state.radians_per_pixel * state.sensitivity) ||
        !std::isfinite(state.intent_yaw - authority->dx * state.radians_per_pixel * state.sensitivity) ||
        !std::isfinite(authority->dy * state.radians_per_pixel * state.sensitivity) ||
        (state.has_absolute_pitch_target && !std::isfinite(state.absolute_pitch_target)))) reason = kInvalidBasis;
    if (reason != kGround) { BlockAuthority(base, state, reason); return 0; }
    authority->admitted = true;
    authority_return = !state.authority.active;
    fresh_sink = state.authority.sink_epoch != state.authority.consumed_epoch;
    // The first return sample can contain motion from the guest-owned interval.
    if (!authority_return && fresh_sink) { dx = authority->dx; dy = authority->dy; }
    ownership_changed = authority->changed;
  } else {
    const auto motion = ironman::replay::Motion(state.input, 6);
    dx = motion.dx; dy = motion.dy;
    ownership_changed = UpdateOwnership(state, dx, dy);
  }
  const uint64_t return_generation = state.intent_generation;
  const float scale = state.radians_per_pixel * state.sensitivity;
  // A pointer movement to the right turns the camera to the right, a pointer
  // movement down looks down.
  const float yaw_delta = dx * scale;
  const float pitch_delta = (state.invert_y ? 1.0f : -1.0f) * dy * scale;

  // When Controller owns the gameplay camera, bypass native camera
  // transformations and heading compensation: the physical right stick drives
  // the camera and the native path does not touch the controller frame.
  if (state.ownership == CameraOwnership::kController) {
    state.last_yaw = 0.0f;
    state.last_pitch = 0.0f;
    state.last_motion_x = dx;
    state.last_motion_y = dy;
    if (!authority) { state.total_motion_x += dx; state.total_motion_y += dy; }
    return 0.0f;
  }

  // One-shot coordinate-origin rebase before this frame's yaw integration
  // (after the original ownership decision). The actor and pitch stay intact.
  if (ContextReferenceEnabled() && state.context_return.armed) {
    auto& ticket = state.context_return;
    const uint64_t now = ironman::camera_probe::NowMicroseconds();
    const bool identity = ironman::camera_probe::PlayerIdentityReady() &&
        ticket.actor == ironman::camera_probe::PlayerActor() &&
        ticket.actor == ironman::camera_probe::ActorPointer() &&
        ticket.revision == ironman::camera_probe::PlayerIdentityRevision() &&
        LoadGuestU32(base, ticket.actor + 4) == ticket.manager &&
        LoadGuestU32(base, ticket.manager + 104) == ticket.actor &&
        LoadGuestU32(base, ticket.manager + 28) == ticket.entity;
    if (!identity || !OwnershipExperimentEnabled() ||
        ticket.generation != state.intent_generation ||
        ticket.controller != controller || state.ownership != CameraOwnership::kMouse ||
        now < ticket.time_us || now - ticket.time_us > 1000000) {
      ObserveReferenceLifecycle(state, "context_return_cancel", "after");
      ticket = {};
    } else if (ticket.pending && caller == 0x822F299C &&
        LoadGuestU32(base, ticket.actor + 16) == 0 &&
        LoadGuestU32(base, ticket.actor + 460) == UINT32_MAX) {
      Vec3 right, up, forward;
      Basis actor_basis;
      const float x = LoadGuestFloat(base, ticket.actor + 192);
      const float z = LoadGuestFloat(base, ticket.actor + 200);
      if (ReadControllerFrame(base, controller, kControllerCameraFrameOffset, right, up, forward) &&
          ContextBasisValid(right, up, forward) &&
          ReadBasis(base, ticket.actor, 160, actor_basis) &&
          ContextBasisValid(actor_basis.right, actor_basis.up, actor_basis.forward) &&
          std::isfinite(x) && std::isfinite(z) && x*x + z*z > 0.0001f &&
          std::isfinite(state.look_yaw) && std::isfinite(state.intent_yaw) &&
          state.intent_generation != UINT64_MAX) {
        const double reference = double(std::atan2(x, z)) + double(state.look_yaw);
        ObserveReferenceLifecycle(state, "context_reference_apply", "before");
        ++state.intent_generation;
        ironman::camera_probe::RebaseCharacterYawConsumer(state.intent_yaw,
            state.intent_sample, state.intent_generation, ticket.actor);
        state.compensation_reference_yaw = std::atan2(std::sin(reference), std::cos(reference));
        state.compensation_actor = ticket.actor;
        state.compensation_controller = controller;
        state.compensation_has_reference = true;
        ticket = {};
        ObserveReferenceLifecycle(state, "context_reference_apply", "after");
      }
    }
  }

  if (!ownership_changed && !authority_return && fresh_sink) {
    state.intent_yaw += -dx * scale;
    ++state.intent_sample;
    state.look_yaw += yaw_delta;
    if (!(OwnershipExperimentEnabled() && state.ownership == CameraOwnership::kMouse)) {
      state.look_pitch = std::clamp(state.look_pitch + pitch_delta, -kPitchLimit, kPitchLimit);
    }
  }

  Vec3 right;
  Vec3 up;
  Vec3 forward;
  if (!ReadControllerFrame(base, controller, kControllerCameraFrameOffset, right, up, forward)) {
    return 0.0f;
  }

  // When Mouse ownership resumes, use the current guest camera frame as the
  // new compensation reference.
  if (ownership_changed) {
    state.compensation_reference_yaw = std::atan2(-forward.x, -forward.z);
    state.compensation_has_reference = true;
    state.compensation_controller = controller;
    state.compensation_actor = ironman::camera_probe::ActorPointer();
    ObserveReferenceLifecycle(state, "handoff_reference", "after");
  }

  if (authority_return) {
    auto& a = state.authority;
    // A valid contextual ticket above has priority and already rebased its
    // generation/consumer. Never perform a second rebase for the same return.
    if (state.intent_generation == return_generation) {
      if (state.intent_generation == UINT64_MAX) {
        a.lockout = true;
        SuspendAuthority(state, kGenerationLimit);
        return 0;
      }
      const float heading = std::atan2(LoadGuestFloat(base, a.sink_actor + 192),
                                       LoadGuestFloat(base, a.sink_actor + 200));
      const double reference = double(heading) + double(state.look_yaw);
      if (!std::isfinite(reference) || !std::isfinite(state.intent_yaw)) {
        SuspendAuthority(state, kInvalidBasis);
        return 0;
      }
      ++state.intent_generation;
      camera_probe::RebaseCharacterYawConsumer(state.intent_yaw, state.intent_sample,
          state.intent_generation, a.sink_actor, "authority_consumer_rebase");
      state.compensation_reference_yaw = std::atan2(std::sin(reference), std::cos(reference));
      state.compensation_actor = a.sink_actor;
      state.compensation_controller = controller;
      state.compensation_has_reference = true;
      state.context_return = {};
    }
    a.actor = a.sink_actor; a.manager = a.sink_manager; a.entity = a.sink_entity;
    a.revision = a.sink_revision; a.controller = controller;
    a.target = LoadGuestU32(base, controller + 644);
    a.secondary = LoadGuestU32(base, controller + 648);
    a.bound = true; a.active = true; a.reason = kGround;
    state.has_absolute_pitch_target = false;
    state.pitch_target_time_us = 0;
    ++a.returns;
    ObserveReferenceLifecycle(state, "authority_reference_ready", "after");
  }

  // Experimental camera yaw compensation (R2C-2A.3).
  // Only active when IRONMAN_NATIVE_CHARACTER_SYNC=1 and the player identity
  // is ready. Measures the original controller frame yaw before the native
  // rotation is applied, establishes a reference heading on first valid
  // observation, and subtracts the wrapped heading difference from the native
  // yaw rotation so the camera heading stays locked to the reference.
  float effective_yaw = -state.look_yaw;
  if (rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_CHARACTER_SYNC")
          .value_or("") == "1" &&
      ironman::camera_probe::PlayerIdentityReady() &&
      ironman::camera_probe::ActorPointer() ==
          ironman::camera_probe::PlayerActor()) {
    const uint32_t actor = ironman::camera_probe::ActorPointer();
    if (actor != state.compensation_actor ||
        controller != state.compensation_controller) {
      ObserveReferenceLifecycle(state, "reference_identity_change", "before");
      state.compensation_reference_yaw = 0.0f;
      state.compensation_has_reference = false;
      state.compensation_controller = controller;
      state.compensation_actor = actor;
      ObserveReferenceLifecycle(state, "reference_identity_change", "after");
    }
    const float original_yaw = std::atan2(-forward.x, -forward.z);
    if (!state.compensation_has_reference) {
      state.compensation_reference_yaw = original_yaw;
      state.compensation_has_reference = true;
      ObserveReferenceLifecycle(state, "reference_initialize", "after");
    }
    const float heading_diff =
        std::atan2(std::sin(original_yaw - state.compensation_reference_yaw),
                   std::cos(original_yaw - state.compensation_reference_yaw));
    effective_yaw = -state.look_yaw - heading_diff;
  } else if (state.compensation_has_reference) {
    ObserveReferenceLifecycle(state, "reference_unavailable", "before");
    state.compensation_reference_yaw = 0.0f;
    state.compensation_has_reference = false;
    state.compensation_controller = 0;
    state.compensation_actor = 0;
    ObserveReferenceLifecycle(state, "reference_unavailable", "after");
  }

  // Experimental absolute gameplay camera pitch (R2E-3B.3).
  // Initialize absolute target pitch from the first valid guest frame after
  // enable, reset or ownership handoff; accumulate mouse pitch into it.
  const bool absolute_pitch_enabled = OwnershipExperimentEnabled() && state.ownership == CameraOwnership::kMouse;
  const float guest_pitch = std::asin(std::clamp(-forward.y, -1.0f, 1.0f));
  float apply_pitch = state.look_pitch;
  if (absolute_pitch_enabled) {
    if (!state.has_absolute_pitch_target || ownership_changed) {
      state.absolute_pitch_target = std::clamp(guest_pitch, -kPitchLimit, kPitchLimit);
      state.has_absolute_pitch_target = true;
    } else {
      state.absolute_pitch_target = std::clamp(state.absolute_pitch_target + pitch_delta, -kPitchLimit, kPitchLimit);
    }
    apply_pitch = state.absolute_pitch_target - guest_pitch;
  }

  // Publish freshness only for the opt-in consumer. The target calculation
  // above and the camera transformations below are unchanged.
  if (absolute_pitch_enabled && ExperimentalPitchSyncEnabled() && fresh_sink) {
    state.pitch_target_time_us = ironman::camera_probe::NowMicroseconds();
  }

  // Experimental mouse ownership (R2E-3B.1): yaw all three basis vectors around
  // world up (guest uses Y-up convention) so the camera does not roll when
  // pitched. Otherwise yaw around the local camera up axis as before. Pitch is
  // applied afterward around the yawed right vector using the yawed up vector.
  constexpr Vec3 kWorldUp{0.0f, 1.0f, 0.0f};
  const bool use_world_up_yaw = OwnershipExperimentEnabled() && state.ownership == CameraOwnership::kMouse;
  const Vec3 yaw_axis = use_world_up_yaw ? kWorldUp : up;
  const Vec3 right_yawed = Rotate(yaw_axis, effective_yaw, right);
  const Vec3 forward_yawed = Rotate(yaw_axis, effective_yaw, forward);
  const Vec3 up_yawed = use_world_up_yaw ? Rotate(yaw_axis, effective_yaw, up) : up;
  const Vec3 up_pitched = Normalize(Rotate(right_yawed, apply_pitch, up_yawed));
  const Vec3 forward_pitched = Normalize(Rotate(right_yawed, apply_pitch, forward_yawed));
  WriteControllerFrame(base, controller, kControllerCameraFrameOffset, right_yawed, up_pitched, forward_pitched);

  if (ironman::camera_probe::Enabled()) {
    ironman::camera_probe::GuestEvent guest_event;
    guest_event.time_us = ironman::camera_probe::NowMicroseconds();
    // The camera matrix of the game holds the camera with the negative
    // forward vector in its third row, so the angles of the frame are recorded
    // with the negative forward vector as well.
    guest_event.yaw = std::atan2(-forward.x, -forward.z);
    guest_event.pitch = std::asin(std::clamp(-forward.y, -1.0f, 1.0f));
    guest_event.written_yaw = std::atan2(-forward_pitched.x, -forward_pitched.z);
    guest_event.written_pitch = std::asin(std::clamp(-forward_pitched.y, -1.0f, 1.0f));
    guest_event.dx = dx;
    guest_event.dy = dy;
    ironman::camera_probe::RecordGuest(guest_event);
  }

  if (g_trace) {
    REXLOG_INFO(
        "IronMan: native camera frame dx={:.2f} dy={:.2f} yaw_delta={:.4f} pitch_delta={:.4f} "
        "forward=({:.4f},{:.4f},{:.4f})",
        static_cast<double>(dx), static_cast<double>(dy), static_cast<double>(yaw_delta),
        static_cast<double>(pitch_delta), static_cast<double>(forward_pitched.x),
        static_cast<double>(forward_pitched.y), static_cast<double>(forward_pitched.z));
  }

  state.last_yaw = yaw_delta;
  state.last_pitch = pitch_delta;
  state.last_motion_x = dx;
  state.last_motion_y = dy;
  if (!authority) { state.total_motion_x += dx; state.total_motion_y += dy; }
  else {
    authority->accepted_motion = !authority_return && !ownership_changed && fresh_sink;
    authority->generation = state.intent_generation;
    state.authority.consumed_epoch = state.authority.sink_epoch;
    state.authority.reason = kGround;
  }
  ++state.applied;
  return yaw_delta;
}

uint64_t AppliedCount() {
  std::lock_guard lock(g_state.mutex);
  return g_state.applied;
}

uint64_t GuestOverwriteCount() {
  std::lock_guard lock(g_state.mutex);
  return g_state.guest_overwrites;
}

CameraOwnership Ownership() {
  std::lock_guard lock(g_state.mutex);
  return g_state.ownership;
}

float LastYawDegrees() {
  std::lock_guard lock(g_state.mutex);
  return g_state.last_yaw * 57.2957795f;
}

float LastPitchDegrees() {
  std::lock_guard lock(g_state.mutex);
  return g_state.last_pitch * 57.2957795f;
}

float LastMotionX() {
  std::lock_guard lock(g_state.mutex);
  return g_state.last_motion_x;
}

float LastMotionY() {
  std::lock_guard lock(g_state.mutex);
  return g_state.last_motion_y;
}

float TotalMotionX() {
  std::lock_guard lock(g_state.mutex);
  return g_state.total_motion_x;
}

float TotalMotionY() {
  std::lock_guard lock(g_state.mutex);
  return g_state.total_motion_y;
}

float OffsetYawDegrees() {
  std::lock_guard lock(g_state.mutex);
  return g_state.offset_yaw * 57.2957795f;
}

float OffsetPitchDegrees() {
  std::lock_guard lock(g_state.mutex);
  return g_state.offset_pitch * 57.2957795f;
}

NativeYawIntent GetNativeYawIntent() {
  std::lock_guard lock(g_state.mutex);
  return {g_state.intent_yaw, g_state.intent_sample, g_state.intent_generation,
          g_state.ownership};
}

bool ExperimentalPitchSyncEnabled() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_PITCH_SYNC").value_or("") == "1";
  return enabled;
}

NativeCameraDiagnosticState GetNativeCameraDiagnosticState() {
  std::lock_guard lock(g_state.mutex);
  return {{g_state.intent_yaw, g_state.intent_sample, g_state.intent_generation,
           g_state.ownership}, g_state.look_yaw, g_state.compensation_reference_yaw,
          g_state.compensation_actor, g_state.compensation_controller,
          g_state.compensation_has_reference, CameraAuthorityEnabled(), g_state.authority.active,
          g_state.authority.lockout, g_state.authority.reason, g_state.authority.camera_epoch,
          g_state.authority.sink_epoch, g_state.authority.drops, g_state.authority.returns,
          g_state.authority.sink_ready, g_state.authority.sink_time, g_state.authority.sink_holder,
          g_state.authority.updating, AirborneSyncEnabled(), g_state.authority.sink_caller};
}

void WithNativePitchTarget(const std::function<void(const NativePitchTarget&)>& visitor) {
  std::lock_guard lock(g_state.mutex);
  visitor({g_state.absolute_pitch_target, g_state.pitch_target_time_us,
           g_state.intent_sample, g_state.intent_generation, g_state.compensation_actor,
           g_state.ownership, Enabled() && g_state.has_absolute_pitch_target &&
               (!CameraAuthorityEnabled() || g_state.authority.active)});
}

}  // namespace ironman::camera_control

// The title composes the camera matrix in this update. The camera entity
// updates its own transform here, so the pointer rotation is applied in the
// builder of that transform, which is the point where the camera matrix of
// the frame is built.
extern "C" REX_FUNC(__imp__sub_822EEC88);
REX_HOOK_RAW(sub_822EEC88) {
  const uint32_t main_object = ctx.r3.u32;
  g_camera_entity = ironman::camera_control::ResolveCameraEntity(base, main_object);
  g_camera_entity_other = ironman::camera_control::ResolveOtherCameraEntity(base, main_object);
  g_update_active = true;
  g_applied = false;
  // The target yaw of the actor is watched around the whole update of the
  // title, so a write that happens outside of the update of the actor is
  // told apart from a write inside of it.
  const uint32_t actor = ironman::camera_probe::ActorPointer();
  const bool watch = ironman::camera_probe::ActorEnabled() && actor != 0;
  const float before = watch ? ironman::camera_probe::LoadActorYaw(base, actor) : 0.0f;
  std::optional<AuthorityCameraUpdate> authority;
  if (ironman::camera_control::CameraAuthorityEnabled()) authority.emplace(base, main_object);
  __imp__sub_822EEC88(ctx, base);
  // Observe the selected camera after the guest update, even when native
  // mouse rotation is suspended by a menu. Ignore the other blending camera.
  if (ironman::controls::scene::frames.load(std::memory_order_relaxed)) {
    // Resolve again after the update. The cached entity was sampled before
    // the update and is zero when using the alternate mouse backend.
    const auto entity = ResolveCameraEntityInternal(base, main_object);
    const auto controller = entity - 108;
    const bool selected = entity > 108 && entity < UINT32_MAX - 945 &&
        LoadGuestU32(base, entity) == kTitleCameraVtable;
    const bool normal = selected && LoadGuestU32(base, entity + 4) == kGameplayCameraState;
    const bool cinematic = selected &&
        (LoadGuestU32(base, controller + 856) || LoadGuestU32(base, controller + 860));
    const bool inhibited = selected && (base[controller + 116] || base[controller + 945]);
    const bool target = selected &&
        LoadGuestU32(base, controller + 644) && LoadGuestU32(base, controller + 648);
    const bool player = normal && !cinematic && !inhibited && target;
    // A few samples distinguish an absent camera from an active cutscene.
    static thread_local unsigned samples = 0;
    if (samples == 0 || samples == 120 || samples == 600)
      REXLOG_INFO("IronMan: KBM11 camera selected={} normal={} cinematic={} inhibited={} target={} video={}",
                  selected, normal, cinematic, inhibited, target,
                  int(ironman::controls::scene::Playing()));
    ++samples;
    ironman::controls::scene::CameraFrame(player);
    if (ironman::controls::scene::Ready()) samples = 0;
  }
  // Only this thread updates the camera.
  static ironman::CameraGuard guard;
  static uint32_t guard_reports = 0;
  if (const auto report =
          guard.Check(base, ironman::camera_control::ResolveCameraEntity(base, main_object));
      !report.empty() && (guard_reports < 20 || guard_reports % 600 == 0)) {
    ++guard_reports;
    REXLOG_WARN("IronMan: {}", report);
  } else if (!report.empty()) {
    ++guard_reports;
  }
  authority.reset();
  g_update_active = false;
  if (watch) {
    const float after = ironman::camera_probe::LoadActorYaw(base, actor);
    if (before != after) {
      ironman::camera_probe::RecordActorYawChange("main_update", actor, before, after);
    }
  }
  ironman::camera_probe::RecordCameraEntity(base, main_object);
  ironman::camera_probe::RecordCameraState(base, main_object);
  ironman::camera_probe::RecordCameraUpdate(base);
}

namespace {

// Gives the solver the acceleration that ironman::CameraMotion measures. It keeps the
// place of the player in the last frame at 416 and how far he came in it at 432, has his
// place in this one at 480, and smooths the difference of the two ways at 448.
void EvenCameraLean(uint8_t* base, uint32_t controller, float step) {
  struct Motion {
    uint32_t controller = 0;
    float step = 0;
    ironman::CameraMotion motion;
  };
  // Only this thread updates the camera. There are two cameras while one blends over.
  static std::array<Motion, 4> motions;
  static size_t next = 0;
  if (!(step > 0)) return;
  auto found = std::ranges::find(motions, controller, &Motion::controller);
  if (found == motions.end()) {
    found = motions.begin() + ptrdiff_t(next);
    next = (next + 1) % motions.size();
    *found = {controller};
  }
  ironman::Vec place;
  for (uint32_t k = 0; k < 3; ++k) place[k] = LoadGuestFloat(base, controller + 480 + 4 * k);
  if (!std::isfinite(place[0] + place[1] + place[2])) {
    *found = {};
    return;
  }
  const ironman::Vec lean = found->motion.Accelerate(place, step);
  const float scale = found->step > 0 ? (step / found->step) * (step / found->step) : 1.0f;
  found->step = step;
  for (uint32_t k = 0; k < 3; ++k) {
    const float way = place[k] - LoadGuestFloat(base, controller + 416 + 4 * k);
    StoreGuestFloat(base, controller + 432 + 4 * k, way - lean[k] * step * step);
    StoreGuestFloat(base, controller + 448 + 4 * k,
                    LoadGuestFloat(base, controller + 448 + 4 * k) * scale);
  }
}

}  // namespace

// Keeps the camera out of walls: (camera, start, target, place, step). It pushes the
// place out by a vector at 352 and toward the start by a distance at 368, and both go
// half the way to their new value in each frame, however short that is.
extern "C" REX_FUNC(__imp__sub_822F3CA8);
REX_HOOK_RAW(sub_822F3CA8) {
  const uint32_t camera = ctx.r3.u32, start = ctx.r4.u32, place = ctx.r6.u32;
  const float factor = ironman::HalfWayFactor(float(ctx.f1.f64));
  ironman::Vec from, at, push;
  for (uint32_t k = 0; k < 3; ++k) {
    from[k] = LoadGuestFloat(base, start + 4 * k);
    at[k] = LoadGuestFloat(base, place + 4 * k);
    push[k] = LoadGuestFloat(base, camera + 352 + 4 * k);
  }
  const float closer = LoadGuestFloat(base, camera + 368);
  __imp__sub_822F3CA8(ctx, base);
  if (!(factor > 0) || std::abs(factor - 1) < 0.001f) return;
  const auto part = [factor](float old, float half) { return old + (half - old) * factor; };
  const float distance = part(closer, LoadGuestFloat(base, camera + 368));
  const ironman::Vec way = {from[0] - at[0], from[1] - at[1], from[2] - at[2]};
  const float length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
  StoreGuestFloat(base, camera + 368, distance);
  for (uint32_t k = 0; k < 3; ++k) {
    const float out = part(push[k], LoadGuestFloat(base, camera + 352 + 4 * k));
    StoreGuestFloat(base, camera + 352 + 4 * k, out);
    StoreGuestFloat(base, place + 4 * k,
                    at[k] + (length > 0 ? way[k] / length * distance : 0.0f) + out);
  }
}

// The camera solver of the guest composes the camera of the gameplay. It
// reads the camera frame of the camera controller, turns it with the look
// input of the player and computes the camera position, the camera target
// and the camera constraints of the player from it.
//
// The pointer rotation is applied to that frame before the solver runs. The
// guest then computes the camera of a frame that the pointer turned, so the
// camera keeps the distance and the collision of the game and the player
// stays in frame.
extern "C" REX_FUNC(__imp__sub_822F3550);
REX_HOOK_RAW(sub_822F3550) {
  const uint32_t controller = ctx.r4.u32;
  const uint32_t caller = uint32_t(ctx.lr);
  using namespace ironman::camera_probe;
  const uint64_t pair = CameraContextProbeEnabled()
      ? RecordCameraContext(base, CameraContextPath::kSolver, "before_native",
                            controller + 108, controller, caller, ironman::camera_control::Enabled()) : 0;
  ironman::camera_control::ApplyToControllerFrame(base, controller, uint32_t(ctx.lr));
  if (pair) RecordCameraContext(base, CameraContextPath::kSolver, "after_native",
      controller + 108, controller, caller, ironman::camera_control::Enabled(), pair);
  EvenCameraLean(base, controller, float(ctx.f1.f64));
  __imp__sub_822F3550(ctx, base);
  if (pair) RecordCameraContext(base, CameraContextPath::kSolver, "after_guest",
      controller + 108, controller, caller, ironman::camera_control::Enabled(), pair);
}

// The builder of the camera transform copies it into the camera matrix of the
// frame. The pointer rotation is written into the transform before that copy,
// so the camera matrix, its inverse and the renderer all use it.
//
// The title camera and the gameplay camera are different classes with
// different builders and different transform offsets, so both builders are
// hooked and every builder writes the transform at the offset of its class.
//
// The gameplay camera is composed by the solver of the guest, which turns the
// camera frame of the controller. The transform of the gameplay camera is not
// written in that state, the pointer rotation would be applied twice.
extern "C" REX_FUNC(__imp__sub_822F3FB8);
REX_HOOK_RAW(sub_822F3FB8) {
  const uint32_t entity = ctx.r4.u32;
  const uint32_t caller = uint32_t(ctx.lr);
  using namespace ironman::camera_probe;
  const bool probe = CameraContextProbeEnabled() && g_update_active;
  const bool candidate = probe && !ironman::camera_control::CameraAuthorityEnabled() && !g_applied && entity != 0 &&
      (entity == g_camera_entity || entity == g_camera_entity_other) &&
      LoadGuestU32(base, entity + 4) != kGameplayCameraState;
  const uint64_t pair = probe
      ? RecordCameraContext(base, CameraContextPath::kLongBuilder, "before_native",
                            entity, entity >= 108 ? entity - 108 : 0, caller, candidate) : 0;
  if (!ironman::camera_control::CameraAuthorityEnabled() && g_update_active && !g_applied && entity != 0 &&
      (entity == g_camera_entity || entity == g_camera_entity_other) &&
      LoadGuestU32(base, entity + 4) != kGameplayCameraState) {
    g_applied = true;
    ironman::camera_control::ApplyToEntity(base, entity, kTitleTransformOffset);
  }
  if (pair) RecordCameraContext(base, CameraContextPath::kLongBuilder, "after_native",
      entity, entity >= 108 ? entity - 108 : 0, caller, candidate, pair);
  __imp__sub_822F3FB8(ctx, base);
  if (pair) RecordCameraContext(base, CameraContextPath::kLongBuilder, "after_guest",
      entity, entity >= 108 ? entity - 108 : 0, caller, candidate, pair);
}

extern "C" REX_FUNC(__imp__sub_822F08B0);
REX_HOOK_RAW(sub_822F08B0) {
  const uint32_t entity = ctx.r4.u32;
  const uint32_t caller = uint32_t(ctx.lr);
  using namespace ironman::camera_probe;
  const bool probe = CameraContextProbeEnabled() && g_update_active;
  const bool candidate = probe && !ironman::camera_control::CameraAuthorityEnabled() && !g_applied && entity != 0 &&
      (entity == g_camera_entity || entity == g_camera_entity_other) &&
      LoadGuestU32(base, entity + 4) != kGameplayCameraState;
  const uint64_t pair = probe
      ? RecordCameraContext(base, CameraContextPath::kQuickBuilder, "before_native",
                            entity, 0, caller, candidate) : 0;
  if (!ironman::camera_control::CameraAuthorityEnabled() && g_update_active && !g_applied && entity != 0 &&
      (entity == g_camera_entity || entity == g_camera_entity_other) &&
      LoadGuestU32(base, entity + 4) != kGameplayCameraState) {
    g_applied = true;
    ironman::camera_control::ApplyToEntity(base, entity, kGameplayTransformOffset);
  }
  if (pair) RecordCameraContext(base, CameraContextPath::kQuickBuilder, "after_native",
                                entity, 0, caller, candidate, pair);
  __imp__sub_822F08B0(ctx, base);
  if (pair) RecordCameraContext(base, CameraContextPath::kQuickBuilder, "after_guest",
                                entity, 0, caller, candidate, pair);
}
