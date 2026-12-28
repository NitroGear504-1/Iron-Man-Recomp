// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <atomic>

namespace ironman {

// Frames per second that the player chose in Settings > Video. The title waits for
// a vertical blank of its screen before each frame, and the graphics driver delivers
// that many. See SetFrameRate in graphics_menu.cpp.
inline std::atomic<int> frame_rate{60};

inline double FrameSeconds() {
  return 1.0 / frame_rate.load(std::memory_order_relaxed);
}

}  // namespace ironman
