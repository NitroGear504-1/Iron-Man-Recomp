// SPDX-License-Identifier: GPL-3.0-only
// The button icons. The Xbox 360 disc has those of the PlayStation 3 too, in the
// same packages. Menus, the HUD, the loading screens and the icons inside text all
// draw the Xbox 360 textures, so these get the picture of the other one: its fetch
// constant, which says where the texels are, their format and their size.
// L2 and R2 stand for the triggers here, as on a controller at a PC. The title's
// own PlayStation 3 version had L1 and R1 there.
#include "button_icons.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string_view>

#include "generated/default/IronMan_funcs.h"
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>

#include "suit_pictures.h"

namespace ironman {
namespace {

struct Icon {
  std::string_view xbox, playstation;
  uint32_t text_width = 0;  // Room for the PlayStation 3 one in text, if it needs more.
};

// Text keeps 32 pixels for a trigger and draws the picture around their middle. LT
// and RT are as wide as that, but L2 and R2 are 49 and would cover what is next to
// them.
constexpr uint32_t kTriggerWidth = 48;

constexpr std::array kIcons = {
    Icon{"controllerButtonsXbox360_buttonA", "controllerButtonsPS3_buttonX"},
    Icon{"controllerButtonsXbox360_buttonB", "controllerButtonsPS3_buttonCircle"},
    Icon{"controllerButtonsXbox360_buttonX", "controllerButtonsPS3_buttonSquare"},
    Icon{"controllerButtonsXbox360_buttonY", "controllerButtonsPS3_buttonTriangle"},
    Icon{"controllerButtonsXbox360_buttonLT", "controllerButtonsPS3_buttonL2", kTriggerWidth},
    Icon{"controllerButtonsXbox360_buttonRT", "controllerButtonsPS3_buttonR2", kTriggerWidth},
    Icon{"controllerButtonsXbox360_buttonLB", "controllerButtonsPS3_buttonL1"},
    Icon{"controllerButtonsXbox360_buttonRB", "controllerButtonsPS3_buttonR1"},
    Icon{"controllerButtonsXbox360_buttonStart", "controllerButtonsPS3_buttonStart"},
    Icon{"controllerButtonsXbox360_buttonBack", "controllerButtonsPS3_buttonSelect"},
    Icon{"controllerButtonsXbox360_dpad", "controllerButtonsPS3_dpad"},
    Icon{"controllerButtonsXbox360_stickL", "controllerButtonsPS3_stickL"},
    Icon{"controllerButtonsXbox360_stickR", "controllerButtonsPS3_stickR"},
    // The loading screens have their own.
    Icon{"controllerButtonsXbox360_buttonA2", "controllerButtonsPS3_buttonX2"},
    Icon{"controllerButtonsXbox360_buttonB2", "controllerButtonsPS3_buttonCircle2"},
    Icon{"controllerButtonsXbox360_buttonLT2", "controllerButtonsPS3_buttonL22", kTriggerWidth},
    Icon{"controllerButtonsXbox360_buttonRT2", "controllerButtonsPS3_buttonR22", kTriggerWidth},
    Icon{"controllerButtonsXbox360_dpad2", "controllerButtonsPS3_dpad2"},
    Icon{"HUD_contextualAction_buttonB", "HUD_contextualAction_buttonCircle"},
};

// A texture of the title has its D3D header at 20, and that has the six words of
// the fetch constant at 28.
constexpr uint32_t kFetch = 20 + 28;
using Fetch = std::array<uint32_t, 6>;

struct Loaded {
  uint32_t xbox = 0, playstation = 0;  // The textures in guest memory, or 0.
  Fetch own{};                         // What the Xbox 360 one was loaded with.
};

std::mutex mutex;  // Levels load on a thread of their own.
std::array<Loaded, kIcons.size()> loaded;
uint8_t* memory = nullptr;
bool playstation_icons = false;

// The picture of the PlayStation 3 controller shows the shoulder buttons from behind, with
// R1 and R2 on the left. They are part of the picture, and the lines to the labels go over
// them, so only the letters on them change places. The numbers are blocks of 4x4 pixels.
struct Picture {
  std::string_view page, name;
  uint64_t hash;                    // Of the texels on the disc.
  uint32_t left, width;             // The letters on the left.
  uint32_t from_right, to_right;    // Those on the right, and where the left ones go.
  uint32_t top[2], height;          // The rows of L2 and R2, and of L1 and R1.
  uint32_t texture = 0;             // In guest memory, or 0.
  bool turned = false;
};
constexpr uint32_t kPictureBlocks = 128, kPictureBytes = 512 * 512;  // DXT3 or DXT5.

std::array pictures = {
    Picture{"Settings_calloutController", "FrontEnd_Settings_controllerPS3", 0x4bc897ab3af9f38d,
            16, 9, 86, 87, {72, 85}, 8},
    Picture{"IGCSettingsControllerMenu", "UI_InGame_Pause_controllerPS3", 0x1727184a787ad47f,
            14, 8, 77, 77, {64, 76}, 6},
};

// Where the Xbox 360 keeps a block of 16 bytes of such a texture.
constexpr uint32_t BlockOffset(uint32_t x, uint32_t y) {
  const uint32_t macro = ((x >> 5) + (y >> 5) * (kPictureBlocks >> 5)) << 11;
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << 4;
  const uint32_t offset =
      macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << 7) + ((y & 1) << 4);
  return ((offset & ~511u) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

void SwapLetters(uint8_t* texels, const Picture& picture) {
  using Block = std::array<uint8_t, 16>;
  std::array<Block, 2 * 16> row;
  for (const uint32_t top : picture.top) {
    for (uint32_t y = top; y < top + picture.height; ++y) {
      for (uint32_t x = 0; x < picture.width; ++x) {
        std::memcpy(&row[x], texels + BlockOffset(picture.left + x, y), 16);
        std::memcpy(&row[16 + x], texels + BlockOffset(picture.from_right + x, y), 16);
      }
      for (uint32_t x = 0; x < picture.width; ++x) {
        std::memcpy(texels + BlockOffset(picture.left + x, y), &row[16 + x], 16);
        std::memcpy(texels + BlockOffset(picture.to_right + x, y), &row[x], 16);
      }
    }
  }
}

uint32_t Load(uint8_t* base, uint32_t address) { return REX_LOAD_U32(address); }
void Store(uint8_t* base, uint32_t address, uint32_t value) { REX_STORE_U32(address, value); }

Fetch Read(uint32_t texture) {
  Fetch fetch;
  for (uint32_t i = 0; i < fetch.size(); ++i) fetch[i] = Load(memory, texture + kFetch + i * 4);
  return fetch;
}

void Show(const Loaded& icon) {
  if (!icon.xbox) return;
  const Fetch fetch = playstation_icons && icon.playstation ? Read(icon.playstation) : icon.own;
  for (uint32_t i = 0; i < fetch.size(); ++i) Store(memory, icon.xbox + kFetch + i * 4, fetch[i]);
}

void Created(uint8_t* base, uint32_t texture, uint32_t name_address) {
  if (!name_address) return;
  const std::string_view name(reinterpret_cast<const char*>(REX_RAW_ADDR(name_address)));
  SuitTextureCreated(base, texture, name);
  for (Picture& picture : pictures) {
    if (name != picture.name) continue;
    std::lock_guard lock(mutex);
    memory = base;
    picture.texture = texture;
    picture.turned = false;
    return;
  }
  if (!name.starts_with("controllerButtons") && !name.starts_with("HUD_contextualAction_button"))
    return;
  std::lock_guard lock(mutex);
  memory = base;
  for (size_t i = 0; i < kIcons.size(); ++i) {
    if (name == kIcons[i].xbox) {
      loaded[i].xbox = texture;
      loaded[i].own = Read(texture);
    } else if (name == kIcons[i].playstation) {
      loaded[i].playstation = texture;
    } else {
      continue;
    }
    Show(loaded[i]);
  }
}

// The title wrote the header again, for texels that moved.
void Changed(uint32_t texture) {
  std::lock_guard lock(mutex);
  for (Loaded& icon : loaded) {
    if (icon.xbox == texture) icon.own = Read(texture);
    if (icon.xbox == texture || icon.playstation == texture) Show(icon);
  }
}

void Deleted(uint32_t texture) {
  SuitTextureDeleted(texture);
  std::lock_guard lock(mutex);
  for (Picture& picture : pictures)
    if (picture.texture == texture) picture.texture = 0;
  for (Loaded& icon : loaded) {
    if (icon.xbox == texture) icon.xbox = 0;
    if (icon.playstation == texture) {
      icon.playstation = 0;
      Show(icon);
    }
  }
}

// What the title found for one glyph of a text, at `glyph`: at 20 how far the text
// moves on, at 32 the texture and at 40 whether it is a picture and not a letter.
// It does this for every text it measures or draws, so the room follows the setting
// at once.
void Placed(uint8_t* base, uint32_t glyph) {
  if (!REX_LOAD_U8(glyph + 40)) return;
  const uint32_t texture = Load(base, glyph + 32);
  std::lock_guard lock(mutex);
  if (!playstation_icons || !texture) return;
  for (size_t i = 0; i < kIcons.size(); ++i)
    if (kIcons[i].text_width && loaded[i].xbox == texture && loaded[i].playstation)
      Store(base, glyph + 20, kIcons[i].text_width);
}

}  // namespace

void ShowPlayStationIcons(bool show) {
  std::lock_guard lock(mutex);
  if (playstation_icons == show) return;
  playstation_icons = show;
  for (const Loaded& icon : loaded) Show(icon);
}

bool TurnControllerPicture(std::string_view page) {
  std::lock_guard lock(mutex);
  for (Picture& picture : pictures) {
    if (picture.page != page || !picture.texture) continue;
    if (picture.turned) return true;
    // A texture has its texels in the object at 72, which has their address at 36.
    const uint32_t surface = Load(memory, picture.texture + 72);
    const uint32_t address = surface ? Load(memory, surface + 36) : 0;
    if (address < 0xA0000000) return false;
    uint8_t* base = memory;
    uint8_t* texels = reinterpret_cast<uint8_t*>(REX_RAW_ADDR(address));
    uint64_t hash = 0xcbf29ce484222325;
    for (uint32_t i = 0; i < kPictureBytes; ++i) hash = (hash ^ texels[i]) * 0x100000001b3;
    picture.turned = hash == picture.hash;
    if (picture.turned) SwapLetters(texels, picture);
    REXLOG_INFO("IronMan: controller picture {} {}", picture.name,
                picture.turned ? "turned" : "is not the known one");
    return picture.turned;
  }
  return false;
}

}  // namespace ironman

// Loads a texture from a package: (texture, package, reader, entry, name).
// Returns a bool.
extern "C" REX_FUNC(__imp__sub_8225C240);
REX_HOOK_RAW(sub_8225C240) {
  const uint32_t texture = ctx.r3.u32, name = ctx.r7.u32;
  __imp__sub_8225C240(ctx, base);
  if (ctx.r3.u32 & 0xFF) ironman::Created(base, texture, name);
}

// Writes the header of a texture again.
extern "C" REX_FUNC(__imp__sub_8225BE90);
REX_HOOK_RAW(sub_8225BE90) {
  const uint32_t texture = ctx.r3.u32;
  __imp__sub_8225BE90(ctx, base);
  ironman::Changed(texture);
}

// The destructor of a texture.
extern "C" REX_FUNC(__imp__sub_8225BCB8);
REX_HOOK_RAW(sub_8225BCB8) {
  ironman::Deleted(ctx.r3.u32);
  __imp__sub_8225BCB8(ctx, base);
}

// Looks up a glyph of a font: (font, character, result). Returns a bool.
extern "C" REX_FUNC(__imp__sub_8226FCC0);
REX_HOOK_RAW(sub_8226FCC0) {
  const uint32_t glyph = ctx.r5.u32;
  __imp__sub_8226FCC0(ctx, base);
  if (ctx.r3.u32 & 0xFF) ironman::Placed(base, glyph);
}
