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
#include <mutex>
#include <string_view>

#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>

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
  std::lock_guard lock(mutex);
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
