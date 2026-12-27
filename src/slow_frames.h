// SPDX-FileCopyrightText: Copyright (C) 2026 NitroGear504
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stop_token>

namespace ironman {

// Waits for a run of slow frames, then notes what the busiest threads are doing
// for a second and writes it to slow-frames.txt in the folder of the logs. While
// the game runs well it only counts frames.
void WatchSlowFrames(std::stop_token stop);

}  // namespace ironman
