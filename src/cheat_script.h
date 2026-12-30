// SPDX-License-Identifier: GPL-3.0-only
// Settings > Cheats, in the front end and in the pause menu, with Unlimited Health,
// Unlimited Energy and No Missile Reload.
// The title's menu flow has a fixed set of pages, so this one is the Video page
// with other rows: _G.PC_cheatsPage tells which of the two was chosen. The rows are
// "PC/" ones, see video_menu_script.h.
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

// Put Keyboard & Mouse on a stock front-end tab. The extra scrolling tab
// belongs to Cheats in this list and Exit to Desktop in the main menu.
inline constexpr std::array kFrontEndList = {
    Edit{R"lua(						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
)lua",
         R"lua(						_G.PC_keyboard = false
						_G.PC_cheatsPage = false
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
					elseif self.currentMenuItem == 6 then
						wasHandled = true
						_G.PC_cheatsPage = false
						_G.PC_keyboard = true
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
					elseif self.currentMenuItem == 7 then
						_G.PC_keyboard = false
						_G.PC_cheatsPage = true
						_G.director.self.sidecarMgr.self.flow:_FlowToScreen("SettingsVideo")
)lua"},
    // The arrow that points down goes away at the last row.
    Edit{"		elseif self.nextMenuItem == CONTROLLER_MAP then\n",
         "		elseif self.nextMenuItem == (self.pcExit and 7 or 6) then\n"},
};

inline constexpr std::array kFrontEndMenu = {
    Edit{R"lua(			self.secondaryMenuChild.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
		end
)lua",
         R"lua(			self.secondaryMenuChild.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
		end
		stringTable.lookup("pcvideo:edit settingsReady")
		self.secondaryMenuChild.self.pcKeyboardList = true
		self.secondaryMenuChild.properties.ButtonName5 = "sPC_KEYBOARD"
		self.secondaryMenuChild.properties.ButtonName6 = "sUI_SETTINGS_SettingsMenu_ButtonName5"
		if self.secondaryMenuChild.self.PC_AddExit and self.secondaryMenuChild.self.buttonGroup then
			self.secondaryMenuChild.self:PC_AddExit(true)
		end
)lua"},
    Edit{R"lua(			elseif screenID == self.SCREENS.SettingsVideo then
)lua",
         R"lua(			elseif screenID == self.SCREENS.SettingsVideo and _G.PC_keyboard then
				stringTable.lookup("pcvideo:edit start 4")
				local page = self.settingsCalloutChild
				if page.properties.MenuName then page.properties.MenuName = "sPC_KEYBOARD" end
				page.self.pcKeyFirst = nil
				page.self.pcKeyPage = true
				page.self:SetPCList({
					{"sPC_BIND0", "PC/Key0"}, {"sPC_BIND1", "PC/Key1"},
					{"sPC_BIND2", "PC/Key2"}, {"sPC_BIND3", "PC/Key3"}
				})
				page:findChild("settings_brightness").properties.Position = vector2.new(640,-1000)
			elseif screenID == self.SCREENS.SettingsVideo and _G.PC_cheatsPage then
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

// The settings list uses the sixth row that the Video page creates.
inline constexpr std::array kPauseMenu = {
    Edit{R"lua(			for i = 1, 4 do
				self.settingsMenu.properties["ButtonName" .. i] = "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
)lua",
         R"lua(			self.settingsMenu.self.pcKeyboardList = true
			self.settingsMenu.self.pcNames[6] = stringTable.lookup("sPC_CHEATS")
			local cheatsRow = self.settingsMenu:findChild("menuItem6")
			cheatsRow.self:EnableMenuItem()
			cheatsRow:findChild("meter").properties.Color = SidecarUI_INVISIBLE
			cheatsRow:findChild("toggle").properties.Color = SidecarUI_INVISIBLE
			for i = 1, 5 do
				self.settingsMenu.properties["ButtonName" .. i] = i == 5 and "sPC_KEYBOARD" or "sUI_SETTINGS_SettingsMenu_ButtonName" .. i
)lua"},
    Edit{R"lua(		self.settingsMenu:findChild("menuItem5").self.active = false
		self.settingsMenu:findChild("menuItem5").self:DisableMenuItem()
)lua",
         ""},
};

inline constexpr std::array kPauseList = {
    Edit{R"lua(					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua",
         R"lua(					_G.PC_keyboard = false
					_G.PC_cheatsPage = false
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
				elseif self.currentMenuItem == 6 then
					wasHandled = true
					_G.PC_cheatsPage = true
					_G.PC_keyboard = false
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua"},
    Edit{R"lua(					if _G.director.self.ProfileMgr.self:CanChangeDevice()then
						_G.director.self.sidecarMgr.self.flow:FlowShowDeviceSelection()
					end
)lua",
         R"lua(					_G.PC_keyboard = true
					_G.PC_cheatsPage = false
					_G.director.self.sidecarMgr.self.flow:_FlowToScreen("PauseSettingsVideo")
)lua"},
    // Back in the list, the row of the page is selected.
    Edit{R"lua(				else
					self:SetMenuItem(self.prevScreenType - 1)
)lua",
         R"lua(				elseif _G.PC_keyboard and self.prevScreenType == self.pauseParent.self.SCREENS.PauseSettingsVideo then
					self:SetMenuItem(5)
					_G.PC_keyboard = false
				elseif _G.PC_cheatsPage and self.prevScreenType == self.pauseParent.self.SCREENS.PauseSettingsVideo then
					self:SetMenuItem(6)
				else
					self:SetMenuItem(self.prevScreenType - 1)
)lua"},
};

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
