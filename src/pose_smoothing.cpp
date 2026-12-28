// SPDX-License-Identifier: GPL-3.0-only
#include "pose_smoothing.h"

#include <bit>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <vector>

#include <rex/logging/log_category.h>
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
} hero;

uint64_t Frame() { return ironman_tick::sequence.load(std::memory_order_relaxed) / 2; }

}  // namespace

namespace ironman {
// The title moved the hero in the air, flying or hovering.
void FlightStep() { hero.flight = Frame(); }
}  // namespace ironman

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
  __imp__sub_82102C50(ctx, base);
  if (hero.pose && hero.jumped && ++hero.lines <= kMostLines)
    REXLOG_INFO("IronMan: smoothed {} bones in the air, most bone {} by {:.2f} degrees, step {:.2f} ms",
                hero.jumped, hero.worst_bone, hero.worst, hero.step * 1000);
  hero.pose = 0;
}

// Sets a bone of a pose: (pose, bone, matrix). The matrix is the caller's own copy.
extern "C" REX_FUNC(__imp__sub_82240E68);
REX_HOOK_RAW(sub_82240E68) {
  const uint32_t bone = ctx.r4.u32, matrix = ctx.r5.u32;
  if (hero.pose && ctx.r3.u32 == hero.pose && bone < 512) {
    if (hero.bones.size() <= bone) hero.bones.resize(bone + 1);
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
    if (plain) {
      const float jump = hero.bones[bone].Update(turn, place, hero.step, hero.flying);
      for (uint32_t c = 0; c < 3; ++c) {
        for (uint32_t r = 0; r < 3; ++r) StoreFloat(base, matrix + 16 * r + 4 * c, turn[r][c]);
        StoreFloat(base, matrix + 48 + 4 * c, place[c]);
      }
      if (jump > 0) {
        ++hero.jumped;
        if (jump > hero.worst) hero.worst = jump, hero.worst_bone = int(bone);
      }
    }
  }
  __imp__sub_82240E68(ctx, base);
}
