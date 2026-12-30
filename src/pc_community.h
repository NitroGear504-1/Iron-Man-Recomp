// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>

namespace ironman::controls::community {
// The view and input listener share the same 1280 x 720 coordinate space.
enum class Item { None, Support, Credits, Kofi, Paypal };
struct Rect {
  float x,y,w,h;
  bool Contains(int px,int py) const {
    return px>=x && px<x+w && py>=y && py<y+h;
  }
};
inline constexpr float tabY=720-20-42;
inline constexpr Rect support{872,tabY,178,42}, credits{1058,tabY,178,42};
inline constexpr Rect second{support.x,tabY-6-68,364,68};
inline constexpr Rect first{support.x,second.y-4-68,364,68};
inline constexpr Rect details{credits.x+credits.w-494,tabY-6-404,494,404};
struct Developer {
  Item link;
  const char *name, *address;
  const wchar_t* url;
  const char *role, *focus;
  std::array<const char*,5> summary;
};
inline constexpr std::array<Developer,2> team{{
  {Item::Kofi,"NITROGEAR504","KO-FI.COM/NITROGEAR504",L"https://ko-fi.com/NitroGear504",
   "PROJECT LEAD, MAIN DEVELOPER AND MAINTAINER","",
   {"CREATED IRON MAN RECOMP FROM THE GROUND UP AND",
    "LEADS ITS DEVELOPMENT. BUILT THE NATIVE DX12",
    "RENDERER, CUSTOMIZED THE SDK AND INTEGRATED",
    "KEYBOARD AND MOUSE CONTROLS. CONTINUES TO",
    "IMPROVE PERFORMANCE AND EXPAND CORE FEATURES."}},
  {Item::Paypal,"WASTELANDER121","PAYPAL.ME/WASTELANDER121",L"https://paypal.me/wastelander121",
   "TOP CONTRIBUTOR","GRAPHICS, GAMEPLAY IMPROVEMENTS AND FEATURES",
   {"RESTORED CUT CONTENT, ADDED ULTRAWIDE SUPPORT",
    "AND FIXED GAMEPLAY TIMING AT HIGH FRAME RATES.",
    "IMPLEMENTED MOTION VECTORS, ANTI-ALIASING,",
    "FSR 3 UPSCALING, DYNAMIC LIGHTING AND",
    "RAY-TRACED SHADOWS AND REFLECTIONS."}}
}};
struct Panel {
  Item tab=Item::None, hover=Item::None;
  bool painted=false, failed=false;
  Item Hit(int x,int y) const {
    if(!painted) return Item::None;
    if(support.Contains(x,y)) return Item::Support;
    if(credits.Contains(x,y)) return Item::Credits;
    if(tab==Item::Support) {
      if(first.Contains(x,y)) return Item::Kofi;
      if(second.Contains(x,y)) return Item::Paypal;
    }
    return Item::None;
  }
  void Toggle(Item button) {
    tab=tab==button ? Item::None : button;
    hover=Item::None;
    failed=false;
  }
};
} // namespace ironman::controls::community
