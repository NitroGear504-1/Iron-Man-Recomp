// SPDX-License-Identifier: GPL-3.0-only
// Where the things in the scene were in the frame before, from the constants of their draws.
//
// Every shader that draws the world has its matrices in the same registers: c0 to c3 from
// the model to the screen, c4 to c7 from the model to the world, and the bones of a skinned
// one from c110. A row vector is multiplied from the left, so each register is a row.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace ironman::d3d12 {

using Matrix = std::array<double, 16>;

inline Matrix Multiply(const Matrix &a, const Matrix &b) {
  Matrix out{};
  for (int r = 0; r < 4; ++r)
    for (int k = 0; k < 4; ++k)
      for (int c = 0; c < 4; ++c)
        out[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
  return out;
}

inline std::optional<Matrix> Invert(Matrix a) {
  Matrix out{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  for (int c = 0; c < 4; ++c) {
    int pivot = c;
    for (int r = c + 1; r < 4; ++r)
      if (std::abs(a[r * 4 + c]) > std::abs(a[pivot * 4 + c]))
        pivot = r;
    const double value = a[pivot * 4 + c];
    if (!std::isfinite(value) || std::abs(value) < 1e-12)
      return std::nullopt;
    for (int k = 0; k < 4; ++k) {
      std::swap(a[pivot * 4 + k], a[c * 4 + k]);
      std::swap(out[pivot * 4 + k], out[c * 4 + k]);
      a[c * 4 + k] /= value;
      out[c * 4 + k] /= value;
    }
    for (int r = 0; r < 4; ++r) {
      const double factor = a[r * 4 + c];
      if (r == c || factor == 0)
        continue;
      for (int k = 0; k < 4; ++k) {
        a[r * 4 + k] -= factor * a[c * 4 + k];
        out[r * 4 + k] -= factor * out[c * 4 + k];
      }
    }
  }
  return out;
}

inline Matrix LoadMatrix(const float *rows) {
  Matrix out;
  std::copy_n(rows, 16, out.begin());
  return out;
}

// How a draw gets from its own clip space to the pixels and depths of the target.
struct ScreenMapping {
  double scale[3], offset[3];           // Of the clip space, as the shaders have them.
  double left, top, width, height;      // The viewport, in host pixels.
  double near_depth, far_depth;
};

// From the title's clip space to {x, y, depth, 1} * w, without a shift by `shift` pixels.
inline Matrix ToScreen(const ScreenMapping &m, double shift_x, double shift_y) {
  const double x = m.width * 0.5, y = -m.height * 0.5, z = m.far_depth - m.near_depth;
  return {m.scale[0] * x, 0, 0, 0,  //
          0, m.scale[1] * y, 0, 0,  //
          0, 0, m.scale[2] * z, 0,  //
          m.offset[0] * x + m.left + x - shift_x, m.offset[1] * y + m.top - y - shift_y,
          m.offset[2] * z + m.near_depth, 1};
}

// The camera of a draw, from its first 16 constants. All of it is in the units of the world.
struct Lens {
  float near_plane = 0.25f, far_plane = 5000;
  float angle = 1;  // From the bottom of the picture to its top.
};
inline Lens LensOf(const float *constants, const ScreenMapping &mapping) {
  const Matrix m = LoadMatrix(constants);
  double along = 0, whole = 0, high = 0;
  for (size_t row = 0; row < 12; row += 4) {
    along += m[row + 2] * m[row + 3];
    whole += m[row + 3] * m[row + 3];
    high += m[row + 1] * m[row + 1];
  }
  Lens lens;
  if (!(whole > 0) || !(high > 0))
    return lens;
  // z = slope * w + rest, and depth = z / w * range + from.
  const double slope = along / whole, rest = m[14] - slope * m[15];
  const double viewport = mapping.far_depth - mapping.near_depth;
  const double range = mapping.scale[2] * viewport,
               from = mapping.offset[2] * viewport + mapping.near_depth;
  const auto distance = [&](double depth) { return range * rest / (depth - from - range * slope); };
  const double near_plane = distance(1), far_plane = distance(0);
  if (std::isfinite(near_plane) && near_plane > 1e-4) {
    lens.near_plane = float(near_plane);
    lens.far_plane = float(std::isfinite(far_plane) && far_plane > near_plane * 2
                               ? std::min(far_plane, near_plane * 1e5)
                               : near_plane * 1e5);
  }
  const double angle = 2 * std::atan(std::sqrt(whole / high) / std::abs(mapping.scale[1]));
  if (std::isfinite(angle) && angle > 0.02 && angle < 3)
    lens.angle = float(angle);
  return lens;
}

// Shifts of the picture by less than a pixel, from frame to frame. Each run of `count`
// covers a pixel evenly.
inline std::array<float, 2> JitterOf(uint64_t frame, uint32_t count = 8) {
  const auto halton = [](uint32_t index, uint32_t base) {
    float value = 0, part = 1;
    for (; index; index /= base) {
      part /= float(base);
      value += part * float(index % base);
    }
    return value;
  };
  const uint32_t index = uint32_t(frame % count) + 1;
  return {halton(index, 2) - 0.5f, halton(index, 3) - 0.5f};
}

// Finds each draw of the world in the frame before.
class SceneHistory {
public:
  static constexpr size_t kMatrices = 32;            // Floats of c0 to c7.
  static constexpr size_t kBones = 110 * 4;          // The first float of the bones.

  struct Entry {
    uint64_t mesh = 0;
    uint32_t constants = 0, count = 0;  // Floats, in the store of the frame.
    int32_t next_mesh = -1, next_place = -1;
  };
  struct Match {
    const float *before = nullptr;      // All constants of the draw, a frame ago.
    bool moved = false;
  };

  void Forget() {
    last_.Clear();
    now_.Clear();
  }
  bool Empty() const { return last_.entries.empty(); }
  void BeginFrame() {
    std::swap(last_, now_);
    now_.Clear();
  }
  // Keeps the draw for the next frame. `mesh` names its shader, vertices and indices.
  Match Add(uint64_t mesh, const float *constants, size_t count) {
    if (count < kMatrices)
      return {};
    now_.Add(mesh, constants, count);
    Match match;
    // Standing still, whatever the order of the draws is.
    for (int32_t i = last_.places[Slot(Place(mesh, constants))]; i >= 0;
         i = last_.entries[size_t(i)].next_place) {
      const Entry &entry = last_.entries[size_t(i)];
      const float *before = last_.floats.data() + entry.constants;
      if (entry.mesh != mesh || entry.count != count ||
          std::memcmp(before + 16, constants + 16, 16 * sizeof(float)))
        continue;
      match.before = before;
      match.moved = count > kBones &&
                    std::memcmp(before + kBones, constants + kBones,
                                (count - kBones) * sizeof(float));
      return match;
    }
    // Else the nearest one with the same mesh.
    double nearest = HUGE_VAL;
    int looked = 0;
    for (int32_t i = last_.meshes[Slot(mesh)]; i >= 0 && looked < 256;
         i = last_.entries[size_t(i)].next_mesh, ++looked) {
      const Entry &entry = last_.entries[size_t(i)];
      if (entry.mesh != mesh || entry.count != count)
        continue;
      const float *before = last_.floats.data() + entry.constants;
      double distance = 0;
      for (size_t k = 28; k < 31; ++k)
        distance += std::pow(double(before[k]) - constants[k], 2);
      if (distance < nearest) {
        nearest = distance;
        match = {before, true};
      }
    }
    return match;
  }

private:
  static constexpr size_t kSlots = 8192;
  static size_t Slot(uint64_t key) {
    return size_t((key * 0x9e3779b97f4a7c15ull) >> 51) & (kSlots - 1);
  }
  static uint64_t Place(uint64_t mesh, const float *constants) {
    uint64_t key = mesh;
    for (size_t k = 16; k < 32; k += 2) {
      uint64_t two;
      std::memcpy(&two, constants + k, sizeof(two));
      key = (key ^ two) * 0xff51afd7ed558ccdull;
      key ^= key >> 32;
    }
    return key;
  }
  struct Frame {
    std::vector<Entry> entries;
    std::vector<float> floats;
    std::vector<int32_t> meshes = std::vector<int32_t>(kSlots, -1);
    std::vector<int32_t> places = std::vector<int32_t>(kSlots, -1);
    void Clear() {
      if (entries.empty())
        return;
      entries.clear();
      floats.clear();
      std::ranges::fill(meshes, -1);
      std::ranges::fill(places, -1);
    }
    void Add(uint64_t mesh, const float *constants, size_t count) {
      const auto index = int32_t(entries.size());
      int32_t &by_mesh = meshes[Slot(mesh)];
      int32_t &by_place = places[Slot(Place(mesh, constants))];
      entries.push_back({mesh, uint32_t(floats.size()), uint32_t(count), by_mesh, by_place});
      floats.insert(floats.end(), constants, constants + count);
      by_mesh = by_place = index;
    }
  };
  Frame last_, now_;
};

// From a pixel and depth of this frame, which is shifted by `shift` pixels, to where the
// same point of the still world was in the frame before, without a shift. `now` and
// `before` are the first 32 constants of one draw in both frames.
inline std::optional<Matrix> CameraMotion(const float *now, const float *before,
                                          const ScreenMapping &mapping, double shift_x,
                                          double shift_y) {
  const auto to_model = Invert(LoadMatrix(now));
  const auto from_screen = Invert(ToScreen(mapping, 0, 0));
  if (!to_model || !from_screen)
    return std::nullopt;
  Matrix motion = Multiply(*from_screen, *to_model);
  if (std::memcmp(now + 16, before + 16, 16 * sizeof(float))) {
    // The model moved too. Through the world, that does not matter.
    const auto to_old_model = Invert(LoadMatrix(before + 16));
    if (!to_old_model)
      return std::nullopt;
    motion = Multiply(Multiply(motion, LoadMatrix(now + 16)), *to_old_model);
  }
  motion = Multiply(motion, LoadMatrix(before));
  motion = Multiply(motion, ToScreen(mapping, shift_x, shift_y));
  // Any factor gives the same place. This one keeps the numbers in the range of a float.
  double largest = 0;
  for (double value : motion) {
    if (!std::isfinite(value))
      return std::nullopt;
    largest = std::max(largest, std::abs(value));
  }
  if (largest <= 0)
    return std::nullopt;
  for (double &value : motion)
    value *= 1024 / largest;
  return motion;
}

}  // namespace ironman::d3d12
