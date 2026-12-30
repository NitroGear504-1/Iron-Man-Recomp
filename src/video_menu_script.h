// SPDX-License-Identifier: GPL-3.0-only
// Edits to the title's own menu scripts that add Resolution, Frame Rate, Draw Distance,
// Anisotropic Filtering and Shadow Resolution to Settings > Video, in the front end and in
// the pause menu.
#pragma once

#include <array>
#include <string_view>

#include "cheat_script.h"
#include "script_edit.h"

namespace ironman::video_menu {

// stringTable.lookup answers requests that start with this text from the host.
inline constexpr std::string_view kRequest = "pcvideo:";

// Display strings the title does not have. The scripts name them by id, like
// every other string of the title.
inline constexpr std::array<Label, 32> kLabels = {{
    {"sPC_VIDEO_RESOLUTION", "RESOLUTION"},
    {"sPC_VIDEO_ASPECT", "ASPECT RATIO"},
    {"sPC_VIDEO_FRAMERATE", "FRAME RATE"},
    {"sPC_VIDEO_DISTANCE", "DRAW DISTANCE"},
    {"sPC_VIDEO_ANISOTROPY", "ANISOTROPIC FILTERING"},
    {"sPC_VIDEO_SHADOWS", "SHADOW RESOLUTION"},
    {"sPC_KEYBOARD", "KEYBOARD & MOUSE"},
    {"sPC_BIND0", "MOUSE SPEED"},
    {"sPC_BIND1", "INVERT MOUSE Y"},
    {"sPC_BIND2", "MOVE FORWARD"},
    {"sPC_BIND3", "MOVE BACK"},
    {"sPC_BIND4", "MOVE LEFT"},
    {"sPC_BIND5", "MOVE RIGHT"},
    {"sPC_BIND6", "LEFT STICK"},
    {"sPC_BIND7", "RIGHT STICK"},
    {"sPC_BIND8", "D-PAD UP"},
    {"sPC_BIND9", "D-PAD DOWN"},
    {"sPC_BIND10", "D-PAD LEFT"},
    {"sPC_BIND11", "D-PAD RIGHT"},
    {"sPC_BIND12", "A / SELECT"},
    {"sPC_BIND13", "B / CANCEL"},
    {"sPC_BIND14", "X BUTTON"},
    {"sPC_BIND15", "Y BUTTON"},
    {"sPC_BIND16", "LEFT BUMPER"},
    {"sPC_BIND17", "RIGHT BUMPER"},
    {"sPC_BIND18", "LT + RMB"},
    {"sPC_BIND19", "RT + LMB"},
    {"sPC_BIND20", "BACK"},
    {"sPC_BIND21", "START"},
    {"sPC_BIND22", "SAVE AND RETURN"},
    {"sPC_CONTROLS_ICONS", "BUTTON ICONS"},
    {"sPC_VIDEO_RESTART", "The new settings will be used the next time you start the game."},
}};

// The settings row of both menus. A row with a "PC/" key gets its values from
// the host and not from the save game.
inline constexpr std::string_view kRowOpen = R"lua(	self.settingKeyName = event.settingKeyName
	self.pcSetting = nil
	if string.sub(self.settingKeyName, 1, 3) == "PC/" then
		local name = string.sub(self.settingKeyName, 4)
		self.pcSetting = name
		self.originalValue = tonumber(stringTable.lookup("pcvideo:get " .. name))
		self.defaultValue = tonumber(stringTable.lookup("pcvideo:default " .. name))
		self.numOptions = tonumber(stringTable.lookup("pcvideo:count " .. name))
		self.inputEntity = self.__entity:findChild("toggle")
		self.inputEntity.self:ClearToggleItems()
		for i = 0, self.numOptions - 1 do
			self.inputEntity.self:AddToggleItem(stringTable.lookup("pcvideo:label " .. name .. " " .. i))
		end
		self.__entity:findChild("meter").properties.Color = SidecarUI_INVISIBLE
		self.inputEntity.properties.Color = SidecarUI_VISIBLE
		self.inputEntity.properties.SettingValue = self.originalValue
		self.inputEntity.self.toggleTextChild.properties.String = self.inputEntity.self.togglers[self.originalValue]
		return
	end
)lua";

// A row is shared by several pages. The property event does not have to fire
// when the new page has the same value, so the text is also set directly.
inline constexpr std::string_view kRowValue =
    "self.inputEntity.properties.SettingValue = currentValue\n"
    "	if self.numOptions ~= 0 then\n"
    "		self.inputEntity.self.toggleTextChild.properties.String = "
    "self.inputEntity.self.togglers[currentValue]\n"
    "	end\n";

inline constexpr std::string_view kRowSave =
    "	local newSetting = self.inputEntity.self:GetSetting()\n"
    "	if self.pcSetting then\n"
    "		stringTable.lookup(\"pcvideo:set \" .. self.pcSetting .. \" \" .. newSetting)\n"
    "		if self.pcSetting == \"Aspect\" then\n"
    "			_G.director.self.sidecarMgr.self:PC_PlaceActiveUI()\n"
    "		end\n"
    "		return\n"
    "	end\n";

inline constexpr std::string_view kRowDefault =
    "	if not self.pcSetting then\n"
    "		self.defaultValue = _G.director.self.ProfileMgr.self:getDefaultSetting(self.settingKeyName)\n"
    "	end\n"
    "	self.inputEntity.properties.SettingValue = self.defaultValue\n";

#define IRONMAN_ROW_EDITS(NAME)                                                                  \
  Edit{"	self.settingKeyName = event.settingKeyName\n", kRowOpen},                              \
      Edit{"self.inputEntity.properties.SettingValue = currentValue\n", kRowValue},              \
      Edit{"	local newSetting = self.inputEntity.self:GetSetting()\n", kRowSave},                 \
      Edit{"	self.defaultValue = _G.director.self.ProfileMgr.self:getDefaultSetting("             \
           "self.settingKeyName)\n	self.inputEntity.properties.SettingValue = self.defaultValue\n", \
           kRowDefault},                                                                         \
      Edit{"function " NAME ":SendEventToFlowMgr(event)\n",                                      \
           "function " NAME ":SendEventToFlowMgr(event)\n"                                       \
           "	if self.pcSetting then\n"                                                            \
           "		stringTable.lookup(\"pcvideo:preview \" .. self.pcSetting .. \" \" .. "             \
           "self.inputEntity.self:GetSetting())\n"                                               \
           "		return\n"                                                                           \
           "	end\n"}

inline constexpr std::array kFrontEndRow = {IRONMAN_ROW_EDITS("Settings_menuItem")};
inline constexpr std::array kPauseRow = {IRONMAN_ROW_EDITS("IGSettings_menuItem")};
#undef IRONMAN_ROW_EDITS

// The brightness test picture is off screen until the Brightness row is
// selected. It fits between that row and the button prompts at 42% size, or at
// 35% in the pause menu.
inline constexpr std::array kFrontEndVideo = {
    Edit{R"lua(				self.settingsCalloutChild.properties.ButtonName1 = "sUI_SETTINGS_VideoMenu_ButtonName1"
				for i = 2, 4 do
					self.settingsCalloutChild.properties["ButtonName" .. i] = "sUI_GLOBALS_Empty"
				end
)lua",
         R"lua(				self.settingsCalloutChild.self:SetPCList({
					{"sPC_VIDEO_RESOLUTION", "PC/Resolution"},
					{"sPC_VIDEO_ASPECT", "PC/Aspect"},
					{"sPC_VIDEO_FRAMERATE", "PC/FrameRate"},
					{"sPC_VIDEO_DISTANCE", "PC/Distance"},
					{"sPC_VIDEO_ANISOTROPY", "PC/Anisotropy"},
					{"sPC_VIDEO_SHADOWS", "PC/Shadows"},
					{"sUI_SETTINGS_VideoMenu_ButtonName1", "Video/Brightness"},
				})
)lua"},
    Edit{"				self.settingsCalloutChild.self.menuItem1Child:SetSettingsWidget(\"Video/Brightness\")\n",
         ""},
    Edit{"brightnessChild.properties.Position = vector2.new(640,200)\n",
         "brightnessChild.properties.Position = vector2.new(640,-1000)\n"
         "				brightnessChild.properties.Scale = vector2.new(0.42,0.42)\n"},
};

// Button Icons, in Settings > Controls.
inline constexpr std::array kFrontEndControls = {
    Edit{R"lua(				for i = 1, 4 do
					self.settingsCalloutChild.properties["ButtonName" .. i] = "sUI_SETTINGS_ControlsMenu_ButtonName" .. i
				end

				self.settingsCalloutChild.self.menuItem1Child:SetSettingsWidget("Controls/LookControls")
				self.settingsCalloutChild.self.menuItem2Child:SetSettingsWidget("Controls/LookSensitivity")
				self.settingsCalloutChild.self.menuItem3Child:SetSettingsWidget("Controls/FlightControls")
				self.settingsCalloutChild.self.menuItem4Child:SetSettingsWidget("Controls/Rumble")
)lua",
         R"lua(				self.settingsCalloutChild.self:SetPCList({
					{"sUI_SETTINGS_ControlsMenu_ButtonName1", "Controls/LookControls"},
					{"sUI_SETTINGS_ControlsMenu_ButtonName2", "Controls/LookSensitivity"},
					{"sUI_SETTINGS_ControlsMenu_ButtonName3", "Controls/FlightControls"},
					{"sUI_SETTINGS_ControlsMenu_ButtonName4", "Controls/Rumble"},
					{"sPC_CONTROLS_ICONS", "PC/Icons"},
				})
)lua"},
};

inline constexpr std::array kPauseControls = {
    Edit{R"lua(		self.settingsMenu:findChild("menuItem5").self.active = false

		self.settingsMenu:findChild("menuItem1"):SetSettingsWidget("Controls/LookControls")
)lua",
         R"lua(		self.settingsMenu.properties.ButtonName5 = "sPC_CONTROLS_ICONS"
		self.settingsMenu:findChild("menuItem5").self:EnableMenuItem()

		self.settingsMenu:findChild("menuItem5"):SetSettingsWidget("PC/Icons")
		self.settingsMenu:findChild("menuItem1"):SetSettingsWidget("Controls/LookControls")
)lua"},
};

// The page with the picture of the controller. The disc has one for the PlayStation
// 3 too, seen from behind, with R1 and R2 on the left. Its four labels there are on
// the wrong side for L1 as fly, L2 as hover, R1 as unibeam and R2 as main weapon.
#define IRONMAN_CONTROLLER_EDITS(NAME)                                                           \
  Edit{"	if debugTool.isHardwareXenon() then	\n", "	if true then\n"},                          \
      Edit{"	self.__entity:setWatchPropertyField(\"State\", true)\n",                           \
           "	self:PC_ShowController()\n"                                                        \
           "	self.__entity:setWatchPropertyField(\"State\", true)\n"},                          \
      Edit{"function " NAME ":OnEntityPropertyChanged(event)\n",                                \
           "function " NAME ":PC_ShowController()\n"                                            \
           "	local controllers = self.__entity:findChild(\"controllers\")\n"                    \
           "	local xbox = controllers:findChild(\"controlsXbox\")\n"                            \
           "	local ps3 = controllers:findChild(\"controlsPS3\")\n"                              \
           "	local icons = stringTable.lookup(\"pcvideo:get Icons\") == \"1\"\n"                \
           "	xbox.properties.Color = icons and SidecarUI_INVISIBLE or SidecarUI_VISIBLE\n"      \
           "	ps3.properties.Color = icons and SidecarUI_VISIBLE or SidecarUI_INVISIBLE\n"       \
           "	self.controllerChild = icons and ps3 or xbox\n"                                    \
           "	if icons and not self.pcSides then\n"                                              \
           "		self.pcSides = true\n"                                                            \
           "		local tags = ps3:findChild(\"controlTags1\")\n"                                   \
           "		for _, button in ipairs({\"tButton_tag1\", \"bButton_tag1\"}) do\n"               \
           "			local left, right = tags:findChild(\"L\" .. button), tags:findChild(\"R\" .. button)\n" \
           "			local text = left.properties.tagContent\n"                                       \
           "			left.properties.tagContent = right.properties.tagContent\n"                      \
           "			right.properties.tagContent = text\n"                                            \
           "			for _, tag in ipairs({left, right}) do\n"                                        \
           "				tag:findChild(\"controllerTagText\").properties.String = tag.properties.tagContent\n" \
           "			end\n"                                                                           \
           "		end\n"                                                                            \
           "	end\n"                                                                             \
           "end\n\n"                                                                           \
           "function " NAME ":OnEntityPropertyChanged(event)\n"                                 \
           "	self:PC_ShowController()\n"}

inline constexpr std::array kFrontEndController = {
    IRONMAN_CONTROLLER_EDITS("Settings_calloutController")};
inline constexpr std::array kPauseController = {
    IRONMAN_CONTROLLER_EDITS("IGCSettingsControllerMenu")};
#undef IRONMAN_CONTROLLER_EDITS

inline constexpr std::array kPauseVideo = {
    Edit{R"lua(		self.settingsMenu.properties.ButtonName1 = "sUI_SETTINGS_VideoMenu_ButtonName1"
		self.settingsMenu:findChild("menuItem1").self:EnableMenuItem()
		for i = 2, 5 do
)lua",
         R"lua(		local rows = {
			{"sPC_VIDEO_RESOLUTION", "PC/Resolution"},
			{"sPC_VIDEO_ASPECT", "PC/Aspect"},
			{"sPC_VIDEO_FRAMERATE", "PC/FrameRate"},
			{"sPC_VIDEO_DISTANCE", "PC/Distance"},
			{"sPC_VIDEO_ANISOTROPY", "PC/Anisotropy"},
			{"sPC_VIDEO_SHADOWS", "PC/Shadows"},
			{"sUI_SETTINGS_VideoMenu_ButtonName1", "Video/Brightness"},
		}
		if _G.PC_keyboard then
			stringTable.lookup("pcvideo:edit start 7")
			self.settingsMenu.properties.MenuName = "sPC_KEYBOARD"
			self.settingsMenu.self.pcKeyFirst = nil
			self.settingsMenu.self.pcKeyPage = true
			rows = {}
			for k = 0, 6 do rows[k+1] = {"sPC_BIND" .. k, "PC/Key" .. k} end
		elseif _G.PC_cheatsPage then
			self.settingsMenu.properties.MenuName = "sPC_CHEATS"
			rows = {
				{"sPC_CHEAT_HEALTH", "PC/Health"},
				{"sPC_CHEAT_ENERGY", "PC/Energy"},
				{"sPC_CHEAT_RELOAD", "PC/Reload"},
			}
		end
		for i = 1, #rows do
			if i > 5 then
				self.settingsMenu.self.pcNames[i] = stringTable.lookup(rows[i][1])
			else
				self.settingsMenu.properties["ButtonName" .. i] = rows[i][1]
			end
			self.settingsMenu:findChild("menuItem" .. i).self:EnableMenuItem()
		end
		for i = #rows + 1, 7 do
)lua"},
    Edit{R"lua(self.settingsMenu:findChild("menuItem1"):SetSettingsWidget("Video/Brightness")
)lua",
         R"lua(for i = 1, #rows do
			self.settingsMenu:findChild("menuItem" .. i):SetSettingsWidget(rows[i][2])
		end
)lua"},
    Edit{"brightnessChild.properties.Position = vector2.new(500,198)\n",
         "brightnessChild.properties.Position = vector2.new(500,-1000)\n"
         "		brightnessChild.properties.Scale = vector2.new(0.35,0.35)\n"},
};

// The page of the front end has fewer rows than there are settings, so its list scrolls.
// What the player chose in a row is kept while the row shows another setting.
#define IRONMAN_SCROLL(CLASS, ROWS, TEXT)                                                           \
  "function " CLASS ":ShowPCRows()\n"                                                               \
  "	for i = 1, " ROWS " do\n"                                                                      \
  "		local item = self.pcList[self.pcFirst + i - 1]\n"                                             \
  "		local row = self[\"menuItem\" .. i .. \"Child\"]\n"                                           \
  "		self.__entity.properties[\"ButtonName\" .. i] = item[1]\n"                                    \
  "		" TEXT "\n"                                                                                   \
  "		row:SetSettingsWidget(item[2])\n"                                                             \
  "		local kept = self.pcKept[item[2]]\n"                                                          \
  "		if kept then\n"                                                                               \
  "			row.self.originalValue = kept.original\n"                                                    \
  "			row.self.inputEntity.properties.SettingValue = kept.value\n"                                 \
  "			if row.self.numOptions ~= 0 then\n"                                                          \
  "				row.self.inputEntity.self.toggleTextChild.properties.String = "                             \
  "row.self.inputEntity.self.togglers[kept.value]\n"                                                \
  "			end\n"                                                                                       \
  "		end\n"                                                                                        \
  "	end\n"                                                                                         \
  "end\n\n"                                                                                        \
  "function " CLASS ":ScrollPCRows(first)\n"                                                        \
  "	for i = 1, " ROWS " do\n"                                                                      \
  "		local row = self[\"menuItem\" .. i .. \"Child\"].self\n"                                      \
  "		self.pcKept[row.settingKeyName] = { value = row.inputEntity.self:GetSetting(), "              \
  "original = row.originalValue }\n"                                                                \
  "	end\n"                                                                                         \
  "	self.pcFirst = first\n"                                                                        \
  "	self:ShowPCRows()\n"                                                                           \
  "end\n\n"                                                                                        \
  "function " CLASS ":PassEnd(direction)\n"                                                         \
  "	if not self.pcList then\n"                                                                     \
  "		return self:SetMenuItem(direction > 0 and 1 or self.numMenuItems)\n"                          \
  "	end\n"                                                                                         \
  "	local first, last = self.pcFirst + direction, #self.pcList - " ROWS " + 1\n"                   \
  "	local wraps = first < 1 or first > last\n"                                                     \
  "	if wraps then\n"                                                                               \
  "		first = direction > 0 and 1 or last\n"                                                        \
  "	end\n"                                                                                         \
  "	self:ScrollPCRows(first)\n"                                                                    \
  "	return self:SetMenuItem((direction > 0) ~= wraps and " ROWS " or 1)\n"                         \
  "end\n\n"                                                                                        \
  "function " CLASS ":ForAllRows(method)\n"                                                         \
  "	local done, start = {}, self.pcFirst\n"                                                        \
  "	local function visit()\n"                                                                      \
  "		for i = 1, self.numMenuItems do\n"                                                            \
  "			local row = self[\"menuItem\" .. i .. \"Child\"].self\n"                                     \
  "			if not done[row.settingKeyName] then\n"                                                      \
  "				done[row.settingKeyName] = true\n"                                                          \
  "				row[method](row)\n"                                                                         \
  "			end\n"                                                                                       \
  "		end\n"                                                                                        \
  "	end\n"                                                                                         \
  "	visit()\n"                                                                                     \
  "	if self.pcList then\n"                                                                         \
  "		self:ScrollPCRows(1)\n"                                                                       \
  "		visit()\n"                                                                                    \
  "		self:ScrollPCRows(#self.pcList - " ROWS " + 1)\n"                                             \
  "		visit()\n"                                                                                    \
  "		self:ScrollPCRows(start)\n"                                                                   \
  "	end\n"                                                                                         \
  "end\n\n"

// Confirming a changed resolution shows a notice before the page closes.
inline constexpr std::array kFrontEndPage = {
    Edit{"function Settings_callout:ResetMenuItem()\n",
         "function Settings_callout:SetPCList(list)\n"
         "	self.pcList = list\n"
         "	self.pcFirst = 1\n"
         "	self.pcKept = {}\n"
         "	self:ShowPCRows()\n"
         "end\n\n" IRONMAN_SCROLL("Settings_callout", "4",
                                  "row.properties.ButtonName = "
                                  "self.__entity.properties[\"ButtonName\" .. i]")
             "function Settings_callout:ResetMenuItem()\n"},
    Edit{"wasHandled = self:SetMenuItem(1)\n", "wasHandled = self:PassEnd(1)\n"},
    Edit{"wasHandled = self:SetMenuItem(self.numMenuItems)\n", "wasHandled = self:PassEnd(-1)\n"},
    Edit{"		self.numMenuItems = 0\n",
         "		if self.__entity.properties.State ~= 1 then\n"
         "			self.pcList = nil\n"
         "		end\n"
         "		self.numMenuItems = 0\n"},
    Edit{R"lua(	for i = 1, self.numMenuItems do
		self["menuItem" .. i .. "Child"].self:SaveSetting()
	end
)lua",
         "	self:ForAllRows(\"SaveSetting\")\n"},
    Edit{R"lua(	for i = 1, self.numMenuItems do
		self["menuItem" .. i .. "Child"].self:ResetDefaultSettings()
	end
)lua",
         "	self:ForAllRows(\"ResetDefaultSettings\")\n"},
    Edit{R"lua(	for i = 1, self.numMenuItems do
		self["menuItem" .. i .. "Child"].self:ResetOriginalSettings()
	end
)lua",
         "	self:ForAllRows(\"ResetOriginalSettings\")\n"},
    Edit{R"lua(	self["menuItem" ..self.currentMenuItem .. "Child"].properties.State = 1
)lua",
         R"lua(	self["menuItem" ..self.currentMenuItem .. "Child"].properties.State = 1
	local brightnessChild = self.__entity:findChild("settings_brightness")
	if self["menuItem" .. num .. "Child"].self.settingKeyName == "Video/Brightness" then
		brightnessChild.properties.Position = vector2.new(640,304)
	else
		brightnessChild.properties.Position = vector2.new(640,-1000)
	end
)lua"},
    Edit{R"lua(			self:SaveSettingsConfirmed()
			_G.director.self.sidecarMgr.self.flow:_FlowBack()
)lua",
         R"lua(			self:SaveSettingsConfirmed()
			if stringTable.lookup("pcvideo:notice") == "1" then
				self.__entity:getParent().self:OpenPopup("sPC_VIDEO_RESTART", "sUI_GLOBALS_Empty", "sUI_GLOBALS_Empty", "sUI_GLOBAL_BUTTONS_OK", "sUI_GLOBALS_Empty", "sUI_GLOBALS_Empty", false)
				self.popup = 3
			else
				_G.director.self.sidecarMgr.self.flow:_FlowBack()
			end
)lua"},
    Edit{"	elseif self.popup == 2 then\n",
         R"lua(	elseif self.popup == 3 then
		if pad:binaryChannelChanged( _G.AcceptKey ) == 1 or pad:binaryChannelChanged( _G.CancelKey ) == 1 then
			wasHandled = true
			self.__entity:getParent().self:ClosePopup()
			self.popup = 0
			_G.director.self.sidecarMgr.self.flow:_FlowBack()
		end
	elseif self.popup == 2 then
)lua"},
};

// The pause menu has five rows and room for seven. With Brightness, the last one, all rows
// move up by two, which leaves the room of two rows for the test picture.
inline constexpr std::array kPauseCallout = {
    Edit{"	self.menuItem5Child = menuChild:findChild(\"menuItem5\")\n",
         R"lua(	self.menuItem5Child = menuChild:findChild("menuItem5")
	self.pcNames = {}
	self.pcRaised = 0
	for i = 6, 7 do
		local row = _createEntity("IGSettings_menuItem", nil, "menuItem" .. i)
		menuChild:addChild(row)
		row.properties.Size = vector2.new(1000, 50)
		row.properties.Position = vector2.new(0, 48 * i - 120)
		self["menuItem" .. i .. "Child"] = row
	end
)lua"},
    Edit{"				local buttonName = self.__entity.properties[\"ButtonName\" .. i];\n",
         "				local buttonName = i > 5 and (self.pcNames[i] or \"\") or self.__entity.properties[\"ButtonName\" .. i];\n"},
    Edit{R"lua(	self.menuChild:findChild("menuItem" .. self.currentMenuItem).properties.State = 1
)lua",
         R"lua(	self.menuChild:findChild("menuItem" .. self.currentMenuItem).properties.State = 1
	local brightnessChild = self.__entity:findChild("igsettings_brightness")
	if self.menuChild:findChild("menuItem" .. num).self.settingKeyName == "Video/Brightness" then
		brightnessChild.properties.Position = vector2.new(500,299)
		self:PC_RaiseRows(2)
	else
		brightnessChild.properties.Position = vector2.new(500,-1000)
		self:PC_RaiseRows(0)
	end
)lua"},
    // Settings uses six rows. Video can use all seven.
    Edit{"	self.screenType = screenType\n",
         "	self.screenType = screenType\n"
         "	_G.PC04_menuActive = true\n"
         "	stringTable.lookup(\"pcvideo:edit open\")\n"
         "	if screenType ~= self.pauseParent.self.SCREENS.PauseSettingsVideo then\n"
         "		local screens = self.pauseParent.self.SCREENS\n"
         "		if self.pcKeyboardList or screenType == screens.PauseSettings or screenType == screens.PauseSettingsMenu then\n"
         "			self.pcNames[6] = stringTable.lookup(\"sPC_CHEATS\")\n"
         "			self.menuItem6Child.self:EnableMenuItem()\n"
         "			self.menuItem6Child:findChild(\"meter\").properties.Color = SidecarUI_INVISIBLE\n"
         "			self.menuItem6Child:findChild(\"toggle\").properties.Color = SidecarUI_INVISIBLE\n"
         "		else\n"
         "			self.menuItem6Child.self.active = false\n"
         "		end\n"
         "		self.menuItem7Child.self.active = false\n"
         "	end\n"
         "	self.pcKeyboardList = nil\n"},
    Edit{"function IGCSettingsMenu:ResetDefaultSettingsConfirmed()\n",
         R"lua(function IGCSettingsMenu:PC_RaiseRows(count)
	if count == self.pcRaised then
		return
	end
	self.pcRaised = count
	for i = 1, 7 do
		self["menuItem" .. i .. "Child"].properties.Position = vector2.new(0, 48 * (i - count) - 120)
	end
	for i = 1, 2 do
		self["menuItem" .. i .. "Child"].properties.Color = count == 0 and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
	end
end

function IGCSettingsMenu:ResetDefaultSettingsConfirmed()
)lua"},
    Edit{R"lua(				for i = 1, self.numMenuItems do
					self["menuItem" .. i .. "Child"].self:SaveSetting()
				end
				_G.director.self.sidecarMgr.self.flow:_FlowBack()
)lua",
         R"lua(				for i = 1, self.numMenuItems do
					self["menuItem" .. i .. "Child"].self:SaveSetting()
				end
				if stringTable.lookup("pcvideo:notice") == "1" then
					UI_OpenPopup(myParent, "sPC_VIDEO_RESTART", "sUI_GLOBALS_Empty", "sUI_GLOBALS_Empty", "sUI_GLOBAL_BUTTONS_OK", "sUI_GLOBALS_Empty", "sUI_GLOBALS_Empty", false)
					self.popup = 3
					return wasHandled
				end
				_G.director.self.sidecarMgr.self.flow:_FlowBack()
)lua"},
    Edit{"	elseif self.popup == 1 then\n",
         R"lua(	elseif self.popup == 3 then
		if pad:binaryChannelChanged( _G.AcceptKey ) == 1 or pad:binaryChannelChanged( _G.CancelKey ) == 1 then
			wasHandled = true
			UI_ExitPopup(myParent)
			self.popup = 0
			_G.director.self.sidecarMgr.self.flow:_FlowBack()
		end
	elseif self.popup == 1 then
)lua"},
};

#undef IRONMAN_SCROLL

// The pages of the menus and the HUD are 1280 pixels wide. They get narrower or lower on
// a picture of another shape, in its middle, see screen_shape.cpp. The title only does
// this for the resolutions of a television. Those that are open when the player chooses
// another shape are placed again.
inline constexpr std::array kPages = {
    Edit{"		self.activeUI[ UIEntity ] = true\n",
         "		self:PC_PlaceUI( UIEntity )\n		self:PC_MenuOpened( UIEntity )\n\n		self.activeUI[ UIEntity ] = true\n"},
    Edit{"function SidecarMgr:RemoveActiveUI( UIEntity, destroy )\n",
         R"lua(function SidecarMgr:PC_MenuOpened( entity )
	local screens = entity.self and entity.self.SCREENS
	local name = string.lower(tostring(entity.properties.Name))
	stringTable.lookup("pcvideo:note KBM09 UI " .. name)
	if name == "ui_hud" or name == "hud" then
		stringTable.lookup("pcvideo:edit hud")
	elseif name == "ui_movie" or name == "ui_cutscene" or name == "ui_cinematic" or name == "ui_intro" or
	       name == "movie" or name == "cutscene" or name == "cinematic" or name == "ui_movieplayer" then
		self.pcMovieRoot = entity
		stringTable.lookup("pcvideo:edit movie")
	end
	local pause = (screens and screens.PauseSettingsVideo) or name == "ui_pause" or name == "pausemenu" or name == "pause"
	local mission = (screens and screens.Suit and screens.Briefing) or name == "evolution" or name == "ui_evolution" or name == "briefing"
	if pause or mission or (screens and screens.MainMenu) or name == "menusystem" then
		self.pcPointerRoot = entity
		stringTable.lookup("pcvideo:edit " .. (pause and "pause" or (mission and "mission" or "root")))
	end
end

function SidecarMgr:PC_PlaceUI( UIEntity )
	local _, _, wide, high = string.find(stringTable.lookup("pcvideo:flat"), "(%S+) (%S+)")
	wide, high = tonumber(wide), tonumber(high)
	if wide == 1 and high == 1 and not self.pcOtherShape then
		return
	end
	self.pcOtherShape = true
	local SizeY = sizesHeight[UIEntity.properties.Name] or 720
	UIEntity.properties.Scale = vector2.new( wide, high )
	UIEntity.properties.Position = vector2.new( (renderUtil.ScreenWidth - 1280 * wide) * 0.5, (renderUtil.ScreenHeight - SizeY * high) * 0.5 )
end

function SidecarMgr:PC_PlaceActiveUI()
	for UIEntity in pairs( self.activeUI ) do
		self:PC_PlaceUI( UIEntity )
	end
end

function SidecarMgr:RemoveActiveUI( UIEntity, destroy )
	if self.pcMovieRoot and self.pcMovieRoot == UIEntity then
		self.pcMovieRoot = nil
		stringTable.lookup("pcvideo:edit movieEnd")
	end
	if self.pcPointerRoot and self.pcPointerRoot == UIEntity then
		self.pcPointerRoot = nil
		_G.PC04_menuActive = nil
		stringTable.lookup("pcvideo:edit close")
	end
)lua"},
};
inline constexpr std::array<Script, 1> kShapeScripts = {{
    {"local SidecarMgr = {", kPages},
}};

// One script takes one list of edits, and these have some for several pages.
inline constexpr auto kFrontEndMenu = Join(Join(kFrontEndVideo, kFrontEndControls), cheats::kFrontEndMenu);
inline constexpr auto kPauseMenu = Join(Join(kPauseVideo, kPauseControls), cheats::kPauseMenu);
inline constexpr auto kPausePage = Join(kPauseCallout, cheats::kPauseList);

inline constexpr std::array<Script, 6> kScripts = {{
    {"local Settings_menuItem = {", kFrontEndRow},
    {"local MenuSystem = {", kFrontEndMenu},
    {"local Settings_callout = {", kFrontEndPage},
    {"local IGSettings_menuItem = {", kPauseRow},
    {"local UI_Pause = {", kPauseMenu},
    {"local IGCSettingsMenu = {", kPausePage},
}};

inline constexpr std::array<Script, 2> kControllerScripts = {{
    {"local Settings_calloutController = {", kFrontEndController},
    {"local IGCSettingsControllerMenu = {", kPauseController},
}};

}  // namespace ironman::video_menu
