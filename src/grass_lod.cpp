// SPDX-License-Identifier: GPL-3.0-only
// Grass without pop-in. The title draws all grass of a patch of ground, or nothing of it, and
// its shader makes plants smaller from 90 m to 110 m. But patches go before that is over, and
// where the ground has a point for each meter, they have no grass from 56 m on. Here each
// plant is gone before its patch can be, and there are fewer of them the further away.
#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

#include <rex/logging/log_category.h>

#include "grass_lod.h"

namespace ironman {

// In draw_distance.cpp: whether the range of detail of the ground is doubled, and how often a
// tree of patches was begun.
bool GroundIsFar();
uint32_t GroundTrees();

namespace {

// From here on a patch has no grass, in points of the ground: where its third level begins.
constexpr float kCovered = 56.0f, kCoveredFar = 80.0f;

// instanceParams. Its first number is for the title, the others were always 0. The next two tell
// the renderer where plants begin to shrink and how fast, see SetGrassFade in guest_driver.cpp,
// and the last one how far away the patch is, see PlanRays in native_d3d12.cpp.
constexpr uint32_t kInstanceParams = 91;
constexpr uint32_t kVertexConstants = 1920;  // In the device of the title.
constexpr uint32_t kPlantSize = 48;          // Three vectors, the place first.

std::atomic<float> reach{0};  // 0: as in the title.
thread_local bool in_grass = false;
thread_local const GrassParts* parts = nullptr;
thread_local uint32_t plants = 0;
thread_local float away = 0;

float LoadFloat(uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(uint32_t(REX_LOAD_U32(address)));
}

}  // namespace
}  // namespace ironman

// Takes finished patches and begins new ones for the camera, at (f1, f2, f3).
extern "C" REX_FUNC(sub_82283F98);
extern "C" REX_FUNC(__imp__sub_822814E0);
REX_HOOK_RAW(sub_822814E0) {
  using namespace ironman;
  using Clock = std::chrono::steady_clock;
  static GrassReach grass;
  static uint32_t trees = 0;
  static auto last = Clock::now();
  static float reported = 0;
  const GrassReach::Place camera{float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64)};
  const uint32_t ground = ctx.r3.u32, before = GroundTrees();
  // Another level, or all of the ground at once.
  if (before != trees) grass.Forget();
  __imp__sub_822814E0(ctx, base);
  trees = GroundTrees();
  if (trees != before) grass.Made(camera);

  float covered = 0;
  if (REX_LOAD_U32(ground + 12)) {
    sub_82283F98(ctx, base);
    if (const uint32_t levels = ctx.r3.u32 ? REX_LOAD_U32(ctx.r3.u32 + 4) : 0)
      if (const uint32_t terrain = REX_LOAD_U32(levels + 1100)) {
        const float meters = LoadFloat(base, REX_LOAD_U32(terrain + 28) + terrain + 40);
        if (meters > 0 && meters < 100)
          covered = meters * (GroundIsFar() ? kCoveredFar : kCovered);
      }
  }
  const auto now = Clock::now();
  reach = grass.Update(camera, covered, std::chrono::duration<float>(now - last).count());
  last = now;
  if (covered > 0 && covered != reported) {
    reported = covered;
    REXLOG_INFO("IronMan: the ground has grass up to {} m, it ends at {} m at most", covered,
                std::min(GrassReach::kFarthest, GrassReach::kSafe * covered));
  }
}

// Makes a patch from a list of its plants, with how many there are behind it. They get into the
// memory of the patch in this order. The place of a plant is at 4 in it.
extern "C" REX_FUNC(__imp__sub_8228B060);
REX_HOOK_RAW(sub_8228B060) {
  const uint32_t list = REX_LOAD_U32(ctx.r1.u32 + 108), count = REX_LOAD_U32(ctx.r1.u32 + 116);
  if (list && count > 1 && count <= 65536) {
    static thread_local std::array<std::vector<uint32_t>, ironman::kGrassGroups> groups;
    for (auto& group : groups) group.clear();
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t plant = REX_LOAD_U32(list + 4 * i);
      groups[ironman::GrassGroup(REX_LOAD_U32(plant + 4), REX_LOAD_U32(plant + 12))].push_back(
          plant);
    }
    uint32_t at = list;
    for (const auto& group : groups)
      for (const uint32_t plant : group) {
        REX_STORE_U32(at, plant);
        at += 4;
      }
  }
  __imp__sub_8228B060(ctx, base);
}

// Draws the grass of all patches in view.
extern "C" REX_FUNC(__imp__sub_82289B90);
REX_HOOK_RAW(sub_82289B90) {
  ironman::in_grass = ironman::reach > 0;
  __imp__sub_82289B90(ctx, base);
  ironman::in_grass = false;
}

// The last call in there before the patches are looked at. f30 is 90 m, and patches are left out
// when they are further away than that and half their size. What is drawn is chosen below.
extern "C" REX_FUNC(__imp__sub_8223FCB0);
REX_HOOK_RAW(sub_8223FCB0) {
  __imp__sub_8223FCB0(ctx, base);
  if (ironman::in_grass) ctx.f30.f64 = 1e9;
}

// Draws one kind of plant of a patch (patch, kind, mesh). The camera is in f27 to f29.
extern "C" REX_FUNC(__imp__sub_8228B860);
REX_HOOK_RAW(sub_8228B860) {
  using namespace ironman;
  if (!in_grass) {
    __imp__sub_8228B860(ctx, base);
    return;
  }
  const uint32_t patch = ctx.r3.u32;
  const uint32_t kind = REX_LOAD_U8(patch + ctx.r4.u32 + 300);
  const uint32_t count = REX_LOAD_U32(patch + 4 * (kind + 71));
  const uint32_t data = REX_LOAD_U32(patch + 4 * (kind + 87));
  if (!count || !data) return;
  const float x = LoadFloat(base, patch + 80) - float(ctx.f27.f64);
  const float y = LoadFloat(base, patch + 84) - float(ctx.f28.f64);
  const float z = LoadFloat(base, patch + 88) - float(ctx.f29.f64);
  const float wide = LoadFloat(base, patch + 96), high = LoadFloat(base, patch + 100),
              deep = LoadFloat(base, patch + 104);
  const float distance = std::sqrt(x * x + y * y + z * z);
  const GrassParts chosen = ChooseGrass(
      count, distance, std::sqrt(wide * wide + high * high + deep * deep), reach, [&](uint32_t i) {
        const uint32_t plant = data + kPlantSize * i;
        return GrassGroup(REX_LOAD_U32(plant), REX_LOAD_U32(plant + 8));
      });
  if (!chosen.count) return;
  parts = &chosen;
  plants = count;
  away = distance;
  __imp__sub_8228B860(ctx, base);
  parts = nullptr;
}

// Draws vertices (device, kind, first, count). Those of a patch are its plants one after the
// other, so a part of them is a draw that begins later.
extern "C" REX_FUNC(__imp__sub_82328150);
REX_HOOK_RAW(sub_82328150) {
  using namespace ironman;
  const GrassParts* const chosen = parts;
  const uint32_t device = ctx.r3.u32, kind = ctx.r4.u32, first = ctx.r5.u32, count = ctx.r6.u32;
  if (!chosen || !plants || count % plants) {
    __imp__sub_82328150(ctx, base);
    return;
  }
  const uint32_t each = count / plants;
  constexpr uint32_t kAt = kVertexConstants + kInstanceParams * 16;
  for (uint32_t i = 0; i < chosen->count; ++i) {
    const GrassPart& part = chosen->part[i];
    REX_STORE_U32(device + kAt + 4, std::bit_cast<uint32_t>(part.start));
    REX_STORE_U32(device + kAt + 8, std::bit_cast<uint32_t>(part.slope));
    REX_STORE_U32(device + kAt + 12, std::bit_cast<uint32_t>(away));
    // Which constants are new, four to a bit.
    REX_STORE_U64(device, REX_LOAD_U64(device) | 1ull << (63 - kInstanceParams / 4));
    ctx.r3.u64 = device;
    ctx.r4.u64 = kind;
    ctx.r5.u64 = first + part.first * each;
    ctx.r6.u64 = part.count * each;
    __imp__sub_82328150(ctx, base);
  }
}
