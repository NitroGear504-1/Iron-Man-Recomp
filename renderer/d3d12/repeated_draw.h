// SPDX-License-Identifier: GPL-3.0-only
// The title draws a model that is in view many times as so many draws, one after the
// other, with nothing changed but the shader constants that place it. In a wide view that
// is 9 of 10 draws. Some also have a texture of their own, for the light on them. This tells
// such draws from the others, so that what was found out for the last one can be used again.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>

namespace ironman::d3d12 {

// What a draw was asked for, apart from the registers.
struct DrawRequest {
  const void *vertex_shader = nullptr, *pixel_shader = nullptr;
  uint32_t primitive = 0, count = 0, major = 0;
  uint32_t indexed = 0, index_base = 0, index_format = 0, index_endian = 0;
  uint64_t index_length = 0;
  bool operator==(const DrawRequest &) const = default;
};

class RepeatedDraw {
 public:
  // The state of the pipeline, where vertices and textures are (32 slots), and the
  // switches of the shaders. All that a draw reads but the constants from 0x4000 to 0x47FF.
  static constexpr uint32_t kState = 0x2000, kStateCount = 0x400;
  static constexpr uint32_t kFetch = 0x4800, kFetchCount = 0xC0, kSlot = 6;
  static constexpr uint32_t kSwitch = 0x4900, kSwitchCount = 0x28;
  // The last event, which is no state, although it is kept with it.
  static constexpr uint32_t kEvent = 0x21F9;

  // To be told before a register takes another value. Most draws are then compared
  // without a look at the registers.
  void Changes(uint32_t index) {
    if (index - kState < kStateCount) {
      state_dirty_ |= index != kEvent;
    } else if (index - kFetch < kFetchCount) {
      fetch_dirty_ |= 1u << ((index - kFetch) / kSlot);
    } else if (index - kSwitch < kSwitchCount) {
      switch_dirty_ = true;
    }
  }
  // The slots with other textures are given in textures, and are no difference.
  bool Same(const DrawRequest &request, const uint32_t *registers, uint32_t &textures) {
    textures = 0;
    if (!known_ || request != request_) return false;
    if (state_dirty_) {
      state_[kEvent - kState] = registers[kEvent];
      if (Differs(state_.data(), registers + kState, kStateCount)) return false;
      state_dirty_ = false;
    }
    if (switch_dirty_) {
      if (Differs(switch_.data(), registers + kSwitch, kSwitchCount)) return false;
      switch_dirty_ = false;
    }
    // Slots that the shaders do not read stay marked, and are of no interest here.
    for (uint32_t slot = 0; slot < 32; ++slot) {
      const uint32_t bit = 1u << slot, first = slot * kSlot;
      if (!(fetch_dirty_ & (vertex_slots_ | texture_slots_) & bit)) continue;
      if (Differs(fetch_.data() + first, registers + kFetch + first, kSlot)) {
        if (vertex_slots_ & bit) return false;
        textures |= bit;
      } else {
        fetch_dirty_ &= ~bit;
      }
    }
    return true;
  }
  // After Same(), when the draw was done with its other textures.
  void TakeTextures(uint32_t slots, const uint32_t *registers) {
    for (uint32_t slot = 0; slot < 32; ++slot)
      if (slots >> slot & 1)
        std::memcpy(fetch_.data() + slot * kSlot, registers + kFetch + slot * kSlot,
                    kSlot * sizeof(uint32_t));
    fetch_dirty_ &= ~slots;
  }
  void Remember(const DrawRequest &request, const uint32_t *registers,
                uint32_t vertex_slots, uint32_t texture_slots) {
    request_ = request;
    vertex_slots_ = vertex_slots;
    texture_slots_ = texture_slots;
    if (state_dirty_)
      std::memcpy(state_.data(), registers + kState, sizeof(state_));
    if (switch_dirty_)
      std::memcpy(switch_.data(), registers + kSwitch, sizeof(switch_));
    if (fetch_dirty_)
      std::memcpy(fetch_.data(), registers + kFetch, sizeof(fetch_));
    state_dirty_ = switch_dirty_ = false;
    fetch_dirty_ = 0;
    known_ = true;
  }
  void Forget() { known_ = false; }

 private:
  static bool Differs(const uint32_t *kept, const uint32_t *now, uint32_t count) {
    return std::memcmp(kept, now, count * sizeof(*kept)) != 0;
  }
  DrawRequest request_;
  std::array<uint32_t, kStateCount> state_{};
  std::array<uint32_t, kFetchCount> fetch_{};
  std::array<uint32_t, kSwitchCount> switch_{};
  uint32_t fetch_dirty_ = UINT32_MAX, vertex_slots_ = 0, texture_slots_ = 0;
  bool state_dirty_ = true, switch_dirty_ = true, known_ = false;
};

}  // namespace ironman::d3d12
