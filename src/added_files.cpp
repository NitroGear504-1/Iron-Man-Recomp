// SPDX-License-Identifier: GPL-3.0-only
#include "added_files.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <rex/filesystem/file_system.h>
#include <rex/logging/log_category.h>
#include <rex/platform/file.h>
#include <rex/platform/process.h>
#include <rex/string/text.h>

#include "suit_converter.h"

namespace ironman {
namespace {

namespace fs = std::filesystem;

// d:\ of the title, and a folder in it that no disc has.
constexpr const char* kFolder = "\\Device\\Harddisk0\\Partition1\\pc";
constexpr const char* kDevice = "\\Device\\IronManAdded";

constexpr const char* kSuit = "IronMan_Ultimate.pkg";
constexpr const char* kFilm = "Evolution_Suit_Ultimate.sfd";
constexpr const char* kModel = "IronMan_TinCan.pkg";
constexpr const char* kStamp = "IronMan_Ultimate.txt";

// The bosses, made from the level packages of the title itself.
struct BossSuit {
  Boss boss;
  const char *name, *level, *suit, *stamp;
  const char* model;  // The suit it is fitted to, IronMan_<model>.pkg.
};
constexpr BossSuit kBosses[] = {
    {Boss::kIronMonger, "Iron Monger", "DVD_IronMonger.pkg", "IronMan_Monger.pkg",
     "IronMan_Monger.txt", "HulkBuster"},
    {Boss::kTitaniumMan, "Titanium Man", "DVD_StarkIndustriesBattle.pkg", "IronMan_Titanium.pkg",
     "IronMan_Titanium.txt", "TinCan"},
};

// What the player's own film and picture of a suit in the menu are called, after
// EvolutionSuit_, or Evolution_Suit_ like those of the title. The title has films
// of its own for most suits. The others show that of another one.
struct SuitNames {
  std::string_view suit;  // Its name in the scripts.
  const char* name;
  bool has_film;
};
constexpr SuitNames kSuitNames[] = {
    {"defaultsuit", "Default", true},     {"flightsuit", "Flight", true},
    {"classicsuit", "Classic", true},     {"tinsuit", "TinCans", true},
    {"extremissuit", "Extremis", true},   {"hulksuit", "Hulkbuster", true},
    {"silversuit", "SilverCenturion", true}, {"ultimatesuit", "Ultimate", true},
    {"escapesuit", "Escape", false},      {"mongersuit", "Monger", false},
    {"titaniumsuit", "Titanium", false},
};
// These do not change after AddFiles.
std::string suit_films[std::size(kSuitNames)];
fs::path suit_pictures[std::size(kSuitNames)];

std::atomic<bool> ultimate_suit{false}, ultimate_film{false};
std::atomic<bool> boss_suits[2]{};
std::vector<AddedSuitMod> suit_mods;

fs::path Folder(const char* variable) {
  return rex::string::to_path(rex::platform::GetEnvironmentValue(variable).value_or(""));
}

bool IsFile(const fs::path& path) {
  std::error_code ignored;
  return fs::is_regular_file(path, ignored);
}

std::vector<uint8_t> Read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  std::vector<uint8_t> data(size_t(fs::file_size(path)));
  if (!file.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size())))
    throw std::runtime_error("a file cannot be read");
  return data;
}

// Tells one version of a file from another.
std::string Describe(const fs::path& path) {
  if (!IsFile(path)) return "none";
  return std::to_string(fs::file_size(path)) + "/" +
         std::to_string(fs::last_write_time(path).time_since_epoch().count());
}

bool HasStamp(const fs::path& file, const std::string& stamp) {
  std::ifstream in(file, std::ios::binary);
  return in && std::string(std::istreambuf_iterator<char>(in), {}) == stamp;
}

void Write(const fs::path& path, const std::vector<uint8_t>& data) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  file.close();
  if (!file) throw std::runtime_error("the converted suit cannot be written");
}

int64_t Milliseconds(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                               start)
      .count();
}

// Leaves the suit and its film in `to`, or throws.
void Convert(const fs::path& ps3, const fs::path& game, const fs::path& to) {
  const std::string stamp = "version " + std::to_string(kSuitConverterVersion) + "\nsuit " +
                            Describe(ps3 / kSuit) + "\nfilm " + Describe(ps3 / kFilm) +
                            "\nmodel " + Describe(game / kModel) + "\n";
  if (IsFile(to / kSuit) && IsFile(ps3 / kFilm) == IsFile(to / kFilm) &&
      HasStamp(to / kStamp, stamp))
    return;
  if (!IsFile(game / kModel)) throw std::runtime_error("the game has no IronMan_TinCan.pkg");
  const auto start = std::chrono::steady_clock::now();
  fs::create_directories(to);
  // The stamp goes first and comes back last, so a half-written suit is not used.
  fs::remove(to / kStamp);
  fs::remove(to / kFilm);
  Write(to / kSuit, ConvertSuit(Read(ps3 / kSuit), "Ultimate", Read(game / kModel), "TinCan"));
  if (IsFile(ps3 / kFilm)) fs::copy_file(ps3 / kFilm, to / kFilm);
  std::ofstream(to / kStamp, std::ios::binary | std::ios::trunc) << stamp;
  REXLOG_INFO("IronMan: Ultimate suit converted in {} ms", Milliseconds(start));
}

void Convert(const BossSuit& suit, const fs::path& game, const fs::path& to) {
  const std::string model = std::string("IronMan_") + suit.model + ".pkg";
  const std::string stamp = "version " + std::to_string(kBossConverterVersion) + "\nlevel " +
                            Describe(game / suit.level) + "\nmodel " +
                            Describe(game / model) + "\n";
  if (IsFile(to / suit.suit) && HasStamp(to / suit.stamp, stamp)) return;
  for (const std::string& file : {std::string(suit.level), model})
    if (!IsFile(game / file)) throw std::runtime_error("the game has no " + file);
  const auto start = std::chrono::steady_clock::now();
  fs::create_directories(to);
  fs::remove(to / suit.stamp);
  Write(to / suit.suit,
        ConvertBoss(Read(game / suit.level), suit.boss, Read(game / model), suit.model));
  std::ofstream(to / suit.stamp, std::ios::binary | std::ios::trunc) << stamp;
  REXLOG_INFO("IronMan: {} suit made in {} ms", suit.name, Milliseconds(start));
}

// The name of a file of a mod. One that the title could not open goes into a copy
// with a plain name.
std::string PlainFile(const fs::path& file, const fs::path& copies, const std::string& plain) {
  const std::string name = rex::string::PathToUTF8(file.filename());
  if (IsPlainName(name)) return name;
  const std::string stamp = name + " " + Describe(file) + "\n";
  if (!IsFile(copies / plain) || !HasStamp(copies / (plain + ".txt"), stamp)) {
    fs::create_directories(copies);
    fs::remove(copies / (plain + ".txt"));
    fs::copy_file(file, copies / plain, fs::copy_options::overwrite_existing);
    std::ofstream(copies / (plain + ".txt"), std::ios::binary | std::ios::trunc) << stamp;
  }
  return "pccopies\\" + plain;
}

// Each suit of the player has a folder of its own on d:, so that its name can be
// anything.
void AddSuitMods(rex::filesystem::IFileSystem& files, const fs::path& game, const fs::path& added) {
  suit_mods.clear();
  fs::path own = Folder("IRONMAN_SUITS");
  if (own.empty()) own = rex::platform::GetExecutableFolder() / "Suits";
  std::vector<SuitMod> all;
  std::error_code ignored;
  for (const fs::path& suits : {own, game / "Suits"}) {
    if (suits != own && fs::equivalent(suits, own, ignored)) continue;
    const auto found = FindSuitMods(
        suits, game, [](const std::string& text) { REXLOG_WARN("IronMan: {}", text); });
    REXLOG_INFO("IronMan: {} suit(s) in {}", found.size(), rex::string::PathToUTF8(suits));
    for (const SuitMod& mod : found) {
      if (std::ranges::find(all, mod.folder, &SuitMod::folder) == all.end())
        all.push_back(mod);
      else
        REXLOG_WARN("IronMan: there are two suits in folders named {}, one is left out", mod.folder);
    }
  }
  const auto show = [&](const fs::path& folder, const std::string& device, const std::string& link) {
    rex::filesystem::MountEntry entry;
    entry.path = "\\Device\\" + device;
    entry.source = folder;
    if (auto mounted = files.Mount(entry); !mounted)
      throw std::runtime_error("not mounted, " + std::string(mounted.error().message));
    if (auto linked = files.Link("\\Device\\Harddisk0\\Partition1\\" + link, entry.path); !linked)
      throw std::runtime_error("not linked, " + std::string(linked.error().message));
  };
  bool copies_shown = false;
  int count = 0;
  for (const SuitMod& found : all) {
    try {
      AddedSuitMod mod{found, {}, {}};
      const std::string number = std::to_string(count++), here = "pcmod" + number;
      const fs::path copies = added / "suits";
      const auto place = [&](const fs::path& file, const char* extension) {
        const std::string name = PlainFile(file, copies, here + extension);
        const bool copied = name.starts_with("pccopies\\");
        if (copied && !copies_shown) {
          show(copies, "IronManModCopies", "pccopies");
          copies_shown = true;
        }
        return copied ? name : here + "\\" + name;
      };
      mod.title_package = place(mod.package, ".pkg");
      mod.title_package.resize(mod.title_package.size() - 4);
      mod.title_film = mod.film.empty() ? mod.game_film : place(mod.film, ".sfd");
      show(mod.package.parent_path(), "IronManMod" + number, here);
      REXLOG_INFO("IronMan: suit \"{}\" from Suits\\{}, made from {}, with {} {} {} {} {}, stats {} {} {} {} {}, ability {}",
                  mod.name, mod.folder, mod.base, mod.parts[0], mod.parts[1], mod.parts[2],
                  mod.parts[3], mod.parts[4], mod.stats[0], mod.stats[1], mod.stats[2],
                  mod.stats[3], mod.stats[4], mod.ability.empty() ? "of the armor" : mod.ability);
      suit_mods.push_back(std::move(mod));
    } catch (const std::exception& error) {
      REXLOG_WARN("IronMan: Suits\\{} left out: {}", found.folder, error.what());
    }
  }
}

}  // namespace

void AddFiles(rex::filesystem::IFileSystem& files) {
  ultimate_suit = ultimate_film = boss_suits[0] = boss_suits[1] = false;
  const fs::path ps3 = Folder("IRONMAN_PS3_FILES"), game = Folder("IRONMAN_GAME_FILES"),
                 added = Folder("IRONMAN_ADDED_FILES");
  if (game.empty() || added.empty()) return;
  AddSuitMods(files, game, added);
  for (size_t i = 0; i < std::size(kSuitNames); ++i) {
    const SuitNames& suit = kSuitNames[i];
    suit_films[i].clear();
    suit_pictures[i].clear();
    for (const char* start : {"EvolutionSuit_", "Evolution_Suit_"}) {
      const std::string name = std::string(start) + suit.name;
      if (!suit.has_film && suit_films[i].empty() && IsFile(game / (name + ".sfd")))
        suit_films[i] = name + ".sfd";
      if (suit_pictures[i].empty() && IsFile(game / (name + ".png")))
        suit_pictures[i] = game / (name + ".png");
    }
    if (!suit.has_film)
      REXLOG_INFO("IronMan: film of {} in the menu: {}", suit.suit,
                  suit_films[i].empty() ? "that of another suit" : suit_films[i]);
    if (!suit_pictures[i].empty())
      REXLOG_INFO("IronMan: picture of {} in the menu: {}", suit.suit,
                  rex::string::PathToUTF8(suit_pictures[i].filename()));
  }
  bool ultimate = false, bosses[2]{};
  if (ps3.empty() || !IsFile(ps3 / kSuit)) {
    REXLOG_INFO("IronMan: no {} in the ps3-files folder, Ultimate suit off", kSuit);
  } else {
    try {
      Convert(ps3, game, added);
      ultimate = true;
    } catch (const std::exception& error) {
      REXLOG_WARN("IronMan: Ultimate suit off, {} was not converted: {}", kSuit, error.what());
    }
  }
  for (size_t i = 0; i < 2; ++i) {
    try {
      Convert(kBosses[i], game, added);
      bosses[i] = true;
    } catch (const std::exception& error) {
      REXLOG_WARN("IronMan: {} suit off: {}", kBosses[i].name, error.what());
    }
  }
  if (!ultimate && !bosses[0] && !bosses[1]) return;
  rex::filesystem::MountEntry entry;
  entry.path = kDevice;
  entry.source = added;
  if (auto mounted = files.Mount(entry); !mounted) {
    REXLOG_WARN("IronMan: added files not mounted, {}", mounted.error().message);
    return;
  }
  if (auto linked = files.Link(kFolder, kDevice); !linked) {
    REXLOG_WARN("IronMan: added files not linked, {}", linked.error().message);
    return;
  }
  ultimate_film = ultimate && IsFile(added / kFilm);
  ultimate_suit = ultimate;
  for (size_t i = 0; i < 2; ++i) boss_suits[i] = bosses[i];
  if (ultimate)
    REXLOG_INFO("IronMan: Ultimate suit on, {} film", ultimate_film ? "with" : "without");
}

bool HasBossSuit(int boss) { return boss >= 0 && boss < 2 && boss_suits[boss]; }
std::string SuitFilmOf(std::string_view suit) {
  const auto found = std::ranges::find(kSuitNames, suit, &SuitNames::suit);
  return found == std::end(kSuitNames) ? "" : suit_films[found - kSuitNames];
}
fs::path SuitPictureOf(std::string_view suit) {
  const auto found = std::ranges::find(kSuitNames, suit, &SuitNames::suit);
  return found == std::end(kSuitNames) ? fs::path{} : suit_pictures[found - kSuitNames];
}
const std::vector<AddedSuitMod>& SuitMods() { return suit_mods; }
bool HasUltimateSuit() { return ultimate_suit; }
bool HasUltimateFilm() { return ultimate_film; }

}  // namespace ironman
