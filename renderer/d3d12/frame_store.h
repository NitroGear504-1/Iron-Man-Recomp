// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace ironman::d3d12 {

// Shader constants of a draw, in the ConstantStore of its frame. Draws one after
// the other share a block when its bytes are the same, so the same address
// means the same bytes.
struct ConstantBlock {
  const uint8_t *bytes = nullptr;
  size_t count = 0;
  const uint8_t *data() const { return bytes; }
  size_t size() const { return count; }
};

class ConstantStore {
  static constexpr size_t kChunk = size_t(1) << 20;
  std::vector<std::unique_ptr<uint8_t[]>> chunks_;
  size_t chunk_ = 0, at_ = 0;
  std::array<ConstantBlock, 6> last_{};

public:
  // Forgets the blocks and keeps the memory.
  void Reset() {
    chunk_ = at_ = 0;
    last_.fill({});
  }
  // A block has at least 16 bytes. Those not given are zero.
  ConstantBlock Add(size_t slot, const void *from, size_t bytes) {
    const size_t size = std::max(size_t(16), bytes);
    auto &last = last_[slot];
    if (last.count == size && bytes == size &&
        !std::memcmp(last.bytes, from, bytes))
      return last;
    const size_t room = (size + 63) & ~size_t(63);
    if (room > kChunk) return last = Large(from, bytes, size);
    if (!chunks_.empty() && at_ + room > kChunk) {
      ++chunk_;
      at_ = 0;
    }
    if (chunk_ == chunks_.size())
      chunks_.push_back(std::make_unique_for_overwrite<uint8_t[]>(kChunk));
    uint8_t *to = chunks_[chunk_].get() + at_;
    at_ += room;
    if (bytes) std::memcpy(to, from, bytes);
    std::memset(to + bytes, 0, size - bytes);
    return last = {to, size};
  }

private:
  ConstantBlock Large(const void *from, size_t bytes, size_t size) {
    // Takes a place of its own in the list, and the next block a new chunk.
    auto own = std::make_unique_for_overwrite<uint8_t[]>(std::max(size, kChunk));
    uint8_t *to = own.get();
    std::memcpy(to, from, bytes);
    if (chunks_.empty()) {
      chunks_.push_back(std::move(own));
    } else {
      ++chunk_;
      chunks_.insert(chunks_.begin() + ptrdiff_t(std::min(chunk_, chunks_.size())),
                     std::move(own));
    }
    at_ = kChunk;
    return {to, size};
  }
};

// The draws of a frame. Records stay in place from frame to frame with the
// memory of their lists. Item::Release() lets go of what a draw holds.
template <class Item> class DrawList {
  std::vector<Item> items_;
  size_t count_ = 0;

public:
  size_t size() const { return count_; }
  bool empty() const { return !count_; }
  Item &operator[](size_t i) { return items_[i]; }
  const Item &operator[](size_t i) const { return items_[i]; }
  auto begin() { return items_.begin(); }
  auto end() { return items_.begin() + ptrdiff_t(count_); }
  Item &Append() {
    if (count_ == items_.size()) items_.emplace_back();
    return items_[count_++];
  }
  void Drop() { items_[--count_].Release(); }
  void clear() {
    while (count_) Drop();
  }
  void swap(DrawList &other) {
    items_.swap(other.items_);
    std::swap(count_, other.count_);
  }
};

}  // namespace ironman::d3d12
