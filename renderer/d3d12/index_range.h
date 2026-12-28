// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace ironman::d3d12 {

// The triangle list made from a guest index buffer, and its highest index.
struct ConvertedIndices {
  std::vector<uint32_t> list;
  uint32_t highest = 0;
};

inline uint32_t HighestIndex(std::span<const uint32_t> list) {
  uint32_t highest = 0;
  for (const uint32_t index : list) highest = std::max(highest, index);
  return highest;
}

// The last vertex a draw reads. The offset is added to each index, the sum is
// cut to the mask, and the result is held between low and high. Every step
// keeps the order of the indices unless a sum passes the mask, so the highest
// index alone decides. Only otherwise all of them are looked at, which took 10
// ms of the busiest frames when each draw did it.
inline uint32_t LastVertex(const ConvertedIndices &indices, uint32_t offset,
                           uint32_t mask, uint32_t low, uint32_t high) {
  if (indices.list.empty()) return 0;
  const auto vertex = [&](uint32_t index) {
    return std::clamp((index + offset) & mask, low, high);
  };
  if (uint64_t(indices.highest) + offset <= mask) return vertex(indices.highest);
  uint32_t last = 0;
  for (const uint32_t index : indices.list) last = std::max(last, vertex(index));
  return last;
}

}  // namespace ironman::d3d12
