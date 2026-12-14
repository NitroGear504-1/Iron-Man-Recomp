#pragma once

#include <rex/hid/input_system.h>
#include <rex/xam/input.h>
#include <array>
#include <cstdint>
#include <thread>

namespace ironman::replay {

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
