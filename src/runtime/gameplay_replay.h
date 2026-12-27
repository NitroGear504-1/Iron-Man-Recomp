#pragma once

#include <rex/hid/input_system.h>
#include <rex/xam/input.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

namespace ironman::replay {

// Set while an in-game menu owns the mouse, so moving over it does not turn the
// camera behind it.
inline std::atomic<bool> menu_owns_pointer{false};

bool Active();
bool Playback();
std::jthread Start();
void Finish();
void Timeout();
void ObserveActor(const std::array<float, 3>& position, uint32_t mode, float yaw,
                  uint64_t identity_revision);
uint32_t Poll(uint32_t user, uint32_t result, rex::xam::X_INPUT_STATE* state);
rex::PointerDelta Motion(rex::hid::IInputSystem* input, uint32_t site);
rex::hid::RightStickSnapshot Stick(rex::hid::IInputSystem* input);

}  // namespace ironman::replay
