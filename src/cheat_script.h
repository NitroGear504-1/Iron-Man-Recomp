// SPDX-License-Identifier: GPL-3.0-only
// Settings > Cheats, in the front end and in the pause menu, with Unlimited Health,
// Unlimited Energy and No Missile Reload.
// The rows are "PC/" ones, see video_menu_script.h. The lists of settings that lead to that
// page and to Settings > Graphics are here too.
#pragma once

#include <array>

#include "script_edit.h"

namespace ironman::cheats {

inline constexpr std::array<Label, 4> kLabels = {{
    {"sPC_CHEATS", "CHEATS"},
    {"sPC_CHEAT_HEALTH", "UNLIMITED HEALTH"},
    {"sPC_CHEAT_ENERGY", "UNLIMITED ENERGY"},
    {"sPC_CHEAT_RELOAD", "NO MISSILE RELOAD"},
}};

// The list of settings: Audio, Video, Graphics, Controls, Controller Map and Cheats. On the
// Xbox 360 the last one chooses the storage device, which a PC does not have.
#define IRONMAN_LIST_ROWS                                                                         \
  Edit{"CONTROLS			= 3\nCONTROLLER_MAP		= 4\nDEVICE_SELECTOR		= 5\n",                          \
       "CONTROLS			= 4\nCONTROLLER_MAP		= 5\nDEVICE_SELECTOR		= 6\n"}

// In the front end it is the main menu's too, which has six rows and the animations to and
// from them.
inline constexpr std::array kFrontEndList = {
    IRONMAN_LIST_ROWS,
    Edit{R"lua(						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
)lua",
         R"lua(						_G.PC_page = "Video"
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
					elseif self.currentMenuItem == 3 or self.currentMenuItem == 6 then
						_G.PC_page = self.currentMenuItem == 3 and "Graphics" or "Cheats"
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
)lua"},
    // The fifth row was the storage device, which could be missing.
    Edit{R"lua(				if _G.director.self.ProfileMgr.self:CanChangeDevice()then
					self:EnableMenuItem(SETTINGS)
				else
					self:DisableMenuItem(SETTINGS)
				end
)lua",
         "				self:EnableMenuItem(SETTINGS)\n"},
    // The arrow that points down goes away at the last row.
    Edit{"		elseif self.nextMenuItem == CONTROLLER_MAP then\n",
         "		elseif self.nextMenuItem == 6 then\n"},
};

inline constexpr std::array kFrontEndMenu = {
    Edit{R"lua(			self.secondaryMenuChild.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
		end
)lua",
         R"lua(			self.secondaryMenuChild.properties["ButtonName" .. i] = i == 3 and "sPC_GRAPHICS" or "sUI_SETTINGS_SettingsMenu_ButtonName" .. (i > 3 and i - 1 or i)
		end
		self.secondaryMenuChild.properties.ButtonName6 = "sPC_CHEATS"
)lua"},
    Edit{R"lua(			elseif screenID == self.SCREENS.SettingsVideo then
)lua",
         R"lua(			elseif screenID == self.SCREENS.SettingsVideo and _G.PC_page == "Cheats" then
				self.settingsCalloutChild.properties.ButtonName1 = "sPC_CHEAT_HEALTH"
				self.settingsCalloutChild.properties.ButtonName2 = "sPC_CHEAT_ENERGY"
				self.settingsCalloutChild.properties.ButtonName3 = "sPC_CHEAT_RELOAD"
				self.settingsCalloutChild.properties.ButtonName4 = "sUI_GLOBALS_Empty"
				self.settingsCalloutChild.self.menuItem1Child:SetSettingsWidget("PC/Health")
				self.settingsCalloutChild.self.menuItem2Child:SetSettingsWidget("PC/Energy")
				self.settingsCalloutChild.self.menuItem3Child:SetSettingsWidget("PC/Reload")
				self.settingsCalloutChild:findChild("settings_brightness").properties.Position = vector2.new(640,-1000)

			elseif screenID == self.SCREENS.SettingsVideo then
)lua"},
};

// The pause menu has five rows. The sixth is made in video_menu_script.h.
inline constexpr std::array kPauseMenu = {
    Edit{R"lua(			for i = 1, 4 do
				self.settingsMenu.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
)lua",
         R"lua(			for i = 1, 5 do
				self.settingsMenu.properties["ButtonName" .. i] = i == 3 and "sPC_GRAPHICS" or "sUI_SETTINGS_SettingsMenu_ButtonName" .. (i > 3 and i - 1 or i)
)lua"},
    Edit{R"lua(		self.settingsMenu:findChild("menuItem5").self.active = false
		self.settingsMenu:findChild("menuItem5").self:DisableMenuItem()
)lua",
         ""},
    // A row shows its meter until it is told to have none.
    Edit{R"lua(		self.settingsMenu:findChild("menuItem5"):SetSettingsWidget("")
)lua",
         R"lua(		self.settingsMenu:findChild("menuItem5"):SetSettingsWidget("")
		self.settingsMenu:findChild("menuItem6"):SetSettingsWidget("")
		self.settingsMenu.self.pcName = stringTable.lookup("sPC_CHEATS")
)lua"},
};

inline constexpr std::array kPauseList = {
    IRONMAN_LIST_ROWS,
    Edit{R"lua(					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua",
         R"lua(					_G.PC_page = "Video"
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
				elseif self.currentMenuItem == 3 then
					_G.PC_page = "Graphics"
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua"},
    Edit{R"lua(					if _G.director.self.ProfileMgr.self:CanChangeDevice()then
						_G.director.self.sidecarMgr.self.flow:FlowShowDeviceSelection()
					end
)lua",
         R"lua(					_G.PC_page = "Cheats"
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua"},
    // Back in the list, the row of the page is selected.
    Edit{R"lua(				else
					self:SetMenuItem(self.prevScreenType - 1)
)lua",
         R"lua(				elseif self.prevScreenType == self.pauseParent.self.SCREENS.PauseSettingsVideo then
					self:SetMenuItem(_G.PC_page == "Graphics" and 3 or _G.PC_page == "Cheats" and 6 or 2)
				elseif self.prevScreenType > self.pauseParent.self.SCREENS.PauseSettingsVideo then
					self:SetMenuItem(self.prevScreenType)
				else
					self:SetMenuItem(self.prevScreenType - 1)
)lua"},
};

#undef IRONMAN_LIST_ROWS

// Hits still push and stagger the player, but take no health. What other ways
// there are to lose it, and all energy, are made up for in each frame. Nothing is
// given back while the player is dead, so that a scripted death goes on.
//
// The missiles wait up to 6 seconds after a volley. The cheat leaves 0.15, so that
// a held button does not fire in every frame. The gauge then has nothing to show.
inline constexpr std::array kBody = {
    Edit{R"lua(		_G.director.self.HUDMgr.self:AuxiliaryWeaponUsed()
		self.attacks.special.burstNumCurrent = 0
		self.attacks.special.canShoot = false
		self.attacks.special.delayTimer:setTimer(self.attacks.special.delay)
)lua",
         R"lua(		local delay = 0.15
		if not self:PC_Cheat( "Reload" ) then
			_G.director.self.HUDMgr.self:AuxiliaryWeaponUsed()
			delay = self.attacks.special.delay
		end
		self.attacks.special.burstNumCurrent = 0
		self.attacks.special.canShoot = false
		self.attacks.special.delayTimer:setTimer(delay)
)lua"},
    Edit{R"lua(			if not main then
				_G.director.self.HUDMgr.self:AuxiliaryWeaponUsed()
			end
)lua",
         R"lua(			if not main then
				if self:PC_Cheat( "Reload" ) then
					delay = 0.15
				else
					_G.director.self.HUDMgr.self:AuxiliaryWeaponUsed()
				end
			end
)lua"},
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
