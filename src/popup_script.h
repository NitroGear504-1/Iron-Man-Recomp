// SPDX-License-Identifier: GPL-3.0-only
// The message box of the mission and suit screens, which also says that the game
// is saving. Its middle is cut to whole pixels of the title's own 1280 by 720, and
// ends 0.4 of one before the right side starts. That is a line as high as the box
// at 1440p and 4K, so the right side moves over to it.
#pragma once

#include <array>

#include "script_edit.h"

namespace ironman::popup {

inline constexpr std::array kBox = {
    Edit{R"lua(	self.canvasChild = self.__entity:findChild("Canvas")
)lua",
         R"lua(	self.canvasChild = self.__entity:findChild("Canvas")
	local frame = self.canvasChild:findChild("frame")
	local side = frame and frame:findChild("frameRight")
	if side then
		side.properties.Position = vector2.new(side.properties.Position.x - 0.42, side.properties.Position.y)
	end
)lua"},
};

inline constexpr std::array<Script, 3> kScripts = {{
    {"local UI_Global_popup ", {}},
    {"local UI_FrontEnd_popup ", {}},
    {"local Evolution_popup = {", kBox},
}};

}  // namespace ironman::popup
