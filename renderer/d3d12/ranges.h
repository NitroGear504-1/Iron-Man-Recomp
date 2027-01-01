// SPDX-License-Identifier: GPL-3.0-only
// Parts of a buffer that are given out and come back.
#pragma once

#include <cstdint>
#include <iterator>
#include <map>

namespace ironman::d3d12 {

class Ranges {
  std::map<uint32_t, uint32_t> free_;  // Where each free part starts, and how long it is.

public:
  explicit Ranges(uint32_t size) { free_.emplace(0, size); }
  // The first one that is large enough, or UINT32_MAX.
  uint32_t Take(uint32_t count) {
    if (!count)
      return UINT32_MAX;
    for (auto it = free_.begin(); it != free_.end(); ++it) {
      const auto [first, size] = *it;
      if (size < count)
        continue;
      free_.erase(it);
      if (size > count)
        free_.emplace(first + count, size - count);
      return first;
    }
    return UINT32_MAX;
  }
  void Give(uint32_t first, uint32_t count) {
    if (first == UINT32_MAX || !count)
      return;
    auto next = free_.lower_bound(first);
    if (next != free_.end() && first + count == next->first) {
      count += next->second;
      next = free_.erase(next);
    }
    if (next != free_.begin())
      if (const auto before = std::prev(next); before->first + before->second == first) {
        before->second += count;
        return;
      }
    free_.emplace(first, count);
  }
};

}  // namespace ironman::d3d12
