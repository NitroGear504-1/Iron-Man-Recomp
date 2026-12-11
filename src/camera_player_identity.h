// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>

#include <windows.h>

namespace ironman::camera_control {

struct CameraPlayerIdentity {
  uint32_t manager;
  uint32_t holder;
  uint32_t entity;
};

// The last observed player can outlive its guest objects during a level
// transition. Read the link and the manager fields as bounded copies: a page
// can go away between a VirtualQuery and a raw load.
inline std::optional<CameraPlayerIdentity> ReadCameraPlayerIdentity(
    const uint8_t* base, uint32_t actor) {
  const auto read = [base](uint32_t address, auto& words) {
    SIZE_T bytes_read = 0;
    return ReadProcessMemory(GetCurrentProcess(), base + address, &words,
                             sizeof(words), &bytes_read) &&
           bytes_read == sizeof(words);
  };
  if (!actor || actor > UINT32_MAX - 7) return std::nullopt;
  uint32_t manager_be;
  if (!read(actor + 4, manager_be)) return std::nullopt;
  const uint32_t manager = _byteswap_ulong(manager_be);
  constexpr uint32_t kFirstField = 12;
  constexpr uint32_t kOwnerField = 104;
  if (!manager || manager > UINT32_MAX - (kOwnerField + 3)) return std::nullopt;

  std::array<uint32_t, (kOwnerField - kFirstField) / 4 + 1> fields;
  if (!read(manager + kFirstField, fields) ||
      _byteswap_ulong(fields[0]) != 1 ||
      _byteswap_ulong(fields.back()) != actor) return std::nullopt;

  return CameraPlayerIdentity{
      manager, _byteswap_ulong(fields[(16 - kFirstField) / 4]),
      _byteswap_ulong(fields[(28 - kFirstField) / 4])};
}

}  // namespace ironman::camera_control
