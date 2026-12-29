// SPDX-License-Identifier: GPL-3.0-only
// Edits to the title's own menu scripts for the settings of the PC, in the front end and in the
// pause menu: Resolution, Aspect Ratio and Frame Rate in Settings > Video, and Settings >
// Graphics with Draw Distance, Anti-Aliasing, Anisotropic Filtering and Shadow Resolution.
// The title's menu flow has a fixed set of pages, so Graphics and Cheats are the Video page
// with other rows: _G.PC_page tells which one was chosen. The lists that lead to them are in
// cheat_script.h.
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
inline constexpr std::array<Label, 10> kLabels = {{
    {"sPC_GRAPHICS", "GRAPHICS"},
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
         R"lua(				self.settingsCalloutChild.self:SetPCList(_G.PC_page == "Graphics" and {
					{"sPC_VIDEO_DISTANCE", "PC/Distance"},
					{"sPC_VIDEO_ANTIALIASING", "PC/Antialiasing"},
					{"sPC_VIDEO_ANISOTROPY", "PC/Anisotropy"},
					{"sPC_VIDEO_SHADOWS", "PC/Shadows"},
				} or {
					{"sPC_VIDEO_RESOLUTION", "PC/Resolution"},
					{"sPC_VIDEO_ASPECT", "PC/Aspect"},
					{"sPC_VIDEO_FRAMERATE", "PC/FrameRate"},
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
// 3 too, seen from behind, with R1 and R2 on the left. button_icons.cpp gives them their usual
// sides, which are those of the labels. If it can not, the labels change sides.
// tagContent takes the id of a text and gives the text, so it can not be copied from one
// label to another. The texts are.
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
           "	if icons then\n"                                                                   \
           "		local turned = stringTable.lookup(\"pcvideo:shoulders " NAME "\") == \"1\"\n"     \
           "		local tags = ps3:findChild(\"controlTags1\")\n"                                   \
           "		for _, button in ipairs({\"tButton_tag1\", \"bButton_tag1\"}) do\n"               \
           "			local left, right = tags:findChild(\"L\" .. button), tags:findChild(\"R\" .. button)\n" \
           "			left:findChild(\"controllerTagText\").properties.String = (turned and left or right).properties.tagContent\n" \
           "			right:findChild(\"controllerTagText\").properties.String = (turned and right or left).properties.tagContent\n" \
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
			{"sUI_SETTINGS_VideoMenu_ButtonName1", "Video/Brightness"},
		}
		if _G.PC_page == "Graphics" then
			self.settingsMenu.properties.MenuName = "sPC_GRAPHICS"
			rows = {
				{"sPC_VIDEO_DISTANCE", "PC/Distance"},
				{"sPC_VIDEO_ANTIALIASING", "PC/Antialiasing"},
				{"sPC_VIDEO_ANISOTROPY", "PC/Anisotropy"},
				{"sPC_VIDEO_SHADOWS", "PC/Shadows"},
			}
		elseif _G.PC_page == "Cheats" then
			self.settingsMenu.properties.MenuName = "sPC_CHEATS"
			rows = {
				{"sPC_CHEAT_HEALTH", "PC/Health"},
				{"sPC_CHEAT_ENERGY", "PC/Energy"},
				{"sPC_CHEAT_RELOAD", "PC/Reload"},
			}
		end
		for i = 1, #rows do
			self.settingsMenu.properties["ButtonName" .. i] = rows[i][1]
			self.settingsMenu:findChild("menuItem" .. i).self:EnableMenuItem()
		end
		for i = #rows + 1, 5 do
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

// The page of the front end has four rows. Settings > Controls has a fifth, which is the last
// row of a second one of the title's own blocks of four. That block is 80 high instead of 224,
// and its panel starts where the fourth row ends. The panel of the first block moves up to end
// there: its height is animated, so it can not get smaller. The other rows and lines of the
// second block are hidden, and what is in it keeps its size.
inline constexpr std::string_view kFiveRows = R"lua(function Settings_callout:SetPCList(list)
	self:PC_SetFive(#list == 5)
	for i, item in ipairs(list) do
		local owner = i == 5 and self.pcMore or self.__entity
		local name = "ButtonName" .. (i == 5 and 4 or i)
		owner.properties[name] = item[1]
		local row = self["menuItem" .. i .. "Child"]
		row.properties.ButtonName = owner.properties[name]
		row:SetSettingsWidget(item[2])
	end
	self.pcPlaced = true
end

function Settings_callout:PC_SetFive(five)
	self.pcFive = five
	if not self.pcMore then
		if not five then
			return
		end
		local size = 80 / 224
		local more = _createEntity("Settings_callout", nil, "calloutMore")
		self.__entity:addChild(more)
		more.self.pcPart = true
		more.properties.Size = vector2.new(1280, 224)
		more.properties.Scale = vector2.new(1, size)
		more.properties.Position = vector2.new(640, 206 + 40)
		for i = 1, 3 do
			more.properties["ButtonName" .. i] = "sUI_GLOBALS_Empty"
			more.self["menuItem" .. i .. "Child"].properties.Color = SidecarUI_INVISIBLE
		end
		for i = 1, 4 do
			more.self["menuItem" .. i .. "Child"].properties.State = 0
			more.self:PC_Decorate("horiz" .. i, false)
		end
		more.self:PC_Decorate("image", false)
		more:findChild("menu").properties.Scale = vector2.new(1, 1 / size)
		-- it is hidden 1000 above, which is on the screen in a lower block
		local brightness = more:findChild("settings_brightness")
		brightness.properties.Position = vector2.new(640, -1000 / size)
		brightness.properties.Color = SidecarUI_INVISIBLE
		local row = more.self.menuItem4Child
		row.properties.Position = vector2.new(0, -15.3)
		more.self:PC_Decorate("horiz5", true, 8.7)
		self.menuItem5Child = row
		self.pcMore = more
	end
	self.pcMore.properties.Color = five and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
	self:PC_Decorate("image", not five)
	local back = self.__entity:findChild("back")
	if back then
		back.properties.Position = vector2.new(640, five and 94 or 112.31)
	end
end

function Settings_callout:PC_Decorate(name, shown, y)
	local lines = self.__entity:findChild("menu"):findChild("framework")
	local part = lines and lines:findChild(name)
	if part then
		part.properties.Color = shown and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
	end
	if part and y then
		part.properties.Position = vector2.new(part.properties.Position.x, y)
	end
end

function Settings_callout:ResetMenuItem()
)lua";

// Confirming a changed resolution shows a notice before the page closes.
inline constexpr std::array kFrontEndPage = {
    Edit{"function Settings_callout:ResetMenuItem()\n", kFiveRows},
    // The pages of the title do not call SetPCList.
    Edit{"		self.numMenuItems = 0\n",
         "		if self.__entity.properties.State == 1 and not self.pcPlaced and not self.pcPart then\n"
         "			self:PC_SetFive(false)\n"
         "		end\n"
         "		self.pcPlaced = false\n"
         "		self.numMenuItems = 0\n"},
    Edit{"		self:ResetMenuItem()\n		UI_IntroOutroAnimationDelay_PropertyChange(",
         "		if self.pcFive then\n"
         "			self.numMenuItems = 5\n"
         "			self.pcMore.properties.State = self.__entity.properties.State\n"
         "		end\n"
         "		if not self.pcPart then\n"
         "			self:ResetMenuItem()\n"
         "		end\n"
         "		UI_IntroOutroAnimationDelay_PropertyChange("},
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

// The pause menu has five rows and room for seven. The list of settings needs a sixth, for
// Cheats. The entity has names for five.
inline constexpr std::array kPauseCallout = {
    // The lines between the rows are pictures of the page, and scripts can not make a picture.
    // The brightness test has the same one, so the line above the sixth row is one of these with
    // everything else hidden.
    Edit{"function IGCSettingsMenu:OnEntityPropertyChanged(event)\n",
         R"lua(function IGCSettingsMenu:PC_AddLine()
	local line = _createEntity("IGSettings_brightness", nil, "pcLine")
	self.__entity:addChild(line)
	-- of its corner, and its middle is at 500, 150
	line.properties.Position = vector2.new(0, 89.75)
	-- it is 980 wide and cuts off what is wider, as the line is
	local bars = line:findChild("barGroup")
	if bars then
		bars.properties.Size = vector2.new(1040, 280)
	end
	for _, name in ipairs({"text", "background", "barGroup1", "barGroup2", "barGroup4", "barGroup5", "barGroup6", "brightnessBar2", "dividerBot2"}) do
		local part = line:findChild(name)
		if part then
			part.properties.Color = SidecarUI_INVISIBLE
		end
	end
	line:findChild("barGroup3").properties.Position = vector2.new(0, 0)
	local divider = line:findChild("dividerTop2")
	divider.properties.Position = vector2.new(0, 0)
	divider.properties.Scale = vector2.new(16.15, 1)
	divider.properties.Color = color.new(1, 1, 1, 0.2)
	line.properties.Color = SidecarUI_INVISIBLE
	self.pcLine = line
end

function IGCSettingsMenu:OnEntityPropertyChanged(event)
)lua"},
    Edit{"	self.menuItem5Child = menuChild:findChild(\"menuItem5\")\n",
         R"lua(	self.menuItem5Child = menuChild:findChild("menuItem5")
	local row = _createEntity("IGSettings_menuItem", nil, "menuItem6")
	menuChild:addChild(row)
	row.properties.Size = vector2.new(1000, 50)
	row.properties.Position = vector2.new(0, 168)
	self.menuItem6Child = row
	self:PC_AddLine()
)lua"},
    Edit{"				local buttonName = self.__entity.properties[\"ButtonName\" .. i];\n",
         "				local buttonName = i == 6 and stringTable.lookup(\"sPC_CHEATS\") or self.__entity.properties[\"ButtonName\" .. i];\n"},
    Edit{R"lua(	self.menuChild:findChild("menuItem" .. self.currentMenuItem).properties.State = 1
)lua",
         R"lua(	self.menuChild:findChild("menuItem" .. self.currentMenuItem).properties.State = 1
	local brightnessChild = self.__entity:findChild("igsettings_brightness")
	if self.menuChild:findChild("menuItem" .. num).self.settingKeyName == "Video/Brightness" then
		brightnessChild.properties.Position = vector2.new(500,299)
	else
		brightnessChild.properties.Position = vector2.new(500,-1000)
	end
)lua"},
    Edit{"	self.screenType = screenType\n",
         "	self.screenType = screenType\n"
         "	self.pcLine.properties.Color = screenType == self.pauseParent.self.SCREENS.PauseSettings and SidecarUI_VISIBLE or SidecarUI_INVISIBLE\n"
         "	self.menuItem6Child.self:EnableMenuItem()\n"
         "	self.menuItem6Child.self.active = screenType == self.pauseParent.self.SCREENS.PauseSettings\n"},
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
