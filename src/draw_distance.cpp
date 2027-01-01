// SPDX-License-Identifier: GPL-3.0-only
// What the title leaves out of the picture. It stops drawing scenery after a
// fixed number of pieces, which is undone here.
// Draw distance: the title swaps far buildings, vehicles and people for flat
// pictures of them, and draws far ground from fewer points. Both start further
// away here.
#include "graphics_menu.h"

#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>

#include <rex/logging/log_category.h>

#include "ground_memory.h"
#include "scene_batches.h"

namespace ironman {
namespace {

// What the title itself returns for an object that is right at the camera.
constexpr double kFullSize = 100.0;
constexpr double kHighFactor = 3.0;

// The ground is a tree of patches, and twice the range needs more of them. The
// title's pools also hold the ground textures and are nearly full already, so
// they get more room first. Larger grids than this are left as they are.
constexpr float kGroundFactor = 2.0f;
constexpr uint32_t kLargestGrid = 2048;

// Points and textures, then indices.
constexpr uint32_t kPointPool = 848u << 16, kLargePointPool = kPointPool + (24u << 20);
constexpr uint32_t kIndexPool = 96u << 16, kLargeIndexPool = kIndexPool + (10u << 20);
constexpr uint32_t kPoolBlocks = 8192;
// Must still be free afterwards, for what the title loads later.
constexpr uint32_t kReserve = 48u << 20;

// The two pools of the title, with their size at 108 and what is used at 112.
constexpr uint32_t kPointPoolAddress = 0x8292F3AC, kIndexPoolAddress = 0x8292F448;

// Patches with this level or a higher one use the coarse textures when the
// range is doubled. That is where the title changes to them too.
constexpr uint32_t kFirstCoarseLevel = 3;

// Chosen once for each level: patches made with different ranges do not join.
std::atomic<bool> ground_chosen{false};
std::atomic<bool> ground_far{false};
bool large_points = false, large_indices = false;
thread_local bool loading_ground = false;
std::atomic<uint32_t> ground_trees{0};

bool HasRoom(uint8_t* base, uint32_t pool, uint32_t wanted) {
  return REX_LOAD_U32(pool + 108) - REX_LOAD_U32(pool + 112) >= wanted;
}

}  // namespace

// For grass_lod.cpp.
bool GroundIsFar() { return ground_far; }
uint32_t GroundTrees() { return ground_trees; }

}  // namespace ironman

// Returns how large an object looks, in degrees. The title compares this with
// about 1.2 (4.8 in the first mission) to choose between the object and its
// flat picture.
extern "C" REX_FUNC(__imp__sub_8223DC10);
REX_HOOK_RAW(sub_8223DC10) {
  __imp__sub_8223DC10(ctx, base);
  const int distance = ironman::DrawDistance();
  if (distance == 2)
    ctx.f1.f64 = ironman::kFullSize;
  else if (distance == 1)
    ctx.f1.f64 = std::min(ironman::kFullSize, ctx.f1.f64 * ironman::kHighFactor);
}

// XPhysicalAlloc(size, highest address, alignment, protection) and XPhysicalFree.
extern "C" REX_FUNC(__imp__sub_8235C7C0);
extern "C" REX_FUNC(sub_8235C850);

namespace ironman {

bool AllocateGround(PPCContext& ctx, uint8_t* base) {
  if (!loading_ground || DrawDistance() == 0) return false;
  const uint64_t r3 = ctx.r3.u64, r4 = ctx.r4.u64, r5 = ctx.r5.u64, r6 = ctx.r6.u64;
  const auto allocate = [&](uint32_t size) {
    ctx.r3.u64 = size;
    ctx.r4.u64 = r4;
    ctx.r5.u64 = r5;
    ctx.r6.u64 = r6;
    __imp__sub_8235C7C0(ctx, base);
    return ctx.r3.u32;
  };
  const auto release = [&](uint32_t address) {
    ctx.r3.u64 = address;
    sub_8235C850(ctx, base);
  };
  const bool points = uint32_t(r3) == kPointPool;
  // The indices alone would not help.
  if (!points && (uint32_t(r3) != kIndexPool || !large_points)) return false;
  if (const uint32_t pool = allocate(points ? kLargePointPool : kLargeIndexPool)) {
    const uint32_t reserve = allocate(kReserve);
    if (reserve) release(reserve);
    if (reserve) {
      (points ? large_points : large_indices) = true;
      ctx.r3.u64 = pool;
      return true;
    }
    release(pool);
  }
  ctx.r3.u64 = r3;
  ctx.r4.u64 = r4;
  ctx.r5.u64 = r5;
  ctx.r6.u64 = r6;
  return false;
}

void SizeGroundPool(PPCContext& ctx) {
  if (!loading_ground) return;
  if (large_points && ctx.r4.u32 == kPointPool) {
    ctx.r4.u64 = kLargePointPool;
    ctx.r5.u64 = kPoolBlocks;
  } else if (large_indices && ctx.r4.u32 == kIndexPool) {
    ctx.r4.u64 = kLargeIndexPool;
    ctx.r5.u64 = kPoolBlocks;
  }
}

}  // namespace ironman

// Loads the ground of a level.
extern "C" REX_FUNC(__imp__sub_82284138);
REX_HOOK_RAW(sub_82284138) {
  ironman::ground_chosen = false;
  ironman::ground_far = false;
  ironman::large_points = ironman::large_indices = false;
  ironman::loading_ground = true;
  __imp__sub_82284138(ctx, base);
  ironman::loading_ground = false;
}

// Makes the root of a new tree of patches. f3 is the points along one side.
extern "C" REX_FUNC(__imp__sub_82283408);
REX_HOOK_RAW(sub_82283408) {
  ++ironman::ground_trees;
  if (!ironman::ground_chosen) {
    const auto grid = uint32_t(ctx.f3.f64);
    ironman::ground_far =
        ironman::large_points && ironman::large_indices && grid <= ironman::kLargestGrid;
    ironman::ground_chosen = true;
    REXLOG_INFO("IronMan: ground of {} points, detail range {}", grid,
                ironman::ground_far ? "doubled" : "as in the title");
  }
  __imp__sub_82283408(ctx, base);
}

// The detail level of a point: 0 within 44 points of the camera, then one more
// each time the distance doubles. (x, y, height, camera x, camera y, ground).
extern "C" REX_FUNC(__imp__sub_82282840);
REX_HOOK_RAW(sub_82282840) {
  if (!ironman::ground_far) {
    __imp__sub_82282840(ctx, base);
    return;
  }
  const float side = std::max(std::fabs(float(ctx.f1.f64 - ctx.f4.f64)),
                              std::fabs(float(ctx.f2.f64 - ctx.f5.f64)));
  const float up = std::fabs(float(ctx.f3.f64 - ctx.f6.f64)) * 0.5f;
  const float steps =
      (std::max(side, up) - 32.0f) / (12.0f * ironman::kGroundFactor) - 1e-5f;
  ctx.r3.s64 =
      steps < 1.0f ? 0 : int((std::bit_cast<uint32_t>(steps) >> 23) & 0xFF) - 126;
}

// Makes one patch. r8 has the two numbers that blend it into the next level:
// 1 / range and -32 - range, with a range of 12 times a power of 4. A patch
// that had no memory comes here again, so a doubled range is left as it is.
extern "C" REX_FUNC(__imp__sub_82287230);
REX_HOOK_RAW(sub_82287230) {
  // The title does not look whether there was memory for the finished patch. r10
  // is set while it must not wait. Otherwise it tries again after no result, so
  // the ground is late instead.
  if (!(ctx.r10.u32 & 0xFF) &&
      (!ironman::HasRoom(base, ironman::kPointPoolAddress, 2u << 20) ||
       !ironman::HasRoom(base, ironman::kIndexPoolAddress, 512u << 10))) {
    static std::atomic<bool> reported{false};
    if (!reported.exchange(true)) REXLOG_WARN("IronMan: the ground waits for memory");
    ctx.r3.u64 = 0;
    return;
  }
  if (ironman::ground_far) {
    const uint32_t blend = ctx.r8.u32;
    const float inverse = std::bit_cast<float>(uint32_t(REX_LOAD_U32(blend)));
    if (inverse > 0.0f) {
      float range = 1.0f / inverse;
      if (std::ilogb(range / 12.0f * 1.01f) % 2 == 0) {
        range *= ironman::kGroundFactor;
        REX_STORE_U32(blend, std::bit_cast<uint32_t>(1.0f / range));
        REX_STORE_U32(blend + 4, std::bit_cast<uint32_t>(-32.0f - range));
      }
    }
  }
  __imp__sub_82287230(ctx, base);
}

// Chooses the textures of a patch by its level, at 44. The title's list of
// textures has a flag at 8, and without it every patch gets the coarse ones.
extern "C" REX_FUNC(sub_82283F98);
extern "C" REX_FUNC(__imp__sub_8228B698);
REX_HOOK_RAW(sub_8228B698) {
  const uint64_t patch = ctx.r3.u64;
  if (!ironman::ground_far || REX_LOAD_U32(ctx.r3.u32 + 44) < ironman::kFirstCoarseLevel) {
    __imp__sub_8228B698(ctx, base);
    return;
  }
  sub_82283F98(ctx, base);
  const uint32_t flag = REX_LOAD_U32(ctx.r3.u32 + 8) + 8;
  const uint8_t before = REX_LOAD_U8(flag);
  REX_STORE_U8(flag, 0);
  ctx.r3.u64 = patch;
  __imp__sub_8228B698(ctx, base);
  REX_STORE_U8(flag, before);
}

// Draws the scenery of a frame.
extern "C" REX_FUNC(__imp__sub_822456B8);
REX_HOOK_RAW(sub_822456B8) {
  const uint64_t scene = ctx.r3.u64, view = ctx.r4.u64;
  if (!REX_LOAD_U32(ctx.r3.u32 + 4)) {
    __imp__sub_822456B8(ctx, base);
    return;
  }
  const uint32_t pieces = ironman::DrawScenery(
      ctx.r3.u32, [&](uint32_t address) { return uint32_t(REX_LOAD_U32(address)); },
      [&](uint32_t address, uint32_t value) { REX_STORE_U32(address, value); },
      [&] {
        ctx.r3.u64 = scene;
        ctx.r4.u64 = view;
        __imp__sub_822456B8(ctx, base);
      });
  // Shows in the log how far above the title's limit the views are.
  static auto next = std::chrono::steady_clock::time_point{};
  static int lines = 0;
  if (pieces <= 2 * ironman::kPiecesPerPass || lines >= 20) return;
  if (const auto now = std::chrono::steady_clock::now(); now >= next) {
    next = now + std::chrono::seconds(10);
    ++lines;
    REXLOG_INFO("IronMan: {} pieces of scenery in view, the title draws {}", pieces,
                ironman::kPiecesPerPass);
  }
}
