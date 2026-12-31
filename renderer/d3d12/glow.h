// SPDX-License-Identifier: GPL-3.0-only
// Settings > Graphics > Enhanced Lighting: finds what glows, for lamps.h. The title draws the
// flash of a repulsor, the unibeam, flames and sparks as flat pieces that add to the picture.
// Their vertices say where they are, how large and of what color. The eyes and the chest of a
// suit are found from its bones. Part of guest_driver.cpp.
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "gpu_draw.h"

namespace ironman::d3d12 {

using Point = std::array<float, 3>;
inline Point Add(const Point &a, const Point &b, float times = 1) {
  return {a[0] + b[0] * times, a[1] + b[1] * times, a[2] + b[2] * times};
}
inline float Length(const Point &a) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }

// Reads one attribute of the vertices of a stream.
struct GlowAttribute {
  const uint8_t *data = nullptr;
  uint32_t size = 0, stride = 0, offset = 0;
  rex::xenos::VertexFormat format = rex::xenos::VertexFormat::kUndefined;
  rex::xenos::Endian endian = rex::xenos::Endian::kNone;
  bool is_integer = false;
  uint32_t Words() const {
    using F = rex::xenos::VertexFormat;
    switch (format) {
      case F::k_8_8_8_8:
      case F::k_32_FLOAT:
        return 1;
      case F::k_16_16_16_16_FLOAT:
        return 2;
      case F::k_32_32_32_FLOAT:
        return 3;
      case F::k_32_32_32_32_FLOAT:
        return 4;
      default:
        return 0;
    }
  }
  bool Has(uint32_t vertex) const {
    return data && stride && Words() &&
           (uint64_t(vertex) * stride + offset + Words()) * 4 <= size;
  }
  std::array<float, 4> At(uint32_t vertex) const {
    using F = rex::xenos::VertexFormat;
    uint32_t words[4]{};
    for (uint32_t i = 0; i < Words(); ++i) {
      std::memcpy(&words[i], data + (size_t(vertex) * stride + offset + i) * 4, 4);
      words[i] = rex::xenos::GPUSwap(words[i], endian);
    }
    std::array<float, 4> value{0, 0, 0, 1};
    if (format == F::k_8_8_8_8) {
      for (uint32_t i = 0; i < 4; ++i)
        value[i] = float(words[0] >> (8 * i) & 0xff) * (is_integer ? 1.0f : 1 / 255.0f);
    } else if (format == F::k_16_16_16_16_FLOAT) {
      for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t half = words[i / 2] >> (16 * (i % 2)) & 0xffff;
        const uint32_t exponent = half >> 10 & 31;
        const float size = exponent ? std::ldexp(float(1024 + (half & 1023)), int(exponent) - 25)
                                    : std::ldexp(float(half & 1023), -24);
        value[i] = half & 0x8000 ? -size : size;
      }
    } else {
      for (uint32_t i = 0; i < Words(); ++i)
        value[i] = std::bit_cast<float>(words[i]);
    }
    return value;
  }
};

// The mean color of a texture times its alpha. In which order its blocks are does not matter.
inline Point MeanColor(rex::xenos::TextureFormat format, rex::xenos::Endian endian,
                       uint32_t swizzle, const uint8_t *data, uint32_t size) {
  using F = rex::xenos::TextureFormat;
  const bool thin = format == F::k_DXT1;
  const bool blocks = thin || format == F::k_DXT2_3 || format == F::k_DXT4_5;
  if (!data || (!blocks && format != F::k_8_8_8_8))
    return {0.3f, 0.3f, 0.3f};
  const uint32_t bytes = thin ? 8 : blocks ? 16 : 4, count = size / bytes;
  if (!count)
    return {0.3f, 0.3f, 0.3f};
  const uint32_t step = std::max(1u, count / 2048) | 1;  // Odd, so that it misses no column.
  std::array<double, 3> sum{};
  uint32_t seen = 0;
  const auto word = [&](const uint8_t *at) {
    uint32_t value;
    std::memcpy(&value, at, 4);
    return rex::xenos::GPUSwap(value, endian);
  };
  for (uint32_t i = 0; i < count; i += step, ++seen) {
    const uint8_t *at = data + size_t(i) * bytes;
    float texel[6]{0, 0, 0, 1, 0, 1};  // x, y, z, w, 0 and 1.
    if (blocks) {
      const uint32_t ends = word(at + bytes - 8), picks = word(at + bytes - 4);
      const uint32_t first = ends & 0xffff, second = ends >> 16;
      const bool cut = thin && first <= second;
      const auto part = [](uint32_t color, uint32_t which) {
        return which == 0   ? float(color >> 11) / 31
               : which == 1 ? float(color >> 5 & 63) / 63
                            : float(color & 31) / 31;
      };
      uint32_t of[4]{};
      for (uint32_t k = 0; k < 16; ++k)
        ++of[picks >> (2 * k) & 3];
      const float a = float(of[0]) + (cut ? of[2] * 0.5f : (of[2] * 2 + of[3]) / 3.0f);
      const float b = float(of[1]) + (cut ? of[2] * 0.5f : (of[2] + of[3] * 2) / 3.0f);
      for (uint32_t k = 0; k < 3; ++k)
        texel[k] = (part(first, k) * a + part(second, k) * b) / 16;
      if (format == F::k_DXT2_3) {
        uint32_t alpha = 0;
        for (const uint32_t half : {word(at), word(at + 4)})
          for (uint32_t k = 0; k < 8; ++k)
            alpha += half >> (4 * k) & 15;
        texel[3] = float(alpha) / (16 * 15);
      } else if (format == F::k_DXT4_5) {
        const uint64_t all = word(at) | uint64_t(word(at + 4)) << 32;
        const float low = float(all & 255), high = float(all >> 8 & 255);
        float alpha = 0;
        for (uint32_t k = 0; k < 16; ++k) {
          const uint32_t pick = uint32_t(all >> (16 + 3 * k) & 7);
          alpha += pick == 0     ? low
                   : pick == 1   ? high
                   : low > high  ? (low * float(8 - pick) + high * float(pick - 1)) / 7
                   : pick == 6   ? 0
                   : pick == 7   ? 255
                                 : (low * float(6 - pick) + high * float(pick - 1)) / 5;
        }
        texel[3] = alpha / (16 * 255);
      }
    } else {
      const uint32_t value = word(at);
      for (uint32_t k = 0; k < 4; ++k)
        texel[k] = float(value >> (8 * k) & 255) / 255;
    }
    const auto component = [&](uint32_t k) { return texel[std::min(swizzle >> (3 * k) & 7, 5u)]; };
    for (uint32_t k = 0; k < 3; ++k)
      sum[k] += double(component(k)) * component(3);
  }
  return {float(sum[0] / seen), float(sum[1] / seen), float(sum[2] / seen)};
}

// What pieces of a draw glow, put together to a few. `base` is added to all indices.
inline void FindGlows(const GlowAttribute &position, const GlowAttribute &color,
                      const std::array<uint32_t, 3> &order, const GlowAttribute *alpha,
                      std::span<const uint32_t> indices, uint32_t base, const Point &texture,
                      std::vector<NativeGlow> &glows) {
  constexpr size_t kMostPieces = 256, kMostGlows = 8;
  constexpr float kNear = 0.7f, kNearBeam = 1.5f;  // Two hands are more than a meter apart.
  const size_t pieces = indices.size() / 6;
  const size_t step = std::max<size_t>(1, (pieces + kMostPieces - 1) / kMostPieces);
  const size_t start = glows.size();
  for (size_t piece = 0; piece < pieces; piece += step) {
    std::array<uint32_t, 4> corners{};
    size_t count = 0;
    for (size_t i = 0; i < 6; ++i) {
      const uint32_t index = (indices[piece * 6 + i] + base) & 0xffffff;
      if (count < 4 && std::find(corners.begin(), corners.begin() + count, index) ==
                           corners.begin() + count)
        corners[count++] = index;
    }
    if (count < 4)
      continue;
    std::array<Point, 4> at;
    Point light{};
    bool good = true;
    for (size_t i = 0; i < 4 && good; ++i) {
      good = position.Has(corners[i]) && color.Has(corners[i]) &&
             (!alpha || alpha->Has(corners[i]));
      if (!good)
        break;
      const auto p = position.At(corners[i]), c = color.At(corners[i]);
      at[i] = {p[0], p[1], p[2]};
      const float open = alpha ? std::clamp(alpha->At(corners[i])[0], 0.0f, 1.0f) : 1.0f;
      for (size_t k = 0; k < 3; ++k)
        light[k] += std::clamp(order[k] < 4 ? c[order[k]] : order[k] == 5 ? 1.0f : 0.0f, 0.0f,
                               8.0f) *
                    open * texture[k] / 4;
      good = std::isfinite(p[0] + p[1] + p[2]) && std::isfinite(light[0] + light[1] + light[2]);
    }
    if (!good)
      continue;
    // Of the three ways to take the corners as two sides, one has the diagonals, which gives
    // nothing. The others are how far the piece goes along both of its axes.
    std::array<Point, 3> ways;
    for (size_t k = 0; k < 3; ++k) {
      const size_t with = k + 1, first = with == 1 ? 2 : 1, second = with == 3 ? 2 : 3;
      for (size_t axis = 0; axis < 3; ++axis)
        ways[k][axis] =
            (at[0][axis] + at[with][axis] - at[first][axis] - at[second][axis]) / 2;
    }
    std::ranges::sort(ways, [](const Point &a, const Point &b) { return Length(a) > Length(b); });
    const float length = Length(ways[0]), width = Length(ways[1]);
    Point middle{};
    for (const auto &corner : at)
      middle = Add(middle, corner, 0.25f);
    const float bright = std::max({light[0], light[1], light[2]});
    const float power = std::min(length * width, 9.0f) * bright * float(step);
    if (!(power > 1e-5f) || !(length < 400))
      continue;
    NativeGlow glow;
    const bool beam = length > 2 && length > 3 * width;
    glow.from = beam ? Add(middle, ways[0], -0.5f) : middle;
    glow.to = beam ? Add(middle, ways[0], 0.5f) : middle;
    glow.power = power;
    for (size_t k = 0; k < 3; ++k)
      glow.color[k] = light[k] / bright;
    // To the one that is there already, each with its part of the power.
    NativeGlow *best = nullptr;
    float nearest = beam ? kNearBeam : kNear;
    for (size_t i = start; i < glows.size(); ++i) {
      auto &other = glows[i];
      const float straight = std::max(Length(Add(glow.from, other.from, -1)),
                                      Length(Add(glow.to, other.to, -1)));
      const float turned = std::max(Length(Add(glow.from, other.to, -1)),
                                    Length(Add(glow.to, other.from, -1)));
      if (std::min(straight, turned) >= nearest)
        continue;
      nearest = std::min(straight, turned);
      best = &other;
      if (turned < straight)
        std::swap(glow.from, glow.to);
    }
    if (best) {
      const float part = power / (best->power + power);
      best->from = Add(best->from, Add(glow.from, best->from, -1), part);
      best->to = Add(best->to, Add(glow.to, best->to, -1), part);
      best->color = Add(best->color, Add(glow.color, best->color, -1), part);
      best->power += power;
      continue;
    }
    if (glows.size() - start == kMostGlows) {
      const auto least = std::min_element(
          glows.begin() + ptrdiff_t(start), glows.end(),
          [](const NativeGlow &a, const NativeGlow &b) { return a.power < b.power; });
      if (least->power < power)
        *least = glow;
      continue;
    }
    glows.push_back(glow);
  }
}

// Whether a mesh is long and thin, as a missile is, and then the two ends of it.
struct LongShape {
  bool is = false;
  Point from{}, to{};
};
inline LongShape FindLongShape(const GlowAttribute &position, std::span<const uint32_t> indices,
                               uint32_t base) {
  LongShape found;
  Point low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
  for (const uint32_t raw : indices) {
    const uint32_t index = (raw + base) & 0xffffff;
    if (raw == 0xffff || raw == 0xffffff || raw == 0xffffffff)  // The end of a strip.
      continue;
    if (!position.Has(index))
      return found;
    const auto p = position.At(index);
    for (size_t k = 0; k < 3; ++k) {
      low[k] = std::min(low[k], p[k]);
      high[k] = std::max(high[k], p[k]);
    }
  }
  const Point size = Add(high, low, -1);
  if (!(Length(size) < 1e6f))
    return found;
  const size_t along = size_t(std::ranges::max_element(size) - size.begin());
  float wide = 0;
  for (size_t k = 0; k < 3; ++k) {
    found.from[k] = found.to[k] = (low[k] + high[k]) / 2;
    if (k != along)
      wide = std::max(wide, size[k]);
  }
  found.from[along] = low[along];
  found.to[along] = high[along];
  // The fins make it wider. Something flat, as a wire, is not one.
  found.is = size[along] > 2 * wide && wide > size[along] * 0.02f;
  return found;
}

// Where the eyes and the chest of a suit are, in the pose that its model has without bones, and
// the bone that moves each. All suits of the size of a man have the same skeleton. The mark that
// was made in the cave has holes for eyes, and the largest suit has its chest higher up.
struct SuitLights {
  struct Light {
    GlowKind kind;
    Point at;
    uint32_t bone;
  };
  std::array<Light, 2> lights;
  uint32_t count = 0;
};
inline SuitLights FindSuitLights(const GlowAttribute &position, const GlowAttribute &weights,
                                 const GlowAttribute &bones) {
  SuitLights found;
  const uint32_t count = position.stride ? position.size / 4 / position.stride : 0;
  if (!count || count > 65536)
    return found;
  float highest = -1e9f;
  for (uint32_t i = 0; i < count && position.Has(i); ++i)
    highest = std::max(highest, position.At(i)[1]);
  const bool large = highest > 1.3f && highest < 1.8f;
  if (!large && !(highest > 0.6f && highest < 0.95f))
    return found;
  constexpr uint32_t kCave = 11281;  // The vertices of the one from the cave.
  const auto add = [&](GlowKind kind, const Point &at, float reach) {
    uint32_t nearest = UINT32_MAX;
    float least = reach;
    for (uint32_t i = 0; i < count && position.Has(i); ++i) {
      const auto p = position.At(i);
      const float off = Length(Add({p[0], p[1], p[2]}, at, -1));
      if (off < least) {
        least = off;
        nearest = i;
      }
    }
    if (nearest == UINT32_MAX || !weights.Has(nearest) || !bones.Has(nearest))
      return;
    const auto weight = weights.At(nearest), bone = bones.At(nearest);
    const auto most = size_t(std::ranges::max_element(weight) - weight.begin());
    if (!(bone[most] >= 0 && bone[most] < 48))
      return;
    found.lights[found.count++] = {kind, at, uint32_t(bone[most] + 0.5f)};
  };
  if (large) {
    add(GlowKind::kChest, {0, 1.15f, 0.4f}, 0.2f);
  } else {
    if (count < kCave || count > kCave + 8)
      add(GlowKind::kEyes, {0, 0.765f, 0.15f}, 0.06f);
    add(GlowKind::kChest, {0, 0.47f, 0.17f}, 0.08f);
  }
  return found;
}

}  // namespace ironman::d3d12
