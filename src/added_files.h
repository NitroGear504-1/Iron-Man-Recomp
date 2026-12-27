// SPDX-License-Identifier: GPL-3.0-only
#pragma once

namespace rex::filesystem {
class IFileSystem;
}

namespace ironman {

// Adds the Ultimate suit when the player put IronMan_Ultimate.pkg of their own
// PlayStation 3 disc in the folder IRONMAN_PS3_FILES. The port has nothing of
// it. The file is converted at the first start and again when it changes, into
// IRONMAN_ADDED_FILES, and the title sees that folder as d:\pc. The folder of
// the title, IRONMAN_GAME_FILES, is only read. Call after the title's own folder
// is mounted.
void AddFiles(rex::filesystem::IFileSystem& files);

bool HasUltimateSuit();

// Evolution_Suit_Ultimate.sfd, the film of the suit in the menu, is there too.
bool HasUltimateFilm();

}  // namespace ironman
