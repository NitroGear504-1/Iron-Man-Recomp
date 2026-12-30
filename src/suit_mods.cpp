// SPDX-License-Identifier: GPL-3.0-only
#include "suit_mods.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <system_error>

namespace ironman {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMostMods = 32, kLongestName = 40, kLongestText = 400;

std::string Utf8(const fs::path& path) {
  const std::u8string text = path.u8string();
  return {text.begin(), text.end()};
}

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out)
    if (c >= 'A' && c <= 'Z') c = char(c + 32);
  return out;
}

std::string_view Trim(std::string_view text) {
  constexpr std::string_view kSpace = " \t\r\n";
  const size_t first = text.find_first_not_of(kSpace);
  if (first == text.npos) return {};
  return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
}

// Does not cut a character of more than one byte in two.
std::string Shorten(std::string_view text, size_t size) {
  if (text.size() > size) {
    while (size && (uint8_t(text[size]) & 0xC0) == 0x80) --size;
    text = text.substr(0, size);
  }
  return std::string(Trim(text));
}

uint32_t U32(const std::string& data, size_t at) {
  if (at > data.size() || data.size() - at < 4) throw std::runtime_error("it is cut short");
  const auto byte = [&](size_t i) { return uint32_t(uint8_t(data[at + i])); };
  return byte(0) << 24 | byte(1) << 16 | byte(2) << 8 | byte(3);
}

std::string ReadPart(std::ifstream& file, uint64_t at, size_t size) {
  std::string data(size, '\0');
  file.clear();
  file.seekg(std::streamoff(at));
  file.read(data.data(), std::streamsize(size));
  data.resize(size_t(std::max<std::streamsize>(0, file.gcount())));
  return data;
}

bool HasExtension(const fs::path& path, std::string_view extension) {
  return Lower(Utf8(path.extension())) == extension;
}

std::vector<fs::path> List(const fs::path& folder, bool folders) {
  std::vector<fs::path> out;
  std::error_code error;
  for (fs::directory_iterator i(folder, error), end; !error && i != end; i.increment(error)) {
    std::error_code ignored;
    if (folders ? i->is_directory(ignored) : i->is_regular_file(ignored)) out.push_back(i->path());
  }
  std::ranges::sort(out, {}, [](const fs::path& path) { return Lower(Utf8(path.filename())); });
  return out;
}

// Without spaces, dashes and the like: "Silver Centurion" and "silver_centurion"
// are the same.
std::string Plain(std::string_view text) {
  std::string out;
  for (const char c : Lower(text))
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out += c;
  return out;
}

const SuitKind* KindByLabel(std::string_view text) {
  const std::string wanted = Plain(text);
  for (const SuitKind& kind : kSuitKinds)
    if (wanted == Plain(kind.label) || wanted == Plain(kind.key)) return &kind;
  return nullptr;
}

std::string ReadWhole(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  std::string text = ReadPart(file, 0, 65536);
  if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
  if (text.starts_with("\xFF\xFE")) {  // What some versions of Notepad call Unicode.
    std::string narrow;
    for (size_t i = 2; i + 1 < text.size(); i += 2) narrow += text[i + 1] ? '?' : text[i];
    return narrow;
  }
  return text;
}

template <typename Use>
void ForEachLine(std::string_view text, const Use& use) {
  for (size_t at = 0; at < text.size();) {
    const size_t end = std::min(text.find('\n', at), text.size());
    use(Trim(text.substr(at, end - at)));
    at = end + 1;
  }
}

using Warn = std::function<void(const std::string&)>;

// The first line with something in it is the name, the rest the description.
void ReadText(const fs::path& path, SuitMod& mod) {
  std::string name, description;
  ForEachLine(ReadWhole(path), [&](std::string_view line) {
    if (line.empty()) return;
    std::string& to = name.empty() ? name : description;
    if (!to.empty()) to += ' ';
    to += line;
  });
  if (!name.empty()) mod.name = Shorten(name, kLongestName);
  if (!description.empty()) mod.description = Shorten(description, kLongestText);
}

// Lines are "key = value", a [section], a comment after ; or #, or blank.
void ReadSettings(const fs::path& path, const fs::path& game, SuitMod& mod, const Warn& warn) {
  std::string all;
  int all_stats = 0;
  mod.parts.fill("");
  const std::string file = "Suits\\" + mod.folder + "\\" + Utf8(path.filename());
  ForEachLine(ReadWhole(path), [&](std::string_view line) {
    const size_t equals = line.find('=');
    if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') return;
    if (equals == line.npos) return warn(file + ": this line is not understood: " + std::string(line));
    const std::string key = Plain(line.substr(0, equals));
    std::string_view value = Trim(line.substr(equals + 1));
    if (value.size() > 1 && value.front() == '"' && value.back() == '"')
      value = value.substr(1, value.size() - 2);
    if (value.empty()) return;
    const auto wrong = [&](std::string_view what) {
      warn(file + ": \"" + std::string(value) + "\" is not " + std::string(what));
    };
    if (key == "film" || key == "movie" || key == "sfd") {
      const fs::path name = fs::path(std::u8string(value.begin(), value.end())).filename();
      std::error_code ignored;
      if (fs::is_regular_file(path.parent_path() / name, ignored)) {
        mod.film = path.parent_path() / name;
      } else if (IsPlainName(value) && fs::is_regular_file(game / name, ignored)) {
        mod.film.clear();
        mod.game_film = value;
      } else {
        wrong("a film in this folder or of the game");
      }
      return;
    }
    if (key == "ability" || key == "special" || key == "specialability") {
      const std::string ability = Plain(value);
      if (ability == "stealth" || ability == "chaff" || ability == "none")
        mod.ability = ability == "stealth" ? "Stealth" : ability == "chaff" ? "Chaff" : "None";
      else if (ability == "shield" || ability == "energyshield")
        mod.ability = "Shield";
      else
        wrong("an ability. There are Stealth, Chaff, Shield and None");
      return;
    }
    constexpr std::pair<std::string_view, int> kKeys[] = {
        {"armor", 0},           {"armour", 0},     {"repulsors", 1},     {"repulsor", 1},
        {"mainweapon", 1},      {"power", 2},      {"powersystem", 2},   {"powersystems", 2},
        {"powerplant", 2},      {"auxiliaryweapon", 3}, {"auxiliaryweapons", 3},
        {"specialweapon", 3},   {"thrusters", 4},  {"mobility", 4},      {"all", 5},
        {"stats", 5},           {"picture", 6}};
    const auto found = std::ranges::find(kKeys, std::string_view(key), &std::pair<std::string_view, int>::first);
    if (found == std::end(kKeys)) return warn(file + ": there is no setting " + std::string(Trim(line.substr(0, equals))));
    if (found->second < 6 && std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; })) {
      if (value.size() != 1 || value[0] < '1' || value[0] > '5') return wrong("from 1 to 5");
      (found->second == 5 ? all_stats : mod.stats[size_t(found->second)]) = value[0] - '0';
      return;
    }
    const SuitKind* kind = KindByLabel(value);
    if (!kind) return wrong(found->second == 6 ? "a suit of the game" : "a number from 1 to 5 or a suit of the game");
    if (found->second == 6) {
      mod.picture = kind->key;
    } else if (found->second == 5) {
      all = kind->key;
    } else {
      mod.parts[size_t(found->second)] = kind->key;
    }
  });
  for (std::string& part : mod.parts)
    if (part.empty()) part = all.empty() ? mod.base : all;
  for (int& number : mod.stats)
    if (!number) number = all_stats;
  // The speed of the flight is out of reach, so these are thrusters of the title
  // that have the number.
  if (const int wanted = mod.stats[4]; wanted && wanted != KindByLabel(mod.parts[4])->stats[4]) {
    constexpr std::string_view kThrusters[] = {"tinsuit", "classicsuit", "Base", "extremissuit", "flightsuit"};
    mod.parts[4] = kThrusters[wanted - 1];
  }
}

}  // namespace

double SuitScale(const SuitMod& mod, size_t part) {
  const SuitKind* kind = KindByLabel(mod.parts[part]);
  if (part == 4 || !mod.stats[part] || !kind) return 1;
  return std::pow(1.2, mod.stats[part] - kind->stats[part]);
}

bool IsPlainName(std::string_view name) {
  return !name.empty() && name.size() <= 42 && std::ranges::all_of(name, [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '-' || c == '.';
  });
}

std::string_view FindSuitKind(const fs::path& package) {
  std::ifstream file(package, std::ios::binary);
  if (!file) throw std::runtime_error("it cannot be read");
  const std::string head = ReadPart(file, 0, 0x20 + 28 * 64);
  const uint32_t count = U32(head, 0x1c);
  if (count < 2 || count > 64) throw std::runtime_error("it is not a package of this game");
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t kind = U32(head, 0x20 + 28 * i + 12);
    // The section with the textures and the model has 0 for the other console.
    if (kind >> 16 == 10 && (kind & 0xFFFF) != 6)
      throw std::runtime_error(
          "it is from the PlayStation 3 version, and only Xbox 360 packages can be used");
  }
  const uint32_t at = U32(head, 0x24), size = U32(head, 0x28);
  if (size > 64 << 20) throw std::runtime_error("it is not a package of this game");
  const std::string names = ReadPart(file, at, size);
  const uint32_t name_count = U32(names, 0);
  if (name_count > 100000) throw std::runtime_error("it is not a package of this game");
  std::set<std::string, std::less<>> all;
  for (uint32_t i = 0; i < name_count; ++i) {
    const size_t start = U32(names, 8 + 8 * size_t(i));
    if (start >= names.size()) throw std::runtime_error("it is damaged");
    all.emplace(names.c_str() + start);
  }
  for (const SuitKind& kind : kSuitKinds) {
    const auto has = [&](std::string_view part) {
      return all.contains("IronMan" + std::string(kind.package) + std::string(part));
    };
    if (has("Model") && has("Character") && has("Behavior") && has("Ragdoll")) return kind.key;
  }
  throw std::runtime_error("it has no suit in it");
}

std::vector<SuitMod> FindSuitMods(const fs::path& suits, const fs::path& game, const Warn& warn) {
  std::vector<SuitMod> out;
  for (const fs::path& folder : List(suits, true)) try {
    SuitMod mod;
    mod.folder = Utf8(folder.filename());
    if (mod.folder.starts_with('.') || mod.folder.starts_with('_')) continue;
    const std::string where = "Suits\\" + mod.folder;
    std::string reason = "there is no .pkg file in it";
    fs::path text, settings;
    for (const fs::path& file : List(folder, false)) {
      const std::string name = Utf8(file.filename());
      if (HasExtension(file, ".sfd") && mod.film.empty()) mod.film = file;
      if (HasExtension(file, ".ini") && settings.empty()) settings = file;
      if (HasExtension(file, ".txt") && text.empty() && !Lower(name).starts_with("readme")) text = file;
      if (!HasExtension(file, ".pkg")) continue;
      if (!mod.package.empty()) {
        warn(where + ": only one suit fits in a folder, " + name + " is left out");
        continue;
      }
      try {
        mod.base = FindSuitKind(file);
        mod.package = file;
      } catch (const std::exception& error) {
        reason = name + " cannot be used, " + error.what();
      }
    }
    if (mod.package.empty()) {
      warn(where + " is not a suit: " + reason);
      continue;
    }
    if (out.size() == kMostMods) {
      warn("there are more than " + std::to_string(kMostMods) + " suits in Suits, the rest is left out");
      break;
    }
    mod.picture = mod.base;
    mod.parts.fill(mod.base);
    mod.name = Shorten(mod.folder, kLongestName);
    if (!text.empty()) ReadText(text, mod);
    if (!settings.empty()) ReadSettings(settings, game, mod, warn);
    if (mod.description.empty()) mod.description = "A suit from the Suits folder.";
    out.push_back(std::move(mod));
  } catch (const std::exception& error) {  // Such as text that is no file name.
    warn("Suits\\" + Utf8(folder.filename()) + " cannot be read, " + error.what());
  }
  return out;
}

}  // namespace ironman
