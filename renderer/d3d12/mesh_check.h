// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <cstdint>

namespace ironman::d3d12 {

// When a mesh was last compared with guest memory. A write to its pages is
// noticed without that, but the page watch can miss one, so the bytes are
// compared too. Doing so for every mesh in every frame read over 100 MB for each
// picture of a large level, so meshes that never change take turns.
struct MeshCheck {
  static constexpr uint32_t kSteady = 30;  // Frames: one compare in each frame.
  static constexpr uint32_t kFixed = 240;  // One compare in four frames.
  static constexpr uint64_t kTurns = 4;

  uint64_t frame = 0;
  uint32_t bytes = 0, unchanged = 0;

  // True while the last compare still counts for a draw that reads so many bytes.
  bool Holds(uint64_t now, uint32_t address, uint32_t used) const {
    if (unchanged < kSteady || bytes < used) return false;
    if (frame == now) return true;
    // The address spreads the turns, so that no frame has all of them.
    const uint64_t turn = (address * 0x9E3779B1u) >> 30;
    return unchanged >= kFixed && now - frame <= kTurns && (now + turn) % kTurns != 0;
  }
  // The bytes were the same.
  void Matched(uint64_t now, uint32_t used) {
    if (frame != now) {
      frame = now;
      bytes = 0;
      ++unchanged;
    }
    bytes = std::max(bytes, used);
  }
};

// How much of a vertex buffer to upload for a draw that reads the first `used` of
// its `size` bytes. `known` is what was uploaded for the same buffer before.
inline uint32_t UploadExtent(uint32_t used, uint32_t size, uint64_t known) {
  uint64_t extent = used;
  // Several draws can each read further than the last. Doubling keeps them from
  // uploading the start again and again.
  if (known) extent = std::max(extent, known < used ? known * 2 : known);
  extent = (extent + 4095) & ~uint64_t{4095};
  return extent * 2 >= size ? size : uint32_t(extent);
}

}  // namespace ironman::d3d12
