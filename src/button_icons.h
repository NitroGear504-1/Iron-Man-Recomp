// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string_view>

namespace ironman {

// Shows the PlayStation 3 button icons in place of the Xbox 360 ones, or the other
// way round, at once and everywhere. The Xbox 360 disc has both. See button_icons.cpp.
void ShowPlayStationIcons(bool show);

// Puts L1 and L2 on the left and R1 and R2 on the right in the picture of the PlayStation 3
// controller that a page has, "Settings_calloutController" of the front end or
// "IGCSettingsControllerMenu" of the pause menu. Returns whether they are there.
bool TurnControllerPicture(std::string_view page);

}  // namespace ironman
