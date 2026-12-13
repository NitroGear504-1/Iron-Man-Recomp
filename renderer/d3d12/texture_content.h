#pragma once

#include <rex/hash.h>

namespace ironman {
constexpr bool TextureVersionMatches(bool verify_live_content, uint64_t cached,
                                     uint64_t current) {
  return !verify_live_content && cached == current;
}

// A page-version miss may be a write to any part of the source (including
// the tail of a plane whose first rows are still black). A prefix is not a
// content identity. The caller only hashes after the write-watch fast path.
inline uint64_t TextureContentHash(std::span<const uint8_t> bytes) {
  return rex::HashXXH3(bytes);
}
} // namespace ironman
