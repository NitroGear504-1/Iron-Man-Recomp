// SPDX-License-Identifier: GPL-3.0-only
// Changes the title's scripts while its packages load, and is the host side of
// the rows of the PC in Settings > Video, Settings > Graphics and Settings > Cheats.
// video_menu_script.h and suit_script.h have the script side.
#include "graphics_menu.h"
#include "pc_menu_request.h"
#include "pc_menu_script.h"

#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <rex/app/app.h>
#include <rex/kernel/heap.h>
#include <rex/kernel/thread_state.h>
#include <rex/logging/log_category.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>

#include "added_files.h"
#include "button_icons.h"
#include "runtime/frame_rate.h"
#include "runtime/held_direction.h"
#include "cheat_script.h"
#include "difficulty_script.h"
#include "exit_script.h"
#include "frame_rate_script.h"
#include "long_beach_script.h"
#include "popup_script.h"
#include "reactor_script.h"
#include "renderer/d3d12/bridge.h"
#include "screen_shape.h"
#include "suit_pictures.h"
#include "suit_script.h"
#include "video_menu_script.h"
#include "warm_files.h"

namespace ironman {
namespace {

constexpr auto kLabels =
    Join(Join(Join(video_menu::kLabels, suits::kLabels), long_beach::kLabels),
         Join(cheats::kLabels, exit_menu::kLabels));
constexpr auto kScripts =
    Join(video_menu::kShapeScripts, Join(Join(Join(video_menu::kScripts, suits::kScripts), long_beach::kScripts),
         Join(Join(popup::kScripts, video_menu::kControllerScripts),
              Join(Join(frame_rate_script::kScripts, difficulty::kScripts),
                   Join(reactor::kScripts, exit_menu::kScripts)))));

struct Choice {
  std::string_view value;  // As in IronMan.toml.
  std::string_view label;
};

// Those of the display, what the file has, and the display's own at the end.
struct Resolutions {
  explicit Resolutions(std::string_view saved) {
    std::array<IronManDisplayMode, 128> modes{};
    const uint32_t count = IronManDisplayModes(modes.data(), uint32_t(modes.size()));
    std::vector<std::pair<uint32_t, uint32_t>> sizes{{1280, 720}};
    for (uint32_t i = 0; i < count; ++i) sizes.push_back({modes[i].width, modes[i].height});
    if (uint32_t width = 0, height = 0; Read(saved, width, height)) sizes.push_back({width, height});
    std::ranges::sort(sizes);
    const auto same = std::ranges::unique(sizes);
    sizes.erase(same.begin(), same.end());
    for (const auto& [width, height] : sizes) {
      values.push_back(std::to_string(width) + "x" + std::to_string(height));
      labels.push_back(std::to_string(width) + " X " + std::to_string(height));
    }
    values.push_back("auto");
    labels.push_back("MATCH DISPLAY");
    for (size_t i = 0; i < values.size(); ++i) choices.push_back({values[i], labels[i]});
  }
  // "1920x1080", or "1080p" as in older files.
  static bool Read(std::string_view text, uint32_t& width, uint32_t& height) {
    const char* end = text.data() + text.size();
    const auto first = std::from_chars(text.data(), end, width);
    if (first.ec != std::errc{} || first.ptr == end) return false;
    if (*first.ptr == 'p') {
      height = width;
      width = height * 16 / 9;
      return true;
    }
    return *first.ptr == 'x' && std::from_chars(first.ptr + 1, end, height).ec == std::errc{};
  }
  int IndexOf(std::string_view text) const {
    uint32_t width = 0, height = 0;
    const std::string value = Read(text, width, height)
                                  ? std::to_string(width) + "x" + std::to_string(height)
                                  : std::string(text);
    const auto found = std::ranges::find(values, value);
    return int((found == values.end() ? values.end() - 1 : found) - values.begin());
  }
  std::vector<std::string> values, labels;
  std::vector<Choice> choices;
};
// The usual displays that are called 21:9 are a little wider than that.
constexpr std::array kShapes = {
    Choice{"4:3", "4:3"},     Choice{"16:10", "16:10"}, Choice{"16:9", "16:9"},
    Choice{"64:27", "21:9"}, Choice{"32:9", "32:9"},   Choice{"auto", "MATCH DISPLAY"},
};
// Every fifth one from 30 up to what the display can show, and that.
struct FrameRates {
  FrameRates() {
    const int shown = int(IronManDisplayRate());
    const int most = shown >= 30 ? shown : 240;
    for (int rate = 30; rate < most; ++rate) rates.push_back(rate);
    rates.push_back(most);
    for (const int rate : rates) values.push_back(std::to_string(rate));
    for (const std::string& value : values) labels.push_back(value + " FPS");
    for (size_t i = 0; i < values.size(); ++i) choices.push_back({values[i], labels[i]});
  }
  // The file can have any other one. Then it is the one below that.
  int IndexOf(std::string_view text) const {
    int rate = 60;
    std::from_chars(text.data(), text.data() + text.size(), rate);
    const auto after = std::ranges::upper_bound(rates, rate);
    return std::max(0, int(after - rates.begin()) - 1);
  }
  std::vector<int> rates;
  std::vector<std::string> values, labels;
  std::vector<Choice> choices;
};
constexpr std::array kAntialiasing = {
    Choice{"off", "OFF"},        Choice{"fxaa", "FXAA"},      Choice{"smaa", "SMAA"},
    Choice{"taa", "TAA"},        Choice{"msaa2x", "MSAA 2X"}, Choice{"msaa4x", "MSAA 4X"},
    Choice{"msaa8x", "MSAA 8X"},
};
constexpr std::array kAnisotropy = {
    Choice{"1", "OFF"}, Choice{"2", "2X"}, Choice{"4", "4X"}, Choice{"8", "8X"},
    Choice{"16", "16X"},
};

// Shadow Resolution and Draw Distance.
constexpr std::array kDetail = {
    Choice{"standard", "STANDARD"}, Choice{"high", "HIGH"}, Choice{"ultra", "ULTRA"},
};

// Every degree of the slider.
struct FieldsOfView {
  FieldsOfView() {
    for (int degrees = 80; degrees <= 120; ++degrees) values.push_back(std::to_string(degrees));
    for (const std::string& value : values) labels.push_back(value + " DEGREES");
    for (size_t i = 0; i < values.size(); ++i) choices.push_back({values[i], labels[i]});
  }
  std::vector<std::string> values, labels;
  std::vector<Choice> choices;
};
// The title's cameras on the ground, hovering and in flight show 1.13 radians from top to
// bottom, which are 96.8 degrees from side to side at 16:9. Its others are narrower, for
// aiming, and all change by the same factor. This is that factor.
double FieldOfViewFactor(int degrees) {
  if (degrees == 97) return 1;
  return std::tan(degrees * std::numbers::pi / 360) / (std::tan(1.13 / 2) * 16 / 9);
}
constexpr std::array kRayTracings = {
    Choice{"off", "OFF"}, Choice{"occlusion", "ON"},
};
constexpr std::array kSunShadows = {
    Choice{"off", "OFF"}, Choice{"moving", "MOVING OBJECTS"}, Choice{"all", "EVERYTHING"},
};
constexpr std::array kReflections = {Choice{"off", "OFF"}, Choice{"on", "ON"}};
constexpr std::array kSharpenings = {
    Choice{"off", "OFF"}, Choice{"low", "LOW"}, Choice{"medium", "MEDIUM"},
    Choice{"high", "HIGH"},
};

constexpr std::array kRayQualities = {
    Choice{"low", "LOW"}, Choice{"medium", "MEDIUM"}, Choice{"high", "HIGH"},
    Choice{"ultra", "ULTRA"},
};


// For a slider of numbers.
struct Numbers {
  Numbers(int first, int last, int step, std::string_view unit) : first(first), step(step) {
    for (int value = first; value <= last; value += step) values.push_back(std::to_string(value));
    for (const std::string& value : values) labels.push_back(value + std::string(unit));
    for (size_t i = 0; i < values.size(); ++i) choices.push_back({values[i], labels[i]});
  }
  // The file can have one between two of these.
  int IndexOf(std::string_view text) const {
    int value = first;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return std::clamp((value - first + step / 2) / step, 0, int(values.size()) - 1);
  }
  int first, step;
  std::vector<std::string> values, labels;
  std::vector<Choice> choices;
};
constexpr std::array kHdrOff = {Choice{"", "WINDOWS HDR IS OFF"}};

// Windows takes a moment to tell, and a menu asks several times for each row.
IronManHdrStatus HdrStatus() {
  using Clock = std::chrono::steady_clock;
  static std::mutex mutex;
  static IronManHdrStatus status;
  static Clock::time_point asked;
  const std::lock_guard lock(mutex);
  if (const auto now = Clock::now(); asked == Clock::time_point{} || now - asked > std::chrono::seconds(1)) {
    IronManGetHdrStatus(&status);
    asked = now;
  }
  return status;
}

// The rows of Settings. They stay the same while the game runs, as the menus are made for them.
struct SettingsRow {
  std::string_view page, label;
};
const std::vector<SettingsRow>& SettingsRows() {
  static const std::vector<SettingsRow> rows = [] {
    std::vector<SettingsRow> out{{"Audio", "sUI_SETTINGS_SettingsMenu_ButtonName1"},
                                 {"Video", "sUI_SETTINGS_SettingsMenu_ButtonName2"}};
    const IronManHdrStatus hdr = HdrStatus();
    REXLOG_INFO("IronMan: display HDR {}, {} in Windows, {} nits", hdr.possible ? "yes" : "no",
                hdr.on ? "on" : "off", hdr.most);
    if (hdr.possible) out.push_back({"HDR", "sPC_HDR_SETTINGS"});
    out.push_back({"Graphics", "sPC_GRAPHICS"});
    if (IronManCanTraceRays()) out.push_back({"RayTracing", "sPC_RAY_TRACING"});
    out.push_back({"Controls", "sUI_SETTINGS_SettingsMenu_ButtonName3"});
    out.push_back({"ControllerMap", "sUI_SETTINGS_SettingsMenu_ButtonName4"});
    out.push_back({"Keyboard", "sPC_KEYBOARD"});
    out.push_back({"Cheats", "sPC_CHEATS"});
    return out;
  }();
  return rows;
}

constexpr std::array kIconSets = {Choice{"xbox", "XBOX"}, Choice{"playstation", "PLAYSTATION"}};

constexpr std::array kUpscalers = {Choice{"none", "NONE"}, Choice{"fsr3", "FSR3"}};
constexpr std::array kUpscalingQualities = {
    Choice{"auto", "AUTO"},
    Choice{"native", "NATIVE"},           Choice{"ultra", "ULTRA QUALITY"},
    Choice{"quality", "QUALITY"},         Choice{"balanced", "BALANCED"},
    Choice{"performance", "PERFORMANCE"}, Choice{"ultra_performance", "ULTRA PERFORMANCE"},
};

constexpr std::array kSwitch = {Choice{"false", "OFF"}, Choice{"true", "ON"}};

std::atomic<GameSettings*> game_settings{nullptr};
rex::gpu::GraphicsSettings* graphics_settings = nullptr;
std::atomic<bool> restart_notice{false};
std::atomic<int> draw_distance{-1};  // Read for every object, so it is kept here.
std::atomic<int> shadow_scale{0};    // And this for every frame.

// The macros add the offset that physical addresses have on the host.
uint32_t Load(uint8_t* base, uint32_t address) { return REX_LOAD_U32(address); }
void Store(uint8_t* base, uint32_t address, uint32_t value) { REX_STORE_U32(address, value); }
char* Host(uint8_t* base, uint32_t address) {
  return reinterpret_cast<char*>(REX_RAW_ADDR(address));
}

// Guest memory for the life of the title. Zero when there is none.
uint32_t Allocate(uint32_t size) {
  auto* thread = rex::kernel::ThreadState::Get();
  if (!thread || !thread->GetAddressSpace()) return 0;
  return thread->GetAddressSpace()->SystemHeapAlloc(size);
}

// ---- Settings ---------------------------------------------------------------

void Save() {
  const std::filesystem::path file = REX_PATHS().config_file.Get();
  std::error_code ignored;
  std::filesystem::create_directories(file.parent_path(), ignored);
  if (auto saved = rex::GetSettingsRegistry().Save(file); !saved)
    REXLOG_WARN("IronMan: video settings not saved, {}", saved.error().message);
}

// The title draws one frame for each vertical blank, and nothing else in it uses
// them: films and sound have a clock of their own. The driver only takes the rate
// with its V-Sync on, which has no other effect in this renderer. The layer of the
// command line is not saved, so the file only has the setting of the menu.
void SetFrameRate(std::string_view value) {
  int rate = 60;
  std::from_chars(value.data(), value.data() + value.size(), rate);
  const int shown = int(IronManDisplayRate());
  rate = std::clamp(rate, 30, shown >= 30 ? shown : 1000);
  if (!graphics_settings) return;
  constexpr auto kLayer = rex::SettingLayer::kCommandLine;
  const auto blanks = graphics_settings->vblank_rate.Set(kLayer, double(rate));
  const auto on = graphics_settings->vsync.Set(kLayer, true);
  if (!blanks || !on) {
    REXLOG_WARN("IronMan: frame rate not changed, {}", (blanks ? on : blanks).error().message);
    return;
  }
  frame_rate = rate;
  REXLOG_INFO("IronMan: frame rate {}", rate);
}

// "16:9", or "auto" for that of the display.
void SetShape(std::string_view value) {
  double wide = 0, high = 0;
  const char* end = value.data() + value.size();
  const auto first = std::from_chars(value.data(), end, wide);
  if (first.ec == std::errc{} && first.ptr != end) std::from_chars(first.ptr + 1, end, high);
  IronManChangeShape(high > 0 ? wide / high : 0);
}

int IndexOf(std::span<const Choice> choices, std::string_view value) {
  int best = 0;
  for (size_t i = 0; i < choices.size(); ++i)
    if (choices[i].value == value) return int(i);
  // The file accepts every anisotropy from 1 to 16. Show the step below it.
  int number = 0;
  std::from_chars(value.data(), value.data() + value.size(), number);
  for (size_t i = 0; i < choices.size(); ++i) {
    int step = 0;
    std::from_chars(choices[i].value.data(), choices[i].value.data() + choices[i].value.size(),
                    step);
    if (step && step <= number) best = int(i);
  }
  return best;
}

std::string_view NextWord(std::string_view& text) {
  const size_t end = text.find(' ');
  const std::string_view word = text.substr(0, end);
  text = end == text.npos ? std::string_view{} : text.substr(end + 1);
  return word;
}

// The suit of the level that was loaded last, which can differ from the setting:
// some levels bring their own.
std::atomic<bool> titanium_worn{false};

// The suits of the player: "mod count", "mod worn", which is a number or none, and
// "mod name|base|picture|ability|package|film <number>", or one of kSuitParts, which
// gives the suit that it is from. With Stat after the part it is the number for the
// menu, or nothing, and with Scale how much stronger the part is.
std::string AnswerMod(const GameSettings& settings, std::string_view request) {
  const std::string_view verb = NextWord(request);
  const std::vector<AddedSuitMod>& mods = SuitMods();
  if (verb == "count") return std::to_string(mods.size());
  if (verb == "worn") {
    const std::string folder(settings.suit_mod.Get());
    for (size_t i = 0; i < mods.size(); ++i)
      if (!folder.empty() && mods[i].folder == folder) return std::to_string(i);
    return "none";
  }
  const std::string_view number = NextWord(request);
  size_t index = mods.size();
  std::from_chars(number.data(), number.data() + number.size(), index);
  if (index >= mods.size()) return "";
  const AddedSuitMod& mod = mods[index];
  for (size_t i = 0; i < kSuitParts.size(); ++i)
    if (verb.starts_with(kSuitParts[i])) {
      const std::string_view what = verb.substr(kSuitParts[i].size());
      if (what == "Stat") return mod.stats[i] ? std::to_string(mod.stats[i]) : "";
      if (what == "Scale") return std::to_string(SuitScale(mod, i));
      return mod.parts[i];
    }
  return verb == "name"      ? mod.name
         : verb == "base"    ? mod.base
         : verb == "picture" ? mod.picture
         : verb == "ability" ? mod.ability
         : verb == "package" ? mod.title_package
         : verb == "film"    ? mod.title_film
                             : "";
}

// The two bosses as suits: "suit get", "suit set <name>|none", "suit has <name>"
// and "suit unlock <name>", which answers 1 when it was locked until now.
// "suit film <name>" is the player's own film for the menu, or nothing.
// "suit picture <name>" draws the player's own picture, see suit_pictures.h.
// "suit worn <name>|none" tells what the level is loaded with, "suit worn" asks.
// "suit set pcmod<number>" is for a suit of the player, which takes the place of
// a boss.
std::string AnswerSuit(GameSettings& settings, std::string_view request) {
  const std::string_view verb = NextWord(request), name = NextWord(request);
  const auto made = [](std::string_view suit) {
    return suit == "mongersuit" ? HasBossSuit(0) : suit == "titaniumsuit" && HasBossSuit(1);
  };
  if (verb == "get") {
    const std::string suit(settings.suit.Get());
    return made(suit) ? suit : "none";
  }
  if (verb == "film") return SuitFilmOf(name);
  if (verb == "picture") return DrawSuitPicture(name) ? "1" : "0";
  if (verb == "worn") {
    if (name.empty()) return titanium_worn ? "titaniumsuit" : "none";
    titanium_worn = name == "titaniumsuit";
    return "1";
  }
  if (verb == "set") {
    std::string mod;
    if (name.starts_with("pcmod")) {
      const std::string_view number = name.substr(5);
      size_t index = SuitMods().size();
      std::from_chars(number.data(), number.data() + number.size(), index);
      if (index >= SuitMods().size()) return "0";
      mod = SuitMods()[index].folder;
    }
    const std::string boss(mod.empty() ? name : std::string_view("none"));
    if (settings.suit.Get() == boss && settings.suit_mod.Get() == mod) return "1";
    if (!settings.suit.Set(rex::SettingLayer::kRuntime, boss) ||
        !settings.suit_mod.Set(rex::SettingLayer::kRuntime, mod))
      return "0";
    REXLOG_INFO("IronMan: suit chosen, {}", mod.empty() ? boss : "Suits\\" + mod);
    Save();
    return "1";
  }
  if (name != "mongersuit" && name != "titaniumsuit") return "0";
  auto& unlocked =
      name == "mongersuit" ? settings.unlocked_mongersuit : settings.unlocked_titaniumsuit;
  if (verb == "has") return made(name) && unlocked.Get() ? "1" : "0";
  if (verb != "unlock" || unlocked.Get()) return "0";
  if (!unlocked.Set(rex::SettingLayer::kRuntime, true)) return "0";
  Save();
  REXLOG_INFO("IronMan: {} unlocked", name);
  return made(name) ? "1" : "0";
}

// "spawn next" answers whether a unit that waits may be created now: not twice in a frame,
// and after one that took long, such as a transport with its soldiers, only after some quick
// frames. "spawn done" follows each one.
std::string AnswerSpawn(std::string_view what) {
  using Clock = std::chrono::steady_clock;
  static thread_local Clock::time_point begun, ended;
  static thread_local uint64_t frame = UINT64_MAX;
  const auto now = Clock::now();
  if (what == "done") {
    ended = now;
    return "1";
  }
  const uint64_t frames = IronManFramesEnded();
  const auto took = ended > begun ? ended - begun : Clock::duration::zero();
  const auto pause = std::min<Clock::duration>(3 * took, std::chrono::milliseconds(50));
  // The second limit is for a loading screen that shows no frames.
  if (now < ended + pause || (frames == frame && now < begun + std::chrono::milliseconds(50)))
    return "0";
  begun = now;
  frame = frames;
  return "1";
}

// Answers "get|default|count <row>", "label|set|preview <row> <index>",
// "cheat Health|Energy|Reload", "notice", "flat", "quit", "ultimate", "ultimatefilm", "mod ..." and "suit ...". "note <text>" writes to the log.
std::string Answer(std::string_view request) {
  GameSettings* settings = game_settings.load(std::memory_order_acquire);
  const std::string_view verb = NextWord(request);
  if (verb == "poll" || verb == "edit") {
    auto menu = controls::menu_input.load().lock();
    if (!menu) return verb == "poll" ? "" : "0";
    const auto action = NextWord(request);
    if (verb == "poll") {
      static thread_local std::string lastPage;
      if (lastPage != action) {
        lastPage.assign(action);
        REXLOG_INFO("IronMan: KBM09 prompt layout {}", action);
      }
      auto response = menu->Poll(action, NextWord(request)!="busy");
      if (!response.empty() && response != "listening")
        REXLOG_INFO("IronMan: KBM09 {} {}", action, response);
      return response;
    }
    if (action == "frontExit" || action == "returnDialog" || action == "exitDialog" || action == "start" || action == "save" || action == "cancel" ||
        action == "root" || action == "pause" || action == "mission" || action == "close" || action == "play")
      REXLOG_INFO("IronMan: KBM09 keyboard {}", action);
    return menu->Edit(action, controls::Number(NextWord(request)));
  }
  if (verb == "notice") return restart_notice.exchange(false) ? "1" : "0";
  if (verb == "note") {
    REXLOG_INFO("IronMan: {}", request);
    if (const std::string_view what = NextWord(request); what == "level" || what == "loading") {
      const auto level = NextWord(request);
      if (auto menu = controls::menu_input.load().lock()) {
        const bool front = level == "MainMenu" || level == "mainmenu" || level == "MAINMENU";
        menu->Edit(front ? std::string_view("loadMenu") : what, 0);
      }
      WarmLevel(level);
    }
    return "1";
  }
  if (verb == "spawn") return AnswerSpawn(NextWord(request));
  if (verb == "flat") return FlatScaleText();
  if (verb == "quit") {
    REXLOG_INFO("IronMan: exit to desktop");
    rex::app::RequestShutdown(0);
    return "1";
  }
  if (verb == "fov") return settings ? std::to_string(FieldOfViewFactor(settings->video_fov_degrees.Get())) : "1";
  if (verb == "row") {
    const auto& rows = SettingsRows();
    const size_t at = size_t(controls::Number(NextWord(request)));
    return std::string(at >= 1 && at <= rows.size() ? rows[at - 1].label : "sUI_GLOBALS_Empty");
  }
  if (verb == "at") {
    const auto& rows = SettingsRows();
    const auto found = std::ranges::find(rows, NextWord(request), &SettingsRow::page);
    return found == rows.end() ? "-1" : std::to_string(found - rows.begin() + 1);
  }
  if (verb == "shoulders") return TurnControllerPicture(NextWord(request)) ? "1" : "0";
  if (verb == "ultimate") return HasUltimateSuit() ? "1" : "0";
  if (verb == "ultimatefilm") return HasUltimateFilm() ? "1" : "0";
  if (verb == "mod") return settings ? AnswerMod(*settings, request) : "none";
  if (verb == "suit") return settings ? AnswerSuit(*settings, request) : "none";
  const std::string_view row = NextWord(request);
  if (row.starts_with("Key")) {
    if (verb == "count") return "1";
    if (verb == "label") {
      auto menu = controls::menu_input.load().lock();
      if (menu) return menu->Edit("value", controls::Number(row.substr(3)));
      return "UNAVAILABLE";
    }
    return "0";
  }
  const bool resolution = row == "Resolution", shadows = row == "Shadows",
             distance = row == "Distance", health = row == "Health", energy = row == "Energy",
             reload = row == "Reload", icons = row == "Icons", rate = row == "FrameRate",
             shape = row == "Aspect", smoothing = row == "Antialiasing",
             vsync = row == "VSync", view = row == "FieldOfView", sharpening = row == "Sharpening",
             rays = row == "RayTracing", ray_shadows = row == "RayShadows",
             reflections = row == "RayReflections", ray_light = row == "RayLight", ray_quality = row == "RayQuality", path_tracing = row == "PathTracing", lighting = row == "Lighting",
             upscaler = row == "Upscaling", upscaling = row == "UpscalingQuality",
             hdr = row == "Hdr", hdr_paper = row == "HdrPaper", hdr_peak = row == "HdrPeak",
             hdr_shadows = row == "HdrShadows", hdr_ui = row == "HdrUi",
             hdr_number = hdr_paper || hdr_peak || hdr_shadows || hdr_ui;
  if (verb == "slider") return view || rate || hdr_number ? "1" : "0";
  if (verb == "cheat") {
    const bool on = settings && ((health && settings->cheat_health.Get()) ||
                                 (energy && settings->cheat_energy.Get()) ||
                                 (reload && settings->cheat_reload.Get()));
    return on ? "1" : "0";
  }
  const bool when_set = resolution || shadows || shape || smoothing || upscaler || upscaling;
  if (!settings || (!when_set && !distance && !health && !energy && !reload && !icons && !rate &&
                    !vsync && !view && !sharpening && !rays && !ray_shadows && !reflections && !ray_light && !ray_quality && !path_tracing && !lighting && !hdr && !hdr_number &&
                    row != "Anisotropy"))
    return "0";
  // The display is known by the time that a menu asks.
  static const Resolutions resolutions(settings->video_resolution.GetText());
  static const FieldsOfView fields_of_view;
  static const FrameRates frame_rates;
  static const Numbers nits(80, 500, 10, " NITS"), peaks(300, 4000, 50, " NITS"),
      shades(0, 100, 1, "");
  const Numbers& numbers = hdr_peak ? peaks : hdr_shadows ? shades : nits;
  const IronManHdrStatus display = hdr || hdr_peak ? HdrStatus() : IronManHdrStatus{};
  const std::span<const Choice> choices = resolution ? std::span<const Choice>(resolutions.choices)
                                          : hdr && !display.on ? std::span<const Choice>(kHdrOff)
                                          : hdr_number ? std::span<const Choice>(numbers.choices)
                                          : shape    ? std::span<const Choice>(kShapes)
                                          : shadows || distance
                                              ? std::span<const Choice>(kDetail)
                                          : health || energy || reload || vsync
                                              ? std::span<const Choice>(kSwitch)
                                          : icons ? std::span<const Choice>(kIconSets)
                                          : smoothing ? std::span<const Choice>(kAntialiasing)
                                          : upscaler
                                              ? std::span<const Choice>(kUpscalers)
                                                    .first(IronManCanUpscale() ? 2 : 1)
                                          : upscaling ? std::span<const Choice>(kUpscalingQualities)
                                          : rate  ? std::span<const Choice>(frame_rates.choices)
                                          : view  ? std::span<const Choice>(fields_of_view.choices)
                                          : sharpening ? std::span<const Choice>(kSharpenings)
                                          : rays  ? std::span<const Choice>(kRayTracings)
                                          : ray_shadows ? std::span<const Choice>(kSunShadows)
                                          : ray_quality ? std::span<const Choice>(kRayQualities)
                                          : reflections || ray_light || path_tracing || lighting || hdr ? std::span<const Choice>(kReflections)
                                              : std::span<const Choice>(kAnisotropy);
  rex::SettingBase& setting =
      resolution ? static_cast<rex::SettingBase&>(settings->video_resolution)
      : shape    ? static_cast<rex::SettingBase&>(settings->video_shape)
      : shadows  ? static_cast<rex::SettingBase&>(settings->video_shadows)
      : distance ? static_cast<rex::SettingBase&>(settings->video_draw_distance)
      : health   ? static_cast<rex::SettingBase&>(settings->cheat_health)
      : energy   ? static_cast<rex::SettingBase&>(settings->cheat_energy)
      : reload   ? static_cast<rex::SettingBase&>(settings->cheat_reload)
      : icons    ? static_cast<rex::SettingBase&>(settings->button_icons)
      : rate     ? static_cast<rex::SettingBase&>(settings->video_frame_rate)
      : smoothing ? static_cast<rex::SettingBase&>(settings->video_antialiasing)
      : upscaler  ? static_cast<rex::SettingBase&>(settings->video_upscaling)
      : upscaling ? static_cast<rex::SettingBase&>(settings->video_upscaling_quality)
      : vsync     ? static_cast<rex::SettingBase&>(settings->video_vsync)
      : view      ? static_cast<rex::SettingBase&>(settings->video_fov_degrees)
      : sharpening ? static_cast<rex::SettingBase&>(settings->video_sharpening)
      : ray_shadows ? static_cast<rex::SettingBase&>(settings->video_sun_shadows)
      : reflections ? static_cast<rex::SettingBase&>(settings->video_reflections)
      : lighting  ? static_cast<rex::SettingBase&>(settings->video_enhanced_lighting)
      : ray_light ? static_cast<rex::SettingBase&>(settings->video_global_illumination)
      : ray_quality ? static_cast<rex::SettingBase&>(settings->video_ray_quality)
      : path_tracing ? static_cast<rex::SettingBase&>(settings->video_path_tracing)
      : hdr         ? static_cast<rex::SettingBase&>(settings->video_hdr)
      : hdr_paper   ? static_cast<rex::SettingBase&>(settings->video_hdr_paper_white)
      : hdr_peak    ? static_cast<rex::SettingBase&>(settings->video_hdr_peak)
      : hdr_shadows ? static_cast<rex::SettingBase&>(settings->video_hdr_shadows)
      : hdr_ui      ? static_cast<rex::SettingBase&>(settings->video_hdr_ui)
      : rays      ? static_cast<rex::SettingBase&>(settings->video_ray_tracing)
                 : static_cast<rex::SettingBase&>(settings->video_anisotropy);
  const auto index_of = [&](std::string_view text) {
    return resolution ? resolutions.IndexOf(text)
           : rate     ? frame_rates.IndexOf(text)
           : hdr_peak && text == "0"
               ? peaks.IndexOf(std::to_string(display.most >= 100 ? int(display.most + 0.5f) : 1000))
           : hdr_number ? numbers.IndexOf(text)
                      : IndexOf(choices, text);
  };
  if (verb == "count") return std::to_string(choices.size());
  if (verb == "stride") return std::to_string(rate || hdr_shadows ? held_direction::Stride() : 1);
  if (verb == "get") return std::to_string(index_of(setting.GetText()));
  if (verb == "default") return std::to_string(index_of(setting.GetDefaultText()));

  int index = -1;
  const std::string_view number = NextWord(request);
  std::from_chars(number.data(), number.data() + number.size(), index);
  if (index < 0 || index >= int(choices.size())) return "";
  const Choice& choice = choices[size_t(index)];
  if (verb == "label") return std::string(choice.label);

  // Holding left or right moves on, see held_direction.h.
  if ((view || rate || hdr_number) && verb == "preview") held_direction::Allow();

  // There is nothing to choose, and what was chosen stays for when it is on again.
  if (hdr && !display.on) return "1";

  // Most change at once, so the player sees them while choosing. These change without a
  // restart too, but only when they are set, because each change takes a moment.
  if (verb == "set" || (verb == "preview" && !when_set)) {
    if (index != index_of(setting.GetText())) {
      const std::string text(choice.value);
      const auto stored =
          resolution ? settings->video_resolution.Set(rex::SettingLayer::kRuntime, text)
          : shape    ? settings->video_shape.Set(rex::SettingLayer::kRuntime, text)
          : shadows  ? settings->video_shadows.Set(rex::SettingLayer::kRuntime, text)
          : distance ? settings->video_draw_distance.Set(rex::SettingLayer::kRuntime, text)
          : health   ? settings->cheat_health.Set(rex::SettingLayer::kRuntime, index == 1)
          : energy   ? settings->cheat_energy.Set(rex::SettingLayer::kRuntime, index == 1)
          : reload   ? settings->cheat_reload.Set(rex::SettingLayer::kRuntime, index == 1)
          : icons    ? settings->button_icons.Set(rex::SettingLayer::kRuntime, text)
          : rate     ? settings->video_frame_rate.Set(rex::SettingLayer::kRuntime, text)
          : smoothing ? settings->video_antialiasing.Set(rex::SettingLayer::kRuntime, text)
          : upscaler  ? settings->video_upscaling.Set(rex::SettingLayer::kRuntime, text)
          : upscaling ? settings->video_upscaling_quality.Set(rex::SettingLayer::kRuntime, text)
          : vsync     ? settings->video_vsync.Set(rex::SettingLayer::kRuntime, index == 1)
          : view      ? settings->video_fov_degrees.Set(rex::SettingLayer::kRuntime,
                                                          rex::i32(std::stoi(text)))
          : sharpening ? settings->video_sharpening.Set(rex::SettingLayer::kRuntime, text)
          : ray_shadows ? settings->video_sun_shadows.Set(rex::SettingLayer::kRuntime, text)
          : reflections ? settings->video_reflections.Set(rex::SettingLayer::kRuntime, text)
          : lighting  ? settings->video_enhanced_lighting.Set(rex::SettingLayer::kRuntime, text)
          : ray_light ? settings->video_global_illumination.Set(rex::SettingLayer::kRuntime, text)
          : ray_quality ? settings->video_ray_quality.Set(rex::SettingLayer::kRuntime, text)
          : path_tracing ? settings->video_path_tracing.Set(rex::SettingLayer::kRuntime, text)
          : hdr         ? settings->video_hdr.Set(rex::SettingLayer::kRuntime, text)
          : hdr_paper   ? settings->video_hdr_paper_white.Set(rex::SettingLayer::kRuntime,
                                                              rex::i32(std::stoi(text)))
          : hdr_peak    ? settings->video_hdr_peak.Set(rex::SettingLayer::kRuntime,
                                                       rex::i32(std::stoi(text)))
          : hdr_shadows ? settings->video_hdr_shadows.Set(rex::SettingLayer::kRuntime,
                                                          rex::i32(std::stoi(text)))
          : hdr_ui      ? settings->video_hdr_ui.Set(rex::SettingLayer::kRuntime,
                                                     rex::i32(std::stoi(text)))
          : rays      ? settings->video_ray_tracing.Set(rex::SettingLayer::kRuntime, text)
                     : settings->video_anisotropy.Set(rex::SettingLayer::kRuntime,
                                                      rex::i32(std::stoi(text)));
      if (!stored) {
        REXLOG_WARN("IronMan: {} not changed, {}", row, stored.error().message);
        return "0";
      }
      if (distance) draw_distance = index;
      if (shadows) shadow_scale = 1 << index;
      if (icons) ShowPlayStationIcons(index == 1);
      if (rate) SetFrameRate(text);
      if (shape) SetShape(text);
      if (setting.IsRestartPending()) restart_notice = true;
    }
    if (verb == "set") {
      REXLOG_INFO("IronMan: settings menu set {} to {}", row, choice.value);
      Save();
    }
  }
  return "1";
}

// ---- Guest strings ----------------------------------------------------------

// One string table entry for each label, in the form the title's table holds:
// two header words, the distance to the text, the id hash, the length, the text.
// The labels of the suits of the player come after the others.
uint32_t LabelEntry(uint8_t* base, size_t index) {
  static std::mutex mutex;
  static std::vector<uint32_t> entries;
  std::lock_guard lock(mutex);
  if (entries.size() <= index) entries.resize(index + 1);
  if (!entries[index]) {
    const bool own = index < kLabels.size();
    const std::string id = own ? "" : "sPC_MOD_" + std::to_string(index - kLabels.size());
    const Label label =
        own ? kLabels[index] : Label{id, SuitMods()[index - kLabels.size()].description};
    const uint32_t entry = Allocate(uint32_t(label.text.size()) + 32);
    if (!entry) return 0;
    Store(base, entry, 0);
    Store(base, entry + 4, 4);
    Store(base, entry + 8, 8);
    Store(base, entry + 12, HashStringId(label.id));
    Store(base, entry + 16, uint32_t(label.text.size()));
    std::memcpy(Host(base, entry + 20), label.text.data(), label.text.size());
    std::memset(Host(base, entry + 20) + label.text.size(), 0, 4);
    entries[index] = entry;
  }
  return entries[index];
}

// ---- Scripts ----------------------------------------------------------------

struct GuestText {
  uint32_t address = 0, size = 0;
};

// Returns the edited script in guest memory, or nothing to compile the
// original. A package loads again with every level, so the copy is kept.
GuestText EditedScript(uint8_t* base, std::string_view source) {
  size_t index = 0;
  while (index < kScripts.size() && !source.starts_with(kScripts[index].start)) ++index;
  if (index == kScripts.size()) return {};
  static std::mutex mutex;
  static std::array<GuestText, kScripts.size()> copies{};
  static std::array<bool, kScripts.size()> tried{};
  std::lock_guard lock(mutex);
  if (tried[index]) return copies[index];
  tried[index] = true;
  const Script& script = kScripts[index];
  auto text = EditScript(script, source);
  if (text && controls::menu_input.load().lock()) {
    const int layouts = controls::AttachArchiveLayout(script.start, *text);
    if (layouts >= 0) REXLOG_INFO("IronMan: KBM09 {} archive layout hooks={}", script.start, layouts);
    const int hooks = controls::AttachMenuInput(script.start, *text);
    if(script.start=="local PauseMenu = {")
      REXLOG_INFO("IronMan: KBM09 pause focus={}",text->find("self.pcFocusMethod = ")!=text->npos?"native":"states");
    if (hooks >= 0) REXLOG_INFO("IronMan: KBM09 {} input handlers={}", script.start, hooks);
  }
  const uint32_t address = text ? Allocate(uint32_t(text->size()) + 1) : 0;
  if (!address) {
    REXLOG_WARN("IronMan: script '{}' {}", script.start,
                text ? "has no memory" : "is not the expected one, left as it is");
    return {};
  }
  std::memcpy(Host(base, address), text->c_str(), text->size() + 1);
  copies[index] = {address, uint32_t(text->size())};
  REXLOG_INFO("IronMan: script '{}' changed", script.start);
  return copies[index];
}

}  // namespace

void AddVideoMenu(GameSettings& settings, rex::gpu::GraphicsSettings& graphics) {
  graphics_settings = &graphics;
  SetFrameRate(settings.video_frame_rate.Get());
  ShowPlayStationIcons(settings.button_icons.Get() == "playstation");
  game_settings.store(&settings, std::memory_order_release);
}

int ShadowMapScale() {
  int value = shadow_scale.load(std::memory_order_relaxed);
  if (!value) {
    const GameSettings* settings = game_settings.load(std::memory_order_acquire);
    if (!settings) return 1;
    value = 1 << IndexOf(kDetail, settings->video_shadows.Get());
    shadow_scale = value;
  }
  return value;
}

int DrawDistance() {
  int value = draw_distance.load(std::memory_order_relaxed);
  if (value < 0) {
    const GameSettings* settings = game_settings.load(std::memory_order_acquire);
    if (!settings) return 0;
    value = IndexOf(kDetail, settings->video_draw_distance.Get());
    draw_distance = value;
  }
  return value;
}

}  // namespace ironman

// lua_load(L, reader, data, name). Every script in a package comes through one
// of the title's two string readers, whose data is {text, size}.
extern "C" REX_FUNC(__imp__sub_82114660);
REX_HOOK_RAW(sub_82114660) {
  const uint32_t reader = ctx.r4.u32, data = ctx.r5.u32;
  if ((reader == 0x821122C8 || reader == 0x82115ED0) && data) {
    const uint32_t text = ironman::Load(base, data), size = ironman::Load(base, data + 4);
    if (text && size) {
      const auto edited = ironman::EditedScript(
          base, std::string_view(ironman::Host(base, text), size));
      if (edited.address) {
        ironman::Store(base, data, edited.address);
        ironman::Store(base, data + 4, edited.size);
      }
    }
  }
  __imp__sub_82114660(ctx, base);
}

// Finds an entry by id hash. The title asks its string tables last, so an id it
// does not have ends here with no result.
extern "C" REX_FUNC(__imp__sub_822715C8);
REX_HOOK_RAW(sub_822715C8) {
  const uint32_t id = ctx.r4.u32;
  __imp__sub_822715C8(ctx, base);
  if (ctx.r3.u32) return;
  static const auto hashes = [] {
    std::vector<uint32_t> out;
    for (const auto& label : ironman::kLabels) out.push_back(ironman::HashStringId(label.id));
    for (size_t i = 0; i < ironman::SuitMods().size(); ++i)
      out.push_back(ironman::HashStringId("sPC_MOD_" + std::to_string(i)));
    return out;
  }();
  for (size_t i = 0; i < hashes.size(); ++i) {
    if (hashes[i] == id) {
      ctx.r3.u64 = ironman::LabelEntry(base, i);
      return;
    }
  }
}

// snprintf(text, size, format, ...). The player's thrusters are effects with
// names made from the suit's thruster type, and the call is the one that makes
// them. Titanium Man gets the ones that he has as a boss, which the title puts on
// the same four points.
extern "C" REX_FUNC(__imp__sub_8210F9C8);
REX_HOOK_RAW(sub_8210F9C8) {
  const bool thruster = uint32_t(ctx.lr) == 0x822BAE74 && ironman::titanium_worn;
  const uint32_t text = ctx.r3.u32, size = ctx.r4.u32, part = ctx.r7.u32, level = ctx.r8.u32;
  __imp__sub_8210F9C8(ctx, base);
  if (!thruster || !text || !part) return;
  const bool hand = *ironman::Host(base, part) == 'H';
  const std::string name = std::string("TitaniumMan_Thruster_Default_") +
                           (hand ? "Hand" : "Foot") + "_Level" + std::to_string(level) + "_VFX";
  if (level < 1 || level > 5 || name.size() >= size) return;
  std::memcpy(ironman::Host(base, text), name.c_str(), name.size() + 1);
  ctx.r3.u64 = name.size();
}

// lua_pushstring(L, text).
extern "C" REX_FUNC(sub_82113E40);

// stringTable.lookup(id), a Lua C function. It is also the way the edited
// scripts reach the host. No id of the title starts with "pcvideo:".
extern "C" REX_FUNC(__imp__sub_821FA298);
REX_HOOK_RAW(sub_821FA298) {
  constexpr std::string_view kRequest = ironman::video_menu::kRequest;
  const uint32_t lua = ctx.r3.u32;
  const uint32_t top = ironman::Load(base, lua + 8), arguments = ironman::Load(base, lua + 12);
  // A value is {payload, type}. Type 4 is a string: a 16-byte header with the
  // length at +12, then the text.
  if (top == arguments + 8 && ironman::Load(base, arguments + 4) == 4) {
    const uint32_t string = ironman::Load(base, arguments);
    const std::string_view text(ironman::Host(base, string + 16),
                                ironman::Load(base, string + 12));
    if (text.starts_with(kRequest)) {
      const std::string answer = ironman::Answer(text.substr(kRequest.size()));
      // Lua copies the text at once, so one buffer for each thread is enough.
      static thread_local uint32_t buffer = 0;
      if (!buffer) buffer = ironman::Allocate(64);
      const size_t size = buffer ? std::min<size_t>(answer.size(), 63) : 0;
      if (buffer) {
        char* out = ironman::Host(base, buffer);
        std::memcpy(out, answer.data(), size);
        out[size] = 0;
      }
      ctx.r3.u64 = lua;
      ctx.r4.u64 = buffer;
      sub_82113E40(ctx, base);
      ctx.r3.s64 = 1;
      return;
    }
  }
  __imp__sub_821FA298(ctx, base);
}
