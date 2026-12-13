#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace ironman {

constexpr bool CanRetireGeometry(uint64_t frame, uint64_t last_use,
                                 uint64_t keep_frames, long owners) {
  return owners == 1 && frame > last_use && frame - last_use > keep_frames;
}

// Ranges are returned only by the renderer after it drops the last cached
// owner and all frame owners have retired. The allocator has no fence policy.
class GeometryArena {
 public:
  static constexpr uint64_t kAlignment = 256;
  explicit GeometryArena(uint64_t capacity) : capacity_(capacity) {}

  std::optional<uint64_t> Allocate(uint64_t aligned_size) {
    if (!aligned_size || aligned_size % kAlignment)
      return std::nullopt;
    auto best = free_.end();
    for (auto it = free_.begin(); it != free_.end(); ++it)
      if (it->size >= aligned_size && (best == free_.end() || it->size < best->size))
        best = it;
    if (best != free_.end()) {
      const auto offset = best->start;
      best->start += aligned_size;
      best->size -= aligned_size;
      if (!best->size)
        free_.erase(best);
      allocated_ += aligned_size;
      reused_ += aligned_size;
      return offset;
    }
    if (aligned_size > capacity_ - cursor_)
      return std::nullopt;
    const auto offset = cursor_;
    cursor_ += aligned_size;
    allocated_ += aligned_size;
    return offset;
  }

  void Retire(uint64_t start, uint64_t size) {
    free_.push_back({start, size});
    retired_ += size;
  }

  void Reclaim() {
    std::sort(free_.begin(), free_.end(), [](auto a, auto b) { return a.start < b.start; });
    size_t count = 0;
    for (const auto range : free_) {
      if (count && free_[count - 1].start + free_[count - 1].size == range.start)
        free_[count - 1].size += range.size;
      else
        free_[count++] = range;
    }
    free_.resize(count);
    // A returned high-end span and the never-allocated tail are one
    // contiguous range, not two independent allocation limits.
    if (!free_.empty() && free_.back().start + free_.back().size == cursor_) {
      cursor_ = free_.back().start;
      free_.pop_back();
    }
  }

  uint64_t Cursor() const { return cursor_; }
  uint64_t AllocatedTotal() const { return allocated_; }
  uint64_t ReusedTotal() const { return reused_; }
  uint64_t RetiredTotal() const { return retired_; }
  uint64_t LiveBytes() const { return allocated_ - retired_; }
  uint64_t TotalFree() const {
    uint64_t total = capacity_ - cursor_;
    for (const auto range : free_)
      total += range.size;
    return total;
  }
  uint64_t LargestFree() const {
    uint64_t largest = capacity_ - cursor_;
    for (const auto range : free_)
      largest = std::max(largest, range.size);
    return largest;
  }

 private:
  struct Range { uint64_t start, size; };
  uint64_t capacity_, cursor_ = 0;
  uint64_t allocated_ = 0, retired_ = 0, reused_ = 0;
  std::vector<Range> free_;
};

}  // namespace ironman
