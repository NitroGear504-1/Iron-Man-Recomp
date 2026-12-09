// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once

#include <atomic>
#include <cstdint>

namespace ironman {

struct MouseProbeState {
  std::atomic<uint64_t> guest_polls{0};
  std::atomic<uint64_t> guest_motion_polls{0};
  std::atomic<int64_t> last_guest_rx{0};
  std::atomic<int64_t> last_guest_ry{0};
};

inline MouseProbeState g_mouse_probe;

}
