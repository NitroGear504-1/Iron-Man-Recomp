#include "native_camera_probe.h"
#include "runtime/gameplay_replay.h"

#include "generated/default/IronMan_funcs.h"
#include "native_camera_control.h"
#include "runtime/flight_steering.h"
#include "runtime/tick_clock.h"

#include <rex/logging/log_category.h>
#include <rex/ppc/call.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/platform.h>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#endif

namespace {

constexpr uint32_t kCameraMatrixAddress = 0x82924A90;
constexpr uint32_t kFrameDeltaAddress = 0x8282BBF8;
constexpr uint32_t kAimTargetAddress = 0x82922A40;
constexpr size_t kMaxCameraRows = 60000;
constexpr size_t kMaxAxisRows = 60000;
constexpr size_t kMaxInjectRows = 20000;
constexpr size_t kMaxEntityRows = 60000;
constexpr size_t kMaxGuestRows = 60000;
constexpr size_t kMaxStateRows = 60000;
constexpr size_t kMaxActorRows = 60000;
constexpr size_t kEntityFieldCount = 64;
constexpr auto kMaxDuration = std::chrono::seconds(600);

// R2E-4A: read-only animation investigation, independent of character sync.
// Startup opt-in; the disabled path does not sample guest state or take locks.
bool AnimationEnabled() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_ANIMATION_PROBE").value_or("") == "1";
  return enabled;
}

bool AttackAnimationProbeEnabled() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_ATTACK_ANIMATION_PROBE").value_or("") == "1";
  return enabled;
}
bool PitchProbeEnabled() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_PITCH_PROBE").value_or("") == "1";
  return enabled;
}

bool ChestBeamProbeEnabled() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_CHEST_BEAM_PROBE").value_or("") == "1";
  return enabled;
}

bool FlightLookProbeEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_FLIGHT_LOOK_PROBE").value_or("") == "1";
  return enabled;
}

ironman::FlightPitch FlightPitchOption() {
  return ironman::host_flight_pitch.load(std::memory_order_relaxed);
}

bool MovementProbeEnabled() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_MOVEMENT_PROBE").value_or("") == "1";
  return enabled;
}

bool MovementPhysicsProbeEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_MOVEMENT_PHYSICS_PROBE").value_or("") == "1";
  return enabled && MovementProbeEnabled();
}

constexpr uint32_t kAnimationActorOffsets[] = {
    32, 36, 40, 48, 52, 56, 136, 364, 368, 372, 376, 528, 532, 536};
constexpr uint32_t kAnimationCharacterOffsets[] = {200, 204, 208, 212, 216, 220, 224, 228, 240, 244};

// The counts of the facing update of the actor. The guest calls it in the
// states of the actor that turn it, so the count tells whether the turn of
// the actor ran in a frame.
std::atomic<uint32_t> g_facing_updates{0};

// Experimental character rotation synchronization (R2C-2A.2).
// Tracks the unapplied native yaw that has not yet been delivered to the
// actor orientation writer sub_822E8FD0. The baseline is (re)initialized on
// first observation, on actor changes, and on intent resets detected through
// the generation counter, so stale yaw is never replayed after a reset.
// Consumer state is protected by character_consumer_mutex so concurrent
// hook invocations cannot corrupt it. The baseline is invalidated on
// identity loss, actor changes, and intent generation changes, but not
// merely because an unrelated guest function call occurs.
constexpr float kCharacterYawBound = 0.0968f;

bool CharacterSyncEnabled() {
  return rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_CHARACTER_SYNC")
      .value_or("") == "1";
}

float character_consumer_baseline = 0.0f;
float character_consumer_consumed = 0.0f;
uint64_t character_consumer_generation = 0;
uint32_t character_consumer_actor = 0;
bool character_consumer_initialized = false;
uint64_t character_consumer_min_generation = 0;
std::mutex character_consumer_mutex;

struct ReferenceGuestTransition {
  uint32_t actor = 0, caller = 0, requested = 0, before = 0, after = 0;
  float yaw_before = 0.0f, yaw_after = 0.0f;
  uint32_t property_object = 0, property_getter = 0, property_target = 0;
};

void WriteReferenceLifecycle(const char* event, const char* phase,
    const ironman::camera_control::NativeCameraDiagnosticState* camera = nullptr,
    const ironman::camera_control::NativeYawIntent* intent = nullptr,
    const ReferenceGuestTransition* transition = nullptr);

void CharacterSyncConsumerInit(const ironman::camera_control::NativeYawIntent& intent,
                               uint32_t actor, const char* reason) {
  // Caller must hold character_consumer_mutex.
  character_consumer_baseline = intent.yaw;
  character_consumer_consumed = 0.0f;
  character_consumer_generation = intent.generation;
  character_consumer_actor = actor;
  character_consumer_initialized = true;
  WriteReferenceLifecycle(reason, "after", nullptr, &intent);
}

// The character of the player is in the world. The update of the actor
// controller only runs in the gameplay, so the first actor row sets this.
std::atomic<bool> g_character_ready{false};

// The number of actor rows that the update of the actor controller wrote. A
// character that is in the world is updated in every frame, so the count
// grows quickly; a character of the title is updated a few times only.
std::atomic<uint32_t> g_actor_updates{0};

std::atomic<uint32_t> g_player_manager{0};
std::atomic<uint32_t> g_player_actor{0};
std::atomic<uint32_t> g_player_character{0};
std::atomic<uint32_t> g_player_entity{0};
std::atomic<bool> g_player_identity_ready{false};
std::atomic<uint64_t> g_player_identity_revision{0};
std::atomic<uint64_t> g_context_normal_yaw_calls{0}, g_context_normal_pitch_calls{0};
std::atomic<uint64_t> g_context_flight_calls{0};

// Sparse lifecycle observations share the movement opt-in, but use a separate
// output lock/file. Never call a camera getter or acquire the main probe mutex
// here. Caller holds consumer (and optionally camera); output has no reverse
// lock path. No file, timestamps or additional locks when disabled.
void WriteReferenceLifecycle(const char* event, const char* phase,
    const ironman::camera_control::NativeCameraDiagnosticState* camera,
    const ironman::camera_control::NativeYawIntent* intent,
    const ReferenceGuestTransition* transition) {
  if (!MovementProbeEnabled()) return;
  static std::mutex output_mutex;
  static std::ofstream output;
  static bool attempted = false;
  static size_t rows = 0;
  static uint64_t start_us = 0;
  std::lock_guard lock(output_mutex);
  const uint64_t time_us = ironman::camera_probe::NowMicroseconds();
  if (!attempted) {
    attempted = true;
    start_us = time_us;
    const auto path = rex::platform::GetEnvironmentValue("IRONMAN_CAMERA_PROBE_FILE");
    if (!path || path->empty()) return;
    output.open(*path + ".lifecycle.csv", std::ios::binary | std::ios::trunc);
    output << std::setprecision(17)
        << "time_us,event,phase,camera_valid,intent_valid,owner,generation,sample,intent_yaw,"
           "look_yaw,reference_yaw,reference_actor,reference_controller,has_reference,"
           "player_actor,identity_ready,consumer_actor,consumer_generation,consumer_baseline,"
           "consumer_consumed,consumer_initialized,min_generation,guest_valid,guest_actor,"
           "guest_caller,requested_state,state_before,state_after,look_yaw_before,look_yaw_after,"
           "identity_revision,property_object,property_getter,property_target\n";
  }
  if (!output.is_open() || rows >= 20000 || time_us - start_us > 600000000) return;
  const auto observed = camera ? camera->intent : intent ? *intent
      : ironman::camera_control::NativeYawIntent{};
  const float missing = std::numeric_limits<float>::quiet_NaN();
  output << time_us << ',' << event << ',' << phase << ',' << bool(camera) << ','
      << bool(camera || intent) << ',' << static_cast<unsigned>(observed.ownership) << ','
      << observed.generation << ',' << observed.sample << ',' << observed.yaw << ','
      << (camera ? camera->look_yaw : missing) << ','
      << (camera ? camera->reference_yaw : missing) << ','
      << (camera ? camera->reference_actor : 0) << ','
      << (camera ? camera->reference_controller : 0) << ','
      << (camera && camera->has_reference) << ','
      << g_player_actor.load(std::memory_order_acquire) << ','
      << g_player_identity_ready.load(std::memory_order_acquire) << ','
      << character_consumer_actor << ',' << character_consumer_generation << ','
      << character_consumer_baseline << ',' << character_consumer_consumed << ','
      << character_consumer_initialized << ',' << character_consumer_min_generation << ','
      << bool(transition) << ',' << (transition ? transition->actor : 0) << ','
      << (transition ? transition->caller : 0) << ',' << (transition ? transition->requested : 0) << ','
      << (transition ? transition->before : 0) << ',' << (transition ? transition->after : 0) << ','
      << (transition ? transition->yaw_before : missing) << ','
      << (transition ? transition->yaw_after : missing) << ','
      << g_player_identity_revision.load(std::memory_order_acquire) << ','
      << (transition ? transition->property_object : 0) << ','
      << (transition ? transition->property_getter : 0) << ','
      << (transition ? transition->property_target : 0) << '\n';
  ++rows;
  output.flush();
}

std::atomic<float> g_delivered_axis_x{0.0f};
std::atomic<float> g_delivered_axis_y{0.0f};
std::atomic<uint64_t> g_delivered_axis_time_us{0};

std::chrono::steady_clock::time_point Origin() {
  static const std::chrono::steady_clock::time_point origin = std::chrono::steady_clock::now();
  return origin;
}

struct Probe {
  std::mutex mutex;
  std::ofstream camera;
  std::ofstream axis;
  std::ofstream inject;
  std::ofstream entity;
  std::ofstream guest;
  std::ofstream controller;
  std::ofstream state;
  std::ofstream actor;
  std::ofstream actor_yaw;
  std::ofstream orientation;
  std::ofstream direction;
  std::ofstream animation;
  std::ofstream pitch;
  std::ofstream flight;
  std::ofstream movement;
  std::ofstream chest_beam;
  size_t chest_beam_rows = 0, chest_beam_commands = 0, chest_beam_samples = 0;
  size_t camera_rows = 0;
  size_t axis_rows = 0;
  size_t inject_rows = 0;
  size_t entity_rows = 0;
  size_t guest_rows = 0;
  size_t controller_rows = 0;
  size_t state_rows = 0;
  size_t actor_rows = 0;
  size_t actor_yaw_rows = 0;
  size_t orientation_rows = 0;
  size_t direction_rows = 0;
  size_t animation_rows = 0;
  size_t pitch_rows = 0;
  size_t flight_rows = 0;
  size_t movement_rows = 0;
  uint64_t pitch_camera_time_us = 0;
  uint32_t pitch_camera_sequence = 0;
  float pitch_camera_angle = 0.0f;
  std::atomic<uint32_t> actor_pointer{0};
  uint32_t sequence = 0;
  bool ready = false;
  bool expired = false;
};

Probe& Global() {
  static Probe probe;
  return probe;
}

void OpenFiles(Probe& probe) {
  const auto path = rex::platform::GetEnvironmentValue("IRONMAN_CAMERA_PROBE_FILE");
  if (!path || path->empty()) {
    return;
  }
  const std::string base = *path;
  if (ChestBeamProbeEnabled()) {
    probe.chest_beam.open(base + ".chest-beam.csv", std::ios::binary | std::ios::trunc);
    if (probe.chest_beam) {
      probe.chest_beam << "time_us,entry_us,event,actor,manager,entity,revision,generation,"
                          "state,mode,override,caller,label,behavior_before,behavior,value,detail\n";
      probe.chest_beam.flush();
    } else {
      REXLOG_INFO("IronMan: could not open ChestBeam phase probe output.");
    }
  }
  probe.camera.open(base + ".camera.csv", std::ios::binary | std::ios::trunc);
  probe.axis.open(base + ".axis.csv", std::ios::binary | std::ios::trunc);
  probe.inject.open(base + ".inject.csv", std::ios::binary | std::ios::trunc);
  probe.entity.open(base + ".entity.csv", std::ios::binary | std::ios::trunc);
  probe.guest.open(base + ".guest.csv", std::ios::binary | std::ios::trunc);
  probe.controller.open(base + ".controller.csv", std::ios::binary | std::ios::trunc);
  probe.state.open(base + ".state.csv", std::ios::binary | std::ios::trunc);
  probe.actor.open(base + ".actor.csv", std::ios::binary | std::ios::trunc);
  probe.actor_yaw.open(base + ".actoryaw.csv", std::ios::binary | std::ios::trunc);
  probe.orientation.open(base + ".orientation.csv", std::ios::binary | std::ios::trunc);
  probe.direction.open(base + ".direction.csv", std::ios::binary | std::ios::trunc);
  if (!probe.camera.is_open() || !probe.axis.is_open() || !probe.inject.is_open() ||
      !probe.entity.is_open() || !probe.guest.is_open() || !probe.controller.is_open() ||
      !probe.state.is_open() || !probe.actor.is_open() || !probe.actor_yaw.is_open() ||
      !probe.orientation.is_open() || !probe.direction.is_open()) {
    REXLOG_INFO("IronMan: camera probe could not open its output files.");
    return;
  }
  probe.camera << "time_us,sequence,delta,m0,m1,m2,m3,m4,m5,m6,m7,m8,m9,m10,m11,m12,m13,m14,m15\n";
  probe.axis << "time_us,index,device,caller,guest,native,result,motion_x,motion_y,opened\n";
  probe.inject << "time_us,label,dx,dy\n";
  probe.entity << "time_us,entity,vtable,builder,updater";
  for (size_t index = 0; index < kEntityFieldCount; ++index) {
    probe.entity << ",f" << index;
  }
  probe.entity << '\n';
  probe.guest << "time_us,yaw,pitch,written_yaw,written_pitch,dx,dy\n";
  probe.controller << "time_us,entity,controller";
  for (size_t index = 0; index < ironman::camera_probe::kControllerBlockFloats; ++index) {
    probe.controller << ",c" << (ironman::camera_probe::kControllerBlockBase + 4 * index);
  }
  probe.controller << '\n';
  probe.state << "time_us,entity,controller,alternative,mode,flag,main_yaw,entity_yaw,entity_scale,"
                 "entity_target,entity_rate";
  for (size_t index = 0; index < 16; ++index) {
    probe.state << ",em" << index;
  }
  for (size_t index = 0; index < 8; ++index) {
    probe.state << ",cm" << index;
  }
  for (size_t index = 0; index < 8; ++index) {
    probe.state << ",ca" << index;
  }
  for (size_t index = 0; index < 8; ++index) {
    probe.state << ",cs" << index;
  }
  for (size_t index = 0; index < 8; ++index) {
    probe.state << ",cv" << index;
  }
  for (size_t index = 0; index < 8; ++index) {
    probe.state << ",cf" << index;
  }
  probe.state << ",gameplay_entity,gameplay_vtable";
  for (size_t index = 0; index < 8; ++index) {
    probe.state << ",gs" << index;
  }
  for (size_t index = 0; index < 8; ++index) {
    probe.state << ",cs_slot" << index;
  }
  for (size_t index = 0; index < 16; ++index) {
    probe.state << ",gm" << index;
  }
  probe.state << ",gameplay_yaw,gameplay_pitch";
  for (size_t index = 0; index < 4; ++index) {
    probe.state << ",at" << index;
  }
  probe.state << '\n';
  probe.actor << "time_us,actor,manager,entity,state,vtable,facing_updates,target_yaw,facing,"
                 "look_eased,look_accum,look_prev,look_rate,look_sensitivity,look_ease_min,"
                 "look_ease_max,look_negative,look_negative_scale,look_scale,gate,camera_yaw,"
                 "camera_pitch,delivered_axis_x,delivered_axis_y,delivered_axis_time_us,"
                 "character_object,character_vtable";
  for (size_t index = 0; index < ironman::camera_probe::kActorOrientationFloats; ++index) {
    probe.actor << ",orient" << index;
  }
  probe.actor << ",yaw";
  for (size_t index = 0; index < 5; ++index) {
    probe.actor << ",character_look" << (200 + 4 * index);
  }
  for (size_t index = 0; index < 16; ++index) {
    probe.actor << ",em" << index;
  }
  probe.actor << ",entity_yaw";
  for (size_t index = 0; index < ironman::camera_probe::kActorVtableSlots; ++index) {
    probe.actor << ",slot" << index;
  }
  probe.actor << ",manager_vtable";
  for (size_t index = 0; index < ironman::camera_probe::kManagerVtableSlots; ++index) {
    probe.actor << ",mslot" << index;
  }
  probe.actor << '\n';
  probe.actor_yaw << "time_us,scope,actor,before,after\n";
  probe.orientation << "time_us,exit_time_us,scope,matrix,actor,caller,caller_function,changed,f1,applied_f1,injected_yaw,pending_yaw,sync_active";
  for (size_t index = 0; index < 12; ++index) {
    probe.orientation << ",before" << index;
  }
  for (size_t index = 0; index < 12; ++index) {
    probe.orientation << ",after" << index;
  }
  probe.orientation << '\n';
  probe.direction << "time_us,source,actor,orientation,actor_1752,gate_post,gate_branch,"
                   "state,direction_x,direction_y,direction_z,packed_xy,packed_z,delta,yaw_rate,"
                   "pitch_rate\n";
  probe.direction.flush();
  if (AnimationEnabled()) {
    probe.animation.open(base + ".animation.csv", std::ios::binary | std::ios::trunc);
    if (probe.animation.is_open()) {
      probe.animation << "time_us,scope,actor,manager,character,animation_object,caller,parameter,value,"
                         "ownership,intent_generation,intent_sample,actor_state,actor_mode,"
                         "basis_yaw,camera_yaw,camera_pitch,look_eased,look_accum,look_prev,look_rate";
      for (const uint32_t offset : kAnimationActorOffsets) {
        probe.animation << ",actor" << offset;
      }
      // Raw words preserve integer flags as well as float-valued fields.
      for (const uint32_t offset : kAnimationCharacterOffsets) {
        probe.animation << ",character_raw" << offset;
      }
      probe.animation << '\n';
      probe.animation.flush();
    } else {
      REXLOG_INFO("IronMan: animation probe could not open its output file.");
    }
  }
  if (PitchProbeEnabled()) {
    probe.pitch.open(base + ".pitch.csv", std::ios::binary | std::ios::trunc);
    if (probe.pitch.is_open()) {
      probe.pitch << std::setprecision(17)
                  << "time_us,exit_time_us,actor,manager,character,caller,mode,ownership,generation,"
                     "entry_dt,entry_scale,input_z,config_scale,config_invert,pitch_gain,"
                     "expected_f27,retained_f27,retained_dt,yaw_seen,callee_preserved,hook_preserved,"
                     "basis_pointer_ok,actor_pointer_ok,gate_valid,gate_s,gate_high,gate_low,"
                     "predicted_theta,predicted_skip,builder_calls,builder_theta,theta_matches,"
                     "axis_x,axis_y,axis_z,right_x,right_y,right_z,"
                     "pitch_before,pitch_after,look_pitch_exit,camera_time_us,camera_sequence,"
                     "camera_age_us,camera_pitch,adjusted_mismatch";
      for (const char* phase : {"entry", "callee_exit", "hook_exit"}) {
        for (unsigned reg = 26; reg <= 31; ++reg) {
          probe.pitch << ',' << phase << "_f" << reg << "_bits";
        }
      }
      probe.pitch << ",experiment_enabled,experiment_status,target_generation,target_sample,"
                     "target_age_us,native_pitch_target,guest_pitch_target,look_pitch_at_boundary,"
                     "step_bound,experimental_theta,adapted_f27,final_theta,final_skip,"
                     "final_theta_matches,target_error_exit,adapted_f27_bits,caller_retained_preserved,"
                     "outer_caller,entry_flag6,entry_actor_mode,airborne_support_function,"
                     "airborne_support460,airborne_support500,airborne_qualified,airborne_enabled,"
                     "landing_outer,landing_support_function,landing_support460,landing_support500,landing_qualified,landing_enabled,chest_beam_qualified,boost_qualified\n";
      probe.pitch.flush();
    } else {
      REXLOG_INFO("IronMan: pitch probe could not open its output file.");
    }
  }
  if (FlightLookProbeEnabled()) {
    probe.flight.open(base + ".flight.csv", std::ios::binary | std::ios::trunc);
    if (probe.flight.is_open()) {
      probe.flight << std::setprecision(17)
          << "time_us,exit_time_us,actor,caller,generation,dt,scale,enabled,boundary_seen,"
             "callee_preserved,abi_valid,caller_retained_preserved,request_seen,request_generation,"
             "request_epoch,request_age_us,input_x,input_y,input_z,invert_x,invert_z,"
             "native_x,native_z,final_x,final_z,adapted,target_damp_calls,manual_damp_calls,"
             "relative_before_x,relative_before_z,relative_after_x,relative_after_z,"
             "look2240,look2241,look2242,look2243,look2244,look2245,look2246,look2247,look2248,"
             "steer_z,steer_invert_z,body_forward_y_before,body_forward_y_after,"
             "guest_tick,steer_override,steer_damper_z\n";
      probe.flight.flush();
    }
  }
  if (MovementProbeEnabled()) {
    probe.movement.open(base + ".movement.csv", std::ios::binary | std::ios::trunc);
    if (probe.movement.is_open()) {
      probe.movement << std::setprecision(17)
          << "time_us,exit_time_us,dt,actor,manager,entity,actor_vtable,manager_vtable,entity_vtable,"
             "character,state_before,state_after,mode_before,mode_after,override_before,identity_after,"
             "position_getter,matrix_getter,position_ptr,matrix_ptr,position_valid,matrix_valid,"
             "poll_time_us,poll_age_us,poll_device,poll_user,poll_status,poll_packet,buttons,"
             "left_x,left_y,right_x,right_y,ground_calls,ground_time_us,ground_caller,ground_mode,"
             "ground_flag140,ground_scale568,ground_scale572,ground_scale576,ground_scale592,ground_scale596,"
             "yaw_calls,original_yaw_sum,injected_yaw_sum,pitch_calls,pitch_status,pitch_correction_sum";
      for (const char* phase : {"before", "after"}) {
        probe.movement << ',' << phase << "_owner," << phase << "_generation,"
            << phase << "_sample," << phase << "_intent_yaw," << phase << "_look_yaw,"
            << phase << "_reference_yaw," << phase << "_reference_actor,"
            << phase << "_reference_controller," << phase << "_has_reference,"
            << phase << "_consumer_actor," << phase << "_consumer_generation,"
            << phase << "_consumer_baseline," << phase << "_consumer_consumed,"
            << phase << "_consumer_initialized";
      }
      for (const auto& field : {std::pair{"input", 3}, {"ground_input", 3},
             {"ground_basis", 9}, {"ground_world", 3}, {"look_before", 9},
             {"look_after", 9}, {"entity_basis", 9}, {"camera_basis", 9},
             {"position_before", 3}, {"position_after", 3}, {"displacement", 3}}) {
        for (int i = 0; i < field.second; ++i) probe.movement << ',' << field.first << i;
      }
      probe.movement << ",interval_valid,interval_start_us,interval_elapsed_us,previous_state,"
                        "previous_mode,previous_generation,previous_left_x,previous_left_y,"
                        "previous_ground_calls";
      for (const char* field : {"previous_input", "previous_world", "interval_displacement"}) {
        for (unsigned i = 0; i < 3; ++i) probe.movement << ',' << field << i;
      }
      probe.movement << ",merged_lt,merged_rt,device_lt,device_rt,vertical_input_after,velocity_y\n";
      probe.movement.flush();
    } else {
      REXLOG_INFO("IronMan: movement probe could not open its output file.");
    }
  }
  probe.ready = true;
  REXLOG_INFO("IronMan: camera probe writing {}", base);
}

float LoadGuestFloat(const uint8_t* base, uint32_t address) {
  uint32_t bits;
  std::memcpy(&bits, base + address, sizeof(bits));
  return std::bit_cast<float>(std::byteswap(bits));
}

uint32_t LoadGuestU32(const uint8_t* base, uint32_t address) {
  uint32_t bits;
  std::memcpy(&bits, base + address, sizeof(bits));
  return __builtin_bswap32(bits);
}

uint8_t LoadGuestU8(const uint8_t* base, uint32_t address) {
  uint8_t value = 0;
  std::memcpy(&value, base + address, 1);
  return value;
}

// INPUT-02A: observations only. Capture the result of an EXISTING input query;
// never poll input again or consume motion. The merged pad does not identify
// which physical key/device contributed a value.
struct MovementPadSample {
  uint64_t time_us = 0;
  uint32_t device = 0, user = 0, status = 0, packet = 0;
  uint16_t buttons = 0;
  uint8_t lt = 0, rt = 0;
  int16_t left_x = 0, left_y = 0, right_x = 0, right_y = 0;
};
std::mutex movement_pad_mutex;
MovementPadSample movement_pad;

uint16_t MovementU16(const uint8_t* base, uint32_t address) {
  uint16_t bits;
  std::memcpy(&bits, base + address, sizeof(bits));
  return std::byteswap(bits);
}

// Resolve only a proven two-instruction pure field accessor. This avoids both
// calling guest code for diagnostics and assuming a player entity layout.
// Unsupported getters yield missing data, never a guessed entity transform.
uint32_t MovementEntityField(const uint8_t* base, uint32_t entity, uint32_t slot,
                             uint32_t& getter) {
  getter = 0;
  if (!entity || (entity & 3)) return 0;
  const uint32_t vtable = LoadGuestU32(base, entity);
  if (vtable < 0x82000400 || vtable + slot + 4 > 0x820C697C || (vtable & 3)) return 0;
  getter = LoadGuestU32(base, vtable + slot);
  if (getter < 0x82100000 || getter > 0x82733BF4 || (getter & 3) ||
      LoadGuestU32(base, getter + 4) != 0x4E800020) return 0;  // blr
  const uint32_t opcode = LoadGuestU32(base, getter);
  const int32_t offset = int16_t(opcode & 0xFFFF);
  if (offset < 0 || offset > 4096 || uint64_t(entity) + offset + 64 > UINT32_MAX) return 0;
  uint32_t field = entity + offset;
  if ((opcode & 0xFFFF0000) == 0x80630000) field = LoadGuestU32(base, field); // lwz r3,d(r3)
  else if ((opcode & 0xFFFF0000) != 0x38630000) return 0; // addi r3,r3,d
  return field >= 0x10000 && field <= UINT32_MAX - 64 && !(field & 3) ? field : 0;
}

bool MovementBasis(const uint8_t* base, uint32_t address, float* values) {
  bool valid = address != 0;
  for (unsigned i = 0; i < 9; ++i) {
    values[i] = address ? LoadGuestFloat(base, address + (i / 3) * 16 + (i % 3) * 4)
                        : std::numeric_limits<float>::quiet_NaN();
    valid &= std::isfinite(values[i]);
  }
  return valid;
}

struct MovementEntitySample {
  uint32_t position_getter = 0, matrix_getter = 0, position_ptr = 0, matrix_ptr = 0;
  bool position_valid = false, matrix_valid = false;
  float position[3] = {}, basis[9] = {};
  void Read(const uint8_t* base, uint32_t entity) {
    position_ptr = MovementEntityField(base, entity, 72, position_getter);
    matrix_ptr = MovementEntityField(base, entity, 64, matrix_getter);
    position_valid = position_ptr != 0;
    for (unsigned i = 0; i < 3; ++i) {
      position[i] = position_ptr ? LoadGuestFloat(base, position_ptr + 4 * i)
                                : std::numeric_limits<float>::quiet_NaN();
      position_valid &= std::isfinite(position[i]);
    }
    matrix_valid = MovementBasis(base, matrix_ptr, basis);
  }
};

// INPUT-02C.2A: observe the verified player's root-motion -> proxy path. These
// are typed reads for the captured entity class, not generic entity offsets.
// No guest callbacks, input polls, camera/consumer locks or guest writes.
class MovementPhysicsScope {
 public:
  enum class Object { kActor, kEntity, kProxy };
  MovementPhysicsScope(const PPCContext& ctx, const uint8_t* base,
      const char* scope, Object object, double dt, uint32_t detail = 0,
      uint32_t vector = 0) : base_(base), scope_(scope), dt_(dt), detail_(detail),
      caller_(uint32_t(ctx.lr)) {
    if (!MovementPhysicsProbeEnabled() || !ironman::camera_probe::Enabled() ||
        !ironman::camera_probe::ActorEnabled()) return;
    revision_ = g_player_identity_revision.load(std::memory_order_acquire);
    actor_ = g_player_actor.load(std::memory_order_acquire);
    manager_ = g_player_manager.load(std::memory_order_acquire);
    entity_ = g_player_entity.load(std::memory_order_acquire);
    if (!Identity()) return;
    // Verified retail vtable: getters 64/72/96/224/228 and setter 100 resolve
    // to 822156E8/822156F0/82215748/8221A628/822DAAD0/82218BE8.
    if (LoadGuestU32(base_, entity_) != 0x820AB310) return;
    proxy_ = LoadGuestU32(base_, entity_ + 644);
    if (!Data(proxy_, 180)) return;
    const uint32_t expected = object == Object::kActor ? actor_ :
        object == Object::kEntity ? entity_ : proxy_;
    if (ctx.r3.u32 != expected) return;
    if (vector && !Data(vector, 16)) return;
    for (unsigned i = 0; i < 3; ++i) argument_[i] = vector ?
        LoadGuestFloat(base_, vector + 4 * i) : std::numeric_limits<float>::quiet_NaN();
    static std::atomic<uint64_t> sequence{0};
    pair_ = sequence.fetch_add(1, std::memory_order_relaxed) + 1;
    Write("before");
  }
  ~MovementPhysicsScope() { if (pair_) Write("after"); }

 private:
  static bool Data(uint32_t address, uint32_t size) {
    return address >= 0x10000 && !(address & 3) &&
        uint64_t(address) + size <= UINT32_MAX;
  }
  bool Identity() const {
    return g_player_identity_ready.load(std::memory_order_acquire) &&
        revision_ == g_player_identity_revision.load(std::memory_order_acquire) &&
        actor_ == g_player_actor.load(std::memory_order_acquire) &&
        manager_ == g_player_manager.load(std::memory_order_acquire) &&
        entity_ == g_player_entity.load(std::memory_order_acquire) &&
        Data(actor_, 756) && Data(manager_, 108) && Data(entity_, 652) &&
        LoadGuestU32(base_, actor_ + 4) == manager_ &&
        LoadGuestU32(base_, manager_ + 104) == actor_ &&
        LoadGuestU32(base_, manager_ + 12) == 1 &&
        LoadGuestU32(base_, manager_ + 28) == entity_;
  }
  void Write(const char* phase) {
    static std::mutex mutex;
    static std::ofstream out;
    static bool attempted = false;
    static size_t rows = 0;
    static uint64_t start_us = 0;
    std::lock_guard lock(mutex);
    const uint64_t now = ironman::camera_probe::NowMicroseconds();
    if (!attempted) {
      attempted = true;
      start_us = now;
      const auto path = rex::platform::GetEnvironmentValue("IRONMAN_CAMERA_PROBE_FILE");
      if (!path || path->empty()) return;
      out.open(*path + ".movement-physics.csv", std::ios::binary | std::ios::trunc);
      out << std::setprecision(17)
          << "time_us,pair,scope,phase,caller,entry_dt,detail,identity_revision,identity_valid,"
             "actor,manager,entity,proxy,state,mode,override,entity_inactive20,entity_skip56,entity_flags72,"
             "entity_flag80,entity_flag88,entity_flag89,entity_contact460,entity_query461,"
             "entity_counter500,animation304,entity_raw312,actor_flag140,actor_flag141,actor_flag608,"
             "actor_raw448,actor_event512,"
             "actor_timer548,actor_gain752,proxy_count100,proxy_count120,proxy_raw132,"
             "proxy_position_ptr,proxy_position_valid";
      for (const char* field : {"argument", "input", "position", "velocity272",
          "root560", "correction432", "proxy_velocity", "proxy_position"})
        for (unsigned i = 0; i < 3; ++i) out << ',' << field << i;
      out << '\n';
    }
    if (!out.is_open() || rows >= 180000 || now - start_us > 600000000) return;
    const bool valid = Identity() && LoadGuestU32(base_, entity_) == 0x820AB310 &&
        LoadGuestU32(base_, entity_ + 644) == proxy_;
    const float missing = std::numeric_limits<float>::quiet_NaN();
    uint32_t position = 0;
    bool position_valid = false;
    if (valid) {
      // Pure accessor chain from sub_825B4EC0: proxy+48 -> object+24 -> +48.
      const uint32_t shape = LoadGuestU32(base_, proxy_ + 48);
      const uint32_t motion = Data(shape, 28) ? LoadGuestU32(base_, shape + 24) : 0;
      if (Data(motion, 64)) position = motion + 48;
      position_valid = position != 0;
      for (unsigned i = 0; i < 3 && position; ++i)
        position_valid &= std::isfinite(LoadGuestFloat(base_, position + 4 * i));
    }
    auto word = [&](uint32_t address) { return valid ? LoadGuestU32(base_, address) : UINT32_MAX; };
    auto byte = [&](uint32_t address) { return valid ? unsigned(base_[address]) : UINT32_MAX; };
    out << now << ',' << pair_ << ',' << scope_ << ',' << phase << ',' << caller_
        << ',' << dt_ << ',' << detail_ << ',' << revision_ << ',' << valid << ','
        << actor_ << ',' << manager_ << ',' << entity_ << ',' << proxy_ << ','
        << word(actor_ + 16) << ',' << word(actor_ + 20) << ',' << word(actor_ + 460)
        << ',' << byte(entity_ + 20) << ',' << word(entity_ + 56) << ',' << word(entity_ + 72)
        << ',' << byte(entity_ + 80) << ',' << byte(entity_ + 88) << ',' << byte(entity_ + 89)
        << ',' << byte(entity_ + 460) << ',' << byte(entity_ + 461)
        << ',' << word(entity_ + 500) << ',' << word(entity_ + 304) << ',' << word(entity_ + 312)
        << ',' << byte(actor_ + 140) << ',' << byte(actor_ + 141) << ',' << byte(actor_ + 608)
        << ',' << word(actor_ + 448) << ',' << word(actor_ + 512)
        << ',' << (valid ? LoadGuestFloat(base_, actor_ + 548) : missing)
        << ',' << (valid ? LoadGuestFloat(base_, actor_ + 752) : missing)
        << ',' << word(proxy_ + 100) << ',' << word(proxy_ + 120) << ',' << word(proxy_ + 132)
        << ',' << position << ',' << position_valid;
    for (float value : argument_) out << ',' << value;
    for (uint32_t address : {actor_ + 32, entity_ + 256, entity_ + 272,
        entity_ + 560, actor_ + 432, proxy_ + 16})
      for (unsigned i = 0; i < 3; ++i)
        out << ',' << (valid ? LoadGuestFloat(base_, address + 4 * i) : missing);
    for (unsigned i = 0; i < 3; ++i)
      out << ',' << (position_valid ? LoadGuestFloat(base_, position + 4 * i) : missing);
    out << '\n';
    if ((++rows & 127) == 0) out.flush();
  }
  const uint8_t* base_;
  const char* scope_;
  double dt_;
  uint32_t detail_, caller_, actor_ = 0, manager_ = 0, entity_ = 0, proxy_ = 0;
  uint64_t revision_ = 0, pair_ = 0;
  float argument_[3] = {};
};

struct MovementConsumerSample {
  uint32_t actor;
  uint64_t generation;
  float baseline, consumed;
  bool initialized;
  static MovementConsumerSample Read() {
    std::lock_guard lock(character_consumer_mutex);
    return {character_consumer_actor, character_consumer_generation,
            character_consumer_baseline, character_consumer_consumed,
            character_consumer_initialized};
  }
};

struct MovementObservation {
  const uint8_t* base = nullptr;
  uint32_t actor = 0, manager = 0, entity = 0, state = 0, mode = 0, override_state = 0;
  uint64_t time_us = 0, ground_time_us = 0;
  double dt = 0.0;
  MovementPadSample pad;
  MovementEntitySample before;
  ironman::camera_control::NativeCameraDiagnosticState camera;
  MovementConsumerSample consumer{};
  float input[3] = {}, look[9] = {}, camera_basis[9] = {};
  unsigned ground_calls = 0, yaw_calls = 0, pitch_calls = 0;
  uint32_t ground_caller = 0, ground_mode = 0, ground_flag140 = 0;
  float ground_input[3] = {}, ground_basis[9] = {}, ground_world[3] = {}, ground_scale[5] = {};
  float original_yaw = 0.0f, injected_yaw = 0.0f, pitch_correction = 0.0f;
  const char* pitch_status = "not_observed";
};
thread_local MovementObservation* g_movement_observation = nullptr;

// Physics may integrate the submitted velocity outside C1640. Pair consecutive
// entry positions with the PREVIOUS entry's input/result as a separate interval.
// Never bridge different identities, storage pointers, nonmonotonic time or a
// gap over 250 ms. This is an observed interval, not a causal physics assertion.
struct MovementIntervalHistory {
  bool valid = false;
  uint32_t actor = 0, manager = 0, entity = 0, position_ptr = 0, state = 0, mode = 0;
  uint64_t time_us = 0, generation = 0;
  int16_t left_x = 0, left_y = 0;
  unsigned ground_calls = 0;
  float position[3] = {}, input[3] = {}, world[3] = {};
};
thread_local MovementIntervalHistory movement_history;

class MovementObservationScope {
 public:
  MovementObservationScope(const PPCContext& ctx, const uint8_t* base)
      : previous_(g_movement_observation) {
    g_movement_observation = nullptr;
    auto& o = observation_;
    o.actor = ctx.r3.u32;
    if (!ironman::camera_probe::ActorEnabled() || !o.actor || !ironman::camera_probe::Enabled()) return;
    o.manager = LoadGuestU32(base, o.actor + 4);
    if (!o.manager || LoadGuestU32(base, o.manager + 12) != 1 ||
        LoadGuestU32(base, o.manager + 104) != o.actor) return;
    o.entity = LoadGuestU32(base, o.manager + 28);
    if (!o.entity) return;
    o.base = base;
    o.time_us = ironman::camera_probe::NowMicroseconds();
    o.dt = ctx.f1.f64;
    o.state = LoadGuestU32(base, o.actor + 16);
    o.mode = LoadGuestU32(base, o.actor + 20);
    o.override_state = LoadGuestU32(base, o.actor + 460);
    o.camera = ironman::camera_control::GetNativeCameraDiagnosticState();
    o.consumer = MovementConsumerSample::Read();
    { std::lock_guard lock(movement_pad_mutex); o.pad = movement_pad; }
    o.before.Read(base, o.entity);
    for (unsigned i = 0; i < 3; ++i) o.input[i] = LoadGuestFloat(base, o.actor + 32 + 4 * i);
    MovementBasis(base, o.actor + 160, o.look);
    MovementBasis(base, kCameraMatrixAddress, o.camera_basis);
    g_movement_observation = &o;
  }

  ~MovementObservationScope() {
    g_movement_observation = previous_;
    const auto& o = observation_;
    if (!o.base || !ironman::camera_probe::Enabled()) return;
    const uint64_t exit_us = ironman::camera_probe::NowMicroseconds();
    const bool identity = LoadGuestU32(o.base, o.actor + 4) == o.manager &&
        LoadGuestU32(o.base, o.manager + 104) == o.actor &&
        LoadGuestU32(o.base, o.manager + 12) == 1 &&
        LoadGuestU32(o.base, o.manager + 28) == o.entity;
    MovementEntitySample after;
    after.Read(o.base, identity ? o.entity : 0);
    const bool position_valid = identity && o.before.position_valid && after.position_valid &&
        after.position_ptr == o.before.position_ptr && after.position_getter == o.before.position_getter;
    float look_after[9];
    MovementBasis(o.base, identity ? o.actor + 160 : 0, look_after);
    const auto camera_after = ironman::camera_control::GetNativeCameraDiagnosticState();
    const auto consumer_after = MovementConsumerSample::Read();
    const auto previous = movement_history;
    const bool interval_valid = position_valid && previous.valid && previous.actor == o.actor &&
        previous.manager == o.manager && previous.entity == o.entity &&
        previous.position_ptr == o.before.position_ptr && previous.time_us < o.time_us &&
        o.time_us - previous.time_us <= 250000;
    movement_history = {position_valid, o.actor, o.manager, o.entity, o.before.position_ptr,
        o.state, o.mode, o.time_us, o.camera.intent.generation, o.pad.left_x, o.pad.left_y, o.ground_calls};
    std::copy(std::begin(o.before.position), std::end(o.before.position), movement_history.position);
    std::copy(std::begin(o.input), std::end(o.input), movement_history.input);
    std::copy(std::begin(o.ground_world), std::end(o.ground_world), movement_history.world);
    // Every source lock was released before acquiring the output mutex.
    Probe& probe = Global();
    std::lock_guard lock(probe.mutex);
    if (!probe.ready || probe.expired || !probe.movement.is_open() || probe.movement_rows >= kMaxActorRows) return;
    auto& out = probe.movement;
    out << o.time_us << ',' << exit_us << ',' << o.dt << ',' << o.actor << ',' << o.manager << ',' << o.entity
        << ',' << LoadGuestU32(o.base, o.actor) << ',' << LoadGuestU32(o.base, o.manager)
        << ',' << (identity ? LoadGuestU32(o.base, o.entity) : 0) << ','
        << (g_player_manager.load(std::memory_order_acquire) == o.manager
                ? g_player_character.load(std::memory_order_acquire) : 0)
        << ',' << o.state << ',' << (identity ? LoadGuestU32(o.base, o.actor + 16) : UINT32_MAX)
        << ',' << o.mode << ',' << (identity ? LoadGuestU32(o.base, o.actor + 20) : UINT32_MAX)
        << ',' << o.override_state << ',' << identity << ',' << o.before.position_getter
        << ',' << o.before.matrix_getter << ',' << o.before.position_ptr << ',' << o.before.matrix_ptr
        << ',' << position_valid << ',' << o.before.matrix_valid << ',' << o.pad.time_us << ','
        << (o.pad.time_us && o.pad.time_us <= o.time_us ? o.time_us - o.pad.time_us : UINT64_MAX)
        << ',' << o.pad.device << ',' << o.pad.user << ',' << o.pad.status << ',' << o.pad.packet
        << ',' << o.pad.buttons << ',' << o.pad.left_x << ',' << o.pad.left_y
        << ',' << o.pad.right_x << ',' << o.pad.right_y << ',' << o.ground_calls
        << ',' << o.ground_time_us << ',' << o.ground_caller << ',' << o.ground_mode << ',' << o.ground_flag140;
    for (const float v : o.ground_scale) out << ',' << v;
    out << ',' << o.yaw_calls << ',' << o.original_yaw << ',' << o.injected_yaw << ',' << o.pitch_calls
        << ',' << o.pitch_status << ',' << o.pitch_correction;
    auto state = [&](const auto& camera, const auto& consumer) {
      out << ',' << (camera.intent.ownership == ironman::camera_control::CameraOwnership::kMouse ? "mouse" : "controller")
          << ',' << camera.intent.generation << ',' << camera.intent.sample << ',' << camera.intent.yaw
          << ',' << camera.look_yaw << ',' << camera.reference_yaw << ',' << camera.reference_actor
          << ',' << camera.reference_controller << ',' << camera.has_reference << ',' << consumer.actor
          << ',' << consumer.generation << ',' << consumer.baseline << ',' << consumer.consumed << ',' << consumer.initialized;
    };
    state(o.camera, o.consumer);
    state(camera_after, consumer_after);
    for (const float v : o.input) out << ',' << v;
    for (const float v : o.ground_input) out << ',' << v;
    for (const float v : o.ground_basis) out << ',' << v;
    for (const float v : o.ground_world) out << ',' << v;
    for (const float v : o.look) out << ',' << v;
    for (const float v : look_after) out << ',' << v;
    for (const float v : o.before.basis) out << ',' << v;
    for (const float v : o.camera_basis) out << ',' << v;
    for (const float v : o.before.position) out << ',' << v;
    for (const float v : after.position) out << ',' << v;
    for (unsigned i = 0; i < 3; ++i)
      out << ',' << (position_valid ? after.position[i] - o.before.position[i]
                                   : std::numeric_limits<float>::quiet_NaN());
    out << ',' << interval_valid << ',' << previous.time_us << ','
        << (interval_valid ? o.time_us - previous.time_us : 0) << ',' << previous.state
        << ',' << previous.mode << ',' << previous.generation << ',' << previous.left_x
        << ',' << previous.left_y << ',' << previous.ground_calls;
    for (const float v : previous.input) out << ',' << v;
    for (const float v : previous.world) out << ',' << v;
    for (unsigned i = 0; i < 3; ++i)
      out << ',' << (interval_valid ? o.before.position[i] - previous.position[i]
                                   : std::numeric_limits<float>::quiet_NaN());
    uint32_t velocity_getter = 0;
    const uint32_t velocity = identity ? MovementEntityField(o.base, o.entity, 96, velocity_getter) : 0;
    out << ',' << unsigned(o.pad.lt) << ',' << unsigned(o.pad.rt)
        << ',' << (o.pad.device ? LoadGuestFloat(o.base, o.pad.device + 72) : 0)
        << ',' << (o.pad.device ? LoadGuestFloat(o.base, o.pad.device + 80) : 0)
        << ',' << (identity ? LoadGuestFloat(o.base, o.actor + 36) : 0)
        << ',' << (velocity ? LoadGuestFloat(o.base, velocity + 4) : std::numeric_limits<float>::quiet_NaN()) << '\n';
    if (++probe.movement_rows % 128 == 0) out.flush();
  }
 private:
  MovementObservation observation_;
  MovementObservation* previous_;
};

uint32_t ResolveEnclosingFunction(uint32_t address) {
  const PPCFuncMapping* best = nullptr;
  for (const PPCFuncMapping* m = kPPCFuncMappings; m->host != nullptr; ++m) {
    if (m->address <= address && (best == nullptr || m->address > best->address)) {
      best = m;
    }
  }
  return best == nullptr ? 0 : static_cast<uint32_t>(best->address);
}

uint32_t ResolveCharacterObject(const uint8_t* base, uint32_t manager) {
  if (manager == 0 || LoadGuestU32(base, manager + 12) != 1) {
    return 0;
  }
  const uint32_t cached_manager = g_player_manager.load(std::memory_order_acquire);
  if (cached_manager == manager) {
    return g_player_character.load(std::memory_order_acquire);
  }
  const uint32_t holder = LoadGuestU32(base, manager + 16);
  const uint32_t vtable = holder == 0 ? 0 : LoadGuestU32(base, holder);
  const uint32_t accessor = vtable == 0 ? 0 : LoadGuestU32(base, vtable + 48);
  if (accessor == 0) {
    return 0;
  }
  PPCFunc* function = rex::ppc::ResolveFunction(accessor);
  if (function == nullptr) {
    return 0;
  }
  return rex::ppc::HostToGuestCall<uint32_t>(function, holder);
}

void RecordAnimationState(const uint8_t* base, uint32_t actor, const char* scope,
                          uint32_t caller, uint32_t parameter = 0,
                          float value = std::numeric_limits<float>::quiet_NaN()) {
  if (!AnimationEnabled() || !ironman::camera_probe::ActorEnabled() ||
      !ironman::camera_probe::PlayerIdentityReady() ||
      actor == 0 || actor != ironman::camera_probe::PlayerActor() ||
      !ironman::camera_probe::Enabled()) {
    return;
  }
  const uint32_t manager = g_player_manager.load(std::memory_order_acquire);
  const uint32_t character = g_player_character.load(std::memory_order_acquire);
  if (manager == 0 || character == 0 || LoadGuestU32(base, actor + 4) != manager ||
      LoadGuestU32(base, manager + 104) != actor) {
    return;
  }
  // Acquire the camera snapshot before the probe lock; never touch the yaw
  // consumer or poll/consume input. Ownership is sampled, not a handoff event.
  const auto intent = ironman::camera_control::GetNativeYawIntent();
  const uint64_t time_us = ironman::camera_probe::NowMicroseconds();
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || !probe.animation.is_open() ||
      probe.animation_rows >= kMaxActorRows) {
    return;
  }
  probe.animation << time_us << ',' << scope << ',' << actor << ',' << manager << ','
                  << character << ',' << LoadGuestU32(base, manager + 36) << ','
                  << caller << ',' << parameter << ',' << value << ','
                  << (intent.ownership == ironman::camera_control::CameraOwnership::kMouse
                          ? "mouse" : "controller")
                  << ',' << intent.generation << ',' << intent.sample << ','
                  << LoadGuestU32(base, actor + 16) << ',' << LoadGuestU32(base, actor + 20)
                  << ',' << std::atan2(-LoadGuestFloat(base, actor + 192),
                                      -LoadGuestFloat(base, actor + 200))
                  << ',' << std::atan2(-LoadGuestFloat(base, kCameraMatrixAddress + 32),
                                      -LoadGuestFloat(base, kCameraMatrixAddress + 40))
                  << ',' << std::asin(std::clamp(-LoadGuestFloat(base, kCameraMatrixAddress + 36),
                                                -1.0f, 1.0f));
  for (const uint32_t offset : {112u, 4536u, 4540u, 4544u}) {
    probe.animation << ',' << LoadGuestFloat(base, manager + offset);
  }
  for (const uint32_t offset : kAnimationActorOffsets) {
    probe.animation << ',' << LoadGuestFloat(base, actor + offset);
  }
  for (const uint32_t offset : kAnimationCharacterOffsets) {
    probe.animation << ',' << LoadGuestU32(base, character + offset);
  }
  probe.animation << '\n';
  if (++probe.animation_rows % 128 == 0) {
    probe.animation.flush();
  }
}

// The script binding sends a live Lua string to the original manager
// behavior setter. Emit only fixed labels, never arbitrary guest text.
enum class BeamCost { Source, Resolve, Readable, CacheRead, TickWait, Trace, TraceWait, PitchTrace, Count };
struct BeamPerf {
  using Clock = std::chrono::steady_clock;
  struct Counter { uint64_t calls = 0, ns = 0; };
  std::array<Counter, size_t(BeamCost::Count)> costs{};
  uint64_t hits = 0, misses = 0;
  Clock::time_point last = Clock::now();
};
thread_local BeamPerf beam_perf;

bool BeamPerfEnabled() {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_CHEST_BEAM_PERF").value_or("") == "1";
  return enabled;
}

class BeamTimer {
 public:
  explicit BeamTimer(BeamCost cost, bool enabled = true)
      : cost_(cost), active_(enabled && BeamPerfEnabled()) {
    if (active_) start_ = BeamPerf::Clock::now();
  }
  ~BeamTimer() { Finish(); }
  void Finish() {
    if (!active_) return;
    auto& c = beam_perf.costs[size_t(cost_)];
    ++c.calls;
    c.ns += std::chrono::duration_cast<std::chrono::nanoseconds>(
        BeamPerf::Clock::now() - start_).count();
    active_ = false;
  }

 private:
  BeamCost cost_;
  bool active_;
  BeamPerf::Clock::time_point start_{};
};

void ReportBeamPerf(bool force = false) {
  if (!BeamPerfEnabled()) return;
  auto& perf = beam_perf;
  const auto now = BeamPerf::Clock::now();
  if (!force && now - perf.last < std::chrono::seconds(2)) return;
  perf.last = now;
  constexpr const char* names[] = {"source", "resolve", "readable", "cache_read",
      "tick_wait", "phase_trace", "phase_trace_wait", "pitch_trace"};
  for (size_t i = 0; i < perf.costs.size(); ++i) {
    auto& c = perf.costs[i];
    if (c.calls)
      REXLOG_INFO("ChestBeam perf {}: calls={} total_us={} mean_us={:.3f}",
                  names[i], c.calls, c.ns / 1000, double(c.ns) / c.calls / 1000.0);
    c = {};
  }
  if (perf.hits || perf.misses)
    REXLOG_INFO("ChestBeam perf cache: hits={} misses={}", perf.hits, perf.misses);
  perf.hits = perf.misses = 0;
}

#ifdef _WIN32
bool ReadBeamCache(const uint8_t* base, uint32_t address, void* out, size_t bytes) {
  BeamTimer timing(BeamCost::CacheRead);
  if (!address || !bytes || bytes - 1 > UINT32_MAX - address) return false;
  SIZE_T read = 0;
  // A bounded copy checks actual readability without enumerating a large
  // guest virtual allocation. Never dereference an old cached host pointer.
  return ReadProcessMemory(GetCurrentProcess(), base + address, out, bytes, &read) &&
      read == bytes;
}
#endif
bool ChestBeamReadable(const uint8_t* base, uint32_t address, size_t bytes) {
  BeamTimer timing(BeamCost::Readable);
#ifdef _WIN32
  if (!address || !bytes || bytes - 1 > UINT32_MAX - address) return false;
  MEMORY_BASIC_INFORMATION info{};
  const auto* start = base + address;
  if (!VirtualQuery(start, &info, sizeof(info)) || info.State != MEM_COMMIT ||
      (info.Protect & PAGE_GUARD)) return false;
  switch (info.Protect & 0xff) {
    case PAGE_READONLY: case PAGE_READWRITE: case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READ: case PAGE_EXECUTE_READWRITE: case PAGE_EXECUTE_WRITECOPY:
      return bytes <= info.RegionSize -
          (reinterpret_cast<uintptr_t>(start) - reinterpret_cast<uintptr_t>(info.BaseAddress));
    default: return false;
  }
#else
  return false;
#endif
}

const char* ChestBeamBehaviorLabel(const uint8_t* base, uint32_t name) {
  if (!name) return "clear";
#ifdef _WIN32
  char text[32]{};
  const bool copied = ReadBeamCache(base, name, text, sizeof(text));
  for (const char* label : {"Chest Beam Ground", "Chest Beam Hover", "Beam Charging Done",
                            "Chest Beam Fire", "Chest Beam Cancel", "Recover Healthy",
                            "Recover Low Health", "Chest Beam Recovered", "Chest Beam Charge",
                            "Invalid Contextual Air", "Invalid Contextual Ground"}) {
    const size_t bytes = std::strlen(label) + 1;
    if ((copied || ReadBeamCache(base, name, text, bytes)) &&
        std::memcmp(text, label, bytes) == 0) return label;
  }
#endif
  return "other";
}

bool ChestBeamPlayer(const uint8_t* base, uint32_t actor, uint32_t manager) {
  using namespace ironman::camera_probe;
  return manager && actor && PlayerIdentityReady() && actor == PlayerActor() &&
      actor == ActorPointer() && manager == g_player_manager.load(std::memory_order_acquire) &&
      LoadGuestU32(base, actor + 4) == manager && LoadGuestU32(base, manager + 104) == actor &&
      LoadGuestU32(base, manager + 12) == 1 && LoadGuestU32(base, manager) == 0x820B1080;
}

struct ChestBeamTick {
  uint32_t actor = 0, manager = 0, entity = 0;
  uint64_t revision = 0, time_us = 0;
};
std::mutex chest_beam_tick_mutex;
ChestBeamTick chest_beam_tick;
thread_local uint32_t* chest_beam_variable_result = nullptr;

uint32_t ResolveChestBeamBehavior(const uint8_t* base, const char* name, size_t bytes,
                                  bool bypass_cache = false) {
  BeamTimer timing(BeamCost::Resolve);
  constexpr uint32_t root = 0x82933B58;
  uint32_t hash = 0;
  for (size_t i = 0; i < bytes - 1; ++i) hash = hash * 31 + uint8_t(name[i]);
  hash &= 0x7fffffff;
#ifdef _WIN32
  struct Entry {
    const uint8_t* base = nullptr;
    uint64_t revision = 0;
    uint32_t actor = 0, manager = 0, registry = 0, buckets = 0, mask = 0;
    uint32_t hash = 0, slot = 0, text = 0, id = UINT32_MAX;
    std::array<uint32_t, 8> path{};
  };
  static thread_local std::array<Entry, 3> entries;
  auto& cache = entries[std::string_view(name) == "Beam Charging Done" ? 0
      : std::string_view(name) == "Chest Beam Ground" ? 2 : 1];
  using namespace ironman::camera_probe;
  const uint32_t actor = PlayerActor(), manager = g_player_manager.load(std::memory_order_acquire);
  const uint64_t revision = PlayerIdentityRevision();
  if (!bypass_cache && cache.base == base && cache.revision == revision && cache.actor == actor &&
      cache.manager == manager && cache.hash == hash) {
    uint32_t root_word{}, header[3]{}, id_word{}, name_word{};
    const uint32_t first = hash & cache.mask;
    const size_t count = cache.slot - first + 1;
    uint32_t path[8]{};
    char text[32]{};
    if (count <= std::size(path) && bytes <= sizeof(text) &&
        ReadBeamCache(base, root, &root_word, sizeof(root_word)) &&
        std::byteswap(root_word) == cache.registry &&
        ReadBeamCache(base, cache.registry + 12, header, sizeof(header)) &&
        std::byteswap(header[0]) == cache.buckets && std::byteswap(header[2]) == cache.mask &&
        ReadBeamCache(base, cache.buckets + 4 * first, path, count * 4) &&
        std::equal(path, path + count, cache.path.begin(),
                   [](uint32_t current, uint32_t expected) { return std::byteswap(current) == expected; }) &&
        ReadBeamCache(base, cache.buckets + 4 * (cache.mask + 1 + cache.slot), &name_word, 4) &&
        std::byteswap(name_word) == cache.text &&
        ReadBeamCache(base, cache.text, text, bytes) && std::memcmp(text, name, bytes) == 0 &&
        ReadBeamCache(base, cache.buckets + 4 * (2 * (cache.mask + 1) + cache.slot), &id_word, 4) &&
        std::byteswap(id_word) == cache.id && revision == PlayerIdentityRevision()) {
      if (BeamPerfEnabled()) ++beam_perf.hits;
      return cache.id;
    }
  }
  if (!bypass_cache) cache = {};
  if (BeamPerfEnabled()) ++beam_perf.misses;
#endif
  if (!ChestBeamReadable(base, root, 4)) return UINT32_MAX;
  const uint32_t registry = LoadGuestU32(base, root);
  if (!ChestBeamReadable(base, registry, 24)) return UINT32_MAX;
  const uint32_t buckets = LoadGuestU32(base, registry + 12);
  const uint32_t mask = LoadGuestU32(base, registry + 20);
  if (!mask || mask > 8191 || ((mask + 1) & mask) ||
      !ChestBeamReadable(base, buckets, 12 * (mask + 1))) return UINT32_MAX;
  for (uint32_t i = 0; i <= mask; ++i) {
    const uint32_t slot = (hash + i) & mask;
    const uint32_t stored = LoadGuestU32(base, buckets + slot * 4);
    if (stored == UINT32_MAX) return UINT32_MAX;
    if (stored != hash) continue;
    const uint32_t text = LoadGuestU32(base, buckets + 4 * (mask + 1 + slot));
    if (ChestBeamReadable(base, text, bytes) &&
        std::memcmp(base + text, name, bytes) == 0) {
      const uint32_t id = LoadGuestU32(base, buckets + 4 * (2 * (mask + 1) + slot));
      if (LoadGuestU32(base, root) != registry || LoadGuestU32(base, registry + 12) != buckets ||
          LoadGuestU32(base, registry + 20) != mask) return UINT32_MAX;
#ifdef _WIN32
      // Cache only short non-wrapping chains with no earlier equal hash:
      // a colliding name could otherwise change without changing that hash.
      if (!bypass_cache && id != UINT32_MAX && i < cache.path.size() && slot >= (hash & mask)) {
        Entry candidate{base, revision, actor, manager, registry, buckets, mask, hash, slot, text, id};
        for (uint32_t j = 0; j <= i; ++j) {
          candidate.path[j] = LoadGuestU32(base, buckets + 4 * ((hash & mask) + j));
          if (j < i && (candidate.path[j] == hash || candidate.path[j] == UINT32_MAX))
            candidate.base = nullptr;
        }
        if (candidate.path[i] == hash && revision == PlayerIdentityRevision()) cache = candidate;
      }
#endif
      return id;
    }
  }
  return UINT32_MAX;
}

void RecordChestBeam(const uint8_t* base, const char* event, uint32_t actor,
                     uint32_t manager, uint32_t caller, const char* label = "",
                     uint64_t entry = 0, uint32_t before = 0, double value = 0,
                     uint64_t expected_revision = 0, uint32_t detail = 0) {
  BeamTimer timing(BeamCost::Trace);
  using namespace ironman::camera_probe;
  const uint64_t revision = PlayerIdentityRevision();
  if ((expected_revision && revision != expected_revision) || !ChestBeamPlayer(base, actor, manager)) return;
  const uint64_t now = NowMicroseconds();
  const auto intent = ironman::camera_control::GetNativeYawIntent();
  const uint32_t state = LoadGuestU32(base, actor + 16);
  const uint32_t mode = LoadGuestU32(base, actor + 20);
  const uint32_t override_state = LoadGuestU32(base, actor + 460);
  const uint32_t behavior = LoadGuestU32(base, manager + 4516);
  const uint32_t entity = LoadGuestU32(base, manager + 28);
  if (revision != PlayerIdentityRevision()) return;
  Probe& probe = Global();
  BeamTimer waiting(BeamCost::TraceWait);
  std::lock_guard lock(probe.mutex);
  waiting.Finish();
  if (!probe.ready || probe.expired || !probe.chest_beam.is_open() ||
      probe.chest_beam_rows >= 30000) return;
  const std::string_view kind(event);
  const bool sample = kind == "stop_update" || kind == "stop_orientation";
  auto& bucket = sample ? probe.chest_beam_samples : probe.chest_beam_commands;
  if (bucket >= (sample ? 24000u : 6000u)) return;
  ++bucket;
  probe.chest_beam << now << ',' << entry << ',' << event << ',' << actor << ',' << manager << ','
             << entity << ',' << revision << ',' << intent.generation << ',' << state << ','
             << mode << ',' << override_state << ',' << caller << ',' << label << ',' << before
             << ',' << behavior << ',' << value << ',' << detail << '\n';
  if (++probe.chest_beam_rows % 64 == 0 || kind == "behavior_setter_return") probe.chest_beam.flush();
}

// 82104F18 returns this singleton. 822A9638 looks up its pointed-to
// registry header +12 via BC7C8/BC740/BC668. Reverse the same bucket
// layout, accepting names only when reachable by the original hash probe.
void RecordChestBeamRegistry(const uint8_t* base, uint32_t actor, uint32_t manager) {
  using namespace ironman::camera_probe;
  constexpr uint32_t root = 0x82933B58;
  if (!ChestBeamReadable(base, root, 4)) return;
  const uint32_t registry = LoadGuestU32(base, root);
  if (!ChestBeamReadable(base, registry, 24)) return;
  const uint32_t buckets = LoadGuestU32(base, registry + 12);
  const uint32_t mask = LoadGuestU32(base, registry + 20);
  if (!mask || mask > 8191 || ((mask + 1) & mask) ||
      !ChestBeamReadable(base, buckets, 12 * (mask + 1))) return;

  const auto revision = PlayerIdentityRevision();
  static thread_local uint64_t last_revision = UINT64_MAX;
  static thread_local uint32_t last_registry = 0, last_buckets = 0;
  if (revision == last_revision && registry == last_registry && buckets == last_buckets) return;
  last_revision = revision;
  last_registry = registry;
  last_buckets = buckets;
  RecordChestBeam(base, "registry_table", actor, manager, registry, "", 0, mask, 0, revision, buckets);
  const uint32_t vtable = LoadGuestU32(base, manager);
  for (uint32_t slot : {152u, 156u, 160u}) {
    RecordChestBeam(base, "dispatch_slot", actor, manager, vtable, "", 0,
                    slot, 0, revision, LoadGuestU32(base, vtable + slot));
  }
  for (uint32_t i = 0; i <= mask; ++i) {
    const uint32_t hash = LoadGuestU32(base, buckets + i * 4);
    if (hash == UINT32_MAX) continue;
    const uint32_t name = LoadGuestU32(base, buckets + 4 * (mask + 1 + i));
    const uint32_t id = LoadGuestU32(base, buckets + 4 * (2 * (mask + 1) + i));
    const bool wanted = id == 39 || id == 138 || id == 33 || id == 34 || id == 227;
    if (!wanted) continue;
    // Check the stored hash and original linear-probe reachability.
    if (!ChestBeamReadable(base, name, 96)) continue;
    const char* value = reinterpret_cast<const char*>(base + name);
    const auto* end = static_cast<const char*>(std::memchr(value, 0, 96));
    if (!end) continue;
    uint32_t calculated = 0;
    for (auto p = value; p != end; ++p) calculated = calculated * 31 + int8_t(*p);
    if ((calculated & 0x7fffffff) != hash) continue;
    uint32_t slot = hash & mask;
    while (slot != i && LoadGuestU32(base, buckets + slot * 4) != UINT32_MAX) slot = (slot + 1) & mask;
    if (slot != i) continue;
    std::string label(value, end);
    for (char& c : label) {
      if (c < ' ' || c > '~' || c == ',' || c == '"') c = '?';
    }
    RecordChestBeam(base, "registry_name", actor, manager, registry, label.c_str(), 0, id, 0, revision, i);
  }
}

// One observation per exact state-0 player call, not a new guest execution
// path. Nested/unrelated calls cannot attach their samples to an outer call.
// C0370 saves/restores f15..31 and r25..31. E9358 must preserve those registers.
// This exact return (C0830) is AFTER all body steering/entity submission, BEFORE
// target tracking and relative-look magnitude/damping. Only the caller's local
// f17/f18 and matching SP+96/+104 slots are adapted; actor input fields, body
// basis and ABI caller values are never overwritten by the adapter.
std::array<uint64_t, 17> FlightRetained(const PPCContext& c) {
  return {c.f15.u64,c.f16.u64,c.f17.u64,c.f18.u64,c.f19.u64,c.f20.u64,
          c.f21.u64,c.f22.u64,c.f23.u64,c.f24.u64,c.f25.u64,c.f26.u64,
          c.f27.u64,c.f28.u64,c.f29.u64,c.f30.u64,c.f31.u64};
}
std::array<uint64_t, 7> FlightGprs(const PPCContext& c) {
  return {c.r25.u64,c.r26.u64,c.r27.u64,c.r28.u64,c.r29.u64,c.r30.u64,c.r31.u64};
}
class FlightObservationScope;
thread_local FlightObservationScope* g_flight_observation = nullptr;
class FlightObservationScope {
 public:
  FlightObservationScope(const PPCContext& c, const uint8_t* memory)
      : previous(g_flight_observation), ctx(c), base(memory),
        entry_fprs(FlightRetained(c)), entry_gprs(FlightGprs(c)) {
    g_flight_observation = nullptr;
    actor = c.r3.u32; caller = uint32_t(c.lr); sp = c.r1.u32;
    dt = c.f1.f64; scale = c.f2.f64;
    if (caller != 0x822C1220 || !ironman::camera_probe::PlayerIdentityReady() ||
        actor != ironman::camera_probe::PlayerActor() ||
        actor != ironman::camera_probe::ActorPointer() ||
        LoadGuestU32(base, actor + 16) != 2 ||
        LoadGuestU32(base, actor + 460) != UINT32_MAX) return;
    manager = g_player_manager.load(std::memory_order_acquire);
    character = g_player_character.load(std::memory_order_acquire);
    if (!manager || !character || LoadGuestU32(base, actor + 4) != manager ||
        LoadGuestU32(base, manager + 104) != actor || LoadGuestU32(base, manager + 12) != 1) return;
    for (unsigned i = 0; i < 3; ++i) input[i] = LoadGuestFloat(base, actor + 48 + i * 4);
    invert_x = LoadGuestU32(base, character + 48);
    invert_z = LoadGuestU32(base, character + 52);
    if (FlightLookProbeEnabled() || FlightPitchOption() != ironman::FlightPitch::Guest) {
      // The guest's flight steering is independent of relative look (input
      // +56 and character +52). Sample it without changing either path.
      steer_z = LoadGuestFloat(base, actor + 40);
      steer_invert_z = LoadGuestU32(base, character + 56);
      body_forward_y = LoadGuestFloat(base, actor + 196);
    }
    relative_x = LoadGuestFloat(base, actor + 80);
    relative_z = LoadGuestFloat(base, actor + 88);
    generation = ironman::camera_control::GetNativeYawIntent().generation;
    time_us = ironman::camera_probe::NowMicroseconds();
    tick = ironman_tick::sequence.load(std::memory_order_relaxed) / 2;
    active = true;
    g_flight_observation = this;
  }
  ~FlightObservationScope() {
    g_flight_observation = previous;
    if (!active) return;
    ironman::camera_control::ObserveAuthorityFlightSink(base, actor, caller, dt, scale);
    if (!FlightLookProbeEnabled() || !ironman::camera_probe::Enabled()) return;
    const uint64_t exit_us = ironman::camera_probe::NowMicroseconds();
    const bool caller_preserved = FlightRetained(ctx) == entry_fprs && FlightGprs(ctx) == entry_gprs && ctx.r1.u32 == sp;
    auto& probe = Global();
    std::lock_guard lock(probe.mutex);
    if (!probe.ready || probe.expired || !probe.flight.is_open() || probe.flight_rows >= kMaxActorRows) return;
    probe.flight << time_us << ',' << exit_us << ',' << actor << ',' << caller << ','
        << generation << ',' << dt << ',' << scale << ',' << ironman::camera_control::FlightLookEnabled()
        << ',' << seen << ',' << callee_preserved << ',' << abi_valid << ',' << caller_preserved
        << ',' << request_seen << ',' << request.generation << ',' << request.epoch << ',' << request.age_us;
    for (float value : input) probe.flight << ',' << value;
    probe.flight << ',' << invert_x << ',' << invert_z << ',' << request.x << ',' << request.z
        << ',' << final_x << ',' << final_z << ',' << adapted << ',' << target_calls << ',' << manual_calls
        << ',' << relative_x << ',' << relative_z << ',' << LoadGuestFloat(base, actor + 80)
        << ',' << LoadGuestFloat(base, actor + 88);
    for (unsigned i = 0; i < 9; ++i)
      probe.flight << ',' << LoadGuestFloat(base, actor + 224 + (i / 3) * 16 + (i % 3) * 4);
    probe.flight << ',' << steer_z << ',' << steer_invert_z << ','
                 << body_forward_y << ',' << LoadGuestFloat(base, actor + 196)
                 << ',' << tick << ',' << steer_override << ',' << steer_damper_z << '\n';
    if (++probe.flight_rows % 128 == 0) probe.flight.flush();
  }
  bool Boundary(const PPCContext& c) const {
    return active && uint32_t(c.lr) == 0x822C0830 && c.r3.u32 == actor + 224;
  }
  void AfterBoundary(PPCContext& c, const std::array<uint64_t,17>& before_fprs,
                     const std::array<uint64_t,7>& before_gprs) {
    if (seen) return;
    seen = true;
    callee_preserved = before_fprs == FlightRetained(c) && before_gprs == FlightGprs(c);
    const float x = float(double(input[0]) * scale) * (invert_x ? -1.0f : 1.0f);
    const float y = float(double(input[1]) * scale);
    const float z = float(double(input[2]) * scale) * (invert_z ? -1.0f : 1.0f);
    final_x = float(c.f17.f64); final_z = float(c.f18.f64);
    abi_valid = callee_preserved && c.r1.u32 == sp - 400 && c.r31.u32 == actor &&
        c.r29.u32 == actor + 224 && c.r30.u32 == actor + 160 &&
        c.r27.u32 == LoadGuestU32(base, manager + 28) && c.f20.f64 == dt &&
        c.f17.f64 == double(x) && c.f16.f64 == double(y) && c.f18.f64 == double(z) &&
        LoadGuestFloat(base, c.r1.u32 + 96) == x && LoadGuestFloat(base, c.r1.u32 + 100) == y &&
        LoadGuestFloat(base, c.r1.u32 + 104) == z;
    ironman::camera_control::WithFlightLookInput(base, actor, dt, [&](const auto& value) {
      request_seen = true; request = value;
      if (!abi_valid || value.generation != generation || !std::isfinite(scale) || scale <= 0 || scale > 1 ||
          !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || std::abs(y) > scale ||
          !std::isfinite(relative_x) || !std::isfinite(relative_z) ||
          LoadGuestU32(base, character + 48) != invert_x || LoadGuestU32(base, character + 52) != invert_z) return;
      double nx = x + double(float(double(value.x) * scale)) * (invert_x ? -1 : 1);
      double nz = z + double(float(double(value.z) * scale)) * (invert_z ? -1 : 1);
      const double radius = std::sqrt(std::max(0.0, scale * scale - double(y) * y));
      const double length = std::hypot(nx, nz);
      if (length > radius && length > 0) { nx *= radius / length; nz *= radius / length; }
      if (!std::isfinite(nx) || !std::isfinite(nz)) return;
      final_x = float(nx); final_z = float(nz);
      c.f17.f64 = final_x; c.f18.f64 = final_z;
      const uint32_t bx = std::byteswap(std::bit_cast<uint32_t>(final_x));
      const uint32_t bz = std::byteswap(std::bit_cast<uint32_t>(final_z));
      std::memcpy(const_cast<uint8_t*>(base) + c.r1.u32 + 96, &bx, sizeof(bx));
      std::memcpy(const_cast<uint8_t*>(base) + c.r1.u32 + 104, &bz, sizeof(bz));
      adapted = true;
    });
  }
  FlightObservationScope* previous;
  const PPCContext& ctx;
  const uint8_t* base;
  std::array<uint64_t,17> entry_fprs;
  std::array<uint64_t,7> entry_gprs;
  uint32_t actor = 0, manager = 0, character = 0, caller = 0, sp = 0, invert_x = 0, invert_z = 0;
  uint64_t generation = 0, time_us = 0;
  double dt = 0, scale = 0;
  float input[3] = {}, relative_x = 0, relative_z = 0, final_x = 0, final_z = 0;
  float steer_z = 0, body_forward_y = 0;
  float steer_damper_z = 0;
  uint64_t tick = 0;
  bool steer_override = false;
  uint32_t steer_invert_z = 0;
  bool active = false, seen = false, callee_preserved = false, abi_valid = false;
  bool request_seen = false, adapted = false;
  unsigned target_calls = 0, manual_calls = 0;
  ironman::camera_control::FlightLookInput request;
};

struct AirborneCallSite {
  uint32_t outer_caller = 0, flag6 = 0, actor_mode = 0;
  uint32_t support_function = 0, support_byte = 0, support_counter = 0;
  bool qualified = false;
};

AirborneCallSite InspectAirborneCall(const PPCContext& c, const uint8_t* base) {
  AirborneCallSite result;
  if (uint32_t(c.lr) != 0x822BCE48 || !ironman::camera_probe::PlayerIdentityReady() ||
      !c.r3.u32 || c.r3.u32 != ironman::camera_probe::PlayerActor() ||
      c.r3.u32 != ironman::camera_probe::ActorPointer()) return result;
  const uint32_t actor = c.r3.u32, manager = LoadGuestU32(base, actor + 4);
  if (!manager || LoadGuestU32(base, manager + 12) != 1 ||
      LoadGuestU32(base, manager + 104) != actor) return result;
  const uint32_t entity = LoadGuestU32(base, manager + 28);
  if (!entity || c.r1.u32 < 0x10000 || c.r1.u32 > UINT32_MAX - 192 || (c.r1.u32 & 15)) return result;
  // BCDF8 saves its incoming LR at oldSP-8, then allocates 192 bytes.
  // This distinguishes ordinary BD9A8's no-support branch from BEBB0's
  // landing/root-motion use of the SAME BCE48 inner call (outer LR BECCC).
  result.outer_caller = LoadGuestU32(base, c.r1.u32 + 184);
  result.flag6 = c.r6.u32;
  result.actor_mode = LoadGuestU32(base, actor + 20);
  const uint32_t vtable = LoadGuestU32(base, entity);
  if (!vtable) return result;
  result.support_function = LoadGuestU32(base, vtable + 232);
  if (result.support_function != 0x82218CB8) return result;
  result.support_byte = base[entity + 460];
  result.support_counter = LoadGuestU32(base, entity + 500);
  result.qualified = result.outer_caller == 0x822BDC7C && c.r29.u32 == 1 &&
      c.r31.u32 == actor && c.r30.u32 == entity && c.r5.u32 == 2 && c.r6.u32 == 0 &&
      c.f2.f64 == 1.0 && std::isfinite(c.f1.f64) && c.f1.f64 > 0 && c.f1.f64 <= 0.05 &&
      LoadGuestU32(base, actor + 16) == 0 && result.actor_mode == 2 &&
      LoadGuestU32(base, actor + 460) == UINT32_MAX &&
      result.support_byte == 0 && result.support_counter >= 12;
  return result;
}

// Exact C1640 update scope. No saved-return-address guessing across unrelated
// callers; BEB10 has a 144-byte frame, C1640 a 288-byte frame.
struct LandingUpdate { uint32_t actor, sp; };
thread_local const LandingUpdate* g_landing_update = nullptr;
class LandingUpdateScope {
 public:
  explicit LandingUpdateScope(const PPCContext& c) : update_{c.r3.u32, c.r1.u32}, previous_(g_landing_update) {
    g_landing_update = &update_;
  }
  ~LandingUpdateScope() { g_landing_update = previous_; }
 private:
  LandingUpdate update_;
  const LandingUpdate* previous_;
};

AirborneCallSite InspectLandingCall(const PPCContext& c, const uint8_t* base) {
  AirborneCallSite r;
  const auto* u = g_landing_update;
  const uint32_t caller = uint32_t(c.lr), actor = c.r3.u32;
  if (!u || actor != u->actor || !ironman::camera_probe::PlayerIdentityReady() ||
      actor != ironman::camera_probe::PlayerActor() || actor != ironman::camera_probe::ActorPointer() ||
      (caller != 0x822BEB50 && caller != 0x822C1864)) return r;
  const uint32_t manager = LoadGuestU32(base, actor + 4);
  if (!manager || LoadGuestU32(base, manager + 12) != 1 ||
      LoadGuestU32(base, manager + 104) != actor) return r;
  const uint32_t entity = LoadGuestU32(base, manager + 28);
  const uint32_t vt = entity ? LoadGuestU32(base, entity) : 0;
  if (!vt || c.r1.u32 < 0x10000 || (c.r1.u32 & 15) ||
      u->sp < 432 || c.r1.u32 != u->sp - (caller == 0x822BEB50 ? 432 : 288)) return r;
  r.outer_caller = caller == 0x822BEB50 ? LoadGuestU32(base, c.r1.u32 + 136) : caller;
  r.support_function = LoadGuestU32(base, vt + 232);
  if (r.support_function != 0x82218CB8) return r;
  r.support_byte = base[entity + 460]; r.support_counter = LoadGuestU32(base, entity + 500);
  const bool support = r.support_byte != 0 || r.support_counter < 12;
  r.qualified = LoadGuestU32(base, actor + 16) == 0 && LoadGuestU32(base, actor + 20) == 1 &&
      LoadGuestU32(base, actor + 460) == 0 && c.r31.u32 == actor && c.r30.u32 == entity &&
      c.r5.u32 == 1 && c.r6.u32 == 0 && c.f2.f64 == 1.0 && c.f1.f64 == c.f31.f64 &&
      std::isfinite(c.f1.f64) && c.f1.f64 > 0 && c.f1.f64 <= 0.05 &&
      (caller == 0x822BEB50 ? (!support && r.outer_caller == 0x822C1898 && c.r29.u32 == 0 && c.f30.f64 == 1.0)
                            : (support && c.r22.u32 == entity));
  return r;
}

struct PitchObservation {
  AirborneCallSite airborne;
  AirborneCallSite landing;
  bool chest_beam = false, boost = false;
  const uint8_t* base = nullptr;
  uint64_t time_us = 0;
  uint32_t actor = 0, manager = 0, character = 0, caller = 0, mode = 0, entry_sp = 0;
  double dt = 0.0, scale = 0.0;
  float input_z = 0.0f, config_scale = 0.0f, gain = 0.0f;
  uint32_t invert = 0;
  uint64_t retained[3][6] = {};
  bool yaw_seen = false, callee_preserved = false, hook_preserved = false;
  bool basis_pointer_ok = false, actor_pointer_ok = false, gate_valid = false;
  float gate_s = 0.0f, high = 0.0f, low = 0.0f, theta = 0.0f;
  bool skip = false;
  unsigned builder_calls = 0;
  double builder_theta = std::numeric_limits<double>::quiet_NaN();
  float axis[3] = {}, right[3] = {};
  float pitch_before = 0.0f, pitch_after = 0.0f;
  uint64_t entry_generation = 0, target_generation = 0, target_sample = 0, target_age_us = 0;
  const char* experiment_status = "disabled";
  float native_target = std::numeric_limits<float>::quiet_NaN();
  float guest_target = std::numeric_limits<float>::quiet_NaN();
  float boundary_pitch = std::numeric_limits<float>::quiet_NaN();
  float step_bound = 0.0f, experimental_theta = 0.0f, final_theta = 0.0f;
  double adapted_f27 = 0.0;
  uint64_t adapted_f27_bits = 0;
  bool final_skip = false;
};

thread_local PitchObservation* g_pitch_observation = nullptr;

float LookPitch(const uint8_t* base, uint32_t actor) {
  const float x = LoadGuestFloat(base, actor + 192);
  const float y = LoadGuestFloat(base, actor + 196);
  const float z = LoadGuestFloat(base, actor + 200);
  const float length = std::sqrt(x * x + y * y + z * z);
  return length > 0.0f ? -std::asin(std::clamp(y / length, -1.0f, 1.0f))
                       : std::numeric_limits<float>::quiet_NaN();
}

void ObservePitchRetained(const PPCContext& ctx, unsigned phase) {
  PitchObservation* observation = g_pitch_observation;
  if (!observation || (phase == 0 &&
      (ctx.r3.u32 != observation->actor + 160 || uint32_t(ctx.lr) != 0x822BC8AC))) {
    return;
  }
  if (phase != 0 && !observation->yaw_seen) return;
  auto& o = *observation;
  const uint64_t bits[] = {ctx.f26.u64, ctx.f27.u64, ctx.f28.u64,
                           ctx.f29.u64, ctx.f30.u64, ctx.f31.u64};
  std::copy(std::begin(bits), std::end(bits), o.retained[phase]);
  if (phase == 0) {
    o.yaw_seen = true;
    o.basis_pointer_ok = ctx.r29.u32 == o.actor + 160;
    o.actor_pointer_ok = ctx.r30.u32 == o.actor;
  } else {
    const bool preserved = std::equal(std::begin(bits), std::end(bits), o.retained[0]);
    if (phase == 1) o.callee_preserved = preserved;
    else o.hook_preserved = preserved;
    o.basis_pointer_ok &= ctx.r29.u32 == o.actor + 160;
    o.actor_pointer_ok &= ctx.r30.u32 == o.actor;
  }
  if (phase != 2) return;
  // Mirror only the upcoming finite-value float operations for observation.
  // This prediction is checked against whether the original builder runs.
  o.gain = LoadGuestFloat(o.base, o.actor + 584);
  o.theta = -float(float(double(o.gain) * ctx.f27.f64) * ctx.f28.f64);
  const double x = LoadGuestFloat(o.base, o.actor + 192);
  const double y = LoadGuestFloat(o.base, o.actor + 196);
  const double z = LoadGuestFloat(o.base, o.actor + 200);
  const float squared = float(std::fma(x, x, double(float(std::fma(z, z, double(float(y * y)))))));
  const float length = float(std::sqrt(double(squared)));
  const float reciprocal = length != 0.0f ? float(1.0 / double(length)) : 0.0f;
  o.gate_s = float(y * reciprocal);
  o.high = LoadGuestFloat(o.base, 0x820BADE4);
  o.low = LoadGuestFloat(o.base, 0x820BB008);
  o.gate_valid = std::isfinite(o.theta) && std::isfinite(o.gate_s) &&
                 std::isfinite(o.high) && std::isfinite(o.low);
  o.skip = (o.gate_s >= o.high && o.theta <= 0.0f) ||
           (o.gate_s <= o.low && o.theta >= 0.0f);
  o.final_theta = o.theta;
  o.final_skip = o.skip;
  o.adapted_f27 = ctx.f27.f64;
  o.adapted_f27_bits = ctx.f27.u64;
}

// This is a caller-local adaptation, NOT a general ABI override of f27.
// BC718 owns/saves/restores f26..31. Only its inner yaw return at BC8AC is
// adapted, while the exact ground BDE3C, opt-in hover BE404, or verified
// ordinary airborne BCE48/BDC7C scope remains on this thread. All pass f2=1
// and r6=0; admitted airborne mode 2 maps to r5=2 in BCDF8.
// The next two fmuls consume f27 before any other call; BC718 later restores
// its own caller's f27. No ordinary entity/pose field is written here.
void AdaptGuestPitch(PPCContext& ctx) {
  if (!ironman::camera_control::ExperimentalPitchSyncEnabled() || !g_pitch_observation) return;
  auto& o = *g_pitch_observation;
  if (o.caller == 0x822BE828) {
    o.experiment_status = "boost_scope";
    if (!o.boost || !ironman::camera_control::BoostSourceValid(o.base, o.actor)) return;
  } else if (o.chest_beam) {
    o.experiment_status = "chest_beam_scope";
    if (!ironman::camera_probe::ChestBeamChargeSource(o.base, o.actor)) return;
  } else if (o.caller == 0x822BEB50 || o.caller == 0x822C1864) {
    o.experiment_status = "landing_disabled";
    if (!ironman::camera_control::LandingSyncEnabled()) return;
    o.experiment_status = "landing_scope";
    if (!o.landing.qualified || o.mode != 1 || o.scale != 1.0 ||
        !ironman::camera_control::LandingSourceValid(o.base, o.actor, o.caller)) return;
  }
  if (o.caller == 0x822BCE48) {
    o.experiment_status = "airborne_disabled";
    if (!ironman::camera_control::AirborneSyncEnabled()) return;
    o.experiment_status = "airborne_scope";
    if (!o.airborne.qualified || o.mode != 2 || o.scale != 1.0) return;
  }
  if (o.caller == 0x822BE404 && !ironman::camera_control::HoverSyncEnabled()) return;
  if (o.caller == 0x822BE404 && (LoadGuestU32(o.base, o.actor + 16) != 1 ||
      LoadGuestU32(o.base, o.actor + 460) != UINT32_MAX || o.mode < 1 || o.mode > 4 || o.scale != 1.0)) return;
  o.experiment_status = "prerequisite";
  if (!CharacterSyncEnabled() || !ironman::camera_control::Enabled()) return;
  o.experiment_status = "abi";
  const float expected = float(double(float(double(o.config_scale) * o.scale)) *
                                (o.invert ? -double(o.input_z) : double(o.input_z)));
  if (!o.yaw_seen || !o.callee_preserved || !o.hook_preserved ||
      !o.basis_pointer_ok || !o.actor_pointer_ok || ctx.f28.f64 != o.dt ||
      ctx.r1.u32 != o.entry_sp - 416 || ctx.r28.u32 != o.mode ||
      ctx.f27.f64 != double(expected) || ctx.f26.f64 != 1.0 || ctx.f31.f64 != 0.0) return;
  o.experiment_status = "parameters";
  if (!std::isfinite(o.dt) || o.dt <= 0.0 || o.dt > 0.1 ||
      !std::isfinite(o.gain) || o.gain <= 0.000001f || o.gain > 1000.0f ||
      !std::isfinite(o.scale) || o.scale <= 0.0 ||
      !std::isfinite(o.config_scale) || o.config_scale <= 0.0f ||
      !std::isfinite(o.input_z) || !o.gate_valid ||
      !(o.low > -1.0f && o.low < 0.0f && o.high > 0.0f && o.high < 1.0f)) return;

  // Pitch about right changes elevation with the verified sign only for an
  // upright, orthonormal look basis. Reject unusual rolled/degenerate states.
  o.experiment_status = "basis";
  float basis[9];
  for (unsigned row = 0; row < 3; ++row) {
    for (unsigned col = 0; col < 3; ++col) {
      basis[row * 3 + col] = LoadGuestFloat(o.base, o.actor + 160 + row * 16 + col * 4);
      if (!std::isfinite(basis[row * 3 + col])) return;
    }
  }
  for (unsigned row = 0; row < 3; ++row) {
    float length2 = 0.0f;
    for (unsigned col = 0; col < 3; ++col) length2 += basis[row * 3 + col] * basis[row * 3 + col];
    if (std::abs(length2 - 1.0f) > 0.002f) return;
    for (unsigned other = 0; other < row; ++other) {
      float dot = 0.0f;
      for (unsigned col = 0; col < 3; ++col) dot += basis[row * 3 + col] * basis[other * 3 + col];
      if (std::abs(dot) > 0.002f) return;
    }
  }
  if (std::abs(basis[1]) > 0.001f || basis[4] <= 0.0f ||
      basis[0] * (basis[4] * basis[8] - basis[5] * basis[7]) -
      basis[1] * (basis[3] * basis[8] - basis[5] * basis[6]) +
      basis[2] * (basis[3] * basis[7] - basis[4] * basis[6]) < 0.99f) return;
  o.boundary_pitch = LookPitch(o.base, o.actor);
  if (!std::isfinite(o.boundary_pitch)) return;

  // Hold camera -> consumer locks through the one context-field write. A
  // concurrent reset/handoff cannot turn this target into a stale generation.
  ironman::camera_control::WithNativePitchTarget([&](const auto& target) {
    o.target_generation = target.generation;
    o.target_sample = target.sample;
    o.native_target = target.pitch;
    o.experiment_status = "controller";
    if (target.ownership != ironman::camera_control::CameraOwnership::kMouse) return;
    std::lock_guard lock(character_consumer_mutex);
    o.experiment_status = "identity_generation";
    if (!target.valid || target.generation != o.entry_generation ||
        target.generation < character_consumer_min_generation || target.actor != o.actor ||
        !ironman::camera_probe::PlayerIdentityReady() ||
        ironman::camera_probe::PlayerActor() != o.actor ||
        ironman::camera_probe::ActorPointer() != o.actor ||
        g_player_manager.load(std::memory_order_acquire) != o.manager ||
        g_player_character.load(std::memory_order_acquire) != o.character ||
        LoadGuestU32(o.base, o.actor + 4) != o.manager ||
        LoadGuestU32(o.base, o.manager + 104) != o.actor ||
        LoadGuestU32(o.base, o.manager + 12) != 1) return;
    if (o.caller == 0x822BCE48) {
      o.experiment_status = "airborne_source";
      const uint32_t entity = LoadGuestU32(o.base, o.manager + 28);
      const uint32_t vtable = entity ? LoadGuestU32(o.base, entity) : 0;
      if (LoadGuestU32(o.base, o.actor + 16) != 0 || LoadGuestU32(o.base, o.actor + 20) != 2 ||
          LoadGuestU32(o.base, o.actor + 460) != UINT32_MAX || !vtable ||
          LoadGuestU32(o.base, vtable + 232) != 0x82218CB8 || o.base[entity + 460] ||
          LoadGuestU32(o.base, entity + 500) < 12) return;
    }
    if (o.boost && !ironman::camera_control::BoostSourceValid(o.base, o.actor)) return;
    if (o.chest_beam && !ironman::camera_probe::ChestBeamChargeSource(o.base, o.actor)) return;
    if (!o.chest_beam && (o.caller == 0x822BEB50 || o.caller == 0x822C1864) &&
        !ironman::camera_control::LandingSourceValid(o.base, o.actor, o.caller)) return;
    o.experiment_status = "target";
    const uint64_t now = ironman::camera_probe::NowMicroseconds();
    if (!target.time_us || target.time_us > now || !std::isfinite(target.pitch)) return;
    o.target_age_us = now - target.time_us;
    if (o.target_age_us > 250000) return;

    o.guest_target = std::clamp(-target.pitch, -std::asin(o.high), -std::asin(o.low));
    // 1.5 rad/s, at most 0.05 rad/call. Bound both added correction and total
    // step; recompute error from the observed basis, never integrate a target.
    o.step_bound = float(std::min(1.5 * o.dt, 0.05));
    const float desired = std::clamp(o.guest_target - o.boundary_pitch,
                                     -o.step_bound, o.step_bound);
    const float correction = std::clamp(desired - o.theta, -o.step_bound, o.step_bound);
    const float total = o.theta + correction;
    o.experiment_status = "step";
    if (!std::isfinite(total) || std::abs(total) > o.step_bound + 1e-7f) return;
    // Invert the exact float-multiply sequence, then verify its rounded result.
    const double term = -double(total) / o.dt / double(o.gain);
    const float actual = -float(double(float(double(o.gain) * term)) * o.dt);
    if (!std::isfinite(term) || !std::isfinite(actual) ||
        std::abs(actual - total) > 1e-7f || std::abs(actual) > o.step_bound + 1e-7f ||
        std::abs(actual - o.theta) > o.step_bound + 1e-7f) return;
    o.final_skip = (o.gate_s >= o.high && actual <= 0.0f) ||
                   (o.gate_s <= o.low && actual >= 0.0f);
    // Retain the ORIGINAL caller gate: do not force the builder to run. Inward
    // return from a finite-step overshoot is naturally allowed by that gate.
    ctx.f27.f64 = term;
    o.adapted_f27 = term;
    o.adapted_f27_bits = ctx.f27.u64;
    o.final_theta = actual;
    o.experimental_theta = actual - o.theta;
    o.experiment_status = "adapted";
  });
}

class PitchObservationScope {
 public:
  PitchObservationScope(const PPCContext& ctx, const uint8_t* base,
                         const AirborneCallSite& airborne, const AirborneCallSite& landing, bool chest_beam, bool boost)
      : previous_(g_pitch_observation), context_(ctx),
        caller_retained_{ctx.f26.u64, ctx.f27.u64, ctx.f28.u64,
                         ctx.f29.u64, ctx.f30.u64, ctx.f31.u64} {
    g_pitch_observation = nullptr;
    if (!ironman::camera_probe::ActorEnabled() ||
        !ironman::camera_probe::PlayerIdentityReady() ||
        (uint32_t(ctx.lr) != 0x822BDE3C &&
            uint32_t(ctx.lr) != 0x822BE828 && !(uint32_t(ctx.lr) == 0x822BE404 &&
            (ironman::camera_control::HoverSyncEnabled() || PitchProbeEnabled())) &&
            !(uint32_t(ctx.lr) == 0x822BCE48 &&
                (ironman::camera_control::AirborneSyncEnabled() || PitchProbeEnabled())) &&
            !((uint32_t(ctx.lr) == 0x822BEB50 || uint32_t(ctx.lr) == 0x822C1864) &&
                (PitchProbeEnabled() || ironman::camera_control::LandingSyncEnabled() || chest_beam))) || ctx.r3.u32 == 0 ||
        ctx.r3.u32 != ironman::camera_probe::PlayerActor()) return;
    auto& o = observation_;
    o.airborne = airborne;
    o.landing = landing;
    o.chest_beam = chest_beam;
    o.boost = boost;
    o.actor = ctx.r3.u32;
    o.manager = g_player_manager.load(std::memory_order_acquire);
    o.character = g_player_character.load(std::memory_order_acquire);
    if (!o.manager || !o.character || LoadGuestU32(base, o.actor + 4) != o.manager ||
        LoadGuestU32(base, o.manager + 104) != o.actor ||
        LoadGuestU32(base, o.manager + 12) != 1) return;
    o.base = base;
    o.time_us = ironman::camera_probe::NowMicroseconds();
    o.caller = uint32_t(ctx.lr);
    o.mode = ctx.r5.u32;
    o.entry_sp = ctx.r1.u32;
    o.dt = ctx.f1.f64;
    o.scale = ctx.f2.f64;
    o.input_z = LoadGuestFloat(base, o.actor + 56);
    o.config_scale = LoadGuestFloat(base, o.character + 44);
    o.invert = LoadGuestU32(base, o.character + 52);
    o.entry_generation = ironman::camera_control::GetNativeYawIntent().generation;
    g_pitch_observation = &o;
    active_ = true;
  }

  ~PitchObservationScope() {
    g_pitch_observation = previous_;
    if (!active_ || !PitchProbeEnabled() || !ironman::camera_probe::Enabled()) return;
    BeamTimer timing(BeamCost::PitchTrace, observation_.chest_beam);
    const auto& o = observation_;
    const uint64_t exit_us = ironman::camera_probe::NowMicroseconds();
    const float exit_pitch = LookPitch(o.base, o.actor);
    const uint64_t caller_exit[] = {context_.f26.u64, context_.f27.u64, context_.f28.u64,
                                    context_.f29.u64, context_.f30.u64, context_.f31.u64};
    const bool caller_preserved = std::equal(std::begin(caller_exit), std::end(caller_exit),
                                             caller_retained_);
    // Camera snapshot precedes probe mutex, matching existing lock ordering.
    const auto intent = ironman::camera_control::GetNativeYawIntent();
    Probe& probe = Global();
    std::lock_guard lock(probe.mutex);
    if (!probe.ready || probe.expired || !probe.pitch.is_open() ||
        probe.pitch_rows >= kMaxActorRows) return;
    const double retained_f27 = std::bit_cast<double>(o.retained[0][1]);
    const double retained_dt = std::bit_cast<double>(o.retained[0][2]);
    const float expected_f27 = float(double(float(double(o.config_scale) * o.scale)) *
                                      (o.invert ? -double(o.input_z) : double(o.input_z)));
    const bool camera_valid = probe.pitch_camera_time_us != 0 &&
                              probe.pitch_camera_time_us <= exit_us;
    const float mismatch = camera_valid ? exit_pitch + probe.pitch_camera_angle
        : std::numeric_limits<float>::quiet_NaN();
    probe.pitch << o.time_us << ',' << exit_us << ',' << o.actor << ',' << o.manager
                << ',' << o.character << ',' << o.caller << ',' << o.mode << ','
                << (intent.ownership == ironman::camera_control::CameraOwnership::kMouse
                        ? "mouse" : "controller") << ',' << intent.generation << ','
                << o.dt << ',' << o.scale << ',' << o.input_z << ',' << o.config_scale
                << ',' << o.invert << ',' << o.gain << ',' << expected_f27 << ','
                << retained_f27 << ',' << retained_dt << ',' << o.yaw_seen << ','
                << o.callee_preserved << ',' << o.hook_preserved << ',' << o.basis_pointer_ok
                << ',' << o.actor_pointer_ok << ',' << o.gate_valid << ',' << o.gate_s
                << ',' << o.high << ',' << o.low << ',' << o.theta << ',' << o.skip
                << ',' << o.builder_calls << ',' << o.builder_theta << ','
                << (o.builder_calls == 1 && o.builder_theta == double(o.theta));
    for (const float v : o.axis) probe.pitch << ',' << v;
    for (const float v : o.right) probe.pitch << ',' << v;
    probe.pitch << ',' << o.pitch_before << ',' << o.pitch_after << ',' << exit_pitch
                << ',' << probe.pitch_camera_time_us << ',' << probe.pitch_camera_sequence
                << ',' << (camera_valid ? exit_us - probe.pitch_camera_time_us : 0)
                << ',' << probe.pitch_camera_angle << ',' << mismatch;
    for (const auto& phase : o.retained) {
      for (const uint64_t bits : phase) probe.pitch << ',' << bits;
    }
    probe.pitch << ',' << ironman::camera_control::ExperimentalPitchSyncEnabled()
                << ',' << o.experiment_status << ',' << o.target_generation
                << ',' << o.target_sample << ',' << o.target_age_us << ',' << o.native_target
                << ',' << o.guest_target << ',' << o.boundary_pitch << ',' << o.step_bound
                << ',' << o.experimental_theta << ',' << o.adapted_f27 << ',' << o.final_theta
                << ',' << o.final_skip << ','
                << (o.builder_calls == 1 && o.builder_theta == double(o.final_theta))
                << ',' << o.guest_target - exit_pitch << ',' << o.adapted_f27_bits
                << ',' << caller_preserved << ',' << o.airborne.outer_caller
                << ',' << o.airborne.flag6 << ',' << o.airborne.actor_mode
                << ',' << o.airborne.support_function << ',' << o.airborne.support_byte
                << ',' << o.airborne.support_counter << ',' << o.airborne.qualified
                << ',' << ironman::camera_control::AirborneSyncEnabled()
                << ',' << o.landing.outer_caller << ',' << o.landing.support_function
                << ',' << o.landing.support_byte << ',' << o.landing.support_counter
                << ',' << o.landing.qualified << ',' << ironman::camera_control::LandingSyncEnabled()
                << ',' << o.chest_beam << ',' << o.boost << '\n';
    if (++probe.pitch_rows % 128 == 0) probe.pitch.flush();
  }

 private:
  PitchObservation observation_;
  PitchObservation* previous_;
  const PPCContext& context_;
  uint64_t caller_retained_[6];
  bool active_ = false;
};

}  // namespace

namespace ironman::camera_probe {

// A charge in progress runs one of two behaviors, in the air or on the ground.
bool ChargingBeamBehavior(const uint8_t* base, uint32_t behavior) {
  constexpr char hover[] = "Chest Beam Hover", ground[] = "Chest Beam Ground";
  return behavior == ResolveChestBeamBehavior(base, hover, sizeof(hover)) ||
      behavior == ResolveChestBeamBehavior(base, ground, sizeof(ground));
}

bool ChestBeamChargeSource(const uint8_t* base, uint32_t actor) {
  BeamTimer timing(BeamCost::Source);
  const uint32_t manager = g_player_manager.load(std::memory_order_acquire);
  if (!ChestBeamPlayer(base, actor, manager) || LoadGuestU32(base, actor + 16) != 4 ||
      LoadGuestU32(base, actor + 20) != 2 || LoadGuestU32(base, actor + 460) != UINT32_MAX)
    return false;
  const uint32_t behavior = LoadGuestU32(base, manager + 4516);
  constexpr char done[] = "Beam Charging Done";
  if (behavior == UINT32_MAX) return false;
  if (behavior == ResolveChestBeamBehavior(base, done, sizeof(done))) return true;
  ChestBeamTick tick;
  {
    BeamTimer waiting(BeamCost::TickWait);
    std::lock_guard lock(chest_beam_tick_mutex);
    waiting.Finish();
    tick = chest_beam_tick;
  }
  const uint64_t now = NowMicroseconds();
  return tick.actor == actor && tick.manager == manager &&
      tick.entity == LoadGuestU32(base, manager + 28) && tick.revision == PlayerIdentityRevision() &&
      tick.time_us && now >= tick.time_us && now - tick.time_us <= 100000 &&
      ChargingBeamBehavior(base, behavior);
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

uint64_t NowMicroseconds() {
  // The absolute epoch of the monotonic clock. Every probe uses this time
  // base, so the mouse and the camera records can be compared directly.
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()
                                                                 .time_since_epoch())
          .count());
}

uint64_t CameraUpdateCount() {
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  return probe.camera_rows;
}

void RecordAxis(const AxisEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.axis_rows >= kMaxAxisRows) {
    return;
  }
  probe.axis << event.time_us << ',' << event.index << ',' << event.device << ',' << event.caller
             << ',' << event.guest << ',' << event.native << ',' << event.result << ','
             << event.motion_x << ',' << event.motion_y << ',' << (event.opened ? 1 : 0) << '\n';
  ++probe.axis_rows;
  if (probe.axis_rows % 128 == 0) {
    probe.axis.flush();
  }
}

void RecordCamera(const CameraEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.camera_rows >= kMaxCameraRows) {
    return;
  }
  if (PitchProbeEnabled()) {
    probe.pitch_camera_time_us = event.time_us;
    probe.pitch_camera_sequence = event.sequence;
    probe.pitch_camera_angle = std::asin(std::clamp(-event.matrix[9], -1.0f, 1.0f));
  }
  probe.camera << event.time_us << ',' << event.sequence << ',' << event.delta;
  for (const float value : event.matrix) {
    probe.camera << ',' << value;
  }
  probe.camera << '\n';
  ++probe.camera_rows;
  probe.camera.flush();
}

void RecordInject(const InjectEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.inject_rows >= kMaxInjectRows) {
    return;
  }
  probe.inject << event.time_us << ',' << event.label << ',' << event.dx << ',' << event.dy << '\n';
  ++probe.inject_rows;
  // The injected moves are rare, so their rows are flushed at once. A run that
  // is stopped keeps the moves it made. A continuous injection writes a row
  // for every move, so the rows are flushed in blocks there.
  const bool continuous = std::string_view(event.label) == "continuous";
  if (!continuous || probe.inject_rows % 256 == 0) {
    probe.inject.flush();
  }
}

void RecordOrientation(const OrientationEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.orientation_rows >= kMaxActorRows) {
    return;
  }
  probe.orientation << event.time_us << ',' << event.exit_time_us << ',' << event.scope << ',' << event.matrix << ',' << event.actor
                    << ',' << event.caller << ',' << event.caller_function << ','
                    << (event.changed ? 1 : 0) << ',' << event.f1 << ',' << event.applied_f1
                    << ',' << event.injected_yaw << ',' << event.pending_yaw
                    << ',' << (event.sync_active ? 1 : 0);
  for (const float value : event.before) {
    probe.orientation << ',' << value;
  }
  for (const float value : event.after) {
    probe.orientation << ',' << value;
  }
  probe.orientation << '\n';
  ++probe.orientation_rows;
  if (probe.orientation_rows % 128 == 0) {
    probe.orientation.flush();
  }
}

void RecordDirection(const DirectionEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.direction_rows >= kMaxActorRows) {
    return;
  }
  probe.direction << event.time_us << ',' << event.source << ',' << event.actor << ','
                  << event.orientation << ',' << event.actor_1752 << ','
                  << event.gate_post << ',' << event.gate_branch << ','
                  << event.state << ',' << event.direction[0] << ',' << event.direction[1] << ','
                  << event.direction[2] << ',' << event.packed_xy << ',' << event.packed_z << ','
                  << event.delta << ',' << event.yaw_rate << ',' << event.pitch_rate << '\n';
  ++probe.direction_rows;
  if (probe.direction_rows % 128 == 0) {
    probe.direction.flush();
  }
}

void RecordGuest(const GuestEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.guest_rows >= kMaxGuestRows) {
    return;
  }
  probe.guest << event.time_us << ',' << event.yaw << ',' << event.pitch << ',' << event.written_yaw
               << ',' << event.written_pitch << ',' << event.dx << ',' << event.dy << '\n';
  ++probe.guest_rows;
  probe.guest.flush();
}

void RecordControllerBlock(const uint8_t* base, uint32_t entity, uint32_t controller,
                           uint64_t time_us) {
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.controller_rows >= kMaxStateRows) {
    return;
  }
  probe.controller << time_us << ',' << entity << ',' << controller;
  for (size_t index = 0; index < kControllerBlockFloats; ++index) {
    probe.controller << ','
                     << LoadGuestFloat(base, controller + kControllerBlockBase + 4 * index);
  }
  probe.controller << '\n';
  ++probe.controller_rows;
  probe.controller.flush();
}

void RecordEntity(const EntityEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.entity_rows >= kMaxEntityRows) {
    return;
  }
  probe.entity << event.time_us << ',' << event.entity << ',' << event.vtable << ',' << event.builder
               << ',' << event.updater;
  for (const float value : event.fields) {
    probe.entity << ',' << value;
  }
  probe.entity << '\n';
  ++probe.entity_rows;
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
  probe.state << event.time_us << ',' << event.entity << ',' << event.controller << ','
              << event.alternative << ',' << event.mode << ',' << event.flag << ',' << event.main_yaw
              << ',' << event.entity_yaw << ',' << event.entity_scale << ',' << event.entity_target
              << ',' << event.entity_rate;
  for (const float value : event.entity_matrix) {
    probe.state << ',' << value;
  }
  for (const float value : event.controller_matrix) {
    probe.state << ',' << value;
  }
  for (const float value : event.controller_angles) {
    probe.state << ',' << value;
  }
  for (const float value : event.controller_state) {
    probe.state << ',' << value;
  }
  for (const float value : event.controller_vector) {
    probe.state << ',' << value;
  }
  for (const float value : event.controller_flags) {
    probe.state << ',' << value;
  }
  probe.state << ',' << event.gameplay_entity << ',' << event.gameplay_vtable;
  for (const uint32_t value : event.gameplay_slots) {
    probe.state << ',' << value;
  }
  for (const uint32_t value : event.camera_slots) {
    probe.state << ',' << value;
  }
  for (const float value : event.gameplay_matrix) {
    probe.state << ',' << value;
  }
  probe.state << ',' << event.gameplay_yaw << ',' << event.gameplay_pitch;
  for (const float value : event.aim_target) {
    probe.state << ',' << value;
  }
  probe.state << '\n';
  ++probe.state_rows;
}

void RecordCameraUpdate(const uint8_t* base) {
  if (!Enabled()) {
    return;
  }
  CameraEvent event;
  event.time_us = NowMicroseconds();
  event.delta = LoadGuestFloat(base, kFrameDeltaAddress);
  for (size_t index = 0; index < 16; ++index) {
    event.matrix[index] = LoadGuestFloat(base, kCameraMatrixAddress + 4 * index);
  }
  Probe& probe = Global();
  {
    std::lock_guard lock(probe.mutex);
    event.sequence = probe.sequence++;
  }
  RecordCamera(event);
}

void RecordCameraEntity(const uint8_t* base, uint32_t main_object) {
  if (!Enabled() || main_object == 0) {
    return;
  }
  EntityEvent event;
  event.time_us = NowMicroseconds();
  const uint32_t handle = LoadGuestU32(base, main_object + 16);
  const uint8_t alternative = LoadGuestU32(base, main_object + 20) != 0 ? 1 : 0;
  const uint32_t parent = handle == 0 ? 0 : LoadGuestU32(base, handle + (alternative ? 112 : 116));
  const uint32_t entity = parent == 0 ? 0 : parent + (alternative ? 104 : 108);
  event.entity = entity;
  if (entity == 0) {
    RecordEntity(event);
    return;
  }
  event.vtable = LoadGuestU32(base, entity);
  if (event.vtable != 0) {
    event.builder = LoadGuestU32(base, event.vtable + 4);
    event.updater = LoadGuestU32(base, event.vtable + 16);
  }
  for (size_t index = 0; index < kEntityFieldCount; ++index) {
    event.fields[index] = LoadGuestFloat(base, entity + 4 * index);
  }
  RecordEntity(event);
}

void RecordCameraState(const uint8_t* base, uint32_t main_object) {
  if (!Enabled() || main_object == 0) {
    return;
  }
  StateEvent event;
  event.time_us = NowMicroseconds();
  event.alternative = LoadGuestU32(base, main_object + 20) != 0 ? 1 : 0;
  event.main_yaw = LoadGuestFloat(base, main_object + 160);
  const uint32_t handle = LoadGuestU32(base, main_object + 16);
  const uint32_t parent = handle == 0 ? 0 : LoadGuestU32(base, handle + (event.alternative ? 112 : 116));
  const uint32_t entity = parent == 0 ? 0 : parent + (event.alternative ? 104 : 108);
  event.entity = entity;
  if (entity == 0) {
    RecordState(event);
    return;
  }
  // The controller of the camera sits in front of the entity. It owns the
  // angles that the guest integrates into the camera matrix.
  const uint32_t controller = entity - 108;
  event.controller = controller;
  // The gameplay camera is the other child of the main object. It is
  // resolved even when the game shows the title, so the vtable of the
  // gameplay camera can be compared with the vtable of the title camera.
  const uint32_t gameplay_parent = handle == 0 ? 0 : LoadGuestU32(base, handle + 112);
  const uint32_t gameplay_entity = gameplay_parent == 0 ? 0 : gameplay_parent + 104;
  event.gameplay_entity = gameplay_entity;
  if (gameplay_entity != 0) {
    event.gameplay_vtable = LoadGuestU32(base, gameplay_entity);
    for (size_t index = 0; index < 8; ++index) {
      event.gameplay_slots[index] = LoadGuestU32(base, event.gameplay_vtable + 4 * index);
    }
    for (size_t index = 0; index < 16; ++index) {
      event.gameplay_matrix[index] = LoadGuestFloat(base, gameplay_entity + 8 + 4 * index);
    }
    event.gameplay_yaw = LoadGuestFloat(base, gameplay_entity + 160);
    event.gameplay_pitch = LoadGuestFloat(base, gameplay_entity + 164);
  }
  for (size_t index = 0; index < 4; ++index) {
    event.aim_target[index] = LoadGuestFloat(base, kAimTargetAddress + 4 * index);
  }
  const uint32_t vtable = LoadGuestU32(base, entity);
  for (size_t index = 0; index < 8; ++index) {
    event.camera_slots[index] = LoadGuestU32(base, vtable + 4 * index);
  }
  event.mode = LoadGuestU32(base, entity + 748);
  event.flag = LoadGuestU32(base, entity + 752);
  event.entity_yaw = LoadGuestFloat(base, entity + 264);
  event.entity_scale = LoadGuestFloat(base, entity + 296);
  event.entity_target = LoadGuestFloat(base, entity + 676);
  event.entity_rate = LoadGuestFloat(base, entity + 680);
  for (size_t index = 0; index < 16; ++index) {
    event.entity_matrix[index] = LoadGuestFloat(base, entity + 756 + 4 * index);
  }
  for (size_t index = 0; index < 8; ++index) {
    event.controller_matrix[index] = LoadGuestFloat(base, controller + 384 + 4 * index);
  }
  const uint32_t angle_offsets[8] = {656, 660, 664, 672, 676, 680, 684, 688};
  for (size_t index = 0; index < 8; ++index) {
    event.controller_angles[index] = LoadGuestFloat(base, controller + angle_offsets[index]);
  }
  const uint32_t state_offsets[8] = {692, 696, 700, 716, 720, 736, 744, 800};
  for (size_t index = 0; index < 8; ++index) {
    event.controller_state[index] = LoadGuestFloat(base, controller + state_offsets[index]);
  }
  const uint32_t vector_offsets[8] = {816, 820, 828, 832, 840, 844, 848, 852};
  for (size_t index = 0; index < 8; ++index) {
    event.controller_vector[index] = LoadGuestFloat(base, controller + vector_offsets[index]);
  }
  const uint32_t flag_offsets[8] = {804, 808, 812, 856, 860, 864, 868, 872};
  for (size_t index = 0; index < 8; ++index) {
    event.controller_flags[index] = LoadGuestFloat(base, controller + flag_offsets[index]);
  }
  for (size_t index = 0; index < kControllerBlockFloats; ++index) {
    event.controller_block[index] =
        LoadGuestFloat(base, controller + kControllerBlockBase + 4 * index);
  }
  RecordState(event);
  RecordControllerBlock(base, entity, controller, event.time_us);
}

bool ActorEnabled() {
  static std::once_flag flag;
  static bool enabled = false;
  std::call_once(flag, [] {
    enabled = rex::platform::GetEnvironmentValue("IRONMAN_ACTOR_PROBE").value_or("") == "1";
  });
  return enabled;
}

bool CharacterReady() { return g_character_ready.load(std::memory_order_acquire); }

void RecordDeliveredLookAxis(uint32_t index, float value, uint64_t time_us) {
  if (index == 20) {
    g_delivered_axis_x.store(value, std::memory_order_relaxed);
  } else if (index == 21) {
    g_delivered_axis_y.store(value, std::memory_order_relaxed);
  } else {
    return;
  }
  g_delivered_axis_time_us.store(time_us, std::memory_order_release);
}

bool PlayerIdentityReady() {
  return g_player_identity_ready.load(std::memory_order_acquire) &&
         g_player_actor.load(std::memory_order_acquire) != 0 &&
         g_player_character.load(std::memory_order_acquire) != 0;
}

uint32_t PlayerActor() {
  return g_player_actor.load(std::memory_order_acquire);
}

uint64_t PlayerIdentityRevision() {
  return g_player_identity_revision.load(std::memory_order_acquire);
}

bool CameraContextProbeEnabled() {
  static const bool enabled = rex::platform::GetEnvironmentValue(
      "IRONMAN_CAMERA_CONTEXT_PROBE").value_or("") == "1";
  return enabled;
}

uint64_t RecordCameraContext(const uint8_t* base, CameraContextPath path, const char* phase,
    uint32_t entity, uint32_t controller, uint32_t caller, bool native_candidate, uint64_t pair) {
  if (!CameraContextProbeEnabled()) return 0;
  constexpr uint32_t kLongVtable = 0x820B5544, kQuickVtable = 0x820B53DC;
  const uint32_t vtable = entity >= 0x10000 && entity <= UINT32_MAX - 176 && !(entity & 3)
      ? LoadGuestU32(base, entity) : 0;
  const bool long_valid = controller >= 0x10000 && controller <= UINT32_MAX - 960 &&
      entity == controller + 108 && vtable == kLongVtable;
  const bool quick_valid = entity && vtable == kQuickVtable;
  uint32_t actor = PlayerActor(), manager = g_player_manager.load(std::memory_order_acquire);
  const bool identity = ActorEnabled() && PlayerIdentityReady() && actor == ActorPointer() &&
      manager && LoadGuestU32(base, manager + 104) == actor &&
      LoadGuestU32(base, actor + 4) == manager;
  if (!identity) actor = manager = 0;
  const uint32_t state = actor ? LoadGuestU32(base, actor + 16) : UINT32_MAX;
  const uint32_t override_state = actor ? LoadGuestU32(base, actor + 460) : UINT32_MAX;
  const uint32_t type = (long_valid || quick_valid) ? LoadGuestU32(base, entity + 4) : UINT32_MAX;
  const uint32_t mode = long_valid ? LoadGuestU32(base, controller + 856) : UINT32_MAX;
  const uint32_t submode = long_valid ? LoadGuestU32(base, controller + 860) : UINT32_MAX;
  const uint32_t override_camera = long_valid ? LoadGuestU8(base, controller + 116) : UINT32_MAX;
  const uint32_t disabled = long_valid ? LoadGuestU8(base, controller + 945) : UINT32_MAX;
  const uint32_t notify = long_valid ? LoadGuestU8(base, controller + 946) : UINT32_MAX;
  const uint32_t target_type = long_valid ? LoadGuestU32(base, controller + 336) : UINT32_MAX;
  const uint32_t target = long_valid ? LoadGuestU32(base, controller + 644) : 0;
  const uint32_t secondary = long_valid ? LoadGuestU32(base, controller + 648) : 0;
  const uint64_t now = NowMicroseconds();
  struct Gate { uint64_t time = 0; std::array<uint32_t, 16> signature{}; };
  struct Output {
    std::mutex mutex;
    std::ofstream file;
    bool attempted = false;
    uint64_t origin = 0, next_pair = 0;
    size_t rows = 0;
    std::array<Gate, 4> gates;
  };
  static Output output;
  const std::array<uint32_t, 16> signature{entity, controller, actor, manager, state,
      override_state, type, mode, submode, override_camera, disabled, notify, target_type,
      target, secondary, caller};
  {
    std::lock_guard lock(output.mutex);
    if (!output.attempted) {
      output.attempted = true;
      output.origin = now;
      const auto file = rex::platform::GetEnvironmentValue("IRONMAN_CAMERA_PROBE_FILE");
      if (file && !file->empty()) output.file.open(*file + ".context.csv", std::ios::binary);
      if (output.file.is_open()) {
        output.file << std::setprecision(17)
            << "time_us,pair,path,phase,caller,entity,vtable,controller,controller_valid,quick_valid,"
               "camera_type,movie_mode,movie_submode,inhibit116,disable945,notify946,target_type,"
               "target_holder,secondary_holder,transition_time,transition_duration,identity_valid,"
               "identity_revision,actor,manager,player_entity,character,"
               "actor_state,actor_mode,actor_override,owner,generation,sample,intent_yaw,look_yaw,"
               "reference_yaw,reference_actor,reference_controller,has_reference,native_candidate,native_applied,"
               "native_dx,native_dy,entity_offset_yaw_deg,entity_offset_pitch_deg,"
               "consumer_actor,consumer_generation,consumer_baseline,"
               "consumer_consumed,consumer_initialized,min_generation,normal_yaw_calls,"
               "normal_pitch_calls,flight_calls,flight_look_x,flight_look_z,flight_roll";
        for (const char* basis : {"look160", "look224", "frame512", "entity_basis", "camera"})
          for (unsigned i = 0; i < 9; ++i) output.file << ',' << basis << i;
        output.file << ",quick_yaw,quick_pitch,quick_yaw_scale,quick_pitch_scale,"
                       "authority_enabled,authority_active,authority_lockout,authority_reason,"
                       "authority_epoch,sink_epoch,authority_drops,authority_returns,sink_ready,"
                       "sink_time_us,sink_holder,sink_updating,player_holder,"
                       "airborne_enabled,normal_sink_caller\n";
      }
    }
    if (!output.file.is_open() || output.rows >= 60000 || now < output.origin ||
        now - output.origin > 600000000) return 0;
    if (!pair) {
      auto& gate = output.gates[static_cast<size_t>(path)];
      if (gate.time && signature == gate.signature && now >= gate.time &&
          now - gate.time < 200000) return 0;
      gate = {now, signature};
      pair = ++output.next_pair;
    }
  }
  // No camera/consumer acquisition while holding output, and no guest callbacks.
  // These are sequential snapshots, not one atomic camera/consumer transaction.
  const auto camera = camera_control::GetNativeCameraDiagnosticState();
  const uint64_t applied = camera_control::AppliedCount();
  const float dx = camera_control::LastMotionX(), dy = camera_control::LastMotionY();
  const float offset_yaw = camera_control::OffsetYawDegrees();
  const float offset_pitch = camera_control::OffsetPitchDegrees();
  uint32_t consumer_actor;
  uint64_t consumer_generation, floor;
  float baseline, consumed;
  bool initialized;
  {
    std::lock_guard lock(character_consumer_mutex);
    consumer_actor = character_consumer_actor;
    consumer_generation = character_consumer_generation;
    baseline = character_consumer_baseline;
    consumed = character_consumer_consumed;
    initialized = character_consumer_initialized;
    floor = character_consumer_min_generation;
  }
  const float missing = std::numeric_limits<float>::quiet_NaN();
  const auto field = [&](uint32_t object, uint32_t offset) {
    return object ? LoadGuestFloat(base, object + offset) : missing;
  };
  std::lock_guard lock(output.mutex);
  if (output.rows >= 60000) return 0;
  output.file << now << ',' << pair << ',' << static_cast<unsigned>(path) << ',' << phase << ','
      << caller << ',' << entity << ',' << vtable << ',' << controller << ',' << long_valid << ','
      << quick_valid << ',' << type << ',' << mode << ',' << submode << ',' << override_camera << ','
      << disabled << ',' << notify << ',' << target_type << ',' << target << ',' << secondary << ','
      << field(long_valid ? controller : 0, 288) << ','
      << field(long_valid ? controller : 0, 292) << ',' << identity << ','
      << PlayerIdentityRevision() << ',' << actor << ',' << manager << ','
      << (manager ? LoadGuestU32(base, manager + 28) : 0) << ','
      << (identity ? g_player_character.load(std::memory_order_acquire) : 0) << ',' << state << ','
      << (actor ? LoadGuestU32(base, actor + 20) : UINT32_MAX) << ',' << override_state << ','
      << static_cast<unsigned>(camera.intent.ownership) << ',' << camera.intent.generation << ','
      << camera.intent.sample << ',' << camera.intent.yaw << ',' << camera.look_yaw << ','
      << camera.reference_yaw << ',' << camera.reference_actor << ',' << camera.reference_controller << ','
      << camera.has_reference << ',' << native_candidate << ',' << applied << ',' << dx << ',' << dy << ','
      << offset_yaw << ',' << offset_pitch << ','
      << consumer_actor << ',' << consumer_generation << ',' << baseline << ',' << consumed << ','
      << initialized << ',' << floor << ',' << g_context_normal_yaw_calls.load() << ','
      << g_context_normal_pitch_calls.load() << ',' << g_context_flight_calls.load() << ','
      << field(actor, 80) << ',' << field(actor, 88) << ',' << field(actor, 364);
  for (const uint32_t address : {actor ? actor + 160 : 0, actor ? actor + 224 : 0,
      long_valid ? controller + 512 : 0,
      long_valid ? entity + 20 : quick_valid ? entity + 8 : 0, kCameraMatrixAddress}) {
    for (unsigned i = 0; i < 9; ++i)
      output.file << ',' << field(address, (i / 3) * 16 + (i % 3) * 4);
  }
  for (const uint32_t offset : {160u, 164u, 168u, 172u})
    output.file << ',' << field(quick_valid ? entity : 0, offset);
  output.file << ',' << camera.authority_enabled << ',' << camera.authority_active << ','
      << camera.authority_lockout << ',' << camera.authority_reason << ',' << camera.authority_epoch
      << ',' << camera.sink_epoch << ',' << camera.authority_drops << ',' << camera.authority_returns
      << ',' << camera.sink_ready << ',' << camera.sink_time_us << ',' << camera.sink_holder
              << ',' << camera.sink_updating << ',' << (manager ? LoadGuestU32(base, manager + 16) : 0)
              << ',' << camera.airborne_enabled << ',' << camera.normal_sink_caller << '\n';
  ++output.rows;
  output.file.flush();
  return pair;
}

void RebaseCharacterYawConsumer(float intent, uint64_t sample, uint64_t generation,
                                uint32_t actor, const char* reason) {
  // Called with camera lock held: same camera -> consumer order as ownership.
  std::lock_guard lock(character_consumer_mutex);
  character_consumer_min_generation = std::max(character_consumer_min_generation, generation);
  CharacterSyncConsumerInit({intent, sample, generation, camera_control::CameraOwnership::kMouse},
                            actor, reason);
}

void CharacterSyncConsumerInvalidate(uint64_t min_generation) {
  std::lock_guard lock(character_consumer_mutex);
  character_consumer_initialized = false;
  if (min_generation > character_consumer_min_generation) {
    character_consumer_min_generation = min_generation;
  }
  WriteReferenceLifecycle("ownership_consumer_invalidate", "after");
}

bool ReferenceLifecycleEnabled() { return MovementProbeEnabled(); }

void RecordCameraLifecycle(const char* event, const char* phase,
                          const camera_control::NativeCameraDiagnosticState& camera) {
  if (!MovementProbeEnabled()) return;
  std::lock_guard lock(character_consumer_mutex);
  WriteReferenceLifecycle(event, phase, &camera);
}

uint32_t ActorUpdateCount() { return g_actor_updates.load(std::memory_order_relaxed); }

void RecordActor(const ActorEvent& event) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.actor_rows >= kMaxActorRows) {
    return;
  }
  probe.actor << event.time_us << ',' << event.actor << ',' << event.manager << ',' << event.entity
              << ',' << event.state << ',' << event.vtable << ',' << event.facing_updates << ','
              << event.target_yaw << ',' << event.facing << ',' << event.look_eased << ','
              << event.look_accum << ',' << event.look_prev << ',' << event.look_rate << ','
              << event.look_sensitivity << ',' << event.look_ease_min << ','
              << event.look_ease_max << ',' << event.look_negative << ','
              << event.look_negative_scale << ',' << event.look_scale << ',' << event.gate << ','
              << event.camera_yaw << ',' << event.camera_pitch << ','
              << event.delivered_axis_x << ',' << event.delivered_axis_y << ','
              << event.delivered_axis_time_us << ',' << event.character_object << ','
              << event.character_vtable;
  for (const float value : event.orientation) {
    probe.actor << ',' << value;
  }
  probe.actor << ',' << event.yaw;
  for (const float value : event.character_look) {
    probe.actor << ',' << value;
  }
  for (const float value : event.entity_matrix) {
    probe.actor << ',' << value;
  }
  probe.actor << ',' << event.entity_yaw;
  for (const uint32_t value : event.slots) {
    probe.actor << ',' << value;
  }
  probe.actor << ',' << event.manager_vtable;
  for (const uint32_t value : event.manager_slots) {
    probe.actor << ',' << value;
  }
  probe.actor << '\n';
  ++probe.actor_rows;
  if (probe.actor_rows % 128 == 0) {
    probe.actor.flush();
  }
}

void RecordActorState(const uint8_t* base, uint32_t actor) {
  if (!ActorEnabled() || actor == 0) {
    return;
  }
  // The manager of the character owns the actor controller and the look input
  // of the player.
  const uint32_t manager = LoadGuestU32(base, actor + 4);
  if (manager == 0) {
    if ((camera_control::ContextReferenceEnabled() || camera_control::CameraAuthorityEnabled()) &&
        g_player_identity_ready.exchange(false, std::memory_order_acq_rel)) {
      g_player_identity_revision.fetch_add(1, std::memory_order_acq_rel);
      std::lock_guard lock(character_consumer_mutex);
      character_consumer_initialized = false;
      WriteReferenceLifecycle("context_identity_loss", "after");
    }
    return;
  }
  const uint32_t player_entity = LoadGuestU32(base, manager + 28);
  const uint32_t character = ResolveCharacterObject(base, manager);
  const uint32_t character_vtable = character ? LoadGuestU32(base, character) : 0;
  const bool identity_matches =
      character != 0 && character_vtable != 0 &&
      LoadGuestU32(base, manager + 104) == actor && LoadGuestU32(base, actor + 4) == manager;
  if (identity_matches) {
    if ((camera_control::ContextReferenceEnabled() || camera_control::CameraAuthorityEnabled()) &&
        (!g_player_identity_ready.load(std::memory_order_acquire) ||
         g_player_manager.load(std::memory_order_acquire) != manager ||
         g_player_actor.load(std::memory_order_acquire) != actor ||
         g_player_entity.load(std::memory_order_acquire) != player_entity ||
         g_player_character.load(std::memory_order_acquire) != character)) {
      g_player_identity_revision.fetch_add(1, std::memory_order_acq_rel);
    }
    g_player_manager.store(manager, std::memory_order_release);
    g_player_actor.store(actor, std::memory_order_release);
    g_player_character.store(character, std::memory_order_release);
    if (camera_control::ContextReferenceEnabled() || camera_control::CameraAuthorityEnabled()) {
      g_player_entity.store(player_entity, std::memory_order_release);
    }
    g_player_identity_ready.store(true, std::memory_order_release);
  } else {
    if ((camera_control::ContextReferenceEnabled() || camera_control::CameraAuthorityEnabled()) &&
        g_player_identity_ready.load(std::memory_order_acquire)) {
      g_player_identity_revision.fetch_add(1, std::memory_order_acq_rel);
    }
    g_player_identity_ready.store(false, std::memory_order_release);
    // Invalidate consumer state on identity loss so stale yaw is not
    // replayed after the player identity changes.
    {
      std::lock_guard lock(character_consumer_mutex);
      const bool was_initialized = character_consumer_initialized;
      character_consumer_initialized = false;
      if (was_initialized) WriteReferenceLifecycle("identity_loss", "after");
    }
  }
  {
    Probe& probe = Global();
    probe.actor_pointer.store(actor, std::memory_order_relaxed);
  }
  // The update of the actor controller only runs while the character is in
  // the world, so the first actor row is the readiness of the game.
  g_character_ready.store(true, std::memory_order_release);
  g_actor_updates.fetch_add(1, std::memory_order_relaxed);
  // Sample on the actor update thread; the recording/marker thread never
  // dereferences guest pointers. Invalid transforms age out of the checkpoint.
  if (identity_matches && replay::Active()) {
    uint32_t getter = 0;
    const uint32_t position = MovementEntityField(base, player_entity, 72, getter);
    if (position) {
      const float x = -LoadGuestFloat(base, kCameraMatrixAddress + 32);
      const float y = -LoadGuestFloat(base, kCameraMatrixAddress + 36);
      const float z = -LoadGuestFloat(base, kCameraMatrixAddress + 40);
      const float length = x * x + y * y + z * z;
      if (length > 0.5f && length < 1.5f && x * x + z * z > 0.01f)
        replay::ObserveActor({LoadGuestFloat(base, position),
                              LoadGuestFloat(base, position + 4),
                              LoadGuestFloat(base, position + 8)},
                             LoadGuestU32(base, actor + 16), std::atan2(x, z),
                             PlayerIdentityRevision());
    }
  }
  // Identity is runtime state; the field/vtable dump is diagnostic only.
  if (!Enabled()) return;
  ActorEvent event;
  event.time_us = NowMicroseconds();
  event.actor = actor;
  event.manager = manager;
  event.state = LoadGuestU32(base, actor + 16);
  event.vtable = LoadGuestU32(base, actor);
  event.facing_updates = g_facing_updates.load(std::memory_order_relaxed);
  event.target_yaw = LoadGuestFloat(base, actor + 24);
  event.facing = LoadGuestFloat(base, actor + 96);
  event.look_eased = LoadGuestFloat(base, manager + 112);
  event.look_accum = LoadGuestFloat(base, manager + 4536);
  event.look_prev = LoadGuestFloat(base, manager + 4540);
  event.look_rate = LoadGuestFloat(base, manager + 4544);
  event.look_sensitivity = LoadGuestFloat(base, manager + 4548);
  event.look_ease_min = LoadGuestFloat(base, manager + 4552);
  event.look_ease_max = LoadGuestFloat(base, manager + 4556);
  event.look_negative = LoadGuestFloat(base, manager + 4564);
  event.look_negative_scale = LoadGuestFloat(base, manager + 4568);
  event.look_scale = LoadGuestFloat(base, manager + 4572);
  event.gate = LoadGuestFloat(base, actor + 672);
  event.delivered_axis_x = g_delivered_axis_x.load(std::memory_order_relaxed);
  event.delivered_axis_y = g_delivered_axis_y.load(std::memory_order_relaxed);
  event.delivered_axis_time_us = g_delivered_axis_time_us.load(std::memory_order_relaxed);
  if (character != 0) {
    for (size_t index = 0; index < 5; ++index) {
      event.character_look[index] = LoadGuestFloat(base, character + 200 + 4 * index);
    }
  }
  for (size_t index = 0; index < kActorOrientationFloats; ++index) {
    event.orientation[index] = LoadGuestFloat(base, actor + 160 + 4 * index);
  }
  event.yaw = LoadGuestFloat(base, actor + 364);
  // The entity of the character belongs to the manager, which owns the look
  // input of the player. Its transform shows the orientation of the character
  // in the world.
  const uint32_t entity = player_entity;
  if (entity != 0) {
    for (size_t index = 0; index < 16; ++index) {
      event.entity_matrix[index] = LoadGuestFloat(base, entity + 756 + 4 * index);
    }
    event.entity_yaw = LoadGuestFloat(base, entity + 264);
  }
  // The camera matrix of the frame holds the camera with the negative forward
  // vector in its third row, so the yaw of the camera is the yaw of that row.
  // The guest rows of the probe use the same convention, so the camera yaw of
  // the actor rows and the camera yaw of the camera rows are the same angle.
  const float camera_forward_x = -LoadGuestFloat(base, kCameraMatrixAddress + 32);
  const float camera_forward_y = -LoadGuestFloat(base, kCameraMatrixAddress + 36);
  const float camera_forward_z = -LoadGuestFloat(base, kCameraMatrixAddress + 40);
  event.camera_yaw = std::atan2(camera_forward_x, camera_forward_z);
  event.camera_pitch = std::asin(std::clamp(camera_forward_y, -1.0f, 1.0f));
  event.entity = player_entity;
  event.character_object = character;
  event.character_vtable = character_vtable;
  if (event.vtable != 0) {
    for (size_t index = 0; index < kActorVtableSlots; ++index) {
      event.slots[index] = LoadGuestU32(base, event.vtable + 4 * index);
    }
  }
  event.manager_vtable = LoadGuestU32(base, manager);
  if (event.manager_vtable != 0) {
    for (size_t index = 0; index < kManagerVtableSlots; ++index) {
      event.manager_slots[index] = LoadGuestU32(base, event.manager_vtable + 4 * index);
    }
  }
  RecordActor(event);
}

uint32_t ActorPointer() {
  Probe& probe = Global();
  return probe.actor_pointer.load(std::memory_order_relaxed);
}

float LoadActorYaw(const uint8_t* base, uint32_t actor) {
  if (actor == 0) {
    return 0.0f;
  }
  return LoadGuestFloat(base, actor + 24);
}

uint32_t LoadActorPointer(const uint8_t* base, uint32_t address) {
  if (address == 0) {
    return 0;
  }
  return LoadGuestU32(base, address);
}

void RecordActorYawChange(const char* scope, uint32_t actor, float before, float after) {
  if (!Enabled()) {
    return;
  }
  Probe& probe = Global();
  std::lock_guard lock(probe.mutex);
  if (!probe.ready || probe.expired || probe.actor_yaw_rows >= kMaxActorRows) {
    return;
  }
  probe.actor_yaw << NowMicroseconds() << ',' << scope << ',' << actor << ',' << before << ','
                   << after << '\n';
  ++probe.actor_yaw_rows;
  probe.actor_yaw.flush();
}

float BeginActorYawWatch(const uint8_t* base) {
  if (!ActorEnabled()) {
    return std::numeric_limits<float>::quiet_NaN();
  }
  const uint32_t actor = ActorPointer();
  if (actor == 0) {
    return std::numeric_limits<float>::quiet_NaN();
  }
  return LoadActorYaw(base, actor);
}

void EndActorYawWatch(const uint8_t* base, float before, const char* scope) {
  if (std::isnan(before)) {
    return;
  }
  const uint32_t actor = ActorPointer();
  if (actor == 0) {
    return;
  }
  const float after = LoadActorYaw(base, actor);
  if (before != after) {
    RecordActorYawChange(scope, actor, before, after);
  }
}

uint32_t ActorFacingUpdateCount() { return g_facing_updates.load(std::memory_order_relaxed); }

void RecordActorFacingUpdate() { g_facing_updates.fetch_add(1, std::memory_order_relaxed); }

}  // namespace ironman::camera_probe

// Original long-camera update, including paths that return before the solver.
extern "C" REX_FUNC(__imp__sub_822F2460);
REX_HOOK_RAW(sub_822F2460) {
  using namespace ironman::camera_probe;
  const uint32_t entity = ctx.r3.u32, caller = uint32_t(ctx.lr);
  const uint32_t controller = entity >= 108 ? entity - 108 : 0;
  const uint64_t pair = CameraContextProbeEnabled()
      ? RecordCameraContext(base, CameraContextPath::kUpdate, "before_guest",
                            entity, controller, caller, false) : 0;
  __imp__sub_822F2460(ctx, base);
  if (pair) RecordCameraContext(base, CameraContextPath::kUpdate, "after_guest",
                                entity, controller, caller, false, pair);
}

// All four observers call the original exactly once with the incoming context.
// The tiny proxy setter is scoped to the two verified submission call sites.
extern "C" REX_FUNC(__imp__sub_822BE950);
REX_HOOK_RAW(sub_822BE950) {
  std::optional<MovementPhysicsScope> trace;
  if (MovementPhysicsProbeEnabled()) trace.emplace(ctx, base, "root_consumer",
      MovementPhysicsScope::Object::kActor, ctx.f1.f64, ctx.r5.u32);
  __imp__sub_822BE950(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_82217DA8);
REX_HOOK_RAW(sub_82217DA8) {
  std::optional<MovementPhysicsScope> trace;
  if (MovementPhysicsProbeEnabled()) trace.emplace(ctx, base, "entity_work",
      MovementPhysicsScope::Object::kEntity, ctx.f1.f64);
  __imp__sub_82217DA8(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_825B4EF0);
REX_HOOK_RAW(sub_825B4EF0) {
  std::optional<MovementPhysicsScope> trace;
  if (MovementPhysicsProbeEnabled() &&
      (ctx.lr == 0x82218C4C || ctx.lr == 0x82218344))
    trace.emplace(ctx, base, "proxy_velocity_submit", MovementPhysicsScope::Object::kProxy,
        std::numeric_limits<double>::quiet_NaN(), 0, ctx.r4.u32);
  __imp__sub_825B4EF0(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_825B7050);
REX_HOOK_RAW(sub_825B7050) {
  std::optional<MovementPhysicsScope> trace;
  if (MovementPhysicsProbeEnabled() && ctx.lr == 0x822183EC &&
      ctx.r4.u32 >= 0x10000 && !(ctx.r4.u32 & 3) && ctx.r4.u32 <= UINT32_MAX - 16)
    trace.emplace(ctx, base, "proxy_integrate", MovementPhysicsScope::Object::kProxy,
        LoadGuestFloat(base, ctx.r4.u32 + 8));
  __imp__sub_825B7050(ctx, base);
}

// Exact original flight call scope. The later relative-look adapter does not
// alter this entry's arguments or invoke the guest function a second time.
extern "C" REX_FUNC(__imp__sub_822C0370);
REX_HOOK_RAW(sub_822C0370) {
  std::optional<FlightObservationScope> flight;
  if (FlightLookProbeEnabled() || ironman::camera_control::FlightLookEnabled() ||
      FlightPitchOption() != ironman::FlightPitch::Guest)
    flight.emplace(ctx, base);
  if (ironman::camera_probe::CameraContextProbeEnabled() &&
      ironman::camera_probe::PlayerIdentityReady() &&
      ctx.r3.u32 == ironman::camera_probe::PlayerActor()) {
    g_context_flight_calls.fetch_add(1, std::memory_order_relaxed);
  }
  __imp__sub_822C0370(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_8229D3F0);
REX_HOOK_RAW(sub_8229D3F0) {
  if (auto* o = g_flight_observation;
      o && uint32_t(ctx.lr) == 0x822C04EC && ctx.r4.u32 == o->actor + 64 &&
      ctx.r1.u32 == o->sp - 400 && ctx.r5.u32 == ctx.r1.u32 + 80) {
    const uint32_t field = ctx.r5.u32 + 8;
    const float original = LoadGuestFloat(base, field);
    o->steer_damper_z = original;
    if (auto steer = ironman::FlightSteeringOverride(
            FlightPitchOption(), float(double(o->steer_z) * o->scale),
            o->steer_invert_z != 0, original)) {
      // Only the caller-owned scratch vector is changed, not an actor,
      // character preference, input device, or relative-look vector.
      auto* slot = const_cast<uint8_t*>(base) + field;
      const uint32_t encoded = std::byteswap(std::bit_cast<uint32_t>(*steer));
      const uint32_t saved = std::byteswap(std::bit_cast<uint32_t>(original));
      std::memcpy(slot, &encoded, sizeof(encoded));
      o->steer_damper_z = *steer;
      o->steer_override = true;
      __imp__sub_8229D3F0(ctx, base);
      std::memcpy(slot, &saved, sizeof(saved));
      return;
    }
  }
  if (auto* o = g_flight_observation; o && ctx.r4.u32 == o->actor + 80) {
    if (uint32_t(ctx.lr) == 0x822C09BC) ++o->target_calls;
    if (uint32_t(ctx.lr) == 0x822C0A0C) ++o->manual_calls;
  }
  __imp__sub_8229D3F0(ctx, base);
}

// Observe only the title's original successful/failed XInput reads at its two
// known poll call sites. The wrapper and SDK query still execute exactly once.
extern "C" REX_FUNC(__imp__sub_82357F98);
REX_HOOK_RAW(sub_82357F98) {
  const bool observe = MovementProbeEnabled() || AttackAnimationProbeEnabled();
  const uint32_t user = observe ? ctx.r3.u32 : UINT32_MAX;
  const uint32_t buffer = observe ? ctx.r4.u32 : 0;
  const uint32_t caller = observe ? uint32_t(ctx.lr) : 0;
  __imp__sub_82357F98(ctx, base);
  if (!observe || user != 0 || buffer < 448 ||
      (caller != 0x8227A890 && caller != 0x8227A8AC)) return;
  MovementPadSample sample;
  sample.time_us = ironman::camera_probe::NowMicroseconds();
  sample.device = buffer - 448;
  sample.user = user;
  sample.status = ctx.r3.u32;
  if (sample.status == 0) {
    sample.packet = LoadGuestU32(base, buffer);
    sample.buttons = MovementU16(base, buffer + 4);
    sample.lt = base[buffer + 6]; sample.rt = base[buffer + 7];
    sample.left_x = std::bit_cast<int16_t>(MovementU16(base, buffer + 8));
    sample.left_y = std::bit_cast<int16_t>(MovementU16(base, buffer + 10));
    sample.right_x = std::bit_cast<int16_t>(MovementU16(base, buffer + 12));
    sample.right_y = std::bit_cast<int16_t>(MovementU16(base, buffer + 14));
  }
  std::lock_guard lock(movement_pad_mutex);
  movement_pad = sample;
}

namespace {

// Compare the input reaching the guest to the original shootBehavior field.
// This is a graph input observation, not a clip/layer or visibility readback.
void RecordAttackAnimation(const uint8_t* base, uint32_t actor) {
  using namespace ironman::camera_probe;
  if (!actor || !PlayerIdentityReady() || actor != PlayerActor() || actor != ActorPointer()) return;
  const uint32_t manager = g_player_manager.load(std::memory_order_acquire);
  if (!manager || LoadGuestU32(base, actor + 4) != manager ||
      LoadGuestU32(base, manager + 104) != actor || LoadGuestU32(base, manager + 12) != 1) return;
  const uint32_t animation = LoadGuestU32(base, manager + 108);
  if (!animation) return;
  MovementPadSample pad;
  {
    std::lock_guard lock(movement_pad_mutex);
    pad = movement_pad;
  }
  const uint64_t now = NowMicroseconds();
  if (!pad.time_us || pad.status || now < pad.time_us || now - pad.time_us > 100000) return;
  const float shoot = LoadGuestFloat(base, animation + 1844);
  const uint32_t behavior = LoadGuestU32(base, manager + 4516);
  const uint64_t revision = PlayerIdentityRevision();
  struct Trace {
    std::mutex mutex;
    std::ofstream file;
    size_t rows = 0;
    bool previous = false;
    const uint64_t start = NowMicroseconds();
    Trace() {
      const auto path = rex::platform::GetEnvironmentValue("IRONMAN_CAMERA_PROBE_FILE");
      if (path && !path->empty()) {
        file.open(*path + ".attack-animation.csv", std::ios::binary | std::ios::trunc);
        if (file) file << "time_us,revision,actor,manager,animation,state,mode,behavior,"
                         "shoot_behavior,poll_us,packet,buttons,main_rt,special_y,auxiliary_x\n";
      }
    }
  };
  static Trace trace;
  const bool special = (pad.buttons & 0x8000) != 0;
  const bool auxiliary = (pad.buttons & 0x4000) != 0;
  // The guest's idle blend rests at 0.01; do not spend the budget on idle.
  const bool active = pad.rt || special || auxiliary || (std::isfinite(shoot) && shoot > 0.01f);
  std::lock_guard lock(trace.mutex);
  if (!trace.file.is_open() || trace.rows >= 12000 || (now >= trace.start && now - trace.start > 600000000ull) ||
      revision != PlayerIdentityRevision()) return;
  if (!active && !trace.previous && trace.rows) return;
  trace.previous = active;
  trace.file << now << ',' << revision << ',' << actor << ',' << manager << ',' << animation << ','
             << LoadGuestU32(base, actor + 16) << ',' << LoadGuestU32(base, actor + 20) << ','
             << behavior << ',' << shoot << ',' << pad.time_us << ',' << pad.packet << ','
             << pad.buttons << ',' << unsigned(pad.rt) << ',' << special << ',' << auxiliary << '\n';
  if (++trace.rows % 32 == 0 || !active) trace.file.flush();
}

}  // namespace
// Observe the exact state-0 velocity construction in BD9A8, before its look
// update. Other calls to this helper can be animation/facing calculations and
// must not overwrite the movement result or conversion-time basis.
extern "C" REX_FUNC(__imp__sub_822BC098);
REX_HOOK_RAW(sub_822BC098) {
  MovementObservation* o = g_movement_observation;
  const uint32_t output = o ? ctx.r3.u32 : 0;
  const bool observe = o && ctx.r4.u32 == o->actor && uint32_t(ctx.lr) == 0x822BDA1C;
  if (observe) {
    ++o->ground_calls;
    o->ground_time_us = ironman::camera_probe::NowMicroseconds();
    o->ground_caller = uint32_t(ctx.lr);
    o->ground_mode = LoadGuestU32(base, o->actor + 20);
    o->ground_flag140 = LoadGuestU8(base, o->actor + 140);
    for (unsigned i = 0; i < 3; ++i) o->ground_input[i] = LoadGuestFloat(base, o->actor + 32 + 4 * i);
    MovementBasis(base, o->actor + 160, o->ground_basis);
    unsigned i = 0;
    for (const uint32_t offset : {568u, 572u, 576u, 592u, 596u})
      o->ground_scale[i++] = LoadGuestFloat(base, o->actor + offset);
  }
  __imp__sub_822BC098(ctx, base);
  if (observe) {
    for (unsigned i = 0; i < 3; ++i) o->ground_world[i] = LoadGuestFloat(base, output + 4 * i);
  }
}

// The update of the actor controller runs in every frame of a character. It
// receives the actor controller of the character, so the state of the actor
// and of its manager can be read without guessing an offset.
//
// The target yaw of the actor is watched around the call, so the function
// that writes it is found in the subtree of the actor update.
extern "C" REX_FUNC(__imp__sub_822C1640);
REX_HOOK_RAW(sub_822C1640) {
  std::optional<LandingUpdateScope> landing_scope;
  if (PitchProbeEnabled() || ironman::camera_control::LandingSyncEnabled() ||
      ChestBeamProbeEnabled() || ironman::camera_control::ChestBeamSyncEnabled() ||
      ironman::camera_control::BoostSyncEnabled()) landing_scope.emplace(ctx);
  std::optional<MovementObservationScope> movement_scope;
  if (MovementProbeEnabled()) movement_scope.emplace(ctx, base);
  const uint32_t actor = ctx.r3.u32;
  if (ironman::camera_control::ChestBeamSyncEnabled() && actor &&
      actor == ironman::camera_probe::PlayerActor() &&
      (LoadGuestU32(base, actor + 16) != 4 || LoadGuestU32(base, actor + 20) != 2 ||
       LoadGuestU32(base, actor + 460) != UINT32_MAX)) {
    std::lock_guard lock(chest_beam_tick_mutex);
    chest_beam_tick = {};
  }
  if (BeamPerfEnabled() && actor && actor == ironman::camera_probe::PlayerActor()) {
    if (ChestBeamPlayer(base, actor, g_player_manager.load(std::memory_order_acquire))) {
      static thread_local uint64_t measured_revision = UINT64_MAX;
      const auto revision = ironman::camera_probe::PlayerIdentityRevision();
      if (revision != measured_revision) {
        constexpr char done[] = "Beam Charging Done", hover[] = "Chest Beam Hover";
        const auto done_id = ResolveChestBeamBehavior(base, done, sizeof(done), true);
        const auto hover_id = ResolveChestBeamBehavior(base, hover, sizeof(hover), true);
        if (done_id != UINT32_MAX && hover_id != UINT32_MAX) {
          measured_revision = revision;
          REXLOG_INFO("ChestBeam perf live registry baseline (uncached), revision={}", revision);
          ReportBeamPerf(true);
          bool agree = true;
          for (int i = 0; i < 16; ++i) {
            agree &= ResolveChestBeamBehavior(base, done, sizeof(done)) == done_id;
            agree &= ResolveChestBeamBehavior(base, hover, sizeof(hover)) == hover_id;
          }
          REXLOG_INFO("ChestBeam perf live registry warm comparison: equal={}", agree);
          ReportBeamPerf(true);
        }
      }
      ReportBeamPerf();
    }
  }
  if (ChestBeamProbeEnabled() && actor && actor == ironman::camera_probe::PlayerActor()) {
    const uint32_t manager = g_player_manager.load(std::memory_order_acquire);
    const auto revision = ironman::camera_probe::PlayerIdentityRevision();
    static thread_local uint64_t last_revision = UINT64_MAX;
    if (revision != last_revision && ChestBeamPlayer(base, actor, manager)) {
      RecordChestBeam(base, "player_identity", actor, manager, uint32_t(ctx.lr));
      last_revision = revision;
    }
    if (ChestBeamPlayer(base, actor, manager)) RecordChestBeamRegistry(base, actor, manager);
    if (LoadGuestU32(base, actor + 16) == 4) {
      RecordChestBeam(base, "stop_update", actor, manager, uint32_t(ctx.lr));
    }
  }
  const uint64_t authority_epoch = ironman::camera_control::CameraAuthorityEnabled()
      ? ironman::camera_control::BeginAuthorityActorUpdate(base, actor) : 0;
  const uint32_t animation_caller = AnimationEnabled() ? static_cast<uint32_t>(ctx.lr) : 0;
  if (AnimationEnabled()) {
    RecordAnimationState(base, actor, "actor_update_before", animation_caller);
  }
  const bool watch = ironman::camera_probe::ActorEnabled() && actor != 0;
  const float before = watch ? ironman::camera_probe::LoadActorYaw(base, actor) : 0.0f;
  __imp__sub_822C1640(ctx, base);
  if (watch) {
    ironman::camera_probe::DirectionEvent direction;
    direction.time_us = ironman::camera_probe::NowMicroseconds();
    direction.source = "actor_update";
    direction.actor = actor;
    direction.orientation = actor + 160;
    direction.state = LoadGuestU32(base, actor + 16);
    direction.actor_1752 = LoadGuestU32(base, actor + 1752);
    const uint32_t manager = LoadGuestU32(base, actor + 4);
    const uint32_t gate_object = manager == 0 ? 0 : LoadGuestU32(base, manager + 108);
    direction.gate_post = gate_object == 0 ? -1 : static_cast<int32_t>(LoadGuestU8(base, gate_object + 1840));
    direction.gate_branch = -1;
    ironman::camera_probe::RecordDirection(direction);
  }
  // The state of the actor is recorded after the update, so the row holds the
  // facing and the count of the facing update of the update it belongs to.
  ironman::camera_probe::RecordActorState(base, actor);
  if (AttackAnimationProbeEnabled()) RecordAttackAnimation(base, actor);
  ironman::camera_control::EndAuthorityActorUpdate(actor, authority_epoch);
  if (AnimationEnabled()) {
    RecordAnimationState(base, actor, "actor_update_after", animation_caller);
  }
  if (watch) {
    const float after = ironman::camera_probe::LoadActorYaw(base, actor);
    if (before != after) {
      ironman::camera_probe::RecordActorYawChange("actor_update", actor, before, after);
    }
  }
}

// Guest state transitions can occur BETWEEN actor-update observations. Observe
// the verified player's state setter, including its existing look-basis copies;
// only emit actual state/heading changes. No register or guest-memory writes.
extern "C" REX_FUNC(__imp__sub_822C1D68);
// Stage 8's existing hook invokes this wrapper AFTER its unchanged tick check.
// Keep one owner of that hook; this helper calls the original exactly once.
extern "C" REX_FUNC(IronManObserveActorStateTransition) {
  std::optional<MovementPhysicsScope> physics_trace;
  if (MovementPhysicsProbeEnabled()) physics_trace.emplace(ctx, base, "state_setter",
      MovementPhysicsScope::Object::kActor, std::numeric_limits<double>::quiet_NaN(), ctx.r4.u32);
  ReferenceGuestTransition transition;
  bool watch = false;
  uint32_t manager = 0;
  if ((MovementProbeEnabled() || ironman::camera_control::ContextReferenceEnabled() ||
       ironman::camera_control::CameraAuthorityEnabled()) &&
      ironman::camera_probe::ActorEnabled() &&
      ironman::camera_probe::PlayerIdentityReady() &&
      ctx.r3.u32 == ironman::camera_probe::PlayerActor()) {
    transition.actor = ctx.r3.u32;
    manager = LoadGuestU32(base, transition.actor + 4);
    watch = manager != 0 && LoadGuestU32(base, manager + 12) == 1 &&
        LoadGuestU32(base, manager + 104) == transition.actor;
    if (watch) {
      transition.caller = uint32_t(ctx.lr);
      transition.requested = ctx.r4.u32;
      transition.before = LoadGuestU32(base, transition.actor + 16);
      transition.yaw_before = std::atan2(LoadGuestFloat(base, transition.actor + 192),
                                        LoadGuestFloat(base, transition.actor + 200));
    }
  }
  __imp__sub_822C1D68(ctx, base);
  if (watch && LoadGuestU32(base, transition.actor + 4) == manager &&
      LoadGuestU32(base, manager + 104) == transition.actor &&
      ironman::camera_probe::PlayerIdentityReady() &&
      transition.actor == ironman::camera_probe::PlayerActor()) {
    transition.after = LoadGuestU32(base, transition.actor + 16);
    transition.yaw_after = std::atan2(LoadGuestFloat(base, transition.actor + 192),
                                     LoadGuestFloat(base, transition.actor + 200));
    ironman::camera_control::ObserveContextStateTransition(base, transition.actor,
                                                         transition.before, transition.after);
    if (MovementProbeEnabled() &&
        (transition.before != transition.after || transition.yaw_before != transition.yaw_after)) {
      // Camera snapshot is read before taking consumer; not an atomic snapshot
      // of both systems. The camera-owned events above are serialized with both.
      const auto camera = ironman::camera_control::GetNativeCameraDiagnosticState();
      std::lock_guard lock(character_consumer_mutex);
      WriteReferenceLifecycle("guest_state_transition", "after", &camera, nullptr, &transition);
    }
  }
}

namespace {
bool ContextData(uint32_t pointer, uint32_t size) {
  return pointer >= 0x10000 && !(pointer & 3) && uint64_t(pointer) + size <= UINT32_MAX;
}

uint32_t ContextLuaArgument(const uint8_t* base, uint32_t lua, uint32_t index) {
  // Positive-index TValue rule from sub_82113540. Read only; no Lua API calls.
  if (!ContextData(lua, 16)) return 0;
  const uint32_t first = LoadGuestU32(base, lua + 12);
  const uint32_t top = LoadGuestU32(base, lua + 8);
  const uint64_t value = uint64_t(first) + 8 * (index - 1);
  return ContextData(first, 8 * index) && value + 8 <= top ? uint32_t(value) : 0;
}

uint32_t ContextUserdata(const uint8_t* base, uint32_t value) {
  if (!value) return 0;
  const uint32_t type = LoadGuestU32(base, value + 4);
  const uint32_t pointer = LoadGuestU32(base, value);
  // sub_82113D70: light userdata is direct, full userdata payload is +32.
  if (type == 2 && ContextData(pointer, 80)) return pointer;
  if (type == 7 && ContextData(pointer, 112)) return pointer + 32;
  return 0;
}

bool ContextFacingBasis(const uint8_t* base, uint32_t matrix) {
  float m[9];
  if (!ContextData(matrix, 64) || !MovementBasis(base, matrix, m)) return false;
  for (unsigned i = 0; i < 16; ++i) {
    if (!std::isfinite(LoadGuestFloat(base, matrix + 4*i))) return false;
  }
  for (unsigned row = 0; row < 3; ++row) {
    float norm = 0;
    for (unsigned c = 0; c < 3; ++c) norm += m[3*row+c] * m[3*row+c];
    if (std::abs(norm - 1.0f) > 0.05f) return false;
    for (unsigned other = row + 1; other < 3; ++other) {
      float dot = 0;
      for (unsigned c = 0; c < 3; ++c) dot += m[3*row+c] * m[3*other+c];
      if (std::abs(dot) > 0.05f) return false;
    }
  }
  const float det = m[0]*(m[4]*m[8]-m[5]*m[7]) -
      m[1]*(m[3]*m[8]-m[5]*m[6]) + m[2]*(m[3]*m[7]-m[4]*m[6]);
  return std::isfinite(det) && std::abs(det - 1.0f) <= 0.05f &&
      m[6]*m[6] + m[8]*m[8] > 0.0001f;
}
}  // namespace

// Lua aiPlayerHook.__newindex. Observe ONLY the canonical desiredFacing key;
// the original inline writer remains solely responsible for both look bases.
extern "C" REX_FUNC(__imp__sub_82139648);
REX_HOOK_RAW(sub_82139648) {
  if (!MovementProbeEnabled() && !ironman::camera_control::ContextReferenceEnabled()) {
    __imp__sub_82139648(ctx, base);
    return;
  }
  ReferenceGuestTransition event;
  uint8_t source[64]{};
  uint64_t revision = 0, generation = 0;
  bool watch = false, verified = false;
  if (ironman::camera_probe::ActorEnabled() && ironman::camera_probe::PlayerIdentityReady()) {
    const uint32_t lua = ctx.r3.u32;
    const uint32_t key = ContextLuaArgument(base, lua, 2);
    const uint32_t string = key ? LoadGuestU32(base, key) : 0;
    watch = key && LoadGuestU32(base, key + 4) == 4 && ContextData(string, 30) &&
        LoadGuestU32(base, string + 8) == 0x5D7378FF &&
        LoadGuestU32(base, string + 12) == 13 &&
        std::memcmp(base + string + 16, "desiredFacing", 13) == 0;
    if (watch) {
      event.actor = ironman::camera_probe::PlayerActor();
      event.caller = uint32_t(ctx.lr);
      event.before = LoadGuestU32(base, event.actor + 16);
      event.yaw_before = std::atan2(LoadGuestFloat(base, event.actor + 192),
                                    LoadGuestFloat(base, event.actor + 200));
      const uint32_t self = ContextUserdata(base, ContextLuaArgument(base, lua, 1));
      event.property_object = self ? LoadGuestU32(base, self + 4) : 0;
      // The exact branch uses virtual byte offset 36 (LR 0x82139A38).
      // Resolve only a proven pure accessor; unsupported implementations reject.
      event.property_target = MovementEntityField(base, event.property_object, 36,
                                                   event.property_getter);
      const uint32_t value = ContextUserdata(base, ContextLuaArgument(base, lua, 3));
      const uint32_t manager = g_player_manager.load(std::memory_order_acquire);
      verified = manager && event.property_target == manager && value &&
          LoadGuestU32(base, manager + 104) == event.actor &&
          LoadGuestU32(base, event.actor + 4) == manager &&
          ContextFacingBasis(base, value + 16);
      if (verified) std::memcpy(source, base + value + 16, sizeof(source));
      revision = ironman::camera_probe::PlayerIdentityRevision();
      generation = ironman::camera_control::GetNativeCameraDiagnosticState().intent.generation;
    }
  }
  __imp__sub_82139648(ctx, base);
  if (watch && ironman::camera_probe::PlayerIdentityReady() &&
      event.actor == ironman::camera_probe::PlayerActor() &&
      revision == ironman::camera_probe::PlayerIdentityRevision()) {
    event.after = LoadGuestU32(base, event.actor + 16);
    event.yaw_after = std::atan2(LoadGuestFloat(base, event.actor + 192),
                                 LoadGuestFloat(base, event.actor + 200));
    verified = verified && std::memcmp(source, base + event.actor + 160, 64) == 0 &&
        std::memcmp(source, base + event.actor + 224, 64) == 0;
    if (verified) ironman::camera_control::ObserveContextFacingWrite(
        base, event.actor, revision, generation);
    if (MovementProbeEnabled()) {
      const auto camera = ironman::camera_control::GetNativeCameraDiagnosticState();
      std::lock_guard lock(character_consumer_mutex);
      WriteReferenceLifecycle(verified ? "desired_facing_verified" : "desired_facing_rejected",
                              "after", &camera, nullptr, &event);
    }
  }
}

// Observe all calls for the verified player to diagnose alternate callers.
// LR 82136F84 is the statically identified aiHook.SetBehavior route.
extern "C" REX_FUNC(__imp__sub_822A9638);
REX_HOOK_RAW(sub_822A9638) {
  const uint32_t manager = ctx.r3.u32;
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t actor = (ChestBeamProbeEnabled() || ironman::camera_control::ChestBeamSyncEnabled())
      ? ironman::camera_probe::PlayerActor() : 0;
  if (!actor || !ChestBeamPlayer(base, actor, manager)) {
    __imp__sub_822A9638(ctx, base);
    return;
  }
  const auto revision = ironman::camera_probe::PlayerIdentityRevision();
  const auto entry = ironman::camera_probe::NowMicroseconds();
  const uint32_t before = LoadGuestU32(base, manager + 4516);
  const char* label = ChestBeamBehaviorLabel(base, ctx.r4.u32);
  __imp__sub_822A9638(ctx, base);
  if (!ChestBeamPlayer(base, actor, manager) ||
      revision != ironman::camera_probe::PlayerIdentityRevision() ||
      before == LoadGuestU32(base, manager + 4516)) return;
  if (ironman::camera_control::ChestBeamSyncEnabled()) {
    std::lock_guard lock(chest_beam_tick_mutex);
    if (chest_beam_tick.manager == manager) chest_beam_tick = {};
  }
  if (ChestBeamProbeEnabled())
    RecordChestBeam(base, "behavior_setter_return", actor, manager, caller, label, entry,
                    before, 0, revision);
}

// Direct child of the behavior setter or variable setter. Keep this
// observation independent of the incoming script bridge's return address.
extern "C" REX_FUNC(__imp__sub_824BC7C8);
REX_HOOK_RAW(sub_824BC7C8) {
  const uint32_t caller = uint32_t(ctx.lr);
  const bool variable = caller == 0x822A978C;
  const bool watched_variable = variable && chest_beam_variable_result;
  const bool watched_behavior = caller == 0x822A968C && ChestBeamProbeEnabled();
  if (!watched_variable && !watched_behavior) {
    __imp__sub_824BC7C8(ctx, base);
    return;
  }
  const uint32_t actor = ironman::camera_probe::PlayerActor();
  const uint32_t manager = ctx.r31.u32;
  const auto revision = ironman::camera_probe::PlayerIdentityRevision();
  const auto entry = ironman::camera_probe::NowMicroseconds();
  const auto* label = ChestBeamBehaviorLabel(base, ctx.r4.u32);
  const uint32_t table = ctx.r3.u32;
  __imp__sub_824BC7C8(ctx, base);
  if (!ChestBeamPlayer(base, actor, manager) ||
      revision != ironman::camera_probe::PlayerIdentityRevision()) return;
  const std::string_view semantic(label);
  if (watched_variable && semantic == "Chest Beam Charge")
    *chest_beam_variable_result = ctx.r3.u32;
  if (ChestBeamProbeEnabled() && semantic != "other")
    RecordChestBeam(base, variable ? "variable_lookup" : "behavior_lookup",
                    actor, manager, caller, label, entry, ctx.r3.u32, 0, revision, table);
}

// Manager vtable byte offset 160: resolves a named animation parameter and
// sends f1 to sub_82103AE0. Capture its input, not an assumed stored result.
extern "C" REX_FUNC(__imp__sub_822A9758);
REX_HOOK_RAW(sub_822A9758) {
  if (AnimationEnabled() && ironman::camera_probe::ActorEnabled() &&
      ironman::camera_probe::PlayerIdentityReady() &&
      ctx.r3.u32 == g_player_manager.load(std::memory_order_acquire)) {
    RecordAnimationState(base, ironman::camera_probe::PlayerActor(),
                         "animation_parameter_input", static_cast<uint32_t>(ctx.lr),
                         ctx.r4.u32, static_cast<float>(ctx.f1.f64));
  }
  using namespace ironman::camera_probe;
  const uint32_t manager = ctx.r3.u32, caller = uint32_t(ctx.lr);
  const uint32_t actor = PlayerActor();
  constexpr char charge[] = "Chest Beam Charge";
#ifdef _WIN32
  char input_name[sizeof(charge)]{};
  const bool named = (ChestBeamProbeEnabled() || ironman::camera_control::ChestBeamSyncEnabled()) &&
      ChestBeamPlayer(base, actor, manager) &&
      ReadBeamCache(base, ctx.r4.u32, input_name, sizeof(input_name)) &&
      std::memcmp(input_name, charge, sizeof(charge)) == 0;
#else
  const bool named = false;
#endif
  if (!named) {
    __imp__sub_822A9758(ctx, base);
    return;
  }
  const auto revision = PlayerIdentityRevision();
  const auto entry = NowMicroseconds();
  const uint32_t entity = LoadGuestU32(base, manager + 28);
  const uint32_t behavior = LoadGuestU32(base, manager + 4516);
  const double value = ctx.f1.f64;
  uint32_t result = UINT32_MAX;
  auto* previous = std::exchange(chest_beam_variable_result, &result);
  __imp__sub_822A9758(ctx, base);
  chest_beam_variable_result = previous;
  if (PlayerIdentityRevision() != revision || !ChestBeamPlayer(base, actor, manager)) return;
  if (ChestBeamProbeEnabled())
    RecordChestBeam(base, "charge_variable_return", actor, manager, caller, charge, entry,
                    behavior, value, revision, result);
  if (!ironman::camera_control::ChestBeamSyncEnabled() || result == UINT32_MAX ||
      !std::isfinite(value) || value <= 0.0 || value >= 1.0 || !entity ||
      entity != LoadGuestU32(base, manager + 28) || LoadGuestU32(base, actor + 16) != 4 ||
      LoadGuestU32(base, actor + 20) != 2 || LoadGuestU32(base, actor + 460) != UINT32_MAX ||
      behavior == UINT32_MAX || behavior != LoadGuestU32(base, manager + 4516) ||
      !ironman::camera_probe::ChargingBeamBehavior(base, behavior)) return;
  std::lock_guard lock(chest_beam_tick_mutex);
  chest_beam_tick = {actor, manager, entity, revision, NowMicroseconds()};
}

// The facing update of the actor turns the actor towards its target yaw. The
// guest calls it in the states of the actor that turn it.
extern "C" REX_FUNC(__imp__sub_822C1058);
REX_HOOK_RAW(sub_822C1058) {
  ironman::camera_probe::RecordActorFacingUpdate();
  __imp__sub_822C1058(ctx, base);
}

// The update of the manager of the character runs in every frame of the
// character. It owns the look input of the player and the actor controller
// of the character.
extern "C" REX_FUNC(__imp__sub_822ADF20);
REX_HOOK_RAW(sub_822ADF20) {
  const uint32_t manager = ctx.r3.u32;
  const uint32_t actor =
      ironman::camera_probe::ActorEnabled() && manager != 0
          ? ironman::camera_probe::LoadActorPointer(base, manager + 104)
          : 0;
  const bool watch = actor != 0;
  const float before = watch ? ironman::camera_probe::LoadActorYaw(base, actor) : 0.0f;
  __imp__sub_822ADF20(ctx, base);
  if (watch) {
    const float after = ironman::camera_probe::LoadActorYaw(base, actor);
    if (before != after) {
      ironman::camera_probe::RecordActorYawChange("manager_update", actor, before, after);
    }
  }
}

// The entry of the look input of the player. It carries the stick value of
// the look stick into the manager of the character.
extern "C" REX_FUNC(__imp__sub_822AE2B8);
REX_HOOK_RAW(sub_822AE2B8) {
  const uint32_t manager = ctx.r3.u32;
  const uint32_t actor =
      ironman::camera_probe::ActorEnabled() && manager != 0
          ? ironman::camera_probe::LoadActorPointer(base, manager + 104)
          : 0;
  const bool watch = actor != 0;
  const float before = watch ? ironman::camera_probe::LoadActorYaw(base, actor) : 0.0f;
  __imp__sub_822AE2B8(ctx, base);
  if (watch) {
    const float after = ironman::camera_probe::LoadActorYaw(base, actor);
    if (before != after) {
      ironman::camera_probe::RecordActorYawChange("look_entry", actor, before, after);
    }
  }
}

// The functions that call the update of the manager of a character. They are
// the candidates for the function that writes the target yaw of the actor,
// because the write happens outside of the update of the manager itself.
#define IRONMAN_WATCH_ACTOR_YAW(name, scope)                                    \
  extern "C" REX_FUNC(__imp__##name);                                           \
  REX_HOOK_RAW(name) {                                                           \
    const float before = ironman::camera_probe::BeginActorYawWatch(base);       \
    __imp__##name(ctx, base);                                                   \
    ironman::camera_probe::EndActorYawWatch(base, before, scope);               \
  }

IRONMAN_WATCH_ACTOR_YAW(sub_822A9DA8, "character_update")
IRONMAN_WATCH_ACTOR_YAW(sub_822BB580, "character_update")
IRONMAN_WATCH_ACTOR_YAW(sub_822DBEC0, "character_update")
IRONMAN_WATCH_ACTOR_YAW(sub_82403540, "character_update")
IRONMAN_WATCH_ACTOR_YAW(sub_8242FB70, "character_update")
IRONMAN_WATCH_ACTOR_YAW(sub_822F0988, "aim_camera_update")

extern "C" REX_FUNC(__imp__sub_822B98C0);
REX_HOOK_RAW(sub_822B98C0) {
  if (ironman::camera_probe::ActorEnabled()) {
    ironman::camera_probe::DirectionEvent event;
    event.time_us = ironman::camera_probe::NowMicroseconds();
    event.source = "direction_source";
    event.actor = ctx.r3.u32;
    event.orientation = ctx.r4.u32;
    event.actor_1752 = event.actor == 0 ? 0 : LoadGuestU32(base, event.actor + 1752);
    event.delta = static_cast<float>(ctx.f1.f64);
    ironman::camera_probe::RecordDirection(event);
  }
  __imp__sub_822B98C0(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_822B9728);
REX_HOOK_RAW(sub_822B9728) {
  if (ironman::camera_probe::ActorEnabled()) {
    ironman::camera_probe::DirectionEvent event;
    event.time_us = ironman::camera_probe::NowMicroseconds();
    event.source = "direction_builder";
    event.actor = ctx.r3.u32;
    event.orientation = ctx.r4.u32;
    event.actor_1752 = event.actor == 0 ? 0 : LoadGuestU32(base, event.actor + 1752);
    event.packed_xy = ctx.r6.u64;
    event.packed_z = ctx.r7.u64;
    event.direction[0] = std::bit_cast<float>(static_cast<uint32_t>(event.packed_xy));
    event.direction[1] = std::bit_cast<float>(static_cast<uint32_t>(event.packed_xy >> 32));
    event.direction[2] = std::bit_cast<float>(static_cast<uint32_t>(event.packed_z));
    event.delta = static_cast<float>(ctx.f1.f64);
    event.yaw_rate = static_cast<float>(ctx.f2.f64);
    event.pitch_rate = static_cast<float>(ctx.f3.f64);
    ironman::camera_probe::RecordDirection(event);
  }
  __imp__sub_822B9728(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_822E9228);
REX_HOOK_RAW(sub_822E9228) {
  PitchObservation* pitch = nullptr;
  if (PitchProbeEnabled() && g_pitch_observation &&
      ctx.r3.u32 == g_pitch_observation->actor + 160 && uint32_t(ctx.lr) == 0x822BC958) {
    pitch = g_pitch_observation;
    ++pitch->builder_calls;
    pitch->builder_theta = ctx.f1.f64;
    for (unsigned i = 0; i < 3; ++i) {
      pitch->axis[i] = LoadGuestFloat(base, ctx.r4.u32 + 4 * i);
      pitch->right[i] = LoadGuestFloat(base, pitch->actor + 160 + 4 * i);
    }
    pitch->pitch_before = LookPitch(base, pitch->actor);
  }
  const uint32_t matrix = ctx.r3.u32;
  const uint32_t actor = ironman::camera_probe::ActorPointer();
  const bool watch = ironman::camera_probe::ActorEnabled() && actor != 0 && matrix == actor + 160;
  if (watch && uint32_t(ctx.lr) == 0x822BC958 &&
      ironman::camera_probe::CameraContextProbeEnabled())
    g_context_normal_pitch_calls.fetch_add(1, std::memory_order_relaxed);
  ironman::camera_probe::OrientationEvent event;
  event.time_us = ironman::camera_probe::NowMicroseconds();
  event.scope = "orientation_builder";
  event.matrix = matrix;
  event.actor = actor;
  event.caller = watch ? static_cast<uint32_t>(ctx.lr) : 0;
  event.caller_function = watch ? ResolveEnclosingFunction(event.caller) : 0;
  if (watch) {
    for (size_t index = 0; index < 12; ++index) {
      event.before[index] = LoadGuestFloat(base, matrix + 4 * index);
    }
  }
  __imp__sub_822E9228(ctx, base);
  if (pitch) pitch->pitch_after = LookPitch(base, pitch->actor);
  if (watch) {
    for (size_t index = 0; index < 12; ++index) {
      event.after[index] = LoadGuestFloat(base, matrix + 4 * index);
    }
    event.changed = false;
    for (size_t index = 0; index < 12; ++index) {
      if (event.before[index] != event.after[index]) {
        event.changed = true;
        break;
      }
    }
    ironman::camera_probe::RecordOrientation(event);
  }
}

// Entry/exit orientation diagnostics for sub_822BC718. Records the monotonic
// entry and exit timestamps, the caller LR, the verified actor pointer, and the
// actor+160 orientation basis before and after the call. Guarded behind
// ActorEnabled(); the original guest function always executes exactly once.
extern "C" REX_FUNC(IronManEven_sub_822BC718);  // See runtime/even_frames.h.
REX_HOOK_RAW(sub_822BC718) {
  const uint32_t authority_actor = ctx.r3.u32, authority_caller = uint32_t(ctx.lr);
  const uint32_t authority_mode = ctx.r5.u32;
  const double authority_dt = ctx.f1.f64;
  const double authority_scale = ctx.f2.f64;
  const uint32_t authority_flags = ctx.r6.u32;
  const auto airborne = authority_caller == 0x822BCE48 &&
      (PitchProbeEnabled() || ironman::camera_control::AirborneSyncEnabled())
      ? InspectAirborneCall(ctx, base) : AirborneCallSite{};
  const auto landing = (PitchProbeEnabled() || ironman::camera_control::LandingSyncEnabled() ||
      ((ChestBeamProbeEnabled() || ironman::camera_control::ChestBeamSyncEnabled()) && authority_caller == 0x822BEB50))
      ? InspectLandingCall(ctx, base) : AirborneCallSite{};
  if (ChestBeamProbeEnabled() && authority_caller == 0x822BEB50 &&
      landing.outer_caller == 0x822C1A38) {
    RecordChestBeam(base, "stop_orientation", authority_actor,
                    g_player_manager.load(std::memory_order_acquire), authority_caller);
  }
  const auto* update = g_landing_update;
  const bool boost = ironman::camera_control::BoostSyncEnabled() && authority_caller == 0x822BE828 &&
      update && update->actor == authority_actor && update->sp >= 416 &&
      ctx.r1.u32 >= 0x10000 && !(ctx.r1.u32 & 15) && ctx.r1.u32 == update->sp - 416 &&
      LoadGuestU32(base, ctx.r1.u32 + 120) == 0x822C1A24 &&
      ctx.r31.u32 == authority_actor && authority_mode == 2 && authority_flags == 0 &&
      authority_scale == 1.0 && ctx.f31.f64 == authority_dt &&
      std::isfinite(authority_dt) && authority_dt > 0 && authority_dt <= 0.05 &&
      ironman::camera_control::BoostSourceValid(base, authority_actor);
  const bool chest_beam = ironman::camera_control::ChestBeamSyncEnabled() &&
      authority_caller == 0x822BEB50 && landing.outer_caller == 0x822C1A38 &&
      authority_mode == 2 && authority_flags == 0 && authority_scale == 1.0 &&
      ctx.f30.f64 == 1.0 && ctx.f31.f64 == authority_dt &&
      std::isfinite(authority_dt) && authority_dt > 0 && authority_dt <= 0.05 &&
      ctx.r31.u32 == authority_actor &&
      ironman::camera_probe::ChestBeamChargeSource(base, authority_actor) &&
      ctx.r30.u32 && ctx.r30.u32 == LoadGuestU32(base, LoadGuestU32(base, authority_actor + 4) + 28);
  std::optional<PitchObservationScope> pitch_scope;
  if (PitchProbeEnabled() || ironman::camera_control::ExperimentalPitchSyncEnabled() ||
      ironman::camera_control::AirborneSyncEnabled() || ironman::camera_control::LandingSyncEnabled() || chest_beam || boost || authority_caller == 0x822BE828)
    pitch_scope.emplace(ctx, base, airborne, landing, chest_beam, boost);
  ironman::camera_control::PrepareAuthorityNormalSink(base, authority_actor, authority_caller,
      authority_mode, authority_dt, authority_scale, authority_flags, airborne.qualified || landing.qualified || chest_beam || boost);
  const uint32_t actor = ironman::camera_probe::ActorPointer();
  const bool watch = ironman::camera_probe::ActorEnabled() && actor != 0;
  ironman::camera_probe::OrientationEvent event;
  event.time_us = watch ? ironman::camera_probe::NowMicroseconds() : 0;
  event.exit_time_us = 0;
  event.scope = "sub_822BC718";
  event.matrix = watch ? actor + 160 : 0;
  event.actor = watch ? actor : 0;
  event.caller = watch ? static_cast<uint32_t>(ctx.lr) : 0;
  event.caller_function = watch ? ResolveEnclosingFunction(event.caller) : 0;
  if (watch) {
    for (size_t index = 0; index < 12; ++index) {
      event.before[index] = LoadGuestFloat(base, actor + 160 + 4 * index);
    }
  }
  IronManEven_sub_822BC718(ctx, base);
  if (ironman::camera_control::CameraAuthorityEnabled())
    ironman::camera_control::ObserveAuthorityGroundSink(base, authority_actor,
        authority_caller, authority_mode, authority_dt, authority_scale, authority_flags, airborne.qualified || landing.qualified || chest_beam || boost);
  if (watch) {
    event.exit_time_us = ironman::camera_probe::NowMicroseconds();
    for (size_t index = 0; index < 12; ++index) {
      event.after[index] = LoadGuestFloat(base, actor + 160 + 4 * index);
    }
    event.changed = false;
    for (size_t index = 0; index < 12; ++index) {
      if (event.before[index] != event.after[index]) {
        event.changed = true;
        break;
      }
    }
    ironman::camera_probe::RecordOrientation(event);
  }
}

// Entry/exit orientation diagnostics for sub_822E9358. Records the monotonic
// entry and exit timestamps, the caller LR, the verified actor pointer, and the
// actor+160 orientation basis before and after the call. Guarded behind
// ActorEnabled(); the original guest function always executes exactly once.
extern "C" REX_FUNC(__imp__sub_822E9358);
REX_HOOK_RAW(sub_822E9358) {
  FlightObservationScope* flight = g_flight_observation;
  if (flight && !flight->Boundary(ctx)) flight = nullptr;
  const auto flight_fprs = flight ? FlightRetained(ctx) : std::array<uint64_t,17>{};
  const auto flight_gprs = flight ? FlightGprs(ctx) : std::array<uint64_t,7>{};
  const uint32_t actor = ironman::camera_probe::ActorPointer();
  const bool watch = ironman::camera_probe::ActorEnabled() && actor != 0;
  ironman::camera_probe::OrientationEvent event;
  event.time_us = watch ? ironman::camera_probe::NowMicroseconds() : 0;
  event.exit_time_us = 0;
  event.scope = "sub_822E9358";
  event.matrix = watch ? actor + 160 : 0;
  event.actor = watch ? actor : 0;
  event.caller = watch ? static_cast<uint32_t>(ctx.lr) : 0;
  event.caller_function = watch ? ResolveEnclosingFunction(event.caller) : 0;
  if (watch) {
    for (size_t index = 0; index < 12; ++index) {
      event.before[index] = LoadGuestFloat(base, actor + 160 + 4 * index);
    }
  }
  __imp__sub_822E9358(ctx, base);
  if (flight) flight->AfterBoundary(ctx, flight_fprs, flight_gprs);
  if (watch) {
    event.exit_time_us = ironman::camera_probe::NowMicroseconds();
    for (size_t index = 0; index < 12; ++index) {
      event.after[index] = LoadGuestFloat(base, actor + 160 + 4 * index);
    }
    event.changed = false;
    for (size_t index = 0; index < 12; ++index) {
      if (event.before[index] != event.after[index]) {
        event.changed = true;
        break;
      }
    }
    ironman::camera_probe::RecordOrientation(event);
  }
}

// Entry/exit orientation diagnostics for sub_822E8FD0. Records the entry and
// exit timestamps, the original f1 argument, and the actor+160 orientation
// basis before and after the call. Only watches calls where r3 == actor+160
// and ctx.lr == 0x822BC8AC (the call from sub_822BC718). Guarded behind
// ActorEnabled(); the original guest function always executes exactly once.
extern "C" REX_FUNC(__imp__sub_822E8FD0);
REX_HOOK_RAW(sub_822E8FD0) {
  const bool pitch_boundary = g_pitch_observation &&
      ctx.r3.u32 == g_pitch_observation->actor + 160 && uint32_t(ctx.lr) == 0x822BC8AC;
  if (pitch_boundary) ObservePitchRetained(ctx, 0);
  const uint32_t actor = ironman::camera_probe::ActorPointer();
  const bool diagnostic_watch = ironman::camera_probe::ActorEnabled() &&
                                actor != 0 &&
                                ctx.r3.u32 == actor + 160 &&
                                static_cast<uint32_t>(ctx.lr) == 0x822BC8AC;
  const bool sync_watch = diagnostic_watch &&
                          (!g_pitch_observation || g_pitch_observation->caller != 0x822BE828 ||
                           (g_pitch_observation->boost && ironman::camera_control::BoostSourceValid(base, actor))) &&
                          ((g_pitch_observation && g_pitch_observation->boost) ||
                           (g_pitch_observation && g_pitch_observation->chest_beam &&
                            ironman::camera_probe::ChestBeamChargeSource(base, actor)) ||
                           (!ironman::camera_control::AirborneSyncEnabled() && !ironman::camera_control::LandingSyncEnabled() &&
                            !ironman::camera_control::ChestBeamSyncEnabled()) ||
                            (g_pitch_observation &&
                              (g_pitch_observation->caller == 0x822BDE3C ||
                               (g_pitch_observation->caller == 0x822BE404 && ironman::camera_control::HoverSyncEnabled()) ||
                               (g_pitch_observation->caller == 0x822BCE48 && ironman::camera_control::AirborneSyncEnabled() && g_pitch_observation->airborne.qualified) ||
                               ((g_pitch_observation->caller == 0x822BEB50 || g_pitch_observation->caller == 0x822C1864) &&
                                   ironman::camera_control::LandingSyncEnabled() && g_pitch_observation->landing.qualified)))) &&
                          ironman::camera_control::Enabled() &&
                          CharacterSyncEnabled() &&
                          ironman::camera_probe::PlayerIdentityReady() &&
                          actor == ironman::camera_probe::PlayerActor();
  if (diagnostic_watch && ironman::camera_probe::CameraContextProbeEnabled())
    g_context_normal_yaw_calls.fetch_add(1, std::memory_order_relaxed);
  const float original_f1 = static_cast<float>(ctx.f1.f64);
  ironman::camera_probe::OrientationEvent event;
  event.time_us = diagnostic_watch ? ironman::camera_probe::NowMicroseconds() : 0;
  event.exit_time_us = 0;
  event.scope = "sub_822E8FD0";
  event.matrix = diagnostic_watch ? ctx.r3.u32 : 0;
  event.actor = diagnostic_watch ? actor : 0;
  event.f1 = diagnostic_watch ? original_f1 : 0.0f;
  event.applied_f1 = original_f1;
  event.injected_yaw = 0.0f;
  event.pending_yaw = 0.0f;
  event.sync_active = false;
  event.caller = diagnostic_watch ? static_cast<uint32_t>(ctx.lr) : 0;
  event.caller_function =
      diagnostic_watch ? ResolveEnclosingFunction(event.caller) : 0;
  if (sync_watch) {
    const auto intent = ironman::camera_control::GetNativeYawIntent();
    if (intent.ownership != ironman::camera_control::CameraOwnership::kController) {
      std::lock_guard lock(character_consumer_mutex);
      if (intent.generation >= character_consumer_min_generation) {
        if (!character_consumer_initialized ||
          character_consumer_generation != intent.generation ||
          character_consumer_actor != actor ||
          actor != ironman::camera_probe::PlayerActor()) {
        const char* reason = !character_consumer_initialized ? "consumer_init_invalid"
            : character_consumer_generation != intent.generation ? "consumer_init_generation"
            : "consumer_init_actor";
        CharacterSyncConsumerInit(intent, actor, reason);
      }
      const float baseline = character_consumer_baseline;
      const float consumed = character_consumer_consumed;
      const float unapplied = intent.yaw - baseline - consumed;
      const float clamped = std::clamp(unapplied, -kCharacterYawBound, kCharacterYawBound);
      event.pending_yaw = unapplied;
      const float final_f1 = original_f1 + clamped;
      if (std::isfinite(intent.yaw) && std::isfinite(original_f1) &&
          std::isfinite(unapplied) && std::isfinite(final_f1)) {
        ctx.f1.f64 = static_cast<double>(final_f1);
        event.applied_f1 = final_f1;
        event.injected_yaw = clamped;
        event.sync_active = true;
        character_consumer_consumed += clamped;
      }
    }
  }
  }
  if (diagnostic_watch) {
    for (size_t index = 0; index < 12; ++index) {
      event.before[index] = LoadGuestFloat(base, event.matrix + 4 * index);
    }
  }
  __imp__sub_822E8FD0(ctx, base);
  if (pitch_boundary) ObservePitchRetained(ctx, 1);
  if (diagnostic_watch) {
    event.exit_time_us = ironman::camera_probe::NowMicroseconds();
    for (size_t index = 0; index < 12; ++index) {
      event.after[index] = LoadGuestFloat(base, event.matrix + 4 * index);
    }
    event.changed = false;
    for (size_t index = 0; index < 12; ++index) {
      if (event.before[index] != event.after[index]) {
        event.changed = true;
        break;
      }
    }
    ironman::camera_probe::RecordOrientation(event);
  }
  if (pitch_boundary) ObservePitchRetained(ctx, 2);
  if (pitch_boundary) AdaptGuestPitch(ctx);
  if (g_movement_observation && event.actor == g_movement_observation->actor) {
    auto& movement = *g_movement_observation;
    ++movement.yaw_calls;
    movement.original_yaw += original_f1;
    movement.injected_yaw += event.injected_yaw;
    if (pitch_boundary) {
      ++movement.pitch_calls;
      movement.pitch_status = g_pitch_observation->experiment_status;
      movement.pitch_correction += g_pitch_observation->experimental_theta;
    }
  }
}
