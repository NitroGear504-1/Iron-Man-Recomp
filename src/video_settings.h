// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>

#include <rex/setting.h>
#include <rex/types.h>

namespace ironman {

// Saved in IronMan.toml. The graphics driver reads the video_* names by text,
// so renames must be made in guest_driver.cpp as well.
class GameSettings final : public rex::SettingOwner {
 public:
  GameSettings() : SettingOwner("ironman") {}
  REX_SETTING(bool, flight_down_ascends, false,
              "Opt into down-to-ascend forward-flight steering without changing guest saves",
              rex::kRequiresRestart);
  REX_SETTING(std::string, video_resolution, "1280x720",
              "Rendering resolution, as 1920x1080. auto takes that of the display");
  REX_SETTING(std::string, video_shape, "16:9",
              "Aspect ratio of the picture. auto takes that of the display",
              rex::Allowed("auto", "4:3", "16:10", "16:9", "64:27", "32:9"));
  REX_SETTING(std::string, video_frame_rate, "60",
              "Most frames per second, from 30 to what the display can show");
  REX_SETTING(bool, video_vsync, false, "Wait for the display when presenting");
  REX_SETTING(std::string, video_aspect, "16:9", "Picture shape in the window",
              rex::Allowed("16:9", "stretch"));
  REX_SETTING(std::string, video_antialiasing, "off",
              "Smooths edges. msaa needs the most of the graphics card, and memory",
              rex::Allowed("off", "fxaa", "smaa", "taa", "msaa2x", "msaa4x", "msaa8x"));
  REX_SETTING(std::string, video_upscaling, "none",
              "fsr3 renders the scene smaller and makes it large with AMD FSR 3. It takes the place of anti-aliasing",
              rex::Allowed("none", "fsr3"));
  REX_SETTING(std::string, video_upscaling_quality, "quality",
              "How much smaller: auto as much as video_frame_rate needs, native not at all, ultra 1.3, quality 1.5, balanced 1.7, performance 2 and ultra_performance 3 times",
              rex::Allowed("auto", "native", "ultra", "quality", "balanced", "performance",
                           "ultra_performance"));
  REX_SETTING(rex::i32, video_anisotropy, 1, "Anisotropic filtering of world textures, 1 is off",
              rex::Range{1, 16});
  REX_SETTING(std::string, video_shadows, "standard",
              "Shadow map resolution. high is 2 times and ultra 4 times the title's own",
              rex::Allowed("standard", "high", "ultra"));
  REX_SETTING(std::string, video_draw_distance, "ultra",
              "How far away objects and ground keep their detail. standard is the title's own",
              rex::Allowed("standard", "high", "ultra"));
  REX_SETTING(std::string, video_hdr, "off",
              "A brighter picture on a display with HDR, where that is on in Windows",
              rex::Allowed("off", "on"));
  REX_SETTING(rex::i32, video_hdr_paper_white, 200, "HDR: how bright white is in the scene, in nits",
              rex::Range{80, 500});
  REX_SETTING(rex::i32, video_hdr_peak, 0,
              "HDR: the brightest that anything gets, in nits. 0 is what the display can do",
              rex::Range{0, 10000});
  REX_SETTING(rex::i32, video_hdr_shadows, 50,
              "HDR: how bright dark parts are. 50 leaves them as they are", rex::Range{0, 100});
  REX_SETTING(rex::i32, video_hdr_ui, 200, "HDR: how bright the HUD and the menus are, in nits",
              rex::Range{80, 500});
  REX_SETTING(std::string, video_sharpening, "off", "Sharpens the scene, after anti-aliasing",
              rex::Allowed("off", "low", "medium", "high"));
  REX_SETTING(std::string, video_enhanced_lighting, "off",
              "Repulsors, the unibeam, thrusters, eyes and other things that glow light up what is around them",
              rex::Allowed("off", "on"));
  REX_SETTING(std::string, video_ray_tracing, "off",
              "occlusion darkens corners and gaps with rays. Needs a graphics card that has them",
              rex::Allowed("off", "occlusion"));
  REX_SETTING(std::string, video_sun_shadows, "off",
              "Shadows of the sun with rays, of what moves or of all. Needs a graphics card that has them",
              rex::Allowed("off", "moving", "all"));
  REX_SETTING(std::string, video_reflections, "off",
              "Suits reflect what is around them, with rays. Needs a graphics card that has them",
              rex::Allowed("off", "on"));
  REX_SETTING(std::string, video_global_illumination, "off",
              "Surfaces give light to each other, with rays. Needs a graphics card that has them",
              rex::Allowed("off", "on"));
  REX_SETTING(std::string, video_ray_quality, "medium",
              "How many rays all of Ray Tracing has for each pixel, and the lights of Enhanced Lighting",
              rex::Allowed("low", "medium", "high", "ultra"));
  REX_SETTING(std::string, video_path_tracing, "off",
              "All light of the sky, and what surfaces give to each other, with paths of rays",
              rex::Allowed("off", "on"));
  REX_SETTING(rex::i32, video_fov_degrees, 97,
              "Field of view in degrees from side to side at 16:9. 97 is the title's own",
              rex::Range{80, 120});
  REX_SETTING(std::string, button_icons, "xbox", "The button icons in menus, hints and the HUD",
              rex::Allowed("xbox", "playstation"));
  REX_SETTING(bool, cheat_health, false, "Settings > Cheats: hits take no health");
  REX_SETTING(bool, cheat_energy, false, "Settings > Cheats: energy is always full");
  REX_SETTING(bool, cheat_reload, false, "Settings > Cheats: missiles need no time to reload");
  // Empty: IronMan.controls or the default. Also set from RecompLauncher.
  REX_SETTING(std::string, pc_mouse_speed, "", "Mouse look speed, 1 is normal");
  REX_SETTING(std::string, pc_mouse_invert, "", "1 inverts the mouse Y axis");
  REX_SETTING(std::string, pc_key_lstick_up, "", "Virtual key code for lstick_up");
  REX_SETTING(std::string, pc_key_lstick_down, "", "Virtual key code for lstick_down");
  REX_SETTING(std::string, pc_key_lstick_left, "", "Virtual key code for lstick_left");
  REX_SETTING(std::string, pc_key_lstick_right, "", "Virtual key code for lstick_right");
  REX_SETTING(std::string, pc_key_lstick_press, "", "Virtual key code for lstick_press");
  REX_SETTING(std::string, pc_key_rstick_press, "", "Virtual key code for rstick_press");
  REX_SETTING(std::string, pc_key_dpad_up, "", "Virtual key code for dpad_up");
  REX_SETTING(std::string, pc_key_dpad_down, "", "Virtual key code for dpad_down");
  REX_SETTING(std::string, pc_key_dpad_left, "", "Virtual key code for dpad_left");
  REX_SETTING(std::string, pc_key_dpad_right, "", "Virtual key code for dpad_right");
  REX_SETTING(std::string, pc_key_a, "", "Virtual key code for a");
  REX_SETTING(std::string, pc_key_b, "", "Virtual key code for b");
  REX_SETTING(std::string, pc_key_x, "", "Virtual key code for x");
  REX_SETTING(std::string, pc_key_y, "", "Virtual key code for y");
  REX_SETTING(std::string, pc_key_left_shoulder, "", "Virtual key code for left_shoulder");
  REX_SETTING(std::string, pc_key_right_shoulder, "", "Virtual key code for right_shoulder");
  REX_SETTING(std::string, pc_key_left_trigger, "", "Virtual key code for left_trigger");
  REX_SETTING(std::string, pc_key_right_trigger, "", "Virtual key code for right_trigger");
  REX_SETTING(std::string, pc_key_back, "", "Virtual key code for back");
  REX_SETTING(std::string, pc_key_start, "", "Virtual key code for start");
  // The save game of the title has no place for these.
  REX_SETTING(std::string, suit, "none",
              "The boss suit that is worn in place of the suit that the save game names",
              rex::Allowed("none", "mongersuit", "titaniumsuit"));
  REX_SETTING(std::string, suit_mod, "",
              "The folder in Suits whose suit is worn in place of the one that the save game names");
  REX_SETTING(bool, unlocked_mongersuit, false, "Iron Monger is unlocked, by the Long Beach mission");
  REX_SETTING(bool, unlocked_titaniumsuit, false, "Titanium Man is unlocked, by the mission On Defense");
  REX_SETTING(rex::i32, video_brightness, 100, "Brightness in percent", rex::Range{50, 200});
};

}  // namespace ironman
