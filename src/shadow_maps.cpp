// SPDX-License-Identifier: GPL-3.0-only
// The title's shadows: a higher shadow map resolution, and its shadow mask at
// a resolution above 1280x720. While rays make the shadows of the sun, the maps
// are not drawn at all.
#include "graphics_menu.h"

#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>

#include <algorithm>
#include <atomic>
#include <utility>
#include <vector>

#include <rex/logging/log_category.h>

#include "ground_memory.h"
#include "renderer/d3d12/bridge.h"

namespace ironman {
namespace {

// Each light has a square shadow map of 256 pixels, or 128, 64 or 32 when it
// is small on the screen. All of them are made with the few calls below, and
// the title reads their size back where it needs it. So multiplying the size
// in those calls, only while the title's shadow code runs, is enough.
constexpr uint32_t kLargestMap = 256;
constexpr uint32_t kPoolSize = 80u << 16;

// The maps and their memory must agree, so ChangeScale() changes both together.
std::atomic<uint32_t> scale{1};
std::atomic<uint32_t> pool_size{kPoolSize};
thread_local bool in_shadow_code = false;
thread_local uint32_t light_size = 0;

struct ShadowCode {
  ShadowCode() : before(in_shadow_code) { in_shadow_code = true; }
  ~ShadowCode() { in_shadow_code = before; }
  const bool before;
};

// The title keeps all of this in one object: the memory of the map that is drawn to at 1380,
// and the pool of the finished ones at 2520, with its memory at 116, its size at 108 and what
// is used at 112. The lights are in a list from 1468 on, with their number at 2492, and have
// the addresses of their two maps at 228 and 284.
constexpr uint32_t kDrawMap = 1380, kPool = 2520, kLights = 1468, kLightCount = 2492;
constexpr uint32_t kPoolBlocks = 2048;
// Not zero until the title has described the maps that it draws to, in each size.
constexpr uint32_t kDescribeMaps = 0x8282BEB8;
// Of the map that is drawn to, at the title's own size.
uint32_t draw_map_size = 0;
// Must still be free after a change, for what the title loads later.
constexpr uint32_t kReserve = 48u << 20;
// Memory that the last frames can still use, and when it is not any more.
struct Old {
  uint32_t address = 0;
  uint32_t frames = 0;
};
std::vector<Old> old_memory;
uint32_t wanted_scale = 0;

bool IsMap(uint32_t width, uint32_t height) {
  return in_shadow_code && scale != 1 && width == height && width <= kLargestMap &&
         width >= 32 && !(width & (width - 1));
}

}  // namespace
}  // namespace ironman

extern "C" REX_FUNC(__imp__sub_8235C7C0);
extern "C" REX_FUNC(__imp__sub_822A2448);
extern "C" REX_FUNC(sub_8235C850);  // XPhysicalFree(address)
extern "C" REX_FUNC(sub_822A2700);  // Gives a part of a pool back: (pool, offset).
extern "C" REX_FUNC(sub_82606858);  // Frees what the title made with new.
extern "C" REX_FUNC(__imp__RtlEnterCriticalSection);
extern "C" REX_FUNC(__imp__RtlLeaveCriticalSection);

namespace ironman {
namespace {

uint32_t Allocate(PPCContext& ctx, uint8_t* base, uint32_t size) {
  ctx.r3.u64 = size;
  ctx.r4.u64 = 0xFFFFFFFF;
  ctx.r5.u64 = 0;
  ctx.r6.u64 = 1028;
  __imp__sub_8235C7C0(ctx, base);
  return ctx.r3.u32;
}
void Free(PPCContext& ctx, uint8_t* base, uint32_t address) {
  ctx.r3.u64 = address;
  sub_8235C850(ctx, base);
}

// Shadows that are made with rays, see ray_tracing.h, take the place of everything in the
// title's shadow mask, and only that is made from the maps. So the title can leave them out while
// that goes on. It still draws the mask, which says where the sun is.
thread_local bool without_maps = false;
// So many frames have to have had such shadows before. This gets longer each time that they stop
// soon after, so that the maps do not come and go all the time.
constexpr uint32_t kFirstWait = 8, kLongestWait = 4096, kSoon = 120;
uint32_t wait_for_rays = kFirstWait, frames_without = 0;

bool CanLeaveOutMaps() {
  const uint32_t traced = IronManSunTraced();
  if (traced >= (frames_without ? 1 : wait_for_rays)) {
    if (!frames_without++) REXLOG_INFO("IronMan: no shadow maps from here on, rays make the shadows");
    if (frames_without == kSoon) wait_for_rays = kFirstWait;
    return true;
  }
  return false;
}

// Gives back the memory of both maps of a light, as the title does when it is done with it. A
// light without maps gets new ones, and they are drawn, in a frame that it is in view in.
void ForgetMaps(PPCContext& ctx, uint8_t* base, uint32_t shadows, uint32_t light) {
  const uint32_t pool = shadows + kPool;
  for (const uint32_t map : {light + 228, light + 284})
    if (const uint32_t address = REX_LOAD_U32(map)) {
      ctx.r3.u64 = pool + 124;
      __imp__RtlEnterCriticalSection(ctx, base);
      ctx.r3.u64 = pool;
      ctx.r4.u64 = address - REX_LOAD_U32(pool + 116);
      sub_822A2700(ctx, base);
      ctx.r3.u64 = pool + 124;
      __imp__RtlLeaveCriticalSection(ctx, base);
      REX_STORE_U32(map, 0);
    }
}

// Between two frames of the title's shadows. All maps are drawn again after this.
void ChangeScale(PPCContext& ctx, uint8_t* base, uint32_t shadows, uint32_t wanted) {
  const uint32_t pool = shadows + kPool;
  uint32_t draw_map = 0, maps = 0, factor = wanted;
  for (;; factor /= 2) {
    if (factor == scale) break;
    draw_map = Allocate(ctx, base, draw_map_size * factor * factor);
    maps = draw_map ? Allocate(ctx, base, kPoolSize * factor * factor) : 0;
    const uint32_t reserve = maps ? Allocate(ctx, base, kReserve) : 0;
    if (reserve) Free(ctx, base, reserve);
    // The title's own size needs little, and there is nothing smaller.
    if (maps && (reserve || factor == 1)) break;
    if (maps) Free(ctx, base, maps);
    if (draw_map) Free(ctx, base, draw_map);
    draw_map = maps = 0;
    if (factor == 1) break;
  }
  if (!maps) {
    REXLOG_WARN("IronMan: no memory for shadow maps up to {} pixels, they stay at {}",
                kLargestMap * wanted, kLargestMap * scale);
    return;
  }
  const uint32_t before = REX_LOAD_U32(pool + 116);
  for (uint32_t i = 0, count = REX_LOAD_U32(shadows + kLightCount); i < count; ++i) {
    const uint32_t light = REX_LOAD_U32(shadows + kLights + 4 * i);
    for (const uint32_t map : {light + 228, light + 284})
      if (const uint32_t address = REX_LOAD_U32(map)) {
        ctx.r3.u64 = pool;
        ctx.r4.u64 = address - before;
        sub_822A2700(ctx, base);
        REX_STORE_U32(map, 0);
      }
  }
  // The lists of the pool, as the title frees them at its end.
  for (const uint32_t list : {44u, 72u, 100u, 20u}) {
    ctx.r3.u64 = REX_LOAD_U32(pool + list);
    REX_STORE_U32(pool + list, 0);
    if (ctx.r3.u32) sub_82606858(ctx, base);
  }
  old_memory.push_back({before, 120});
  old_memory.push_back({uint32_t(REX_LOAD_U32(shadows + kDrawMap)), 120});
  scale = factor;
  pool_size = kPoolSize * factor * factor;
  REX_STORE_U32(pool + 116, maps);
  ctx.r3.u64 = pool;
  ctx.r4.u64 = pool_size;
  ctx.r5.u64 = kPoolBlocks;
  __imp__sub_822A2448(ctx, base);
  REX_STORE_U32(shadows + kDrawMap, draw_map);
  REX_STORE_U8(kDescribeMaps, 1);
  REXLOG_INFO("IronMan: shadow maps changed to up to {} pixels, pool of {} MiB",
              kLargestMap * factor, pool_size >> 20);
}

}  // namespace
}  // namespace ironman

// Makes the memory pool for all maps and one map to draw depth in.
extern "C" REX_FUNC(__imp__sub_82256480);
REX_HOOK_RAW(sub_82256480) {
  using namespace ironman;
  wanted_scale = uint32_t(ShadowMapScale());
  scale = wanted_scale;
  const ShadowCode code;
  __imp__sub_82256480(ctx, base);
  REXLOG_INFO("IronMan: shadow maps up to {} pixels, pool of {} MiB", kLargestMap * scale,
              pool_size >> 20);
}

// Draws all maps of a frame, then the mask from them.
extern "C" REX_FUNC(__imp__sub_8225A698);
REX_HOOK_RAW(sub_8225A698) {
  using namespace ironman;
  const ShadowCode code;
  const uint32_t wanted = uint32_t(ShadowMapScale());
  if (wanted != wanted_scale || !old_memory.empty()) {
    const PPCContext saved = ctx;
    std::erase_if(old_memory, [&](Old& old) {
      if (--old.frames) return false;
      if (old.address) Free(ctx, base, old.address);
      return true;
    });
    // One change at a time, so that there is never memory for three.
    if (wanted != wanted_scale && old_memory.empty() && draw_map_size) {
      wanted_scale = wanted;
      if (wanted != scale) ChangeScale(ctx, base, saved.r3.u32, wanted);
    }
    ctx = saved;
  }
  without_maps = CanLeaveOutMaps();
  if (!without_maps && frames_without) {
    REXLOG_INFO("IronMan: shadow maps again after {} frames", frames_without);
    if (frames_without < kSoon) wait_for_rays = std::min(wait_for_rays * 4, kLongestWait);
    frames_without = 0;
    // The title keeps a map for some frames, and nothing was drawn in these.
    const PPCContext saved = ctx;
    const uint32_t shadows = saved.r3.u32;
    for (uint32_t i = 0, count = REX_LOAD_U32(shadows + kLightCount); i < count; ++i)
      ForgetMaps(ctx, base, shadows, REX_LOAD_U32(shadows + kLights + 4 * i));
    ctx = saved;
  }
  __imp__sub_8225A698(ctx, base);
  without_maps = false;
}

// Draws the mask, in tiles that each have a list of lights. A light without maps counts as not
// there. Only here the lights seem to have none: they stay as they are for the title, which
// goes on to find the lights and to keep them up to date.
extern "C" REX_FUNC(__imp__sub_82259DE0);
REX_HOOK_RAW(sub_82259DE0) {
  using namespace ironman;
  static thread_local std::vector<std::pair<uint32_t, uint32_t>> hidden;
  hidden.clear();
  if (without_maps) {
    const uint32_t shadows = ctx.r3.u32;
    for (uint32_t i = 0, count = REX_LOAD_U32(shadows + kLightCount); i < count; ++i) {
      const uint32_t map = REX_LOAD_U32(shadows + kLights + 4 * i) + 228;
      hidden.emplace_back(map, REX_LOAD_U32(map));
      REX_STORE_U32(map, 0);
    }
  }
  __imp__sub_82259DE0(ctx, base);
  for (const auto& [map, address] : hidden) REX_STORE_U32(map, address);
}

// XPhysicalAlloc(size, ...). The title lowers the resolution of maps until they
// fit in the pool, so a smaller pool than wanted still works.
REX_HOOK_RAW(sub_8235C7C0) {
  if (ironman::AllocateGround(ctx, base)) return;
  // The other thing that the title gets while it makes the pool is the map to draw to.
  if (ironman::in_shadow_code && !ironman::draw_map_size && ctx.r3.u32 != ironman::kPoolSize)
    ironman::draw_map_size = ctx.r3.u32 / (ironman::scale * ironman::scale);
  if (!ironman::in_shadow_code || ironman::scale == 1 ||
      ctx.r3.u32 != ironman::kPoolSize) {
    __imp__sub_8235C7C0(ctx, base);
    return;
  }
  const uint64_t r4 = ctx.r4.u64, r5 = ctx.r5.u64, r6 = ctx.r6.u64;
  for (uint32_t factor = ironman::scale * ironman::scale;; factor /= 2) {
    const uint32_t size = ironman::kPoolSize * factor;
    ctx.r3.u64 = size;
    ctx.r4.u64 = r4;
    ctx.r5.u64 = r5;
    ctx.r6.u64 = r6;
    __imp__sub_8235C7C0(ctx, base);
    if (ctx.r3.u32 || factor == 1) {
      ironman::pool_size = size;
      return;
    }
  }
}

// Starts a pool of r4 bytes.
REX_HOOK_RAW(sub_822A2448) {
  ironman::SizeGroundPool(ctx);
  if (ironman::in_shadow_code && ctx.r4.u32 == ironman::kPoolSize)
    ctx.r4.u64 = ironman::pool_size;
  __imp__sub_822A2448(ctx, base);
}

// XGSetSurfaceHeader(width, height, ...).
extern "C" REX_FUNC(__imp__sub_8239F080);
REX_HOOK_RAW(sub_8239F080) {
  if (ironman::IsMap(ctx.r3.u32, ctx.r4.u32)) {
    ctx.r3.u64 = ctx.r3.u32 * ironman::scale;
    ctx.r4.u64 = ctx.r4.u32 * ironman::scale;
  }
  __imp__sub_8239F080(ctx, base);
}

// XGSetTextureHeader(width, height, ...). Returns the size in memory.
extern "C" REX_FUNC(__imp__sub_8239F310);
REX_HOOK_RAW(sub_8239F310) {
  if (ironman::IsMap(ctx.r3.u32, ctx.r4.u32)) {
    ctx.r3.u64 = ctx.r3.u32 * ironman::scale;
    ctx.r4.u64 = ctx.r4.u32 * ironman::scale;
  }
  __imp__sub_8239F310(ctx, base);
}

// Draws the map of one light. The light has its size, without the scale, at 144.
extern "C" REX_FUNC(__imp__sub_82259598);
REX_HOOK_RAW(sub_82259598) {
  if (ironman::without_maps) return;
  ironman::light_size = REX_LOAD_U32(ctx.r4.u32 + 144);
  __imp__sub_82259598(ctx, base);
  ironman::light_size = 0;
}

// SetTexture(device, slot, texture, changed). For no texture, the title leaves the last one in
// the registers. For the mask that is a map whose memory is used for other things by now, and
// the renderer would read it. Without a type and an address there is none. The next texture in
// the slot sets both again. What is kept in the same words is how the slot is sampled.
extern "C" REX_FUNC(__imp__sub_8231BB80);
REX_HOOK_RAW(sub_8231BB80) {
  if (ironman::without_maps && !ctx.r5.u32) {
    const uint32_t device = ctx.r3.u32, fetch = device + (ctx.r4.u32 + 48) * 24;
    REX_STORE_U32(fetch, REX_LOAD_U32(fetch) & ~3u);
    REX_STORE_U32(fetch + 4, REX_LOAD_U32(fetch + 4) & 0xFFFu);
    REX_STORE_U64(device + 24, REX_LOAD_U64(device + 24) | ctx.r6.u64);
  }
  __imp__sub_8231BB80(ctx, base);
}

// SetViewport(device, x, y, width, height, near, far) with floats from f1 on.
// Setting a target also ends here, with the size of the target. That one has
// the scale already.
extern "C" REX_FUNC(__imp__sub_8231C1A0);
REX_HOOK_RAW(sub_8231C1A0) {
  const uint32_t size = ironman::light_size;
  if (size && ctx.f3.f64 == size && ctx.f4.f64 == size && ironman::IsMap(size, size)) {
    ctx.f3.f64 *= ironman::scale;
    ctx.f4.f64 *= ironman::scale;
  }
  __imp__sub_8231C1A0(ctx, base);
}

// Lights the shadow mask in 8x8 screen tiles. The title clears the tiles
// without shadows and draws a quad for each of the others, from (f1, f2) to
// (f3, f4) on a target of f5 by f6 pixels.
//
// Its corners are half a pixel right of and below the tile, as Direct3D 9
// places pixel centers. That covers the right pixels at 1280x720. At a higher
// resolution the same half pixel is one or more real pixels, which stay
// cleared (lit) at the left and top of a tile and show as thin bright lines.
// Moving the corners to the exact edges covers the same pixels at 1280x720.
// The texture coordinates come from the same numbers and stay correct.
extern "C" REX_FUNC(__imp__sub_82256960);
REX_HOOK_RAW(sub_82256960) {
  ctx.f1.f64 -= 0.5;
  ctx.f2.f64 -= 0.5;
  ctx.f3.f64 -= 0.5;
  ctx.f4.f64 -= 0.5;
  __imp__sub_82256960(ctx, base);
}
