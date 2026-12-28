// SPDX-License-Identifier: GPL-3.0-only
// The title moves with the length of a frame, but some of its code counts frames
// instead, for the 60 there are in a second on the console. Prepare-Runtime.ps1 puts
// these functions into copies of those routines, so that they do in a second what they
// do at 60 FPS. At 60 FPS every result is the title's own.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>

#include "tick_clock.h"

namespace ironman_even {

inline double GuestFloat(const uint8_t* base, uint32_t address) {
  uint32_t bits;
  std::memcpy(&bits, base + address, 4);
  return std::bit_cast<float>(std::byteswap(bits));
}

// How many frames of the console this one is.
inline double Frames(const uint8_t* base) {
  const double frames = GuestFloat(base, 0x8282BBF8) * 60.0;
  if (!std::isfinite(frames) || frames <= 0 || std::abs(frames - 1.0) < 0.001) return 1.0;
  return std::min(frames, 6.0);
}

// value += (target - value) * part, in each frame.
inline double Blend(const uint8_t* base, double part) {
  const double frames = Frames(base);
  return frames == 1.0 ? part : 1.0 - std::pow(1.0 - part, frames);
}

// value *= part, in each frame.
inline double Keep(const uint8_t* base, double part) {
  const double frames = Frames(base);
  return frames == 1.0 ? part : std::pow(part, frames);
}

// A random push in each frame, that the title makes as long as the frame. Many small
// ones cancel out more than a few large ones, so it takes the root to be as strong.
inline double Push(const uint8_t* base, double strength) {
  const double frames = Frames(base);
  return frames == 1.0 ? strength : strength / std::sqrt(frames);
}

// Something that is done once in so many frames.
inline int Every(const uint8_t* base, int count) {
  return std::max(1, int(std::lround(count / Frames(base))));
}

// The title can only act on a timer in a frame, so at 60 FPS each time is a whole number
// of 60ths. It is as long at the other rates.
constexpr double kEarly = 0.0001;  // The sum of the steps is not exact.
inline double InFrames(double seconds) {
  return std::max(1.0, std::ceil(seconds * 60.0 - 0.01)) / 60.0;
}

// The time until an enemy's next shot. `left` is what was left of the last one, less
// this frame. What it ran out too early counts for the next, unless it had run out
// before this frame and the enemy waited for something else.
inline double Reload(double delay, double left, double step) {
  const double late = left <= 0 && left + step > kEarly ? -left : 0.0;
  return std::max(0.0, InFrames(delay) - late - kEarly);
}

// Whether a script's timer is due. `elapsed` is its time since it was started or last
// went off, with this frame.
inline bool Due(uint32_t timer, double elapsed, double step, double interval) {
  if (!(interval > 0)) return elapsed >= interval;
  struct State {
    double lead = 0, late = 0;
    uint64_t fired = 0;
  };
  static std::unordered_map<uint32_t, State> states;
  static uint64_t frame = 0, sequence = 0;
  const uint64_t now = ironman_tick::sequence.load(std::memory_order_relaxed);
  if (now != sequence) {
    sequence = now;
    ++frame;
  }
  // Those of timers that are gone. The others lose less than a frame.
  if (states.size() > 4096) states.clear();
  State& state = states[timer];
  // One that goes on or that the script starts again at once, as for a gun that keeps
  // firing, makes up for what it was late by.
  if (elapsed == step)
    state.lead = state.fired && state.fired + 1 == frame ? state.late : 0.0;
  const double over = elapsed + state.lead - InFrames(interval);
  if (over < -kEarly) return false;
  state.late = std::clamp(over, 0.0, step);
  state.fired = frame;
  return true;
}

}  // namespace ironman_even
