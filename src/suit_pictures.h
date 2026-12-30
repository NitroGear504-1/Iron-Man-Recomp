// SPDX-License-Identifier: GPL-3.0-only
// The player's own pictures of the suits, next to the parts of a suit in the menu.
// The title has each as a texture. The widest, that of the Hulkbuster, is the one
// that the player's pictures are drawn into, and it gets its own texels back when
// the title shows it.
#pragma once

#include <cstdint>
#include <string_view>

namespace ironman {

// Draws the player's picture of a suit, by its name in the scripts, into the
// texture "hulksuit". False without one, and the texture is as on the disc then.
bool DrawSuitPicture(std::string_view suit);

// For the hooks in button_icons.cpp: the title made or deleted a texture.
void SuitTextureCreated(uint8_t* base, uint32_t texture, std::string_view name);
void SuitTextureDeleted(uint32_t texture);

}  // namespace ironman
