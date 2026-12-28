// SPDX-License-Identifier: GPL-3.0-only
// Which files a level uses besides those that are read in full while it loads.
#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace ironman {

inline std::string Lower(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return out;
}

// `list` is CIS_<level>.pkg, in which the title names the sound banks and the cutscenes of
// the level. The package of the level comes first, since the thread that draws reads it.
// The cutscenes, which are the largest, come last.
inline std::vector<std::string> LevelFiles(std::string_view level, std::string_view list) {
  // The menu reads little, and no level is played in it.
  if (level.empty() || Lower(level) == "mainmenu") return {};
  std::vector<std::string> files{"DVD_" + std::string(level) + ".pkg"}, films;
  const auto add = [](std::vector<std::string>& to, std::string name) {
    if (std::ranges::find(to, name) == to.end()) to.push_back(std::move(name));
  };
  const auto part_of_name = [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.';
  };
  for (size_t at = 0; at < list.size();) {
    if (!part_of_name(list[at])) {
      ++at;
      continue;
    }
    const size_t start = at;
    while (at < list.size() && part_of_name(list[at])) ++at;
    const std::string_view name = list.substr(start, at - start);
    if (name.size() > 4 && name.ends_with(".sfd")) {
      add(films, std::string(name));
    } else if (name.size() > 4 && name.ends_with(".fsb")) {
      const std::string lower = Lower(name);
      // Played from the disk little by little, on another thread, and 250 MB together.
      if (lower == "music.fsb" || lower == "streaming_fx.fsb") continue;
      if (std::ranges::any_of(std::vector{"_french", "_german", "_italian", "_spanish"},
                              [&](const char* other) { return lower.find(other) != lower.npos; }))
        continue;
      add(files, std::string(name));
    }
  }
  files.insert(files.end(), films.begin(), films.end());
  return files;
}

}  // namespace ironman
