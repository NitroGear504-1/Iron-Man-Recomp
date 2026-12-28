// SPDX-License-Identifier: GPL-3.0-only
// Trucks, tanks and launchers have a speed that they drive at, but the title does not hold
// them to it: what the physics adds when one runs into a slope stays, and there is more of
// that the shorter a frame is. They drive too fast at a high frame rate, get thrown into the
// air and tip over. This holds each to its own speed.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace ironman {

constexpr float kMostUp = 6.0f;    // Meters a second, more than any slope that they drive on.
constexpr float kMostTilt = 1.5f;  // Radians a second.

// Right, up and forward. Each returns whether it changed something.
inline bool LimitAlong(std::array<float, 3>& v, float most) {
  if (!std::isfinite(v[0] + v[1] + v[2]) || !std::isfinite(most)) return false;
  const float along = std::sqrt(v[0] * v[0] + v[2] * v[2]);
  if (along <= most * 1.001f || along <= 0) return false;
  v[0] *= most / along;
  v[2] *= most / along;
  return true;
}

inline bool LimitUp(std::array<float, 3>& v, float speed) {
  const float most = std::max(kMostUp, speed * 0.5f);
  if (!std::isfinite(v[1]) || !std::isfinite(speed) || v[1] <= most) return false;
  v[1] = most;
  return true;
}

// How fast it leans to a side or to the front. Turning, around the second axis, stays.
inline bool LimitTilt(std::array<float, 3>& turn) { return LimitAlong(turn, kMostTilt); }

}  // namespace ironman
