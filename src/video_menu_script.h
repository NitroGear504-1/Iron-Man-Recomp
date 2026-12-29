// SPDX-License-Identifier: GPL-3.0-only
// Edits to the title's own menu scripts that add Resolution, Frame Rate, Draw Distance,
// Anti-Aliasing, Anisotropic Filtering and Shadow Resolution to Settings > Video, in the front end and in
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
inline constexpr std::array<Label, 9> kLabels = {{
    {"sPC_VIDEO_RESOLUTION", "RESOLUTION"},
    {"sPC_VIDEO_ASPECT", "ASPECT RATIO"},
    {"sPC_VIDEO_FRAMERATE", "FRAME RATE"},
    {"sPC_VIDEO_DISTANCE", "DRAW DISTANCE"},
    {"sPC_VIDEO_ANTIALIASING", "ANTI-ALIASING"},
    {"sPC_VIDEO_ANISOTROPY", "ANISOTROPIC FILTERING"},
    {"sPC_VIDEO_SHADOWS", "SHADOW RESOLUTION"},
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
					{"sPC_VIDEO_ANTIALIASING", "PC/Antialiasing"},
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
			{"sPC_VIDEO_ANTIALIASING", "PC/Antialiasing"},
			{"sPC_VIDEO_ANISOTROPY", "PC/Anisotropy"},
			{"sPC_VIDEO_SHADOWS", "PC/Shadows"},
			{"sUI_SETTINGS_VideoMenu_ButtonName1", "Video/Brightness"},
		}
		if _G.PC_cheatsPage then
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
		for i = #rows + 1, 8 do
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

// The page of the front end has four rows. Settings > Video has twice that and shows them
// all, see PC_SetTall. Settings > Controls has one more, so its list scrolls. What the player chose in a row is kept while the row shows another setting.
#define IRONMAN_SCROLL(CLASS, ROWS, TEXT)                                                           \
  "function " CLASS ":ShowPCRows()\n"                                                               \
  "	for i = 1, " ROWS " do\n"                                                                      \
  "		local item = self.pcList[self.pcFirst + i - 1]\n"                                             \
  "		local row = self[\"menuItem\" .. i .. \"Child\"]\n"                                           \
  "		local owner = i > 4 and self.pcMore or self.__entity\n"                                      \
  "		local name = \"ButtonName\" .. (i > 4 and i - 4 or i)\n"                                     \
  "		owner.properties[name] = item[1]\n"                                                          \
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

// A second one of the title's own blocks of four rows, below the first, makes a page of
// eight. Each has its panel, lines and animations. The two panels touch halfway between
// the rows, and the whole is a little smaller to fit between the title and the buttons.
// The rows of the second block are menuItem5 to menuItem8 of the first, which does the
// work for both. With Brightness, the last one, the first block makes way for the test
// picture. Only the height of a panel is animated, so without a width it is gone.
#define IRONMAN_TALL_PAGE                                                                          \
  "function Settings_callout:PC_SetTall(tall)\n"                                                   \
  "	self.pcRows = tall and 8 or 4\n"                                                              \
  "	if not tall and not self.pcMore then\n"                                                       \
  "		return\n"                                                                                    \
  "	end\n"                                                                                        \
  "	if not self.pcMore then\n"                                                                    \
  "		local more = _createEntity(\"Settings_callout\", nil, \"calloutMore\")\n"                    \
  "		self.__entity:addChild(more)\n"                                                              \
  "		more.self.pcPart = true\n"                                                                   \
  "		more.properties.Size = vector2.new(1280, 224)\n"                                             \
  "		more.properties.Position = vector2.new(640, 304)\n"                                          \
  "		for i = 1, 4 do\n"                                                                           \
  "			local row = more.self[\"menuItem\" .. i .. \"Child\"]\n"                                    \
  "			row.properties.State = 0\n"                                                                 \
  "			self[\"menuItem\" .. (i + 4) .. \"Child\"] = row\n"                                         \
  "		end\n"                                                                                       \
  "		more.self:PC_Decorate(\"horiz1\", false)\n"                                                  \
  "		more.self:PC_Panel(50, 16)\n"                                                                \
  "		self.pcMore = more\n"                                                                        \
  "	end\n"                                                                                        \
  "	self.pcMore.properties.Color = tall and SidecarUI_VISIBLE or SidecarUI_INVISIBLE\n"           \
  "	self.__entity.properties.Scale = tall and vector2.new(0.8, 0.8) or vector2.new(1, 1)\n"       \
  "	self.__entity.properties.Position = vector2.new(640, tall and 364 or 390)\n"                  \
  "	self:PC_Decorate(\"image\", not tall)\n"                                                      \
  "	self:PC_ShowFirst(true)\n"                                                                    \
  "end\n\n"                                                                                        \
  "function Settings_callout:PC_Decorate(name, shown)\n"                                           \
  "	local lines = self.__entity:findChild(\"menu\"):findChild(\"framework\")\n"                   \
  "	local part = lines and (name == \"\" and lines or lines:findChild(name))\n"                   \
  "	if part then\n"                                                                               \
  "		part.properties.Color = shown and SidecarUI_VISIBLE or SidecarUI_INVISIBLE\n"                \
  "	end\n"                                                                                        \
  "end\n\n"                                                                                        \
  "function Settings_callout:PC_Panel(width, down)\n"                                              \
  "	local back = self.__entity:findChild(\"back\")\n"                                             \
  "	if back then\n"                                                                               \
  "		back.properties.Scale = vector2.new(width, back.properties.Scale.y)\n"                       \
  "		back.properties.Position = vector2.new(640, 112 + down)\n"                                   \
  "	end\n"                                                                                        \
  "end\n\n"                                                                                        \
  "function Settings_callout:PC_ShowFirst(shown)\n"                                                \
  "	local tall = self.pcRows == 8\n"                                                              \
  "	self:PC_Panel(not shown and 0 or tall and 50 or 40, tall and -16 or 0)\n"                     \
  "	self:PC_Decorate(\"\", shown)\n"                                                              \
  "	for i = 1, tall and 4 or 0 do\n"                                                              \
  "		self[\"menuItem\" .. i .. \"Child\"].properties.Color = shown and SidecarUI_VISIBLE or SidecarUI_INVISIBLE\n" \
  "	end\n"                                                                                        \
  "end\n\n"

// Confirming a changed resolution shows a notice before the page closes.
inline constexpr std::array kFrontEndPage = {
    Edit{"function Settings_callout:ResetMenuItem()\n",
         "function Settings_callout:SetPCList(list)\n"
         "	self.pcList = list\n"
         "	self.pcFirst = 1\n"
         "	self.pcKept = {}\n"
         "	self:PC_SetTall(#list == 8)\n"
         "	self:ShowPCRows()\n"
         "end\n\n" IRONMAN_TALL_PAGE IRONMAN_SCROLL("Settings_callout", "self.pcRows",
                                  "row.properties.ButtonName = owner.properties[name]")
             "function Settings_callout:ResetMenuItem()\n"},
    Edit{"wasHandled = self:SetMenuItem(1)\n", "wasHandled = self:PassEnd(1)\n"},
    Edit{"wasHandled = self:SetMenuItem(self.numMenuItems)\n", "wasHandled = self:PassEnd(-1)\n"},
    Edit{"		self.numMenuItems = 0\n",
         "		if self.__entity.properties.State ~= 1 then\n"
         "			self.pcList = nil\n"
         "		elseif not self.pcList and not self.pcPart then\n"
         "			self:PC_SetTall(false)\n"
         "		end\n"
         "		self.numMenuItems = 0\n"},
    Edit{"		self:ResetMenuItem()\n		UI_IntroOutroAnimationDelay_PropertyChange(",
         "		if self.pcRows == 8 then\n"
         "			self.numMenuItems = 8\n"
         "			self.pcMore.properties.State = self.__entity.properties.State\n"
         "		end\n"
         "		if not self.pcPart then\n"
         "			self:ResetMenuItem()\n"
         "		end\n"
         "		UI_IntroOutroAnimationDelay_PropertyChange("},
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
	local test = self["menuItem" .. num .. "Child"].self.settingKeyName == "Video/Brightness"
	if test and self.pcRows == 8 then
		brightnessChild.properties.Position = vector2.new(640,96)
		brightnessChild.properties.Scale = vector2.new(0.6,0.6)
	elseif test then
		brightnessChild.properties.Position = vector2.new(640,304)
	else
		brightnessChild.properties.Position = vector2.new(640,-1000)
	end
	if self.pcRows == 8 then
		self:PC_ShowFirst(not test)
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

// The pause menu has five rows and room for seven. A page with eight scrolls by one row. With
// Brightness, the last one, it scrolls until five are left, which leaves the room of two rows
// for the test picture.
inline constexpr std::array kPauseCallout = {
    Edit{"	self.menuItem5Child = menuChild:findChild(\"menuItem5\")\n",
         R"lua(	self.menuItem5Child = menuChild:findChild("menuItem5")
	self.pcNames = {}
	self.pcRaised = 0
	for i = 6, 8 do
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
		self:PC_RaiseRows(self.numMenuItems - 5)
	else
		brightnessChild.properties.Position = vector2.new(500,-1000)
		if self.numMenuItems <= 7 or num == 1 then
			self:PC_RaiseRows(0)
		elseif num == 7 then
			self:PC_RaiseRows(1)
		else
			self:PC_RaiseRows(math.min(self.pcRaised, 1))
		end
	end
)lua"},
    // The other pages of this menu have no more than five rows.
    Edit{"	self.screenType = screenType\n",
         "	self.screenType = screenType\n"
         "	if screenType ~= self.pauseParent.self.SCREENS.PauseSettingsVideo then\n"
         "		self.menuItem6Child.self.active = false\n"
         "		self.menuItem7Child.self.active = false\n"
         "		self.menuItem8Child.self.active = false\n"
         "	end\n"},
    Edit{"function IGCSettingsMenu:ResetDefaultSettingsConfirmed()\n",
         R"lua(function IGCSettingsMenu:PC_RaiseRows(count)
	self.pcRaised = count
	for i = 1, 8 do
		self["menuItem" .. i .. "Child"].properties.Position = vector2.new(0, 48 * (i - count) - 120)
	end
	for i = 1, self.numMenuItems do
		self["menuItem" .. i .. "Child"].properties.Color = i > count and i - count <= 7 and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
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
#undef IRONMAN_TALL_PAGE

// The pages of the menus and the HUD are 1280 pixels wide. They get narrower or lower on
// a picture of another shape, in its middle, see screen_shape.cpp. The title only does
// this for the resolutions of a television. Those that are open when the player chooses
// another shape are placed again.
inline constexpr std::array kPages = {
    Edit{"		self.activeUI[ UIEntity ] = true\n",
         "		self:PC_PlaceUI( UIEntity )\n\n		self.activeUI[ UIEntity ] = true\n"},
    Edit{"function SidecarMgr:RemoveActiveUI( UIEntity, destroy )\n",
         R"lua(function SidecarMgr:PC_PlaceUI( UIEntity )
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
