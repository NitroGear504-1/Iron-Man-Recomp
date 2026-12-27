// SPDX-License-Identifier: GPL-3.0-only
// Makes a suit package of the PlayStation 3 disc usable by the Xbox 360 title.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ironman {

// Changes with every change of the output, so that older conversions are made
// again.
inline constexpr int kSuitConverterVersion = 1;

// `ps3` is the content of IronMan_<name>.pkg of the PlayStation 3 disc and
// `model` that of an Xbox 360 suit package, IronMan_<model_name>.pkg, with the
// same parts. The result has the layout of `model` and the suit of `ps3`.
// Throws std::runtime_error when a file is not what it should be.
std::vector<uint8_t> ConvertSuit(std::span<const uint8_t> ps3, std::string_view name,
                                 std::span<const uint8_t> model, std::string_view model_name);

}  // namespace ironman
