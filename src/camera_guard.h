// SPDX-License-Identifier: GPL-3.0-only
// Keeps one bad number from blacking out the picture for good. The title's
// camera moves from where it was in the frame before, so once its position is
// not a number, it stays that way until the level loads again: the game runs
// on, the HUD shows, and nothing of the scene can be drawn.
// After each camera update this puts back the last good value of every number
// that went bad, and writes to the log which ones, to find the cause.
#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace ironman {

class CameraGuard {
 public:
  static constexpr uint32_t kTitleVtable = 0x820B5544, kGameplayVtable = 0x820B53DC;

  // Returns a line for the log when it had to step in.
  std::string Check(uint8_t* base, uint32_t entity) {
    if (!entity) return {};
    const uint32_t vtable = Load(base, entity);
    // The title camera is a part of its controller, 108 bytes into it.
    const bool title = vtable == kTitleVtable && entity >= 108;
    if (!title && vtable != kGameplayVtable) return {};
    const uint32_t start = title ? entity - 108 : entity;
    const uint32_t words = title ? kWords : 24;
    const uint32_t matrix = title ? entity + 20 : entity + 8;
    bool good = true;
    for (uint32_t i = 0; i < 16; ++i) good &= Sane(Load(base, matrix + i * 4));

    if (good) {
      for (uint32_t i = 0; i < words; ++i) last_[i] = Load(base, start + i * 4);
      start_ = start;
      return {};
    }
    if (start_ != start) return "camera is not a number, with no earlier one to use";
    std::string report = "camera is not a number, last good values used:";
    for (uint32_t i = 0; i < words; ++i) {
      const uint32_t now = Load(base, start + i * 4);
      if (now == last_[i] || !(Bad(now) || InMatrix(start + i * 4, matrix)) || Bad(last_[i]))
        continue;
      if (report.size() < 700)
        report += " +" + std::to_string(i * 4) + "=" + Text(last_[i]) + (Bad(now) ? "" : "*");
      Store(base, start + i * 4, last_[i]);
    }
    return report;
  }

  static uint32_t Load(const uint8_t* base, uint32_t address) {
    uint32_t bits;
    std::memcpy(&bits, base + address, 4);
    return std::byteswap(bits);
  }

 private:
  static constexpr uint32_t kWords = 960 / 4;

  // Infinity or not a number. Small negative integers look the same.
  static bool Bad(uint32_t bits) {
    return (bits & 0x7F800000u) == 0x7F800000u && bits < 0xFFFF0000u;
  }
  static bool Sane(uint32_t bits) {
    const float value = std::bit_cast<float>(bits);
    return std::isfinite(value) && std::abs(value) < 1e6f;
  }
  static bool InMatrix(uint32_t address, uint32_t matrix) {
    return address >= matrix && address < matrix + 64;
  }
  static std::string Text(uint32_t bits) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.4g", double(std::bit_cast<float>(bits)));
    return text;
  }
  static void Store(uint8_t* base, uint32_t address, uint32_t value) {
    value = std::byteswap(value);
    std::memcpy(base + address, &value, 4);
  }

  std::array<uint32_t, kWords> last_{};
  uint32_t start_ = 0;
};

}  // namespace ironman
