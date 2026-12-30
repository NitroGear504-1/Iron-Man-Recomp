// SPDX-License-Identifier: GPL-3.0-only
// Turns a picture into texels of the Xbox 360: DXT3 blocks, tiled.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ironman {

// Red, green, blue and alpha from 0 to 1.
struct FloatPicture {
  int width = 0, height = 0;
  std::vector<std::array<float, 4>> pixels;
  FloatPicture(int w, int h) : width(w), height(h), pixels(size_t(w) * size_t(h)) {}
  std::array<float, 4>& At(int x, int y) { return pixels[size_t(y) * size_t(width) + size_t(x)]; }
};

// How much each pixel of one line counts for each pixel of a line of another length.
struct LineWeights {
  int first = 0;
  std::vector<float> weights;
};
inline std::vector<LineWeights> WeighLine(int from, int to) {
  const float step = float(from) / float(to), reach = std::max(step, 1.0f);
  std::vector<LineWeights> out(static_cast<size_t>(to));
  for (int i = 0; i < to; ++i) {
    const float middle = (float(i) + 0.5f) * step - 0.5f;
    LineWeights& line = out[size_t(i)];
    line.first = std::max(0, int(std::ceil(middle - reach)));
    const int last = std::min(from - 1, int(std::floor(middle + reach)));
    float sum = 0;
    for (int k = line.first; k <= last; ++k) {
      line.weights.push_back(std::max(0.0f, 1 - std::abs(float(k) - middle) / reach));
      sum += line.weights.back();
    }
    for (float& weight : line.weights) weight /= sum;
  }
  return out;
}

// The picture as large as it fits, in the middle of a clear one. The colors of the
// result are times the alpha.
inline FloatPicture FitPicture(const uint8_t* rgba, int width, int height, int to_width,
                               int to_height) {
  const float scale = std::min(float(to_width) / float(width), float(to_height) / float(height));
  const int w = std::clamp(int(std::lround(float(width) * scale)), 1, to_width);
  const int h = std::clamp(int(std::lround(float(height) * scale)), 1, to_height);
  const auto across = WeighLine(width, w), down = WeighLine(height, h);
  FloatPicture narrow(w, height), out(to_width, to_height);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < w; ++x)
      for (size_t k = 0; k < across[size_t(x)].weights.size(); ++k) {
        const uint8_t* pixel =
            rgba + (size_t(y) * size_t(width) + size_t(across[size_t(x)].first) + k) * 4;
        const float alpha = float(pixel[3]) / 255 * across[size_t(x)].weights[k];
        auto& to = narrow.At(x, y);
        for (size_t c = 0; c < 3; ++c) to[c] += float(pixel[c]) / 255 * alpha;
        to[3] += alpha;
      }
  const int left = (to_width - w) / 2, top = (to_height - h) / 2;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      for (size_t k = 0; k < down[size_t(y)].weights.size(); ++k)
        for (size_t c = 0; c < 4; ++c)
          out.At(left + x, top + y)[c] +=
              narrow.At(x, down[size_t(y)].first + int(k))[c] * down[size_t(y)].weights[k];
  return out;
}

// Colors without the alpha in them. Clear pixels take the color of what is next to
// them, which shows where the title draws between two pixels.
inline void SpreadColors(FloatPicture& picture) {
  std::vector<uint8_t> known(picture.pixels.size());
  for (size_t i = 0; i < known.size(); ++i) {
    auto& pixel = picture.pixels[i];
    known[i] = pixel[3] > 1 / 255.0f;
    if (known[i])
      for (size_t c = 0; c < 3; ++c) pixel[c] = std::min(pixel[c] / pixel[3], 1.0f);
  }
  for (int pass = 0; pass < 4; ++pass) {
    const std::vector<uint8_t> before = known;
    for (int y = 0; y < picture.height; ++y)
      for (int x = 0; x < picture.width; ++x) {
        const size_t at = size_t(y) * size_t(picture.width) + size_t(x);
        if (before[at]) continue;
        std::array<float, 3> sum{};
        float count = 0;
        for (int v = std::max(y - 1, 0); v <= std::min(y + 1, picture.height - 1); ++v)
          for (int u = std::max(x - 1, 0); u <= std::min(x + 1, picture.width - 1); ++u)
            if (before[size_t(v) * size_t(picture.width) + size_t(u)]) {
              for (size_t c = 0; c < 3; ++c) sum[c] += picture.At(u, v)[c];
              ++count;
            }
        if (!count) continue;
        for (size_t c = 0; c < 3; ++c) picture.pixels[at][c] = sum[c] / count;
        known[at] = 1;
      }
  }
}

using Block = std::array<uint8_t, 16>;

inline Block MakeBlock(const std::array<std::array<float, 4>, 16>& pixels) {
  Block out{};
  std::array<float, 3> mean{}, axis{1, 1, 1};
  float total = 0;
  for (size_t i = 0; i < 16; ++i) {
    const int alpha = int(std::lround(std::clamp(pixels[i][3], 0.0f, 1.0f) * 15));
    out[i / 2] |= uint8_t(alpha << (i % 2 * 4));
    const float weight = pixels[i][3] + 0.01f;
    for (size_t c = 0; c < 3; ++c) mean[c] += pixels[i][c] * weight;
    total += weight;
  }
  for (float& value : mean) value /= total;
  // The line through the colors along which they differ most, and its ends.
  for (int round = 0; round < 6; ++round) {
    std::array<float, 3> next{};
    for (const auto& pixel : pixels) {
      float along = 0;
      for (size_t c = 0; c < 3; ++c) along += (pixel[c] - mean[c]) * axis[c];
      for (size_t c = 0; c < 3; ++c) next[c] += (pixel[c] - mean[c]) * along * (pixel[3] + 0.01f);
    }
    const float length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
    if (length < 1e-9f) break;
    for (size_t c = 0; c < 3; ++c) axis[c] = next[c] / length;
  }
  const float squared = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
  float low = 0, high = 0;
  for (const auto& pixel : pixels) {
    float along = 0;
    for (size_t c = 0; c < 3; ++c) along += (pixel[c] - mean[c]) * axis[c];
    low = std::min(low, along / squared);
    high = std::max(high, along / squared);
  }
  const auto pack = [&](float along) {
    const auto part = [&](size_t c, int most) {
      return uint32_t(std::lround(std::clamp(mean[c] + axis[c] * along, 0.0f, 1.0f) * float(most)));
    };
    return part(0, 31) << 11 | part(1, 63) << 5 | part(2, 31);
  };
  const std::array<uint32_t, 2> ends{pack(high), pack(low)};
  std::array<std::array<float, 3>, 4> colors{};
  for (size_t i = 0; i < 2; ++i)
    colors[i] = {float(ends[i] >> 11) / 31, float(ends[i] >> 5 & 63) / 63, float(ends[i] & 31) / 31};
  for (size_t c = 0; c < 3; ++c) {
    colors[2][c] = (2 * colors[0][c] + colors[1][c]) / 3;
    colors[3][c] = (colors[0][c] + 2 * colors[1][c]) / 3;
  }
  uint32_t choices = 0;
  for (size_t i = 0; i < 16; ++i) {
    uint32_t best = 0;
    float least = 1e9f;
    for (uint32_t k = 0; k < 4; ++k) {
      float distance = 0;
      for (size_t c = 0; c < 3; ++c) {
        const float d = colors[k][c] - pixels[i][c];
        distance += d * d;
      }
      if (distance < least) least = distance, best = k;
    }
    choices |= best << (2 * i);
  }
  for (size_t i = 0; i < 2; ++i) {
    out[8 + 2 * i] = uint8_t(ends[i]);
    out[9 + 2 * i] = uint8_t(ends[i] >> 8);
  }
  for (size_t i = 0; i < 4; ++i) out[12 + i] = uint8_t(choices >> (8 * i));
  return out;
}

// Where a block of 16 bytes is in a texture that is `across` blocks wide in memory.
constexpr uint32_t TiledBlock(uint32_t x, uint32_t y, uint32_t across) {
  const uint32_t macro = ((x >> 5) + (y >> 5) * (across >> 5)) << 11;
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << 4;
  const uint32_t offset =
      macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << 7) + ((y & 1) << 4);
  return ((offset & ~511u) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

// The bytes of a texture of this size, with those of each 16 bits the other way round.
inline std::vector<uint8_t> MakeTexels(const uint8_t* rgba, int width, int height, int to_width,
                                       int to_height, uint32_t across) {
  FloatPicture picture = FitPicture(rgba, width, height, to_width, to_height);
  SpreadColors(picture);
  const uint32_t columns = uint32_t(to_width + 3) / 4, rows = uint32_t(to_height + 3) / 4;
  std::vector<uint8_t> out(size_t(across) * ((rows + 31) & ~31u) * 16);
  for (uint32_t y = 0; y < rows; ++y)
    for (uint32_t x = 0; x < columns; ++x) {
      std::array<std::array<float, 4>, 16> pixels;
      for (int i = 0; i < 16; ++i)
        pixels[size_t(i)] = picture.At(std::min(int(x) * 4 + i % 4, to_width - 1),
                                       std::min(int(y) * 4 + i / 4, to_height - 1));
      Block block = MakeBlock(pixels);
      for (size_t i = 0; i < 16; i += 2) std::swap(block[i], block[i + 1]);
      std::memcpy(out.data() + TiledBlock(x, y, across), block.data(), 16);
    }
  return out;
}

}  // namespace ironman
