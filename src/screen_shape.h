// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>

namespace ironman {

// How much narrower and lower than the title's 1280x720 a page of the menus or the HUD is
// drawn, so that it keeps its shape on a picture of another one.
struct FlatScale {
  float x = 1, y = 1;
  bool IsWhole() const { return x == 1 && y == 1; }
};
FlatScale GetFlatScale();
// Both, for the title's scripts.
std::string FlatScaleText();

}  // namespace ironman
