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

// Settings: Audio, Video, HDR Settings where the display has it, Graphics, Ray Tracing where the
// graphics card has it, Controls, Controller Map, Keyboard & Mouse, Cheats. The host knows which
// rows there are: "pcvideo:row <number>" gives the text of one and "pcvideo:at <page>" its number.
// Reuse the device selector for the last row. The keyboard page always follows Controller Map.
#define IRONMAN_LIST_ROWS                                                                         \
  Edit{"CONTROLS			= 3\nCONTROLLER_MAP		= 4\nDEVICE_SELECTOR		= 5\n",                          \
       "CONTROLS			= 4\nCONTROLLER_MAP		= 5\nDEVICE_SELECTOR		= 7\n"                           \
       "PC_HDR			= -1\nPC_GRAPHICS		= 3\nPC_RAY_TRACING		= -1\n"}
#define IRONMAN_FIND_ROWS                                                                         \
  "	PC_HDR = tonumber(stringTable.lookup(\"pcvideo:at HDR\"))\n"                                  \
  "	PC_GRAPHICS = tonumber(stringTable.lookup(\"pcvideo:at Graphics\"))\n"                        \
  "	PC_RAY_TRACING = tonumber(stringTable.lookup(\"pcvideo:at RayTracing\"))\n"                   \
  "	CONTROLS = tonumber(stringTable.lookup(\"pcvideo:at Controls\"))\n"                           \
  "	CONTROLLER_MAP = tonumber(stringTable.lookup(\"pcvideo:at ControllerMap\"))\n"                \
  "	DEVICE_SELECTOR = tonumber(stringTable.lookup(\"pcvideo:at Cheats\"))\n"

// In the front end it is the main menu's too, which has six rows and the animations to and
// from them. Extra rows are made in exit_script.h.
inline constexpr std::array kFrontEndList = {
    IRONMAN_LIST_ROWS,
    Edit{"	self:Initialize()\n",
         IRONMAN_FIND_ROWS "	self:Initialize()\n"},
    Edit{R"lua(						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
)lua",
         R"lua(						_G.PC_page = "Video"
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
					elseif self.currentMenuItem == CONTROLLER_MAP + 1 then
						wasHandled = true
						_G.PC_page = "Keyboard"
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
					elseif self.currentMenuItem == PC_HDR or self.currentMenuItem == PC_GRAPHICS or self.currentMenuItem == PC_RAY_TRACING or self.currentMenuItem == DEVICE_SELECTOR then
						_G.PC_page = self.currentMenuItem == PC_HDR and "HDR" or self.currentMenuItem == PC_GRAPHICS and "Graphics" or self.currentMenuItem == PC_RAY_TRACING and "RayTracing" or "Cheats"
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
         R"lua(			self.secondaryMenuChild.properties["ButtonName" .. i] = stringTable.lookup("pcvideo:row " .. i)
		end
		self.secondaryMenuChild.properties.ButtonName6 = stringTable.lookup("pcvideo:row 6")
		stringTable.lookup("pcvideo:edit settingsReady")
		local menu = self.secondaryMenuChild.self
		menu.pcKeyboardList = true
		if menu.PC_AddRows and menu.buttonGroup then menu:PC_AddRows(true) end
)lua"},
    Edit{R"lua(			elseif screenID == self.SCREENS.SettingsVideo then
)lua",
         R"lua(			elseif screenID == self.SCREENS.SettingsVideo and _G.PC_page == "Keyboard" then
				stringTable.lookup("pcvideo:edit start 0")
				local page = self.settingsCalloutChild
				if page.properties.MenuName then page.properties.MenuName = "sPC_KEYBOARD" end
				page.self.pcKeyFirst = nil
				page.self.pcKeyPage = true
				page.self:SetPCList({
					{"sPC_BIND0", "PC/Key0"}, {"sPC_BIND1", "PC/Key1"},
					{"sPC_BIND2", "PC/Key2"}, {"sPC_BIND3", "PC/Key3"},
					{"sPC_BIND4", "PC/Key4"}, {"sPC_BIND5", "PC/Key5"},
					{"sPC_BIND6", "PC/Key6"}
				})
				page:findChild("settings_brightness").properties.Position = vector2.new(640,-1000)
			elseif screenID == self.SCREENS.SettingsVideo and _G.PC_page == "Cheats" then
				self.settingsCalloutChild.self:SetPCList({
					{"sPC_CHEAT_HEALTH", "PC/Health"},
					{"sPC_CHEAT_ENERGY", "PC/Energy"},
					{"sPC_CHEAT_RELOAD", "PC/Reload"},
				})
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
				self.settingsMenu.properties["ButtonName" .. i] = stringTable.lookup("pcvideo:row " .. i)
)lua"},
    Edit{R"lua(		self.settingsMenu:findChild("menuItem5").self.active = false
		self.settingsMenu:findChild("menuItem5").self:DisableMenuItem()
)lua",
         ""},
    // A row shows its meter until it is told to have none.
    Edit{R"lua(		self.settingsMenu:findChild("menuItem5"):SetSettingsWidget("")
)lua",
         R"lua(		self.settingsMenu:findChild("menuItem5"):SetSettingsWidget("")
		for i = 6, tonumber(stringTable.lookup("pcvideo:at Cheats")) do
			self.settingsMenu:findChild("menuItem" .. i):SetSettingsWidget("")
			self.settingsMenu.self["pcName" .. i] = stringTable.lookup(stringTable.lookup("pcvideo:row " .. i))
		end
)lua"},
};

inline constexpr std::array kPauseList = {
    IRONMAN_LIST_ROWS,
    Edit{"	self.pauseParent = self.__entity:getParent():getParent()\n",
         IRONMAN_FIND_ROWS "	self.pauseParent = self.__entity:getParent():getParent()\n"},
    Edit{R"lua(					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua",
         R"lua(					_G.PC_page = "Video"
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
				elseif self.currentMenuItem == CONTROLLER_MAP + 1 then
					wasHandled = true
					_G.PC_page = "Keyboard"
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
				elseif self.currentMenuItem == PC_HDR or self.currentMenuItem == PC_GRAPHICS or self.currentMenuItem == PC_RAY_TRACING then
					_G.PC_page = self.currentMenuItem == PC_HDR and "HDR" or self.currentMenuItem == PC_GRAPHICS and "Graphics" or "RayTracing"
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
					self:SetMenuItem(_G.PC_page == "HDR" and PC_HDR or _G.PC_page == "Graphics" and PC_GRAPHICS or _G.PC_page == "RayTracing" and PC_RAY_TRACING or _G.PC_page == "Keyboard" and CONTROLLER_MAP + 1 or _G.PC_page == "Cheats" and DEVICE_SELECTOR or 2)
				elseif self.prevScreenType > self.pauseParent.self.SCREENS.PauseSettingsVideo then
					self:SetMenuItem(self.prevScreenType + CONTROLS - 3)
				else
					self:SetMenuItem(self.prevScreenType - 1)
)lua"},
};

#undef IRONMAN_LIST_ROWS
#undef IRONMAN_FIND_ROWS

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
	if _G.PC04_menuActive then
		_G.PC04_menuActive = nil
		stringTable.lookup("pcvideo:edit play")
	end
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
