// SPDX-License-Identifier: GPL-3.0-only
// The title ships its scripts as text and compiles them while a package loads.
// The port changes some of them in memory just before that. The game files are
// never changed.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ironman {

struct Label {
  std::string_view id;
  std::string_view text;
};

// The title's string id hash, sub_82271F80.
inline uint32_t HashStringId(std::string_view id) {
  const auto low = [&](size_t i) { return uint32_t(uint16_t(int16_t(int8_t(id[i])))); };
  const auto pair = [&](size_t i) { return (uint32_t(uint8_t(id[i + 1])) << 8) | low(i); };
  uint32_t hash = uint32_t(id.size());
  size_t i = 0;
  for (; i + 4 <= id.size(); i += 4) {
    hash += pair(i);
    hash ^= (pair(i + 2) ^ (hash << 5)) << 11;
    hash += hash >> 11;
  }
  switch (id.size() - i) {
    case 3:
      hash += pair(i);
      hash ^= ((uint32_t(uint8_t(id[i + 2])) << 2) ^ hash) << 16;
      hash += hash >> 11;
      break;
    case 2:
      hash += pair(i);
      hash ^= hash << 11;
      hash += hash >> 17;
      break;
    case 1:
      hash += uint32_t(int32_t(int8_t(id[i])));
      hash ^= hash << 10;
      hash += hash >> 1;
      break;
    default:
      break;
  }
  hash ^= hash << 3;
  hash += hash >> 5;
  hash ^= hash << 2;
  hash += hash >> 15;
  hash ^= hash << 10;
  return hash;
}

struct Edit {
  std::string_view find;  // Must occur exactly once, or at least once with all.
  std::string_view replace;
  bool all = false;
};

struct Script {
  std::string_view start;  // The first text of the script.
  std::span<const Edit> edits;
};

// Lists of edits, scripts or labels, one after the other.
template <typename T, size_t A, size_t B>
constexpr std::array<T, A + B> Join(const std::array<T, A>& a, const std::array<T, B>& b) {
  std::array<T, A + B> out{};
  std::copy(a.begin(), a.end(), out.begin());
  std::copy(b.begin(), b.end(), out.begin() + A);
  return out;
}

// Applies every edit, or returns nothing when the text is not the expected one.
inline std::optional<std::string> EditScript(const Script& script, std::string_view source) {
  std::string text;
  text.reserve(source.size() + 8192);
  for (const char c : source) {
    if (c != '\r') text += c;
  }
  for (const Edit& edit : script.edits) {
    size_t at = text.find(edit.find);
    if (at == std::string::npos) return {};
    if (!edit.all && text.find(edit.find, at + 1) != std::string::npos) return {};
    do {
      text.replace(at, edit.find.size(), edit.replace);
      at = text.find(edit.find, at + edit.replace.size());
    } while (edit.all && at != std::string::npos);
  }
  return text;
}

}  // namespace ironman
