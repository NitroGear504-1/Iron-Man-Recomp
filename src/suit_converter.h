// SPDX-License-Identifier: GPL-3.0-only
// Makes a suit package of the PlayStation 3 disc usable by the Xbox 360 title,
// and suits of two of the bosses.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ironman {

// Changes with every change of the output, so that older conversions are made
// again.
inline constexpr int kSuitConverterVersion = 1;
inline constexpr int kBossConverterVersion = 5;

// `ps3` is the content of IronMan_<name>.pkg of the PlayStation 3 disc and
// `model` that of an Xbox 360 suit package, IronMan_<model_name>.pkg, with the
// same parts. The result has the layout of `model` and the suit of `ps3`.
// Throws std::runtime_error when a file is not what it should be.
std::vector<uint8_t> ConvertSuit(std::span<const uint8_t> ps3, std::string_view name,
                                 std::span<const uint8_t> model, std::string_view model_name);

// A boss of the title as a suit. `level` is the content of the level package
// that has the boss, DVD_IronMonger.pkg or DVD_StarkIndustriesBattle.pkg, and
// `suit` that of a suit package, IronMan_<suit_name>.pkg, all of the Xbox 360
// disc. The result has the names and everything else of that suit, so that the
// title can load it in its place, but the skeleton and all animations are fitted
// to the boss. Iron Monger goes well with the Hulkbuster and Titanium Man with
// any of the others.
enum class Boss { kIronMonger, kTitaniumMan };
std::vector<uint8_t> ConvertBoss(std::span<const uint8_t> level, Boss boss,
                                 std::span<const uint8_t> suit, std::string_view suit_name);

}  // namespace ironman
