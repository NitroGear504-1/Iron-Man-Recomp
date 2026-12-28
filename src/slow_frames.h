// SPDX-FileCopyrightText: Copyright (C) 2026 NitroGear504
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stop_token>

namespace ironman {

// Waits for a single frame that takes much longer than the others, notes what every thread
// does while it lasts, and writes it to slow-frames.txt in the folder of the logs. While the
// game runs well it only counts frames. Only with IRONMAN_SLOW_FRAMES=1. With 2, which
// Profile.bat sets, it notes what the game does while it stays below its frame rate instead,
// in slow-stretches.txt.
void WatchSlowFrames(std::stop_token stop);

}  // namespace ironman
