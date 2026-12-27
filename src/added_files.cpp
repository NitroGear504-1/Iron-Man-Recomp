// SPDX-License-Identifier: GPL-3.0-only
#include "added_files.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <rex/filesystem/file_system.h>
#include <rex/logging/log_category.h>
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

std::atomic<bool> ultimate_suit{false}, ultimate_film{false};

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

// Leaves the suit and its film in `to`, or throws.
void Convert(const fs::path& ps3, const fs::path& game, const fs::path& to) {
  const std::string stamp = "version " + std::to_string(kSuitConverterVersion) + "\nsuit " +
                            Describe(ps3 / kSuit) + "\nfilm " + Describe(ps3 / kFilm) +
                            "\nmodel " + Describe(game / kModel) + "\n";
  if (IsFile(to / kSuit) && IsFile(ps3 / kFilm) == IsFile(to / kFilm)) {
    std::ifstream file(to / kStamp, std::ios::binary);
    if (std::string(std::istreambuf_iterator<char>(file), {}) == stamp) return;
  }
  if (!IsFile(game / kModel)) throw std::runtime_error("the game has no IronMan_TinCan.pkg");
  const auto start = std::chrono::steady_clock::now();
  fs::create_directories(to);
  // The stamp goes first and comes back last, so a half-written suit is not used.
  fs::remove(to / kStamp);
  fs::remove(to / kFilm);
  const std::vector<uint8_t> suit =
      ConvertSuit(Read(ps3 / kSuit), "Ultimate", Read(game / kModel), "TinCan");
  std::ofstream package(to / kSuit, std::ios::binary | std::ios::trunc);
  package.write(reinterpret_cast<const char*>(suit.data()), std::streamsize(suit.size()));
  package.close();
  if (!package) throw std::runtime_error("the converted suit cannot be written");
  if (IsFile(ps3 / kFilm)) fs::copy_file(ps3 / kFilm, to / kFilm);
  std::ofstream(to / kStamp, std::ios::binary | std::ios::trunc) << stamp;
  REXLOG_INFO("IronMan: Ultimate suit converted in {} ms",
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - start)
                  .count());
}

}  // namespace

void AddFiles(rex::filesystem::IFileSystem& files) {
  ultimate_suit = ultimate_film = false;
  const fs::path ps3 = Folder("IRONMAN_PS3_FILES"), game = Folder("IRONMAN_GAME_FILES"),
                 added = Folder("IRONMAN_ADDED_FILES");
  if (ps3.empty() || game.empty() || added.empty()) return;
  if (!IsFile(ps3 / kSuit)) {
    REXLOG_INFO("IronMan: no {} in the ps3-files folder, Ultimate suit off", kSuit);
    return;
  }
  try {
    Convert(ps3, game, added);
  } catch (const std::exception& error) {
    REXLOG_WARN("IronMan: Ultimate suit off, {} was not converted: {}", kSuit, error.what());
    return;
  }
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
  ultimate_film = IsFile(added / kFilm);
  ultimate_suit = true;
  REXLOG_INFO("IronMan: Ultimate suit on, {} film", ultimate_film ? "with" : "without");
}

bool HasUltimateSuit() { return ultimate_suit; }
bool HasUltimateFilm() { return ultimate_film; }

}  // namespace ironman
