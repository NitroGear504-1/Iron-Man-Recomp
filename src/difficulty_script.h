// SPDX-License-Identifier: GPL-3.0-only
// The bar of a quick time event falls all the time, and each press raises it by 0.1. On
// Normal it takes 4 to 6 presses a second to fill it for most enemies. Hard added one to
// one and a half to that, which is now about 0.4.
#pragma once

#include <array>

#include "script_edit.h"

namespace ironman::difficulty {

inline constexpr std::array kConstants = {
    Edit{"_G.difficultyHard_MiniGameRateFall = -0.13\n", "_G.difficultyHard_MiniGameRateFall = -0.04\n"},
};

inline constexpr std::array<Script, 1> kScripts = {{
    {"_G.LuaFloatTolerance = .001", kConstants},
}};

}  // namespace ironman::difficulty
