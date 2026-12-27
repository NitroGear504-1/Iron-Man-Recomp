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

std::string ReplaceApp(std::string_view text, std::string_view app) {
  constexpr std::string_view kToken = "{app}";
  std::string out;
  for (size_t at = 0;;) {
    const size_t found = text.find(kToken, at);
    out += text.substr(at, found - at);
    if (found == std::string_view::npos)
      return out;
    out += app;
    at = found + kToken.size();
  }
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

LaunchSettings ParseLaunchSettings(std::string_view text, std::string_view app) {
  LaunchSettings out;
  if (text.starts_with("\xEF\xBB\xBF"))
    text.remove_prefix(3);
  while (!text.empty()) {
    const size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    if (line.ends_with('\r'))
      line.remove_suffix(1);
    if (line.starts_with("env ")) {
      line.remove_prefix(4);
      const size_t equals = line.find('=');
      if (equals != std::string_view::npos && equals != 0)
        out.environment.emplace_back(line.substr(0, equals),
                                     ReplaceApp(line.substr(equals + 1), app));
    } else if (line.starts_with("arg --")) {
      out.arguments.push_back(ReplaceApp(line.substr(4), app));
    }
  }
  return out;
}

std::optional<rex::CLIArgList> PreparePortable(const rex::CLIArgList& args) {
  // Launch.ps1 always sets this one.
  if (rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_OUTPUT"))
    return args;
  const fs::path app = rex::platform::GetExecutableFolder();
  std::ifstream file(app / "IronMan.launch", std::ios::binary);
  if (!file)
    return args;
  const std::string text{std::istreambuf_iterator<char>(file), {}};
  const LaunchSettings settings = ParseLaunchSettings(text, rex::string::PathToUTF8(app));

  std::error_code error;
  if (!fs::is_regular_file(app / "game" / "Default.xex", error)) {
    rex::ShowMessageBox(
        rex::MessageType::kError,
        std::format("The game files are missing.\n\nCopy your own extracted Xbox 360 game into this "
                    "folder, so that Default.xex is directly in it:\n\n{}",
                    rex::string::PathToUTF8(app / "game")));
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
