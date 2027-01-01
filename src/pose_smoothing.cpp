// SPDX-License-Identifier: GPL-3.0-only
#include "pose_smoothing.h"

#include <array>
#include <bit>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/platform/process.h>
#include <rex/ppc/hook.h>

#include "runtime/frame_rate.h"
#include "runtime/tick_clock.h"

namespace {

constexpr int kMostLines = 200;
constexpr uint64_t kFramesAfterFlight = 60;  // For a jump that is still being smoothed.

uint32_t LoadU32(const uint8_t* base, uint32_t address) {
  uint32_t bits;
  std::memcpy(&bits, base + address, 4);
  return std::byteswap(bits);
}
float LoadFloat(const uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(LoadU32(base, address));
}
void StoreFloat(uint8_t* base, uint32_t address, float value) {
  const uint32_t bits = std::byteswap(std::bit_cast<uint32_t>(value));
  std::memcpy(base + address, &bits, 4);
}

// Only the game's main thread uses this.
struct Hero {
  uint64_t flight = 0;      // The last frame he flew in.
  uint64_t updated = 0;     // The last frame his bones came in.
  uint32_t animation = 0;
  uint32_t pose = 0;        // While its bones are written.
  bool flying = false;
  float step = 0;
  std::vector<ironman::SmoothBone> bones;
  float worst = 0;
  int worst_bone = 0, jumped = 0, lines = 0;
  // While his animation goes on, and for how many frames more one of its clips has started again.
  bool running = false;
  int looped = 0;
  uint32_t loop_pose = 0, loop_animation = 0;
  ironman::SmoothLoop loop;
} hero;

// How the hero stands in each frame, to find out where a loop of his animations halts or jumps:
// how far all of his bones turned and moved since the frame before, and some of them alone.
struct PoseLog {
  static constexpr std::array<uint32_t, 8> kBones = {0, 7, 8, 10, 12, 26, 45, 73};
  static constexpr int kMostRows = 20000;
  std::ofstream file;
  std::vector<std::array<float, 12>> last;
  uint32_t pose = 0, animation = 0;
  double turned = 0, moved = 0;
  int bones = 0, rows = 0;
  std::array<std::array<float, 12>, kBones.size()> some{};

  void Begin(uint32_t its_animation, uint32_t its_pose) {
    pose = rows < kMostRows ? its_pose : 0;
    if (animation != its_animation) last.clear();
    animation = its_animation;
    turned = moved = 0;
    bones = 0;
  }
  void Bone(uint32_t bone, const ironman::Rows& its_turn, const ironman::Offset& its_place) {
    std::array<float, 12> now;
    for (uint32_t c = 0; c < 3; ++c) {
      for (uint32_t r = 0; r < 3; ++r) now[r * 3 + c] = its_turn[r][c];
      now[9 + c] = its_place[c];
    }
    if (last.size() <= bone) last.resize(bone + 1, now);
    double turn = 0, way = 0;
    for (size_t k = 0; k < 12; ++k) {
      const double change = double(now[k]) - last[bone][k];
      (k < 9 ? turn : way) += change * change;
    }
    turned += std::sqrt(turn);
    moved += std::sqrt(way);
    last[bone] = now;
    ++bones;
    for (size_t k = 0; k < kBones.size(); ++k)
      if (kBones[k] == bone) some[k] = now;
  }
  void End(const uint8_t* base, uint64_t frame, float step, bool smoothed) {
    if (!pose) return;
    // Both kinds of matrices of a pose: the title draws with those in the world, which it keeps for
    // this frame and the one before.
    std::array<std::array<float, 3>, 3> world{};
    if (const uint32_t frames = LoadU32(base, 0x8282B924u); frames && bones)
      if (const uint32_t matrices = LoadU32(base, pose + 4 * (LoadU32(base, frames) % 2 + 3)))
        for (size_t k = 0; k < 3; ++k)
          for (uint32_t c = 0; c < 3; ++c)
            world[k][c] = LoadFloat(base, matrices + 64 * std::array{7u, 12u, 26u}[k] + 48 + 4 * c);
    pose = 0;
    if (!file.is_open()) {
      file.open(std::filesystem::path(
                    rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_OUTPUT").value_or(".")) /
                "hero-pose.csv");
      file << "frame,animation,step_ms,smoothed,bones,turned,moved";
      for (const uint32_t bone : kBones)
        for (const char* part : {"ax", "ay", "az", "bx", "by", "bz", "x", "y", "z"})
          file << ',' << bone << part;
      file << ",root_x,root_y,root_z,left_x,left_y,left_z,right_x,right_y,right_z\n";
    }
    file << frame << ',' << animation << ',' << step * 1000 << ',' << smoothed << ',' << bones << ',' << turned << ','
         << moved;
    for (const auto& bone : some)
      for (const size_t k : {0, 1, 2, 3, 4, 5, 9, 10, 11}) file << ',' << bone[k];
    for (const auto& place : world)
      for (const float value : place) file << ',' << value;
    file << '\n';
    ++rows;
  }
} pose_log;

uint64_t Frame() { return ironman_tick::sequence.load(std::memory_order_relaxed) / 2; }

}  // namespace

namespace ironman {
// The title moved the hero in the air, flying or hovering.
void FlightStep() { hero.flight = Frame(); }
}  // namespace ironman

extern "C" REX_FUNC(__imp__sub_82240E68);
namespace {
void SetBone(PPCContext& ctx, uint8_t* base) { __imp__sub_82240E68(ctx, base); }
}  // namespace

// Which part of its animation a clip plays in this frame: (clip, step, ..., begin, end, loops).
// The last is how many times it started again in that.
extern "C" REX_FUNC(__imp__sub_824CDD70);
REX_HOOK_RAW(sub_824CDD70) {
  const uint32_t loops = ctx.r7.u32;
  __imp__sub_824CDD70(ctx, base);
  if (hero.running && loops && int32_t(LoadU32(base, loops)) > 0) hero.looped = 3;
}

// Moves the animation of a character on: (animation, step). It writes each bone with the
// function below. The hero is the one without levels of detail, whose number is at 304.
extern "C" REX_FUNC(__imp__sub_82102C50);
REX_HOOK_RAW(sub_82102C50) {
  const uint32_t animation = ctx.r3.u32;
  const uint64_t frame = Frame();
  if (hero.flight && frame - hero.flight <= kFramesAfterFlight && LoadU32(base, animation + 304) == 0) {
    if (hero.animation != animation || frame - hero.updated > 1) hero.bones.clear();
    hero.animation = animation;
    hero.updated = frame;
    hero.pose = LoadU32(base, animation + 156);
    hero.flying = frame - hero.flight <= 1;
    hero.step = float(ctx.f1.f64);
    hero.worst = 0;
    hero.jumped = 0;
  }
  const float step = float(ctx.f1.f64);
  // The one that has no levels of detail.
  const bool is_hero = LoadU32(base, animation + 304) == 0;
  if (is_hero) {
    if (hero.loop_animation != animation) hero.loop.Forget();
    hero.loop_animation = animation;
    hero.loop_pose = LoadU32(base, animation + 156);
    hero.loop.Begin();
    hero.running = true;
  }
  __imp__sub_82102C50(ctx, base);
  if (is_hero) {
    hero.running = false;
    const uint32_t pose = hero.loop_pose;
    hero.loop_pose = 0;
    const bool smoothed = hero.loop.End(step, hero.looped > 0);
    if (hero.loop.Started()) hero.looped = 0;
    if (hero.looped > 0) --hero.looped;
    pose_log.Begin(animation, pose);
    const PPCContext saved = ctx;
    // Below what the title has on its stack.
    const uint32_t matrix = (ctx.r1.u32 - 512) & ~15u;
    for (uint32_t bone = 0; bone < hero.loop.Count(); ++bone) {
      if (!hero.loop.Has(bone)) continue;
      const ironman::Rows& turn = hero.loop.Turn(bone);
      const ironman::Offset& place = hero.loop.Place(bone);
      pose_log.Bone(bone, turn, place);
      if (!smoothed) continue;
      for (uint32_t c = 0; c < 3; ++c) {
        for (uint32_t r = 0; r < 3; ++r) StoreFloat(base, matrix + 16 * r + 4 * c, turn[r][c]);
        StoreFloat(base, matrix + 48 + 4 * c, place[c]);
      }
      for (uint32_t r = 0; r < 4; ++r) StoreFloat(base, matrix + 16 * r + 12, r == 3 ? 1.0f : 0.0f);
      ctx.r1.u64 = matrix - 256;
      ctx.r3.u64 = pose;
      ctx.r4.u64 = bone;
      ctx.r5.u64 = matrix;
      SetBone(ctx, base);
    }
    ctx = saved;
    pose_log.End(base, frame, step, smoothed);
  }
  if (hero.pose && hero.jumped && ++hero.lines <= kMostLines)
    REXLOG_INFO("IronMan: smoothed {} bones in the air, most bone {} by {:.2f} degrees, step {:.2f} ms",
                hero.jumped, hero.worst_bone, hero.worst, hero.step * 1000);
  hero.pose = 0;
}

// Sets a bone of a pose: (pose, bone, matrix). The matrix is the caller's own copy.
REX_HOOK_RAW(sub_82240E68) {
  const uint32_t bone = ctx.r4.u32, matrix = ctx.r5.u32;
  const bool in_air = hero.pose && ctx.r3.u32 == hero.pose;
  if ((in_air || (hero.loop_pose && ctx.r3.u32 == hero.loop_pose)) && bone < 512) {
    ironman::Rows turn;
    ironman::Offset place;
    float sum = 0;
    for (uint32_t c = 0; c < 3; ++c) {
      for (uint32_t r = 0; r < 3; ++r) sum += turn[r][c] = LoadFloat(base, matrix + 16 * r + 4 * c);
      sum += place[c] = LoadFloat(base, matrix + 48 + 4 * c);
    }
    // Some bones have a size too, which stays out of this.
    bool plain = std::isfinite(sum);
    for (const auto& row : turn)
      plain = plain && std::abs(row[0] * row[0] + row[1] * row[1] + row[2] * row[2] - 1) < 0.01f;
    if (plain && in_air) {
      if (hero.bones.size() <= bone) hero.bones.resize(bone + 1);
      // Where an animation starts again, all bones go on together, see SmoothLoop.
      const float jump =
          hero.bones[bone].Update(turn, place, hero.step, hero.flying && hero.looped == 0);
      for (uint32_t c = 0; c < 3; ++c) {
        for (uint32_t r = 0; r < 3; ++r) StoreFloat(base, matrix + 16 * r + 4 * c, turn[r][c]);
        StoreFloat(base, matrix + 48 + 4 * c, place[c]);
      }
      if (jump > 0) {
        ++hero.jumped;
        if (jump > hero.worst) hero.worst = jump, hero.worst_bone = int(bone);
      }
    }
    if (hero.loop_pose) hero.loop.Set(bone, turn, place, plain);
  }
  __imp__sub_82240E68(ctx, base);
}
