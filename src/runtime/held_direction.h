// SPDX-License-Identifier: GPL-3.0-only
// The title's menus only hear of a button when it goes down or up. For the slider of Field of
// View, left or right that stays down is let go and pressed again many times a second.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

#include <rex/xam/input.h>

namespace ironman::held_direction {

inline std::atomic<int64_t> allowed_until{0};  // In milliseconds of the steady clock.

inline std::atomic<int64_t> held_since{0};     // The same, or 0 while none is held.

inline int64_t Now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Each step of the slider allows the next ones, so this ends by itself when it is left.
inline void Allow() { allowed_until.store(Now() + 700, std::memory_order_relaxed); }

// How far a step of a long slider goes. By one, until left or right was held for a while.
inline int Stride() {
  const int64_t since = held_since.load(std::memory_order_relaxed);
  return since && Now() - since > 1500 ? 5 : 1;
}

// Changes what the title is told of a controller. `user` is 0 to 3.
inline void Apply(uint32_t user, rex::xam::X_INPUT_STATE& state, int64_t now) {
  constexpr uint16_t kLeft = 4, kRight = 8;
  constexpr int kStick = 12000, kWait = 350, kPhase = 18;
  struct Held {
    int direction = 0;
    int64_t since = 0, turned = 0;
    bool released = false;
    uint32_t turns = 0;
  };
  static Held all[4];
  Held& held = all[user & 3];
  const uint16_t buttons = state.gamepad.buttons;
  const int stick = state.gamepad.thumb_lx;
  const int direction = buttons & kLeft    ? -1
                        : buttons & kRight ? 1
                        : stick < -kStick  ? -1
                        : stick > kStick   ? 1
                                           : 0;
  const bool repeats = direction && direction == held.direction &&
                       now < allowed_until.load(std::memory_order_relaxed);
  if (direction != held.direction) {
    held.direction = direction;
    held.since = now;
    held_since.store(direction ? now : 0, std::memory_order_relaxed);
  }
  bool released = false;
  if (repeats && now - held.since >= kWait) {
    released = held.released;
    if (now - held.turned >= kPhase) {
      released = !released;
      held.turned = now;
    }
  }
  if (released != held.released) {
    held.released = released;
    ++held.turns;
  }
  if (released) {
    state.gamepad.buttons = uint16_t(buttons & ~(kLeft | kRight));
    state.gamepad.thumb_lx = int16_t(0);
  }
  // A new number says that something changed.
  state.packet_number = state.packet_number + held.turns;
}

}  // namespace ironman::held_direction
