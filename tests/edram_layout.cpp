#include "renderer/d3d12/edram_layout.h"
#include "renderer/d3d12/uniform_depth_shader.h"

#include <array>
#include <string>

using namespace ironman::edram;

constexpr Surface Color(uint32_t base, uint32_t pitch,
                        Samples samples = Samples::k1X) {
  return {base, pitch, 0, 1, samples, Plane::kColor};
}
constexpr Surface Depth(uint32_t base, uint32_t pitch,
                        Samples samples = Samples::k4X) {
  return {base, pitch, 0, 1, samples, Plane::kDepthStencil};
}

static_assert(Color(0, 400).TileWidth() == 80);
static_assert(Color(0, 400).TileHeight() == 16);
static_assert(Color(0, 400, Samples::k2X).TileWidth() == 80);
static_assert(Color(0, 400, Samples::k2X).TileHeight() == 8);
static_assert(Depth(0, 200).TileWidth() == 40);
static_assert(Depth(0, 200).TileHeight() == 8);
static_assert(Depth(0, 200).RowPitch() == Color(0, 400).RowPitch());
static_assert(Surface{0, 400, 6, 2, Samples::k4X, Plane::kColor}.RowPitch() == 20);

constexpr Rect kDepthClear{0, 0, 160, 176};
constexpr Rect kColorClear{0, 0, 320, 352};
// Copy destination bounds may be narrower than the source EDRAM clear.
constexpr Rect kResolveRegion{32, 16, 144, 80};
static_assert(ClipRect(kResolveRegion, 128, 64) == Rect{32, 16, 128, 64});
static_assert(ClipRect(kResolveRegion, 160, 80) == kResolveRegion);
static_assert(!ClipRect({32, 16, 32, 64}, 160, 80));
static_assert(!ClipRect({160, 16, 176, 64}, 160, 80));
static_assert(ProjectUniformClear(Depth(1440, 200), kDepthClear,
                                 Color(1440, 400), 400) == kColorClear);
static_assert(ProjectUniformClear(Depth(620, 200), kDepthClear,
                                 Color(620, 400), 400) == kColorClear);
static_assert(ProjectUniformClear(Depth(625, 200), kDepthClear,
                                 Color(620, 400), 400) == Rect{0, 16, 320, 368});
static_assert(ProjectUniformClear(Color(620, 400), kColorClear,
                                 Depth(620, 200), 200) == kDepthClear);
static_assert(ProjectUniformClear(Depth(1440, 80), {0, 0, 80, 64},
                                 Color(1440, 160), 160) == Rect{0, 0, 160, 128});
static_assert(ProjectUniformClear(Depth(20, 200, Samples::k2X), {80, 8, 160, 16},
                                 Color(20, 200), 64) == Rect{80, 16, 160, 32});
static_assert(!ProjectUniformClear(Depth(1440, 200), {1, 0, 160, 176},
                                  Color(1440, 400), 400));
static_assert(!ProjectUniformClear(Depth(1440, 200), kDepthClear,
                                  Color(1440, 320), 400));
static_assert(!ProjectUniformClear(Depth(1440, 200), kDepthClear,
                                  Color(1500, 400), 400));
static_assert(!ProjectUniformClear(Depth(1442, 200), kDepthClear,
                                  Color(1440, 400), 400));
static_assert(!Cover(Depth(2047, 200), {0, 0, 80, 8}));
static_assert(Cover(Color(2047, 80), {0, 0, 80, 16})->Row(0).end == kTileCount);
static_assert(ProjectUniformClear(Depth(1440, 160), {0, 0, 160, 16},
                                Color(1440, 320), 320) == Rect{0, 0, 320, 32});
static_assert(ProjectUniformClear(Depth(786, 160), {0, 0, 160, 16},
                                Color(786, 320), 320) == Rect{0, 0, 320, 32});
static_assert(!ProjectUniformClear(Depth(786, 160), {0, 0, 160, 15},
                                 Color(786, 320), 320));
static_assert(!ProjectUniformClear(Depth(786, 160), {0, 0, 160, 16},
                                 Color(786, 400), 320));

constexpr bool TilesPreserved() {
  const auto region = *Cover(Depth(1440, 200), kDepthClear);
  std::array<uint32_t, 125> color{};
  color.fill(0x12345678);
  // D24:S8 packed bits, not a floating-point color conversion.
  constexpr uint32_t clear = 0x654321AB;
  for (uint32_t row = 0; row < region.rows; ++row) {
    const auto tiles = region.Row(row);
    for (uint32_t tile = tiles.begin; tile < tiles.end; ++tile)
      color[tile - 1440] = clear;
  }
  for (size_t i = 0; i < color.size(); ++i)
    if (color[i] != (i / 5 < 22 && i % 5 < 4 ? clear : 0x12345678))
      return false;
  return true;
}
static_assert(TilesPreserved());

constexpr auto kTouched = *Cover(Depth(1440, 200), kDepthClear);
static_assert(kTouched.Overlaps(*Cover(Color(1443, 80), {0, 0, 80, 16})));
static_assert(!kTouched.Overlaps(*Cover(Color(1444, 80), {0, 0, 80, 16})));
static_assert(!kTouched.Overlaps(*Cover(Color(1565, 80), {0, 0, 80, 16})));

constexpr bool ResolveOrdering() {
  int backing{}, unrelated{};
  ResourceVersion first{&backing, 17}, second{&backing, 18};
  UniqueCommand match;
  if (Consumes(first, 11, first, 18))
    match.Consider(11);
  if (Consumes(second, 20, first, 18))
    match.Consider(20);
  if (!match || match.index != 11 || Consumes(first, 11, second, 24) ||
      Consumes(second, 20, {&unrelated, 18}, 24) ||
      Consumes(second, 20, second, 20) || !Consumes(second, 20, second, 24))
    return false;
  match.Consider(11);
  if (!match)
    return false;
  match.Consider(20);
  return !match && match.ambiguous;
}
static_assert(ResolveOrdering());

constexpr bool TwoResolveChain() {
  // The intermediate consumer is after the second clear, but before the
  // second resolve. It must use the first snapshot, not the nearest clear.
  int first_image{}, second_image{};
  constexpr size_t first_producer = 0, first_clear = 1, first_copy = 2;
  constexpr size_t second_producer = 3, second_clear = 4, intermediate = 5;
  constexpr size_t second_copy = 6, final = 7;
  const ResourceVersion first{&first_image, 1}, second{&second_image, 2};
  return first_producer < first_clear && first_clear < first_copy &&
         second_producer < second_clear && second_clear < second_copy &&
         Consumes(first, first_copy, first, intermediate) &&
         !Consumes(second, second_copy, second, intermediate) &&
         Consumes(second, second_copy, second, final) &&
         !Consumes(first, first_copy, second, final);
}
static_assert(TwoResolveChain());

constexpr bool ReusedColorTargetLayouts() {
  int rtv{}, other_rtv{};
  const ColorView start{Color(620, 400, Samples::k4X), &rtv};
  const ColorView producer{Color(620, 400), &rtv};
  const ColorView resolve{Color(620, 400), &rtv};
  constexpr Rect copy{0, 0, 352, 352};
  constexpr Rect write{0, 0, 40, 8};
  const auto tiles = *Cover(resolve.surface, copy);
  // A 4x startup binding of the same allocation cannot permanently poison
  // the later 1x producer/resolve pair, nor can a write-disabled binding.
  return start != producer && producer == resolve &&
         !ConflictingColorWrite(resolve, tiles, producer, write, true) &&
         !ConflictingColorWrite(resolve, tiles, start, write, false) &&
         ConflictingColorWrite(resolve, tiles, start, write, true) &&
         ConflictingColorWrite(resolve, tiles, {producer.surface, &other_rtv},
                               write, true) &&
         !ConflictingColorWrite(resolve, tiles, {Color(900, 400), &other_rtv},
                                write, true);
}
static_assert(ReusedColorTargetLayouts());

int main() {
  constexpr std::string_view program =
      "exec\n"
      "vfetch_full r1.xyz1, r0.x, vf12, DataFormat=FMT_32_32_32_FLOAT, Stride=7, Signed=true, NumFormat=integer, PrefetchCount=3\n"
      "vfetch_mini r0, Offset=3, DataFormat=FMT_32_32_32_32_FLOAT, Signed=true, NumFormat=integer\n"
      "alloc interpolators\nexec\nmax o0, r0, r0\nalloc position\nexec\n"
      "max oPos, r1, r1\nexece\nmax r0._, c0, c0\n";
  if (!IsPositionPassthrough(program) ||
      IsPositionPassthrough(program.substr(0, program.find("max oPos"))))
    return 1;
  std::string transformed(program);
  transformed.replace(transformed.find("max oPos"), 3, "add");
  if (IsPositionPassthrough(transformed))
    return 2;
}
