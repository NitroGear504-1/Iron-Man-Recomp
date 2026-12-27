// SPDX-FileCopyrightText: Copyright (C) 2026 NitroGear504
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/cli.h>

namespace ironman {

// What scripts/Launch.ps1 would have given the game, read from a text file.
struct LaunchSettings {
  std::vector<std::pair<std::string, std::string>> environment;
  std::vector<std::string> arguments;
};

// Lines are "env NAME=VALUE", "arg --name=value", blank or a # comment. {app}
// stands for the folder of the game. Everything else is skipped.
LaunchSettings ParseLaunchSettings(std::string_view text, std::string_view app);

// The portable build has IronMan.launch next to the executable and is started
// directly. This applies that file and returns the command line to use, or
// nothing after telling the player what is missing. In every other case, such as
// a start through Launch.ps1, the command line comes back unchanged.
std::optional<rex::CLIArgList> PreparePortable(const rex::CLIArgList& args);

}  // namespace ironman
