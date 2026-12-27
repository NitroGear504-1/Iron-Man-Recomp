// SPDX-FileCopyrightText: Copyright (C) 2026 NitroGear504
// SPDX-License-Identifier: GPL-3.0-only
#include "portable.h"

#include <format>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

#include <rex/platform/file.h>
#include <rex/platform/process.h>
#include <rex/string/text.h>

namespace ironman {
namespace {

namespace fs = std::filesystem;

std::string ReplaceAll(std::string text, std::string_view token, std::string_view value) {
  for (size_t at = 0; (at = text.find(token, at)) != std::string::npos; at += value.size())
    text.replace(at, token.size(), value);
  return text;
}

void SkipByteOrderMark(std::string_view& text) {
  if (text.starts_with("\xEF\xBB\xBF"))
    text.remove_prefix(3);
}

// Takes the next line out of the text, without its line ending.
std::string_view NextLine(std::string_view& text) {
  const size_t end = text.find('\n');
  std::string_view line = text.substr(0, end);
  text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
  if (line.ends_with('\r'))
    line.remove_suffix(1);
  return line;
}

std::string ReadFile(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}

// Keeps the logs of this run and of the one before it, so a report can still be
// made after the game was started again.
bool PrepareLogs(const fs::path& logs) {
  std::error_code error;
  fs::create_directories(logs, error);
  if (error)
    return false;
  const fs::path latest = logs / "latest", previous = logs / "previous";
  if (fs::exists(latest, error)) {
    fs::remove_all(previous, error);
    fs::rename(latest, previous, error);
  }
  fs::create_directories(latest, error);
  return !error;
}

}  // namespace

LaunchSettings ParseLaunchSettings(std::string_view text, std::string_view app,
                                   std::string_view game) {
  const auto fill = [&](std::string_view value) {
    return ReplaceAll(ReplaceAll(std::string(value), "{app}", app), "{game}", game);
  };
  LaunchSettings out;
  SkipByteOrderMark(text);
  while (!text.empty()) {
    std::string_view line = NextLine(text);
    if (line.starts_with("env ")) {
      line.remove_prefix(4);
      const size_t equals = line.find('=');
      if (equals != std::string_view::npos && equals != 0)
        out.environment.emplace_back(line.substr(0, equals), fill(line.substr(equals + 1)));
    } else if (line.starts_with("arg --")) {
      out.arguments.push_back(fill(line.substr(4)));
    }
  }
  return out;
}

fs::path ParseDiscPath(std::string_view text, const fs::path& app) {
  constexpr std::string_view kAround = " \t\"";
  SkipByteOrderMark(text);
  while (!text.empty()) {
    std::string_view line = NextLine(text);
    const size_t first = line.find_first_not_of(kAround);
    if (first == std::string_view::npos || line[first] == '#')
      continue;
    line = line.substr(first, line.find_last_not_of(kAround) - first + 1);
    // "\game" means the folder next to the executable, not one on the drive.
    // Two slashes start the name of another PC and stay.
    const auto slash = [](char c) { return c == '\\' || c == '/'; };
    if (slash(line[0]) && (line.size() == 1 || !slash(line[1])))
      line.remove_prefix(1);
    fs::path path = (app / rex::string::to_path(line)).lexically_normal();
    if (path.filename() == "Default.xex")
      path = path.parent_path();
    if (!path.has_filename())
      path = path.parent_path();
    return path;
  }
  return app / "game";
}

std::optional<rex::CLIArgList> PreparePortable(const rex::CLIArgList& args) {
  // Launch.ps1 always sets this one.
  if (rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_OUTPUT"))
    return args;
  const fs::path app = rex::platform::GetExecutableFolder();
  const std::string text = ReadFile(app / "IronMan.launch");
  if (text.empty())
    return args;
  const fs::path game = ParseDiscPath(ReadFile(app / "disc_path.txt"), app);
  const LaunchSettings settings = ParseLaunchSettings(
      text, rex::string::PathToUTF8(app), rex::string::PathToUTF8(game));

  std::error_code error;
  if (!fs::is_regular_file(game / "Default.xex", error)) {
    rex::ShowMessageBox(
        rex::MessageType::kError,
        std::format("The game files are missing.\n\nCopy your own extracted Xbox 360 game into this "
                    "folder, so that Default.xex is directly in it:\n\n{}\n\nTo use another folder, "
                    "change disc_path.txt next to IronMan.exe.",
                    rex::string::PathToUTF8(game)));
    return std::nullopt;
  }
  if (!PrepareLogs(app / "logs")) {
    rex::ShowMessageBox(
        rex::MessageType::kError,
        std::format("The game cannot write to its own folder, so it could not save.\n\nMove the "
                    "whole folder somewhere else, for example out of Program Files:\n\n{}",
                    rex::string::PathToUTF8(app)));
    return std::nullopt;
  }
  fs::current_path(app, error);

  for (const auto& [name, value] : settings.environment)
    rex::platform::SetEnvironmentValue(name, value);
  // What the player typed comes last, so it wins.
  std::vector<std::string> all = settings.arguments;
  const auto typed = args.GetAll();
  all.insert(all.end(), typed.begin(), typed.end());
  return rex::CLIArgList::Parse(all);
}

}  // namespace ironman
