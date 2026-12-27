// SPDX-FileCopyrightText: Copyright (C) 2026 NitroGear504
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/cli.h>

namespace ironman {

// What scripts/Launch.ps1 would have given the game, read from a text file.
struct LaunchSettings {
  std::vector<std::pair<std::string, std::string>> environment;
  std::vector<std::string> arguments;
};

// Lines are "env NAME=VALUE", "arg --name=value", blank or a # comment. {app}
// stands for the folder of the executable and {game} for the game files.
// Everything else is skipped.
LaunchSettings ParseLaunchSettings(std::string_view text, std::string_view app,
                                   std::string_view game);

// The folder with the game files, from the text of disc_path.txt. The first line
// that is not blank or a # comment counts. A path without a drive starts at the
// folder of the executable, so it stays right when that folder is moved. Without
// a path it is the folder named game.
std::filesystem::path ParseDiscPath(std::string_view text, const std::filesystem::path& app);

// The portable build has IronMan.launch next to the executable and is started
// directly. This applies that file and returns the command line to use, or
// nothing after telling the player what is missing. In every other case, such as
// a start through Launch.ps1, the command line comes back unchanged.
std::optional<rex::CLIArgList> PreparePortable(const rex::CLIArgList& args);

}  // namespace ironman
