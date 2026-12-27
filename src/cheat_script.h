// SPDX-License-Identifier: GPL-3.0-only
// Settings > Cheats, in the front end and in the pause menu, with Unlimited Health
// and Unlimited Energy.
// The title's menu flow has a fixed set of pages, so this one is the Video page
// with other rows: _G.PC_cheatsPage tells which of the two was chosen. The rows are
// "PC/" ones, see video_menu_script.h.
#pragma once

#include <array>

#include "script_edit.h"

namespace ironman::cheats {

inline constexpr std::array<Label, 3> kLabels = {{
    {"sPC_CHEATS", "CHEATS"},
    {"sPC_CHEAT_HEALTH", "UNLIMITED HEALTH"},
    {"sPC_CHEAT_ENERGY", "UNLIMITED ENERGY"},
}};

// The list of settings in the front end. It is the main menu's too, which has six
// rows, so the sixth row and the animations to and from it are there.
inline constexpr std::array kFrontEndList = {
    Edit{R"lua(						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
)lua",
         R"lua(						_G.PC_cheatsPage = false
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
					elseif self.currentMenuItem == 6 then
						_G.PC_cheatsPage = true
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
)lua"},
    // The arrow that points down goes away at the last row.
    Edit{"		elseif self.nextMenuItem == CONTROLLER_MAP then\n",
         "		elseif self.nextMenuItem == 6 then\n"},
};

inline constexpr std::array kFrontEndMenu = {
    Edit{R"lua(			self.secondaryMenuChild.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
		end
)lua",
         R"lua(			self.secondaryMenuChild.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
		end
		self.secondaryMenuChild.properties.ButtonName6 = "sPC_CHEATS"
)lua"},
    Edit{R"lua(			elseif screenID == self.SCREENS.SettingsVideo then
)lua",
         R"lua(			elseif screenID == self.SCREENS.SettingsVideo and _G.PC_cheatsPage then
				self.settingsCalloutChild.properties.ButtonName1 = "sPC_CHEAT_HEALTH"
				self.settingsCalloutChild.properties.ButtonName2 = "sPC_CHEAT_ENERGY"
				self.settingsCalloutChild.properties.ButtonName3 = "sUI_GLOBALS_Empty"
				self.settingsCalloutChild.properties.ButtonName4 = "sUI_GLOBALS_Empty"
				self.settingsCalloutChild.self.menuItem1Child:SetSettingsWidget("PC/Health")
				self.settingsCalloutChild.self.menuItem2Child:SetSettingsWidget("PC/Energy")
				self.settingsCalloutChild:findChild("settings_brightness").properties.Position = vector2.new(640,-1000)

			elseif screenID == self.SCREENS.SettingsVideo then
)lua"},
};

// The pause menu has five rows, and four settings on the Xbox 360.
inline constexpr std::array kPauseMenu = {
    Edit{R"lua(			for i = 1, 4 do
				self.settingsMenu.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
)lua",
         R"lua(			for i = 1, 5 do
				self.settingsMenu.properties["ButtonName" .. i] = i == 5 and "sPC_CHEATS" or "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
)lua"},
    Edit{R"lua(		self.settingsMenu:findChild("menuItem5").self.active = false
		self.settingsMenu:findChild("menuItem5").self:DisableMenuItem()
)lua",
         ""},
};

inline constexpr std::array kPauseList = {
    Edit{R"lua(					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua",
         R"lua(					_G.PC_cheatsPage = false
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua"},
    Edit{R"lua(					if _G.director.self.ProfileMgr.self:CanChangeDevice()then
						_G.director.self.sidecarMgr.self.flow:FlowShowDeviceSelection()
					end
)lua",
         R"lua(					_G.PC_cheatsPage = true
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua"},
    // Back in the list, the row of the page is selected.
    Edit{R"lua(				else
					self:SetMenuItem(self.prevScreenType - 1)
)lua",
         R"lua(				elseif _G.PC_cheatsPage and self.prevScreenType == self.pauseParent.self.SCREENS.PauseSettingsVideo then
					self:SetMenuItem(5)
				else
					self:SetMenuItem(self.prevScreenType - 1)
)lua"},
};

// Hits still push and stagger the player, but take no health. What other ways
// there are to lose it, and all energy, are made up for in each frame. Nothing is
// given back while the player is dead, so that a scripted death goes on.
inline constexpr std::array kBody = {
    Edit{"			local damage = _G:DifficultyModifyDamage(params.damage)\n",
         "			local damage = self:PC_Cheat( \"Health\" ) and 0 or _G:DifficultyModifyDamage(params.damage)\n"},
    Edit{R"lua(function IronManBody:OnIronManBody_MainTick( event )
)lua",
         R"lua(function IronManBody:PC_Cheat( name )
	return stringTable.lookup("pcvideo:cheat " .. name) == "1"
end

function IronManBody:OnIronManBody_MainTick( event )
	if self.aiHook.health > 0 then
		local most = self.__entity.properties
		if self.aiHook.health < most.HealthMax and self:PC_Cheat( "Health" ) then
			self.aiHook.health = most.HealthMax
		end
		if self.aiHook.energy < most.EnergyMax and self:PC_Cheat( "Energy" ) then
			self.aiHook.energy = most.EnergyMax
		end
	end
)lua"},
};

}  // namespace ironman::cheats
