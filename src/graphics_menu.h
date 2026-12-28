// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "video_settings.h"

namespace ironman {

// Adds Resolution, Draw Distance, Anisotropic Filtering and Shadow Resolution to
// the title's own Settings > Video page. Call before the title launches. The settings must outlive it.
void AddVideoMenu(GameSettings& settings);

// How many times the title's own size shadow maps are wide and high: 1, 2 or
// 4. A change in the menu is used at the next start.
int ShadowMapScale();

// 0 is the title's own, 1 high and 2 ultra. A change in the menu is used at once.
int DrawDistance();

}  // namespace ironman
