// SPDX-License-Identifier: GPL-3.0-only
// The title's shadows: a higher shadow map resolution, and its shadow mask at
// a resolution above 1280x720.
#include "graphics_menu.h"

#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>

#include <atomic>

#include <rex/logging/log_category.h>

#include "ground_memory.h"

namespace ironman {
namespace {

// Each light has a square shadow map of 256 pixels, or 128, 64 or 32 when it
// is small on the screen. All of them are made with the few calls below, and
// the title reads their size back where it needs it. So multiplying the size
// in those calls, only while the title's shadow code runs, is enough.
constexpr uint32_t kLargestMap = 256;
constexpr uint32_t kPoolSize = 80u << 16;

// Read once, before the first use. The maps and their memory must agree.
std::atomic<uint32_t> scale{1};
std::atomic<uint32_t> pool_size{kPoolSize};
thread_local bool in_shadow_code = false;
thread_local uint32_t light_size = 0;

struct ShadowCode {
  ShadowCode() : before(in_shadow_code) { in_shadow_code = true; }
  ~ShadowCode() { in_shadow_code = before; }
  const bool before;
};

bool IsMap(uint32_t width, uint32_t height) {
  return in_shadow_code && scale != 1 && width == height && width <= kLargestMap &&
         width >= 32 && !(width & (width - 1));
}

}  // namespace
}  // namespace ironman

// Makes the memory pool for all maps and one map to draw depth in.
extern "C" REX_FUNC(__imp__sub_82256480);
REX_HOOK_RAW(sub_82256480) {
  ironman::scale = uint32_t(ironman::ShadowMapScale());
  const ironman::ShadowCode code;
  __imp__sub_82256480(ctx, base);
  REXLOG_INFO("IronMan: shadow maps up to {} pixels, pool of {} MiB",
              ironman::kLargestMap * ironman::scale, ironman::pool_size >> 20);
}

// Draws all maps of a frame, then the mask from them.
extern "C" REX_FUNC(__imp__sub_8225A698);
REX_HOOK_RAW(sub_8225A698) {
  const ironman::ShadowCode code;
  __imp__sub_8225A698(ctx, base);
}

// XPhysicalAlloc(size, ...). The title lowers the resolution of maps until they
// fit in the pool, so a smaller pool than wanted still works.
extern "C" REX_FUNC(__imp__sub_8235C7C0);
REX_HOOK_RAW(sub_8235C7C0) {
  if (ironman::AllocateGround(ctx, base)) return;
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
extern "C" REX_FUNC(__imp__sub_822A2448);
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
  ironman::light_size = REX_LOAD_U32(ctx.r4.u32 + 144);
  __imp__sub_82259598(ctx, base);
  ironman::light_size = 0;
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
