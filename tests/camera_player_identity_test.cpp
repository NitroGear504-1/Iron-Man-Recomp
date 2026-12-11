// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#include "../src/camera_player_identity.h"

#include <cstdio>
#include <cstring>

int main() {
  using ironman::camera_control::ReadCameraPlayerIdentity;
  SYSTEM_INFO info{};
  GetSystemInfo(&info);
  const uint32_t page = info.dwPageSize;
  auto* base = static_cast<uint8_t*>(VirtualAlloc(
      nullptr, page * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  if (!base) return 1;

  constexpr uint32_t actor = 32;
  const uint32_t manager = page + 32;
  const auto write = [base](uint32_t address, uint32_t value) {
    value = _byteswap_ulong(value);
    std::memcpy(base + address, &value, sizeof(value));
  };
  write(actor + 4, manager);
  write(manager + 12, 1);
  write(manager + 16, 0x5678);
  write(manager + 28, 0x1234);
  write(manager + 104, actor);

  auto identity = ReadCameraPlayerIdentity(base, actor);
  const bool live = identity && identity->manager == manager &&
                    identity->holder == 0x5678 && identity->entity == 0x1234;
  write(manager + 104, actor + 4);
  const bool wrong_owner = !ReadCameraPlayerIdentity(base, actor);
  write(manager + 104, actor);
  const bool decommitted = VirtualFree(base + page, page, MEM_DECOMMIT) &&
                           !ReadCameraPlayerIdentity(base, actor) &&
                           !ReadCameraPlayerIdentity(base, page);
  // The manager starts in the live page, but its owner field straddles the
  // boundary. A partial read must not expose a usable identity.
  write(actor + 4, page - 48);
  const bool truncated = !ReadCameraPlayerIdentity(base, actor);
  VirtualFree(base, 0, MEM_RELEASE);

  std::printf("live=%d wrong_owner=%d decommitted=%d truncated=%d\n",
              live, wrong_owner, decommitted, truncated);
  return live && wrong_owner && decommitted && truncated ? 0 : 1;
}
