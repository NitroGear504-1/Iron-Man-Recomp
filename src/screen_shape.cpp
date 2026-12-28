// SPDX-License-Identifier: GPL-3.0-only
// The shape of the picture: 16:9 as on the disc, or that of another display. The title
// still renders 1280x720 pixels, which the renderer makes as wide as they should be, see
// IronManSelectRenderSize. So here the scene shows more or less at its sides, and what
// is flat gets narrower or lower to keep its shape. The title does the same by itself on a
// 4:3 television, where it renders 640x480, and most of this is what it does there.
#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

#include "renderer/d3d12/bridge.h"
#include "screen_shape.h"

namespace ironman {
namespace {

constexpr double kTitleAspect = 1280.0 / 720.0;

// Set while a flat page draws a model of its own, as for a suit. The page is made
// narrower afterwards, and the model with it.
thread_local bool in_flat_page = false;
// Set while a film makes its quad, whose corners are then at this address.
thread_local bool making_film = false;
thread_local uint32_t film_corners = 0;

struct Set {
  explicit Set(bool& flag) : flag(flag), before(flag) { flag = true; }
  ~Set() { flag = before; }
  bool& flag;
  const bool before;
};

float Number(uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(uint32_t(REX_LOAD_U32(address)));
}
void Store(uint8_t* base, uint32_t address, float value) {
  REX_STORE_U32(address, std::bit_cast<uint32_t>(value));
}
void Multiply(uint8_t* base, uint32_t address, float factor) {
  Store(base, address, Number(base, address) * factor);
}

// The place and size of something flat, in the object that its owner's 13th function
// returns: x and y at 272, and their factors at 304.
uint32_t Placement(PPCContext& ctx, uint8_t* base, uint32_t owner) {
  if (!owner) return 0;
  ctx.r3.u64 = owner;
  ctx.ctr.u64 = REX_LOAD_U32(REX_LOAD_U32(owner) + 48);
  REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);
  return ctx.r3.u32;
}

}  // namespace

FlatScale GetFlatScale() {
  const double wide = IronManPictureAspect() / kTitleAspect;
  return {float(std::min(1.0, 1.0 / wide)), float(std::min(1.0, wide))};
}

std::string FlatScaleText() {
  const FlatScale scale = GetFlatScale();
  return std::to_string(scale.x) + " " + std::to_string(scale.y);
}

}  // namespace ironman

// Height over width of the picture, for the projection, for what is in view, and for the
// scripts. The angle from top to bottom stays the same.
extern "C" REX_FUNC(__imp__sub_82251440);
REX_HOOK_RAW(sub_82251440) {
  __imp__sub_82251440(ctx, base);
  if (!ironman::in_flat_page) ctx.f1.f64 = float(1.0 / IronManPictureAspect());
}

// Draws the model of a flat page.
extern "C" REX_FUNC(__imp__sub_822D17D8);
REX_HOOK_RAW(sub_822D17D8) {
  const ironman::Set flat(ironman::in_flat_page);
  __imp__sub_822D17D8(ctx, base);
}

// Makes the pages that the game shows without its scripts, as while it loads. The page is
// at 8, and is there after the first call. The title can keep it and come here again.
extern "C" REX_FUNC(__imp__sub_8223EC10);
REX_HOOK_RAW(sub_8223EC10) {
  using namespace ironman;
  const uint32_t owner = ctx.r3.u32;
  const bool ready = REX_LOAD_U8(owner + 12) != 0;
  __imp__sub_8223EC10(ctx, base);
  if (ready || !ctx.r3.u32) return;
  const uint64_t result = ctx.r3.u64;
  if (const uint32_t place = Placement(ctx, base, REX_LOAD_U32(owner + 8))) {
    constexpr std::array<uint32_t, 4> kOffsets = {304, 308, 272, 276};
    struct Kept {
      std::array<float, 4> title{}, ours{};
    };
    static std::mutex mutex;
    static std::unordered_map<uint32_t, Kept> places;
    std::array<float, 4> now{};
    for (size_t i = 0; i < now.size(); ++i) now[i] = Number(base, place + kOffsets[i]);
    const std::scoped_lock lock(mutex);
    Kept& kept = places[place];
    // Not what the last call left here.
    if (now != kept.ours) kept.title = now;
    const FlatScale scale = GetFlatScale();
    kept.ours = {kept.title[0] * scale.x, kept.title[1] * scale.y,
                 kept.title[2] * scale.x + 640.0f * (1 - scale.x),
                 kept.title[3] * scale.y + 360.0f * (1 - scale.y)};
    for (size_t i = 0; i < now.size(); ++i) Store(base, place + kOffsets[i], kept.ours[i]);
  }
  ctx.r3.u64 = result;
}

// The marks on targets are placed on the picture itself and not on a page. The title calls
// one of these three each time that it places a mark, and makes it smaller on a television.
extern "C" REX_FUNC(__imp__sub_822D8EF0);
REX_HOOK_RAW(sub_822D8EF0) {
  using namespace ironman;
  static std::atomic<bool> other_shape{false};
  const uint32_t owner = ctx.r3.u32;
  __imp__sub_822D8EF0(ctx, base);
  const FlatScale scale = GetFlatScale();
  if (!scale.IsWhole()) other_shape = true;
  if (!other_shape) return;
  if (const uint32_t place = Placement(ctx, base, owner)) {
    Store(base, place + 304, scale.x);
    Store(base, place + 308, scale.y);
  }
}

#define IRONMAN_MARK(SYMBOL)                                          \
  extern "C" REX_FUNC(__imp__##SYMBOL);                               \
  REX_HOOK_RAW(SYMBOL) {                                              \
    using namespace ironman;                                          \
    const uint32_t owner = ctx.r3.u32;                                \
    __imp__##SYMBOL(ctx, base);                                       \
    const FlatScale scale = GetFlatScale();                           \
    if (scale.IsWhole()) return;                                      \
    if (const uint32_t place = Placement(ctx, base, owner)) {         \
      Multiply(base, place + 304, scale.x);                           \
      Multiply(base, place + 308, scale.y);                           \
    }                                                                 \
  }
IRONMAN_MARK(sub_822DAEF8)
IRONMAN_MARK(sub_822DA268)
#undef IRONMAN_MARK

// Gives the memory of a vertex buffer to write in.
extern "C" REX_FUNC(__imp__sub_8225C8A8);
REX_HOOK_RAW(sub_8225C8A8) {
  __imp__sub_8225C8A8(ctx, base);
  if (ironman::making_film) ironman::film_corners = ctx.r3.u32;
}

// Makes what a film is drawn with. The quad covers the picture, from -1 to 1, with x and y
// first in each corner of 20 bytes.
extern "C" REX_FUNC(__imp__sub_822CDBD0);
REX_HOOK_RAW(sub_822CDBD0) {
  using namespace ironman;
  film_corners = 0;
  {
    const Set making(making_film);
    __imp__sub_822CDBD0(ctx, base);
  }
  const FlatScale scale = GetFlatScale();
  if (scale.IsWhole() || !film_corners) return;
  for (uint32_t corner = 0; corner < 4; ++corner) {
    Multiply(base, film_corners + 20 * corner, scale.x);
    Multiply(base, film_corners + 20 * corner + 4, scale.y);
  }
}
