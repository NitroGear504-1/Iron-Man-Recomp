// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once
#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ironman::renderer {
// Capture/replay schema, not the game's D3D ABI. Snapshot guest data before the
// title reuses it; no borrowed PPCContext or upload-buffer pointers cross APIs.
enum class EventKind : std::uint32_t { FrameBegin, ResourceCreate, ResourceUpload,
    StateBind, Draw, Resolve, Present, ResourceDestroy };
struct BufferSnapshot {
  std::uint32_t guest_address = 0;
  std::uint32_t stride_bytes = 0;
  std::uint32_t guest_format = 0;
  std::uint64_t generation = 0;
  std::vector<std::uint8_t> guest_endian_bytes;
};
struct CaptureEvent {
  EventKind kind = EventKind::FrameBegin;
  std::uint64_t frame = 0, sequence = 0;
  std::uint32_t guest_pc = 0, guest_lr = 0;
  std::array<std::uint32_t, 8> argument_gprs{}; // r3-r10, normalized to host integers.
  std::uint64_t vertex_shader_hash = 0, pixel_shader_hash = 0;
  std::vector<BufferSnapshot> resources;
  std::vector<std::uint32_t> state_words; // Versioned decoded-state snapshot, not a native PSO.
};
std::string_view BackendName();
inline constexpr std::uint32_t kTitleId = 0x534507F2;
inline constexpr std::uint32_t kCaptureSchema = 1;
}
