// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stop_token>
#include <string_view>

namespace ironman {

// The title reads each part of a city from its files when the hero gets there, on the
// thread that draws. A hard disk takes 10 to 20 ms for that, which is a stutter. Windows
// keeps what was read once in memory that is free, so this reads the files of the level
// that is played ahead, and lets them go again after it. It takes the disk only when nobody
// else wants it. The files are only read. Runs until `stop`.
void WarmFiles(std::stop_token stop);

// A level begins to load, or the menu, which is called MainMenu.
void WarmLevel(std::string_view name);

}  // namespace ironman
