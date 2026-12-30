// SPDX-License-Identifier: GPL-3.0-only
// Suits of the player: every folder in "Suits" with a suit package in it is one
// more suit in the menu. See Suits/README.txt. This part needs only the standard
// library, added_files.cpp shows the files to the title.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ironman {

// A suit of the title. A mod is a changed package of one, and has its names.
struct SuitKind {
  std::string_view key;      // In the scripts and the save game.
  std::string_view package;  // IronMan<this>.pkg, and the names in it.
  std::string_view label;    // In suit.ini.
  std::array<int, 5> stats;  // From 1 to 5 in the menu of the title, as in kSuitParts.
};
inline constexpr SuitKind kSuitKinds[] = {
    {"Base", "", "Mark III", {3, 3, 3, 3, 3}},
    {"flightsuit", "_Flight", "Mark II", {2, 2, 4, 2, 5}},
    {"classicsuit", "_Classic", "Classic", {4, 5, 2, 2, 2}},
    {"tinsuit", "_TinCan", "Classic Mark I", {4, 4, 2, 4, 1}},
    {"extremissuit", "_Extremis", "Extremis", {3, 3, 2, 3, 4}},
    {"hulksuit", "_HulkBuster", "Hulkbuster", {5, 4, 2, 3, 1}},
    {"silversuit", "_SilverCenturion", "Silver Centurion", {2, 4, 3, 4, 2}},
    {"ultimatesuit", "_Ultimate", "Ultimate", {3, 3, 2, 3, 4}},
    {"escapesuit", "_Escape", "Mark I", {2, 2, 4, 2, 5}},
};

// What a suit is made of. The title has all of these for each of its suits, and
// they can be mixed. These are its names for them, in the order of the stats in
// the menu.
inline constexpr std::array<std::string_view, 5> kSuitParts = {
    "Armor", "MainWeapon", "PowerPlant", "SpecialWeapon", "Thrusters"};

struct SuitMod {
  std::string folder;       // Its name, which the settings keep.
  std::string name;         // In the menu.
  std::string description;
  std::string base;         // The key of the suit whose package it is.
  std::string picture;      // The key of the suit whose picture the menu shows.
  std::array<std::string, kSuitParts.size()> parts;  // The keys of the suits they are from.
  std::array<int, kSuitParts.size()> stats{};  // From 1 to 5, or 0 for those of the part.
  std::string ability;      // Stealth, Chaff, Shield or None, empty for that of the armor.
  std::filesystem::path package;
  std::filesystem::path film;  // For the menu, in the folder of the suit. Can be empty.
  std::string game_film;       // Or the name of one of the title.
};

// The key of the suit whose package this is. Throws std::runtime_error with the
// reason when it is none that the title can use.
std::string_view FindSuitKind(const std::filesystem::path& package);

// The suits in a folder, by name. Says what is wrong with the others. `game` has
// the films of the title.
std::vector<SuitMod> FindSuitMods(const std::filesystem::path& suits,
                                  const std::filesystem::path& game,
                                  const std::function<void(const std::string&)>& warn);

// How much stronger a part is with its number than it is by itself: a fifth for
// each step. The thrusters are always 1, their number chooses the part.
double SuitScale(const SuitMod& mod, size_t part);

// Whether the title can open a file with this name.
bool IsPlainName(std::string_view name);

}  // namespace ironman
