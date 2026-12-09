// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once

#include <cstdint>

namespace ironman::camera_control {
struct NativeCameraDiagnosticState;
}

namespace ironman::camera_probe {

// INPUT-02A.2: sparse, read-only events under the existing movement probe flag.
// Camera caller holds its state lock; recording follows camera -> consumer ->
// independent output lock and never obtains a camera lock itself.
bool ReferenceLifecycleEnabled();
uint64_t PlayerIdentityRevision();
bool ChestBeamChargeSource(const uint8_t* base, uint32_t actor);
// Caller holds camera state; preserves camera -> consumer lock order.
void RebaseCharacterYawConsumer(float intent, uint64_t sample, uint64_t generation,
                               uint32_t actor, const char* reason = "context_consumer_rebase");
void RecordCameraLifecycle(const char* event, const char* phase,
                          const camera_control::NativeCameraDiagnosticState& camera);

// Read-only camera authority investigation; startup opt-in, independent output.
enum class CameraContextPath : uint32_t { kUpdate, kSolver, kLongBuilder, kQuickBuilder };
bool CameraContextProbeEnabled();
// pair=0 selects a before sample; nonzero pairs force its subsequent phases.
// Call outside camera/consumer locks. Never consumes input or calls guest code.
uint64_t RecordCameraContext(const uint8_t* base, CameraContextPath path, const char* phase,
    uint32_t entity, uint32_t controller, uint32_t caller, bool native_candidate,
    uint64_t pair = 0);

// Number of floats of the camera controller that the probe records, starting
// at kControllerBlockBase.
inline constexpr size_t kControllerBlockFloats = 185;

struct AxisEvent {
  uint64_t time_us = 0;
  uint32_t index = 0;
  uint32_t device = 0;
  uint32_t caller = 0;
  float guest = 0.0f;
  float native = 0.0f;
  float result = 0.0f;
  float motion_x = 0.0f;
  float motion_y = 0.0f;
  bool opened = false;
};

struct CameraEvent {
  uint64_t time_us = 0;
  uint32_t sequence = 0;
  float delta = 0.0f;
  float matrix[16] = {};
};

struct InjectEvent {
  uint64_t time_us = 0;
  const char* label = "";
  float dx = 0.0f;
  float dy = 0.0f;
};

struct OrientationEvent {
  uint64_t time_us = 0;
  uint64_t exit_time_us = 0;
  const char* scope = "";
  uint32_t matrix = 0;
  uint32_t actor = 0;
  // The original f1 argument passed to the watched function.
  float f1 = 0.0f;
  // The final f1 value written to the guest context (original + injected).
  float applied_f1 = 0.0f;
  // The yaw injected into f1 by the experimental synchronization.
  float injected_yaw = 0.0f;
  // The unapplied native yaw pending delivery before clamping.
  float pending_yaw = 0.0f;
  // Whether experimental synchronization was active for this call.
  bool sync_active = false;
  // The return address of the call, so the caller of the builder is known.
  uint32_t caller = 0;
  // The start address of the function that holds the return address.
  uint32_t caller_function = 0;
  // Reports whether the basis changed inside the builder.
  bool changed = false;
  float before[12] = {};
  float after[12] = {};
};

struct DirectionEvent {
  uint64_t time_us = 0;
  const char* source = "";
  uint32_t actor = 0;
  uint32_t orientation = 0;
  // The raw word at actor+1752. The field is class specific, so the value is
  // only an observation and is never used as a pointer.
  uint32_t actor_1752 = 0;
  // The gate byte at the +1840 of the gate object. The value is -1 when the
  // byte was not observed at that phase.
  int32_t gate_post = -1;
  int32_t gate_branch = -1;
  uint32_t state = 0;
  float direction[3] = {};
  uint64_t packed_xy = 0;
  uint64_t packed_z = 0;
  float delta = 0.0f;
  float yaw_rate = 0.0f;
  float pitch_rate = 0.0f;
};

struct EntityEvent {
  uint64_t time_us = 0;
  uint32_t entity = 0;
  uint32_t vtable = 0;
  uint32_t builder = 0;
  uint32_t updater = 0;
  float fields[64] = {};
};

// The camera transform of the title before the native camera writes its own
// rotation into it, and the transform after that write.
struct GuestEvent {
  uint64_t time_us = 0;
  float yaw = 0.0f;
  float pitch = 0.0f;
  float written_yaw = 0.0f;
  float written_pitch = 0.0f;
  float dx = 0.0f;
  float dy = 0.0f;
};

// The camera state of the game: the mode of the camera entity, the angles
// that the guest keeps for the camera and the controller that owns them.
struct StateEvent {
  uint64_t time_us = 0;
  uint32_t entity = 0;
  uint32_t controller = 0;
  uint32_t alternative = 0;
  uint32_t mode = 0;
  uint32_t flag = 0;
  float main_yaw = 0.0f;
  float entity_yaw = 0.0f;
  float entity_scale = 0.0f;
  float entity_target = 0.0f;
  float entity_rate = 0.0f;
  float entity_matrix[16] = {};
  float controller_matrix[8] = {};
  float controller_angles[8] = {};
  float controller_state[8] = {};
  float controller_vector[8] = {};
  float controller_flags[8] = {};
  uint32_t gameplay_entity = 0;
  uint32_t gameplay_vtable = 0;
  uint32_t gameplay_slots[8] = {};
  uint32_t camera_slots[8] = {};
  // The transform of the gameplay camera lives at entity+8, its look angles
  // are the yaw at entity+160 and the pitch at entity+164.
  float gameplay_matrix[16] = {};
  float gameplay_yaw = 0.0f;
  float gameplay_pitch = 0.0f;
  // The shared aim target of the guest. The player controller smooths the
  // direction of the player towards it and the camera solver compares it with
  // the camera target of the controller.
  float aim_target[4] = {};
  // The whole controller block of the camera, so the look state that the
  // guest keeps for the camera can be found without guessing an offset.
  float controller_block[kControllerBlockFloats] = {};
};

// Base offset of the controller block that the probe records.
inline constexpr uint32_t kControllerBlockBase = 224;

// Number of virtual method slots of the actor class that the probe records.
inline constexpr size_t kActorVtableSlots = 64;

// Number of virtual method slots of the manager class that the probe records.
inline constexpr size_t kManagerVtableSlots = 48;

// Number of floats of the orientation block of the actor that the probe
// records. The block starts at actor+160.
inline constexpr size_t kActorOrientationFloats = 16;

// The state of the actor controller of the player character.
//
// The manager of the character owns the look input of the player. It keeps
// the accumulated look angle at manager+4536 and the eased look angle at
// manager+112. The actor controller of the manager keeps the yaw that the
// actor turns towards at actor+24 and the eased facing of the actor at
// actor+96.
struct ActorEvent {
  uint64_t time_us = 0;
  uint32_t actor = 0;
  uint32_t manager = 0;
  uint32_t entity = 0;
  uint32_t state = 0;
  uint32_t vtable = 0;
  uint32_t facing_updates = 0;
  float target_yaw = 0.0f;
  float facing = 0.0f;
  float look_eased = 0.0f;
  float look_accum = 0.0f;
  float look_prev = 0.0f;
  float look_rate = 0.0f;
  float look_sensitivity = 0.0f;
  float look_ease_min = 0.0f;
  float look_ease_max = 0.0f;
  float look_negative = 0.0f;
  float look_negative_scale = 0.0f;
  float look_scale = 0.0f;
  float gate = 0.0f;
  float camera_yaw = 0.0f;
  float camera_pitch = 0.0f;
  float delivered_axis_x = 0.0f;
  float delivered_axis_y = 0.0f;
  uint64_t delivered_axis_time_us = 0;
  uint32_t character_object = 0;
  uint32_t character_vtable = 0;
  float character_look[5] = {};
  // The orientation block of the actor and the yaw that the actor keeps
  // beside it, so the facing of the actor can be compared with the
  // orientation of the actor and with the camera of the game.
  float orientation[kActorOrientationFloats] = {};
  float yaw = 0.0f;
  // The transform of the entity of the character. The manager of the player
  // owns the look input, so the entity that it owns belongs to the player.
  float entity_matrix[16] = {};
  float entity_yaw = 0.0f;
  uint32_t slots[kActorVtableSlots] = {};
  uint32_t manager_vtable = 0;
  uint32_t manager_slots[kManagerVtableSlots] = {};
};

// Reports whether the probe writes its output files.
bool Enabled();

// Microseconds since the process started, shared by every record.
uint64_t NowMicroseconds();

// Number of camera updates that the probe recorded.
uint64_t CameraUpdateCount();

// Records one camera axis read of the native mouse path.
void RecordAxis(const AxisEvent& event);

// Records one camera update with the guest camera matrix.
void RecordCamera(const CameraEvent& event);

// Records the camera entity that owns the camera matrix.
void RecordEntity(const EntityEvent& event);

// Records the camera state of the game.
void RecordState(const StateEvent& event);

// Reports whether the actor diagnostics write their rows.
bool ActorEnabled();

void RecordDeliveredLookAxis(uint32_t index, float value, uint64_t time_us);

bool PlayerIdentityReady();

void CharacterSyncConsumerInvalidate(uint64_t min_generation);

// The actor identity of the player, stored when the player identity becomes
// ready. Zero when not ready.
uint32_t PlayerActor();

// Reports whether the character of the player is in the world. The update of
// the actor controller only runs while the character is in the gameplay, so
// the first actor row is the readiness of the game.
bool CharacterReady();

// Reports how many times the update of the actor controller ran. A character
// in the world is updated in every frame, so the count grows quickly. The
// count separates a real character from a character of the title, which is
// updated a few times only.
uint32_t ActorUpdateCount();

// Records one update of the actor controller of a character.
void RecordActor(const ActorEvent& event);

// Reads the actor controller of a character and records its state.
void RecordActorState(const uint8_t* base, uint32_t actor);

// Counts the calls of the facing update of the actor.
uint32_t ActorFacingUpdateCount();

// Counts one call of the facing update of the actor.
void RecordActorFacingUpdate();

// The actor controller of the last actor update.
uint32_t ActorPointer();

// Reads the target yaw of an actor controller.
float LoadActorYaw(const uint8_t* base, uint32_t actor);

// Reads a pointer of the guest.
uint32_t LoadActorPointer(const uint8_t* base, uint32_t address);

// Records a change of the target yaw of the actor controller.
void RecordActorYawChange(const char* scope, uint32_t actor, float before, float after);

// Reads the target yaw of the actor controller before a call. The value is
// returned to EndActorYawWatch, which records a change of the field.
float BeginActorYawWatch(const uint8_t* base);

// Records a change of the target yaw of the actor controller after a call.
void EndActorYawWatch(const uint8_t* base, float before, const char* scope);

// Records one pointer move that the host delivered to the input system.
void RecordInject(const InjectEvent& event);

void RecordOrientation(const OrientationEvent& event);

void RecordDirection(const DirectionEvent& event);

// Records the camera transform of the title before the native camera writes
// its own rotation into it.
void RecordGuest(const GuestEvent& event);

// Reads the guest camera matrix and the frame step and records them.
void RecordCameraUpdate(const uint8_t* base);

// Resolves the camera entity of the main game object and records its state.
void RecordCameraEntity(const uint8_t* base, uint32_t main_object);

// Records the camera state of the game.
void RecordCameraState(const uint8_t* base, uint32_t main_object);

}  // namespace ironman::camera_probe
