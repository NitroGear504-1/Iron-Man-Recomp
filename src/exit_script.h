// SPDX-License-Identifier: GPL-3.0-only
// "Exit to desktop", as the last row of the main menu and of the pause menu. Both ask first.
#pragma once

#include <array>

#include "script_edit.h"

namespace ironman::exit_menu {

inline constexpr std::array<Label, 4> kLabels = {{
    {"sPC_EXIT", "EXIT TO DESKTOP"},
    {"sPC_EXIT_ASK", "Exit to desktop?"},
    {"sPC_EXIT_ASK_MISSION", "Exit to desktop? All progress in this mission will be lost."},
    // The main menu describes the row that is selected, by its number.
    {"sUI_MAIN_MENU_MainMenu_ButtonDescription7", "Close the game and return to the desktop."},
}};

// The main menu has six rows, 38 apart, and moves all of them behind a fixed bar with one
// animation for each step, such as "5to6". For the seventh, the rows are put 38 higher in
// their group, which then makes the step of the sixth again. The first row would be over
// the logo there and is hidden. The list of settings is the same kind of menu, and has a
// seventh row too if it has Ray Tracing, see cheat_script.h.
inline constexpr std::array kMainMenu = {
    Edit{"		for i = 1, self.buttonGroup.numChildren do",
         "		self:PC_AddSeventh()\n		for i = 1, self.buttonGroup.numChildren do"},
    Edit{"			local stringID = self.__entity.properties[\"ButtonName\" .. i];\n",
         "			local stringID = i == 7 and stringTable.lookup(self.screenType == self.menuSystemParent.self.SCREENS.MainMenu and \"sPC_EXIT\" or \"sPC_CHEATS\") or self.__entity.properties[\"ButtonName\" .. i];\n"},
    Edit{R"lua(		if propValue == 1 then
			self.upArrow.properties.State = self.upArrow.properties.State
)lua",
         R"lua(		self:PC_ShowFirstRow(self.currentMenuItem ~= 7)
		if propValue == 1 then
			self.upArrow.properties.State = self.upArrow.properties.State
)lua"},
    Edit{"					elseif self.currentMenuItem == BONUS_FEATURES then\n",
         R"lua(					elseif self.currentMenuItem == 7 then
						wasHandled = true
						self.menuSystemParent.self:OpenPopup("sPC_EXIT_ASK", "sUI_GLOBALS_Empty", "sUI_GLOBALS_Empty", "sUI_GLOBAL_BUTTONS_YES", "sUI_GLOBAL_BUTTONS_NO", "sUI_GLOBALS_Empty", false)
						self.popup = 5

					elseif self.currentMenuItem == BONUS_FEATURES then
)lua"},
    Edit{"		elseif self.popup == 4 then\n",
         R"lua(		elseif self.popup == 5 then
			if pad:binaryChannelChanged( _G.AcceptKey ) == 1 then
				wasHandled = true
				self.allowInput = false
				stringTable.lookup("pcvideo:quit")
			elseif pad:binaryChannelChanged( _G.CancelKey ) == 1 then
				wasHandled = true
				self.menuSystemParent.self:ClosePopup()
				self.popup = 0
			end
		elseif self.popup == 4 then
)lua"},
    Edit{"		elseif self.nextMenuItem == BONUS_FEATURES then\n",
         "		elseif self.nextMenuItem == (self.pcSeventh and 7 or BONUS_FEATURES) then\n"},
    Edit{"	self.currentAnimation = self.currentMenuItem .. \"to\" .. self.nextMenuItem\n",
         R"lua(	self.currentAnimation = self.currentMenuItem .. "to" .. self.nextMenuItem
	if self.nextMenuItem == 7 then
		self.currentAnimation = "5to6"
		self:PC_PlaceRows(true, 55)
		self:PC_ShowFirstRow(false)
	elseif self.currentMenuItem == 7 then
		self.currentAnimation = "6to5"
	elseif self.pcRaised then
		self:PC_PlaceRows(false, 17)
	end
)lua"},
    Edit{"		self.currentMenuItem = self.nextMenuItem\n",
         "		self.currentMenuItem = self.nextMenuItem\n		self:PC_ShowFirstRow(self.currentMenuItem ~= 7)\n"},
    Edit{"function menu:ResetMenuItem()\n",
         R"lua(function menu:PC_AddSeventh()
	local screens = self.menuSystemParent.self.SCREENS
	if self.pcSeventh or not (self.screenType == screens.MainMenu or self.screenType == screens.SettingsMenu and DEVICE_SELECTOR == 7) then
		return
	end
	local row = _createEntity("menuTab", nil, "menutab7")
	if row then
		self.buttonGroup:addChild(row)
		row.properties.Size = vector2.new(330, 38)
		row.properties.Position = vector2.new(0, 167)
		row.self:EnableMenuItem()
		self.pcSeventh = true
	end
end

function menu:PC_PlaceRows(raised, groupY)
	self.pcRaised = raised
	for i = 1, 7 do
		self.buttonGroup:findChild("menutab" .. i).properties.Position = vector2.new(0, 38 * i - (raised and 137 or 99))
	end
	self.buttonGroup.properties.Position = vector2.new(165, groupY)
end

function menu:PC_ShowFirstRow(shown)
	if self.pcSeventh then
		self.buttonGroup:findChild("menutab1").properties.Color = shown and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
	end
end

function menu:ResetMenuItem()
	if self.pcRaised then
		self:PC_PlaceRows(false, 207)
	end
)lua"},
};

// The pause menu has four rows, 48 apart, and room for more.
inline constexpr std::array kPauseMenu = {
    Edit{"	self.numMenuItems = 4\n",
         R"lua(	self.numMenuItems = 4
	local row = _createEntity("PauseMenuItem", nil, "menuItem5")
	if row then
		self.__entity:addChild(row)
		row.properties.Size = vector2.new(500, 36)
		row.properties.Position = vector2.new(250, 210)
		row.properties.MenuItemText = "sPC_EXIT"
		row.properties.Enabled = 1
		row.properties.Color = SidecarUI_VISIBLE
		self.numMenuItems = 5
	end
)lua"},
    Edit{R"lua(				else
					UI_OpenPopup(pauseParent, "sUI_POPUPS_ReturnToMainMenu")lua",
         R"lua(				elseif self.currentSelection == 5 then
					UI_OpenPopup(pauseParent, "sPC_EXIT_ASK_MISSION", "sUI_GLOBALS_Empty", "sUI_GLOBALS_Empty", "sUI_GLOBAL_BUTTONS_YES", "sUI_GLOBAL_BUTTONS_NO", "sUI_GLOBALS_Empty")
					self.popup = 1
				else
					UI_OpenPopup(pauseParent, "sUI_POPUPS_ReturnToMainMenu")lua"},
    Edit{R"lua(	elseif self.popup == 1 then
		if pad:binaryChannelChanged( _G.AcceptKey  ) == 1 then
)lua",
         R"lua(	elseif self.popup == 1 then
		if self.currentSelection == 5 and pad:binaryChannelChanged( _G.AcceptKey  ) == 1 then
			wasHandled = true
			self.popup = 2
			stringTable.lookup("pcvideo:quit")
		elseif pad:binaryChannelChanged( _G.AcceptKey  ) == 1 then
)lua"},
};

inline constexpr std::array<Script, 1> kScripts = {{
    {"local PauseMenu = {", kPauseMenu},
}};

}  // namespace ironman::exit_menu
