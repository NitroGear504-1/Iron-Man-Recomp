// SPDX-License-Identifier: GPL-3.0-only
// Settings > Cheats, in the front end and in the pause menu, with Unlimited Health,
// Unlimited Energy and No Missile Reload.
// The rows are "PC/" ones, see video_menu_script.h. The lists of settings that lead to that
// page, to Settings > Graphics and to Settings > Ray Tracing are here too.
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

// The list of settings: Audio, Video, Graphics, Ray Tracing, Controls, Controller Map and
// Cheats. On the Xbox 360 the last one chooses the storage device, which a PC does not have.
// Without a graphics card for it there is no Ray Tracing. That is known when the menus are made.
#define IRONMAN_LIST_ROWS                                                                         \
  Edit{"CONTROLS			= 3\nCONTROLLER_MAP		= 4\nDEVICE_SELECTOR		= 5\n",                          \
       "CONTROLS			= 4\nCONTROLLER_MAP		= 5\nDEVICE_SELECTOR		= 6\nPC_RAY_TRACING		= -1\n"}

// In the front end it is the main menu's too, which has six rows and the animations to and
// from them. The seventh is made in exit_script.h.
inline constexpr std::array kFrontEndList = {
    IRONMAN_LIST_ROWS,
    Edit{"	self:Initialize()\n",
         R"lua(	if stringTable.lookup("pcvideo:rays") == "1" then
		PC_RAY_TRACING, CONTROLS, CONTROLLER_MAP, DEVICE_SELECTOR = 4, 5, 6, 7
	end
	self:Initialize()
)lua"},
    Edit{R"lua(						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
)lua",
         R"lua(						_G.PC_page = "Video"
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
					elseif self.currentMenuItem == 3 or self.currentMenuItem == PC_RAY_TRACING or self.currentMenuItem == DEVICE_SELECTOR then
						_G.PC_page = self.currentMenuItem == 3 and "Graphics" or self.currentMenuItem == PC_RAY_TRACING and "RayTracing" or "Cheats"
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
         "		elseif self.nextMenuItem == DEVICE_SELECTOR then\n"},
};

inline constexpr std::array kFrontEndMenu = {
    Edit{R"lua(			self.secondaryMenuChild.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
		end
)lua",
         R"lua(			local rays = stringTable.lookup("pcvideo:rays") == "1" and 1 or 0
			self.secondaryMenuChild.properties["ButtonName" .. i] = i == 3 and "sPC_GRAPHICS" or i == 3 + rays and "sPC_RAY_TRACING" or "sUI_SETTINGS_SettingsMenu_ButtonName" .. (i > 3 and i - 1 - rays or i)
		end
		self.secondaryMenuChild.properties.ButtonName6 = stringTable.lookup("pcvideo:rays") == "1" and "sUI_SETTINGS_SettingsMenu_ButtonName4" or "sPC_CHEATS"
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

// The pause menu has five rows. The others are made in video_menu_script.h.
inline constexpr std::array kPauseMenu = {
    Edit{R"lua(			for i = 1, 4 do
				self.settingsMenu.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
)lua",
         R"lua(			for i = 1, 5 do
				local rays = stringTable.lookup("pcvideo:rays") == "1" and 1 or 0
				self.settingsMenu.properties["ButtonName" .. i] = i == 3 and "sPC_GRAPHICS" or i == 3 + rays and "sPC_RAY_TRACING" or "sUI_SETTINGS_SettingsMenu_ButtonName" .. (i > 3 and i - 1 - rays or i)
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
		self.settingsMenu:findChild("menuItem7"):SetSettingsWidget("")
		self.settingsMenu.self.pcName6 = stringTable.lookup(stringTable.lookup("pcvideo:rays") == "1" and "sUI_SETTINGS_SettingsMenu_ButtonName4" or "sPC_CHEATS")
		self.settingsMenu.self.pcName7 = stringTable.lookup("sPC_CHEATS")
)lua"},
};

inline constexpr std::array kPauseList = {
    IRONMAN_LIST_ROWS,
    Edit{"	self.pauseParent = self.__entity:getParent():getParent()\n",
         R"lua(	if stringTable.lookup("pcvideo:rays") == "1" then
		PC_RAY_TRACING, CONTROLS, CONTROLLER_MAP, DEVICE_SELECTOR = 4, 5, 6, 7
	end
	self.pauseParent = self.__entity:getParent():getParent()
)lua"},
    Edit{R"lua(					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua",
         R"lua(					_G.PC_page = "Video"
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
				elseif self.currentMenuItem == 3 or self.currentMenuItem == PC_RAY_TRACING then
					_G.PC_page = self.currentMenuItem == 3 and "Graphics" or "RayTracing"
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
					self:SetMenuItem(_G.PC_page == "Graphics" and 3 or _G.PC_page == "RayTracing" and PC_RAY_TRACING or _G.PC_page == "Cheats" and DEVICE_SELECTOR or 2)
				elseif self.prevScreenType > self.pauseParent.self.SCREENS.PauseSettingsVideo then
					self:SetMenuItem(self.prevScreenType + DEVICE_SELECTOR - 6)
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
