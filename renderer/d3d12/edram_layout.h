#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace ironman::edram {

constexpr uint32_t kTileCount = 2048;

struct Rect {
  uint32_t left, top, right, bottom;
  constexpr bool operator==(const Rect &) const = default;
};

constexpr std::optional<Rect> ClipRect(Rect rect, uint32_t width,
                                       uint32_t height) {
  rect.right = std::min(rect.right, width);
  rect.bottom = std::min(rect.bottom, height);
  if (rect.left >= rect.right || rect.top >= rect.bottom)
    return std::nullopt;
  return rect;
}

struct TileRange {
  uint32_t begin, end;
  constexpr bool Overlaps(TileRange other) const {
    return begin < end && other.begin < other.end &&
           begin < other.end && other.begin < end;
  }
};

enum class Samples : uint8_t { k1X, k2X, k4X };
enum class Plane : uint8_t { kColor, kDepthStencil };

// Pitch and rectangle coordinates are guest pixels, not host RTV samples.
// Tile ranges are half-open and measured in physical EDRAM tiles.
struct Surface {
  uint32_t base, pitch, format, words_per_sample;
  Samples samples;
  Plane plane;
  constexpr bool operator==(const Surface &) const = default;

  constexpr bool Valid() const {
    return base < kTileCount && pitch && pitch <= 4096 &&
           (words_per_sample == 1 || words_per_sample == 2) &&
           samples <= Samples::k4X;
  }
  constexpr uint32_t TileWidth() const {
    return 80 / (samples == Samples::k4X ? 2 : 1) / words_per_sample;
  }
  constexpr uint32_t TileHeight() const {
    return samples == Samples::k1X ? 16 : 8;
  }
  constexpr uint32_t RowPitch() const {
    return (pitch + TileWidth() - 1) / TileWidth();
  }
};

// A rectangle may have gaps in physical memory between rows. Do not infer
// overlap or ownership from its first and last tile alone.
struct TileRows {
  uint32_t first, stride, columns, rows;
  constexpr TileRange Row(uint32_t row) const {
    const uint32_t begin = first + row * stride;
    return {begin, begin + columns};
  }
  constexpr bool Overlaps(TileRows other) const {
    uint32_t i = 0, j = 0;
    while (i < rows && j < other.rows) {
      const auto a = Row(i), b = other.Row(j);
      if (a.Overlaps(b))
        return true;
      if (a.end <= b.begin)
        ++i;
      else
        ++j;
    }
    return false;
  }
};

constexpr std::optional<TileRows> Cover(Surface surface, Rect rect) {
  if (!surface.Valid() || rect.left >= rect.right || rect.top >= rect.bottom ||
      rect.right > surface.pitch || rect.bottom > kTileCount * 16)
    return std::nullopt;
  const auto w = surface.TileWidth(), h = surface.TileHeight();
  const auto left = rect.left / w, right = (rect.right - 1) / w + 1;
  const auto top = rect.top / h, bottom = (rect.bottom - 1) / h + 1;
  TileRows result{surface.base + top * surface.RowPitch() + left,
                  surface.RowPitch(), right - left, bottom - top};
  if (result.Row(result.rows - 1).end > kTileCount)
    return std::nullopt;
  return result;
}

// A host RTV can be reused by different guest layouts, and binding an RTV
// with its write mask disabled does not create a guest owner.
struct ColorView {
  Surface surface;
  const void *backing;
  constexpr bool operator==(const ColorView &) const = default;
};

constexpr bool ConflictingColorWrite(ColorView read, TileRows read_tiles,
                                     ColorView write, Rect write_rect,
                                     bool color_written) {
  if (!color_written || write == read)
    return false;
  write_rect.right = std::min(write_rect.right, write.surface.pitch);
  if (write_rect.left >= write_rect.right || write_rect.top >= write_rect.bottom)
    return false;
  if (const auto written = Cover(write.surface, write_rect))
    return written->Overlaps(read_tiles);
  return write.surface.base < read_tiles.Row(read_tiles.rows - 1).end;
}

// A uniform 32-bit tile can be reinterpreted between sample layouts even
// when arbitrary texels cannot. This fast path only handles transfers that
// map to one rectangular whole-tile clear; it never clears neighboring tiles.
constexpr std::optional<Rect> ProjectUniformClear(Surface source, Rect rect,
                                                  Surface dest,
                                                  uint32_t dest_height) {
  const auto tiles = Cover(source, rect);
  if (!tiles || !dest.Valid() || source.words_per_sample != 1 ||
      dest.words_per_sample != 1 || tiles->first < dest.base ||
      rect.left % source.TileWidth() || rect.right % source.TileWidth() ||
      rect.top % source.TileHeight() || rect.bottom % source.TileHeight() ||
      (tiles->rows > 1 && tiles->stride != dest.RowPitch()))
    return std::nullopt;
  const auto relative = tiles->first - dest.base;
  const auto column = relative % dest.RowPitch();
  const auto row = relative / dest.RowPitch();
  Rect projected{column * dest.TileWidth(), row * dest.TileHeight(),
                 (column + tiles->columns) * dest.TileWidth(),
                 (row + tiles->rows) * dest.TileHeight()};
  if (projected.right > dest.pitch || projected.bottom > dest_height)
    return std::nullopt;
  return projected;
}

struct ResourceVersion {
  const void *resource = nullptr;
  uint64_t generation = 0;
  constexpr bool operator==(const ResourceVersion &) const = default;
};

constexpr bool Consumes(ResourceVersion publication, size_t resolve,
                        ResourceVersion binding, size_t draw) {
  return publication.resource && publication.generation &&
         publication == binding && resolve < draw;
}

// A second plausible command is an ambiguity, not permission to choose the
// earliest (or latest) by accident. Duplicate bindings of the same command
// are fine, for example unsigned SRVs shared by different fetch bindings.
struct UniqueCommand {
  static constexpr auto kMissing = std::numeric_limits<size_t>::max();
  size_t index = kMissing;
  bool ambiguous = false;

  constexpr void Consider(size_t command) {
    if (index == kMissing)
      index = command;
    else if (index != command)
      ambiguous = true;
  }
  constexpr explicit operator bool() const {
    return index != kMissing && !ambiguous;
  }
};

} // namespace ironman::edram
