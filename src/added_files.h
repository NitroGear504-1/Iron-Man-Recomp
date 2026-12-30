// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "suit_mods.h"

namespace rex::filesystem {
class IFileSystem;
}

namespace ironman {

// Adds the Ultimate suit when the player put IronMan_Ultimate.pkg of their own
// PlayStation 3 disc in the folder IRONMAN_PS3_FILES. The port has nothing of
// it. The file is converted at the first start and again when it changes, into
// IRONMAN_ADDED_FILES, and the title sees that folder as d:\pc. The folder of
// the title, IRONMAN_GAME_FILES, is only read. Call after the title's own folder
// is mounted. The suits of Iron Monger and Titanium Man are made there too, out
// of the title's own level packages. The suits in IRONMAN_SUITS, or in the folder
// Suits next to the executable without it, and in the folder Suits of the title
// are read from where they are.
void AddFiles(rex::filesystem::IFileSystem& files);

bool HasUltimateSuit();

// Evolution_Suit_Ultimate.sfd, the film of the suit in the menu, is there too.
bool HasUltimateFilm();

// 0 is Iron Monger, 1 is Titanium Man.
bool HasBossSuit(int boss);

// The player's own film for a suit in the menu, by its name in the scripts:
// EvolutionSuit_Monger.sfd, EvolutionSuit_Titanium.sfd or EvolutionSuit_Escape.sfd
// in the folder of the title. Empty without one.
std::string SuitFilmOf(std::string_view suit);

// The player's own picture, such as EvolutionSuit_Monger.png, for any of the suits.
std::filesystem::path SuitPictureOf(std::string_view suit);

// A suit of the player, and its files as the title sees them on d:, the package
// without .pkg. The film can be empty.
struct AddedSuitMod : SuitMod {
  std::string title_package, title_film;
};

// Does not change after AddFiles.
const std::vector<AddedSuitMod>& SuitMods();

}  // namespace ironman
