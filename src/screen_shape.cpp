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
// What is drawn in a page but has places of its own starts from this transform in the title's
// stack.
thread_local uint32_t first_transform = 0;
// Set while the title sizes an arrow that points to a target out of view.
thread_local bool sizing_arrow = false;
// The images of those arrows.
std::array<std::atomic<uint32_t>, 16> arrow_images{};
// Set while a page draws a film: what to make it narrower or lower by.
thread_local const FlatScale* page_film_scale = nullptr;
// Set while a film makes its quad, whose corners are then at this address.
thread_local bool making_film = false;
thread_local uint32_t film_corners = 0;

// The quad of a film: where its corners are, their x and y as the title made them, and what
// they were made narrower or lower by.
struct Film {
  uint32_t corners = 0;
  std::array<float, 8> title{};
  FlatScale scale;
};
std::mutex films_mutex;
std::unordered_map<uint32_t, Film> films;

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

// A range of the picture along one axis, in the title's 1280x720 pixels.
struct Range {
  float low = 0, high = 0;
};

// The title's stack of 2D transforms, whose last one places what is drawn now. Each has 64
// bytes, with x and y of both axes and of the origin in the first 3 of its 4 rows.
struct Transform {
  float xx = 1, xy = 0, yx = 0, yy = 1, x = 0, y = 0;
};
Transform ReadTransform(uint8_t* base, uint32_t address) {
  return {Number(base, address),      Number(base, address + 4),  Number(base, address + 16),
          Number(base, address + 20), Number(base, address + 32), Number(base, address + 36)};
}

bool IsArrow(uint32_t image) {
  for (const auto& arrow : arrow_images) {
    if (arrow.load(std::memory_order_relaxed) == image) return image != 0;
  }
  return false;
}

// Whether what is drawn now belongs to something that was made narrower or lower: with page,
// to a page, and without, to a page or to a mark on a target.
bool IsScaled(uint8_t* base, uint32_t stack, uint32_t depth, const FlatScale& scale, bool page) {
  const auto same = [](float a, float b, float by) { return std::abs(a - b) < by; };
  for (uint32_t i = first_transform; i < depth; ++i) {
    const Transform at = ReadTransform(base, stack + 64 * i);
    if (same(at.xx, scale.x, 0.001f) && same(at.yy, scale.y, 0.001f) && same(at.xy, 0, 0.001f) &&
        same(at.yx, 0, 0.001f) && (!page || same(at.x, 640.0f * (1 - scale.x), 0.5f)))
      return true;
  }
  return false;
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
  FlatScale scale = GetFlatScale();
  if (!scale.IsWhole()) other_shape = true;
  if (!other_shape) return;
  if (sizing_arrow) scale = {};
  if (const uint32_t place = Placement(ctx, base, owner)) {
    Store(base, place + 304, scale.x);
    Store(base, place + 308, scale.y);
  }
}

// Sizes the arrow to a target out of view. It moves along the sides of the picture, on a path
// made for all of the 1280x720. So the path stays whole, and only the image of the arrow, at
// 516, keeps its shape, see sub_822D39D0.
extern "C" REX_FUNC(__imp__sub_822D9718);
REX_HOOK_RAW(sub_822D9718) {
  using namespace ironman;
  const uint32_t owner = ctx.r3.u32;
  {
    const Set sizing(sizing_arrow);
    __imp__sub_822D9718(ctx, base);
  }
  const uint32_t place = Placement(ctx, base, REX_LOAD_U32(owner + 516));
  const uint32_t image = place ? REX_LOAD_U32(place + 336) : 0;
  if (!image || IsArrow(image)) return;
  static std::atomic<uint32_t> next{0};
  arrow_images[next++ % arrow_images.size()] = image;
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
  const uint32_t owner = ctx.r3.u32;
  film_corners = 0;
  {
    const Set making(making_film);
    __imp__sub_822CDBD0(ctx, base);
  }
  Film film{film_corners};
  if (film_corners) {
    for (uint32_t corner = 0; corner < 4; ++corner) {
      film.title[2 * corner] = Number(base, film_corners + 20 * corner);
      film.title[2 * corner + 1] = Number(base, film_corners + 20 * corner + 4);
    }
  }
  const std::scoped_lock lock(films_mutex);
  films[owner] = film;
}

// Draws the film of a page. It covers the part of the picture that the title draws in now,
// which can be a window of the page, as that for a suit. Such a window is narrower or lower
// already. The stack of these parts is at 24, with x, y, width and height in each.
extern "C" REX_FUNC(__imp__sub_822D2718);
REX_HOOK_RAW(sub_822D2718) {
  using namespace ironman;
  const uint32_t parts = REX_LOAD_U32(ctx.r3.u32 + 24), depth = REX_LOAD_U32(ctx.r3.u32 + 28);
  FlatScale scale;
  if (!first_transform && parts && depth && depth <= 256) {
    scale = GetFlatScale();
    const auto side = [&](uint32_t index, uint32_t offset) {
      return int32_t(REX_LOAD_U32(parts + 16 * index + offset));
    };
    if (side(depth - 1, 8) < side(0, 8) - 2) scale.x = 1;
    if (side(depth - 1, 12) < side(0, 12) - 2) scale.y = 1;
  }
  const FlatScale* const before = page_film_scale;
  page_film_scale = &scale;
  __imp__sub_822D2718(ctx, base);
  page_film_scale = before;
}

// Draws a film. One can go on for long, as behind the main menu, where the player can choose
// another shape for the picture. So the quad gets its shape here.
extern "C" REX_FUNC(__imp__sub_822CE1E8);
REX_HOOK_RAW(sub_822CE1E8) {
  using namespace ironman;
  {
    const std::scoped_lock lock(films_mutex);
    const auto found = films.find(ctx.r3.u32);
    const FlatScale scale = page_film_scale ? *page_film_scale : GetFlatScale();
    if (found != films.end() && found->second.corners &&
        (found->second.scale.x != scale.x || found->second.scale.y != scale.y)) {
      Film& film = found->second;
      film.scale = scale;
      for (uint32_t corner = 0; corner < 4; ++corner) {
        Store(base, film.corners + 20 * corner, film.title[2 * corner] * scale.x);
        Store(base, film.corners + 20 * corner + 4, film.title[2 * corner + 1] * scale.y);
      }
    }
  }
  __imp__sub_822CE1E8(ctx, base);
}

// These draw what is in a page but not placed on it. The first two draw a part into a texture,
// and then that: a part with effects of its own, whose transform is before the new first one,
// and a part seen through a mask, as most text of the menus. The third is the radar, which
// also draws the marks on targets and the arrows to them, on the picture itself.
#define IRONMAN_OWN_PLACES(SYMBOL, OWN)                               \
  extern "C" REX_FUNC(__imp__##SYMBOL);                               \
  REX_HOOK_RAW(SYMBOL) {                                              \
    using namespace ironman;                                          \
    const uint32_t before = first_transform;                          \
    first_transform = REX_LOAD_U32(ctx.r3.u32 + 16) + OWN;            \
    __imp__##SYMBOL(ctx, base);                                       \
    first_transform = before;                                         \
  }
IRONMAN_OWN_PLACES(sub_822CF700, 1)
IRONMAN_OWN_PLACES(sub_822D0B08, 0)
IRONMAN_OWN_PLACES(sub_822DCE70, 0)
#undef IRONMAN_OWN_PLACES

// Draws one image of a page: f1 to f4 are x, y, width and height, before the transform.
//
// The pages were made for a picture that ends where they do. So the title leaves what it
// does not need yet just outside, which a wider or higher picture would show. That is left
// out here. The rulers of the HUD repeat, and go on to the sides of the picture. One small
// texture over the whole page, as for a fade, covers the whole picture.
extern "C" REX_FUNC(__imp__sub_822D39D0);
REX_HOOK_RAW(sub_822D39D0) {
  using namespace ironman;
  const FlatScale scale = GetFlatScale();
  const uint32_t self = ctx.r3.u32, image = ctx.r8.u32;
  const uint32_t stack = REX_LOAD_U32(self + 12), depth = REX_LOAD_U32(self + 16);
  if (scale.IsWhole() || !stack || !depth || depth > 256) {
    __imp__sub_822D39D0(ctx, base);
    return;
  }
  if (!IsScaled(base, stack, depth, scale, true)) {
    if (!IsArrow(image) || IsScaled(base, stack, depth, scale, false)) {
      __imp__sub_822D39D0(ctx, base);
      return;
    }
    // Around its own origin, after it was turned.
    const uint32_t at = stack + 64 * (depth - 1);
    constexpr std::array<uint32_t, 4> kAxes = {0, 4, 16, 20};
    std::array<float, 4> axes{};
    for (size_t i = 0; i < axes.size(); ++i) {
      axes[i] = Number(base, at + kAxes[i]);
      Store(base, at + kAxes[i], axes[i] * (i % 2 ? scale.y : scale.x));
    }
    __imp__sub_822D39D0(ctx, base);
    for (size_t i = 0; i < axes.size(); ++i) Store(base, at + kAxes[i], axes[i]);
    return;
  }
  const Transform now = ReadTransform(base, stack + 64 * (depth - 1));
  float x = float(ctx.f1.f64), y = float(ctx.f2.f64);
  float width = float(ctx.f3.f64), height = float(ctx.f4.f64);

  // Where it is on the page, whose sides are 0 and 1280, and 0 and 720.
  const auto range = [](float at, float a, float b, float middle, float scale) {
    const float low = at + std::min(a, 0.0f) + std::min(b, 0.0f);
    const float high = at + std::max(a, 0.0f) + std::max(b, 0.0f);
    return Range{(low - middle) / scale + middle, (high - middle) / scale + middle};
  };
  const Range across = range(now.x + now.xx * x + now.yx * y, now.xx * width, now.yx * height,
                             640.0f, scale.x);
  const Range down = range(now.y + now.xy * x + now.yy * y, now.xy * width, now.yy * height,
                           360.0f, scale.y);
  const float wide = across.high - across.low, high = down.high - down.low;

  const auto draw = [&](float at_x, float at_y, float w, float h) {
    ctx.r3.u64 = self;
    ctx.r8.u64 = image;
    ctx.f1.f64 = at_x;
    ctx.f2.f64 = at_y;
    ctx.f3.f64 = w;
    ctx.f4.f64 = h;
    __imp__sub_822D39D0(ctx, base);
  };

  // A ruler has 13 of these next to each other, at the top and at the bottom.
  constexpr float kSection = 108.0f, kRuler = 13 * kSection;
  const bool ruler = wide > 90 && wide < 140 && high > 22 && high < 42 &&
                     ((down.low > -6 && down.high < 38) || (down.low > 682 && down.high < 726));
  if (ruler && std::abs(now.xx) > 0.001f) {
    const float side = 640.0f / scale.x;
    // In the direction of x before the transform.
    const float step = kRuler * scale.x / now.xx;
    for (int i = -4; i <= 4; ++i) {
      if (across.high + kRuler * i > 640 - side && across.low + kRuler * i < 640 + side)
        draw(x + step * i, y, width, height);
    }
    return;
  }

  constexpr float kEdge = 2.5f;
  if (across.high < kEdge || across.low > 1280 - kEdge || down.high < kEdge ||
      down.low > 720 - kEdge)
    return;

  const bool upright = std::abs(now.xy) < 0.001f && std::abs(now.yx) < 0.001f &&
                       std::abs(now.xx) > 0.001f && std::abs(now.yy) > 0.001f;
  if (upright && width <= 16 && height <= 16 && (wide >= 1200 || high >= 600)) {
    const auto extend = [](float& at, float& size, float origin, float factor, const Range& on,
                           float end) {
      float from = origin + factor * at, to = from + factor * size;
      float& low = from < to ? from : to;
      float& high = from < to ? to : from;
      if (on.low < kEdge) low = std::min(low, 0.0f);
      if (on.high > end - kEdge) high = std::max(high, end);
      at = (from - origin) / factor;
      size = (to - from) / factor;
    };
    extend(x, width, now.x, now.xx, across, 1280);
    extend(y, height, now.y, now.yy, down, 720);
  }
  draw(x, y, width, height);
}
