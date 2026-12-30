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

// The title animates six positions. Shift the rows for later selections
// and reuse the 5-to-6 and 6-to-5 animations in either direction.
inline constexpr std::array kMainMenu = {
    Edit{"self.buttonGroup:findChild(\"menutab\" .. i)", "self:PC_Tab(i)", true},
    Edit{"self.buttonGroup:findChild(\"menutab\" .. self.currentMenuItem)", "self:PC_Tab(self.currentMenuItem)", true},
    // The title turns the input back on after this loop. Should a row fail, the menu must still
    // take input, and the log says which row it was.
    Edit{"		for i = 1, self.buttonGroup.numChildren do",
         "		self:PC_AddRows()\n"
         "		local pcRow = 0\n"
         "		local pcDone, pcWhy = pcall(function()\n"
         "		for i = 1, self.pcRowCount or 6 do\n"
         "			pcRow = i"},
    Edit{"			local stringID = self.__entity.properties[\"ButtonName\" .. i];\n",
         "			local stringID = i > 6 and stringTable.lookup(self:PC_RowLabel(i)) or self.__entity.properties[\"ButtonName\" .. i];\n"},
    Edit{R"lua(		if propValue == 1 then
			self.upArrow.properties.State = self.upArrow.properties.State
)lua",
         R"lua(		self:PC_ShowRows(self.currentMenuItem)
		end)
		if not pcDone then
			stringTable.lookup("pcvideo:note menu row " .. pcRow .. " of " .. tostring(self.pcRowCount) .. ", children " .. tostring(self.buttonGroup.numChildren) .. ": " .. tostring(pcWhy))
			self.numMenuItems = self.pcRowCount or 6
		end
		if propValue == 1 then
			self:PC_StartupBrightness()
			self.upArrow.properties.State = self.upArrow.properties.State
)lua"},
    Edit{"					elseif self.currentMenuItem == BONUS_FEATURES then\n",
         R"lua(					elseif self.currentMenuItem == 7 then
						wasHandled = true
						self.menuSystemParent.self:OpenPopup("sPC_EXIT_ASK", "sUI_GLOBALS_Empty", "sUI_GLOBALS_Empty", "sUI_GLOBAL_BUTTONS_YES", "sUI_GLOBAL_BUTTONS_NO", "sUI_GLOBALS_Empty", false)
						self.popup = 5
						stringTable.lookup("pcvideo:edit frontExit")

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
         "		elseif self.nextMenuItem == (self.pcRowCount or BONUS_FEATURES) then\n"},
    Edit{"	self.currentAnimation = self.currentMenuItem .. \"to\" .. self.nextMenuItem\n",
         R"lua(	self.currentAnimation = self.currentMenuItem .. "to" .. self.nextMenuItem
	if self.pcRowCount and self.nextMenuItem > 6 and self.nextMenuItem > self.currentMenuItem then
		self.currentAnimation = "5to6"
		self:PC_PlaceRows(self.nextMenuItem - 6, 55)
		self:PC_ShowRows(self.nextMenuItem)
	elseif self.pcRowCount and self.currentMenuItem > 6 then
		self.currentAnimation = "6to5"
		self:PC_PlaceRows(self.currentMenuItem - 6, 17)
		self:PC_ShowRows(self.nextMenuItem)
	elseif self.pcOffset and self.pcOffset > 0 then
		self:PC_PlaceRows(0, 17)
	end
)lua"},
    Edit{"		self.currentMenuItem = self.nextMenuItem\n",
         "		self.currentMenuItem = self.nextMenuItem\n		self:PC_ShowRows(self.currentMenuItem)\n"},
    Edit{"function menu:ResetMenuItem()\n",
         R"lua(function menu:PC_RowLabel(i)
	if i > (self.pcRowCount or 0) then return "sUI_GLOBALS_Empty" end
	if not self.pcSettingsList then return "sPC_EXIT" end
	return i == DEVICE_SELECTOR and "sPC_CHEATS" or "sPC_KEYBOARD"
end

-- The title owns Video/Brightness. Initialize the original, hidden Video
-- widget from the profile and send its preview once, without saving or
-- advancing the meter. The normal page setup replaces this widget on entry.
function menu:PC_StartupBrightness()
	local owner = self.menuSystemParent and self.menuSystemParent.self
	if not owner or not owner.SCREENS or self.screenType ~= owner.SCREENS.MainMenu or owner.pcBrightnessDone then return end
	local page = owner.settingsCalloutChild
	local item = page and page.self and page.self.menuItem1Child
	if not item or not _G.director or not _G.director.self or not _G.director.self.ProfileMgr then return end
	if not pcall then return end
	owner.pcBrightnessDone = true
	local ok, value = pcall(function()
		local row = item.self
		-- The row takes its setting a little later, so this is for the next try. Asking
		-- again then would show the meter after it is hidden below.
		if row and row.settingKeyName ~= "Video/Brightness" then item:SetSettingsWidget("Video/Brightness") end
		if not row or row.settingKeyName ~= "Video/Brightness" or not row.inputEntity or not row.inputEntity.self then return nil end
		local current = row.inputEntity.self:GetSetting()
		if type(current) ~= "number" then return nil end
		row:SendEventToFlowMgr({settingKeyName = row.settingKeyName, settingValue = current, value = current})
		-- The first page that opens has this row too, and must not show the meter.
		row.__entity:findChild("meter").properties.Color = SidecarUI_INVISIBLE
		row.settingKeyName = ""
		return current
	end)
	if ok and value == nil and not owner.pcBrightnessRetried then
		owner.pcBrightnessRetried = true
		owner.pcBrightnessDone = false
		return
	end
	if ok and value ~= nil then
		stringTable.lookup("pcvideo:note StartupBrightness preview " .. tostring(value))
	else
		stringTable.lookup("pcvideo:note StartupBrightness skipped " .. tostring(value))
	end
end

-- No two entities can be created with the same name, so the extra rows of the
-- main menu and of the settings list, which are both there, have their own.
function menu:PC_Tab(i)
	return self.pcTabs and self.pcTabs[i] or self.buttonGroup:findChild("menutab" .. i)
end

function menu:PC_AddRows(forceSettings)
	local screens = self.menuSystemParent.self.SCREENS
	local main = not forceSettings and self.screenType == screens.MainMenu
	local settings = not main and (forceSettings or self.pcKeyboardList or (screens.SettingsMenu and self.screenType == screens.SettingsMenu))
	if not forceSettings then self.pcKeyboardList = nil end
	self.pcSettingsList = settings
	self.pcRowCount = settings and DEVICE_SELECTOR or main and 7 or nil
	if self.pcRowCount then
		_G.PC04_menuActive = true
		stringTable.lookup("pcvideo:edit open")
	end
	for i = 7, 8 do
		local row = self:PC_Tab(i)
		if i <= (self.pcRowCount or 0) then
			if not row then
				row = _createEntity("menuTab", nil, (settings and "pcSettingsTab" or "pcMainTab") .. i)
				if row then
					self.buttonGroup:addChild(row)
					self.pcTabs = self.pcTabs or {}
					self.pcTabs[i] = row
				else
					stringTable.lookup("pcvideo:note menu row " .. i .. " was not created")
				end
			end
			if row then
				row.properties.Size = vector2.new(330, 38)
				row.properties.Position = vector2.new(0, 38 * (i - (self.pcOffset or 0)) - 99)
				row.self:EnableMenuItem()
				row.properties.Color = SidecarUI_VISIBLE
				-- Until it has a text, a row says UNKNOWN.
				local ok, why = pcall(function() row.self:SetText(stringTable.lookup(self:PC_RowLabel(i))) end)
				if not ok then
					stringTable.lookup("pcvideo:note menu row " .. i .. " text: " .. tostring(why))
				end
			end
		elseif row then
			row.self.active = false
			row.properties.Color = SidecarUI_INVISIBLE
		end
	end
end

function menu:PC_PlaceRows(offset, groupY)
	self.pcOffset = offset
	for i = 1, self.pcRowCount or 6 do
		local row = self:PC_Tab(i)
		if row then row.properties.Position = vector2.new(0, 38 * (i - offset) - 99) end
	end
	self.buttonGroup.properties.Position = vector2.new(165, groupY)
end

function menu:PC_ShowRows(choice)
	if not self.pcRowCount or not choice then return end
	for i = 1, 2 do
		local row = self:PC_Tab(i)
		row.properties.Color = i <= choice - 6 and SidecarUI_INVISIBLE or SidecarUI_VISIBLE
	end
end

function menu:ResetMenuItem()
	if self.pcOffset and self.pcOffset > 0 then
		self:PC_PlaceRows(0, 207)
		self:PC_ShowRows(1)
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
					stringTable.lookup("pcvideo:edit exitDialog")
				else
					stringTable.lookup("pcvideo:edit returnDialog")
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
