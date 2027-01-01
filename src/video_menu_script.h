// SPDX-License-Identifier: GPL-3.0-only
// Edits to the title's own menu scripts for the settings of the PC, in the front end and in the
// pause menu: Resolution, Aspect Ratio, Frame Rate, V-Sync, Field of View and Sharpening in
// Settings > Video, and Settings > Graphics with Draw Distance, Upscaling, Upscaling Quality,
// Anti-Aliasing, Anisotropic Filtering, Shadow Resolution and Enhanced Lighting. Settings > HDR
// Settings is only there where the display has HDR, and Settings > Ray
// Tracing has Ambient Occlusion, Sun Shadows, Reflections and Global Illumination, and is only
// there where the graphics card can do it.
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
inline constexpr std::array<Label, 53> kLabels = {{
    {"sPC_GRAPHICS", "GRAPHICS"},
    {"sPC_HDR_SETTINGS", "HDR SETTINGS"},
    {"sPC_HDR", "HDR"},
    {"sPC_HDR_PAPER", "PAPER WHITE"},
    {"sPC_HDR_PEAK", "PEAK BRIGHTNESS"},
    {"sPC_HDR_SHADOWS", "SHADOWS"},
    {"sPC_HDR_UI", "UI BRIGHTNESS"},
    {"sPC_VIDEO_RESOLUTION", "RESOLUTION"},
    {"sPC_VIDEO_ASPECT", "ASPECT RATIO"},
    {"sPC_VIDEO_FRAMERATE", "MAX FRAME RATE"},
    {"sPC_VIDEO_VSYNC", "V-SYNC"},
    {"sPC_VIDEO_FOV", "FIELD OF VIEW"},
    {"sPC_VIDEO_SHARPENING", "SHARPENING"},
    {"sPC_RAY_TRACING", "RAY TRACING"},
    {"sPC_RAYS_OCCLUSION", "AMBIENT OCCLUSION"},
    {"sPC_RAYS_SHADOWS", "SUN SHADOWS"},
    {"sPC_RAYS_REFLECTIONS", "REFLECTIONS"},
    {"sPC_RAYS_LIGHT", "GLOBAL ILLUMINATION"},
    {"sPC_RAYS_QUALITY", "RAY TRACING QUALITY"},
    {"sPC_RAYS_PATHS", "PATH TRACING"},
    {"sPC_VIDEO_DISTANCE", "DRAW DISTANCE"},
    {"sPC_VIDEO_UPSCALING", "UPSCALING"},
    {"sPC_VIDEO_UPSCALING_QUALITY", "UPSCALING QUALITY"},
    {"sPC_VIDEO_ANTIALIASING", "ANTI-ALIASING"},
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
    {"sPC_VIDEO_LIGHTING", "ENHANCED LIGHTING"},
    {"sPC_CONTROLS_ICONS", "BUTTON ICONS"},
    {"sPC_VIDEO_RESTART", "The new settings will be used the next time you start the game."},
}};

// The settings row of both menus. A row with a "PC/" key gets its values from
// the host and not from the save game.
// Some, such as Field of View, have the title's own meter, which goes from 0 to 100, and the
// text of the toggle beside it. The rows are shared by pages, so all that is undone for the
// next setting.
inline constexpr std::string_view kRowOpen = R"lua(	self.settingKeyName = event.settingKeyName
	self.PC_ShowSlider = function(self, on)
		if on == (self.pcSlider or false) then
			return
		end
		self.pcSlider = on
		local toggle, meter = self.__entity:findChild("toggle"), self.__entity:findChild("meter")
		local shown = on and SidecarUI_INVISIBLE or SidecarUI_VISIBLE
		toggle:findChild("bumperLeft").properties.Color = shown
		toggle:findChild("bumperRight").properties.Color = shown
		local panel = toggle:findChild("panel")
		if panel then
			panel.properties.Color = shown
		else
			toggle:findChild("back").properties.Color = on and SidecarUI_INVISIBLE or color.new(1, 1, 1, 0.3)
		end
		local text = toggle.self.toggleTextChild
		if on then
			self.pcTextX, self.pcTextY = text.properties.Position.x, text.properties.Position.y
			text.properties.Position = vector2.new(-95, self.pcTextY)
			-- The step can be smaller than what the meter can show, so the number is kept here too.
			self.PC_SetStep = function(row, value)
				meter.properties.SettingValue = value * row.pcStep
				row.pcIndex, row.pcShown = value, meter.properties.SettingValue
			end
			meter.self.GetSetting = function(this)
				if self.pcIndex and this.__entity.properties.SettingValue == self.pcShown then
					return self.pcIndex
				end
				return math.floor(this.__entity.properties.SettingValue / self.pcStep + 0.5)
			end
			meter.self.UpdateSetting = function(this, direction)
				local stride = tonumber(stringTable.lookup("pcvideo:stride " .. self.pcSetting)) or 1
				local value = this:GetSetting() + direction * stride
				self:PC_SetStep(math.max(0, math.min(self.numOptions - 1, value)))
				self:SendEventToFlowMgr()
			end
		else
			text.properties.Position = vector2.new(self.pcTextX, self.pcTextY)
			meter.self.GetSetting = nil
			meter.self.UpdateSetting = nil
		end
	end
	self.PC_ShowDegrees = function(self)
		local toggle = self.__entity:findChild("toggle").self
		toggle.toggleTextChild.properties.String = stringTable.lookup("pcvideo:label " .. self.pcSetting .. " " .. self.inputEntity.self:GetSetting())
	end
	-- With an upscaler, Anti-Aliasing has the name of that. What the player chose for it stays
	-- as it is below that, for when there is none again.
	self.PC_ShowUpscaler = function(self)
		local row, from = _G.PC_smoothingRow, _G.PC_upscalerRow
		if not row or not from then
			return
		end
		local toggle, chosen = row.inputEntity.self, from.inputEntity.self
		local index = chosen:GetSetting()
		local on = index > 0
		toggle.UpdateSetting = on and function() end or nil
		toggle.toggleTextChild.properties.String = on and chosen.togglers[index] or toggle.togglers[toggle:GetSetting()]
		for _, name in ipairs({"bumperLeft", "bumperRight"}) do
			row.__entity:findChild("toggle"):findChild(name).properties.Color = on and SidecarUI_INVISIBLE or SidecarUI_VISIBLE
		end
	end
	if _G.PC_smoothingRow == self then
		local toggle = self.__entity:findChild("toggle")
		toggle.self.UpdateSetting = nil
		if not self.pcSlider then
			toggle:findChild("bumperLeft").properties.Color = SidecarUI_VISIBLE
			toggle:findChild("bumperRight").properties.Color = SidecarUI_VISIBLE
		end
		_G.PC_smoothingRow = nil
	end
	if _G.PC_upscalerRow == self then
		_G.PC_upscalerRow = nil
	end
	self:PC_ShowSlider(string.sub(self.settingKeyName, 1, 3) == "PC/" and stringTable.lookup("pcvideo:slider " .. string.sub(self.settingKeyName, 4)) == "1")
	self.pcSetting = nil
	if string.sub(self.settingKeyName, 1, 3) == "PC/" then
		local name = string.sub(self.settingKeyName, 4)
		self.pcSetting = name
		self.originalValue = tonumber(stringTable.lookup("pcvideo:get " .. name))
		self.defaultValue = tonumber(stringTable.lookup("pcvideo:default " .. name))
		self.numOptions = tonumber(stringTable.lookup("pcvideo:count " .. name))
		self.inputEntity = self.__entity:findChild("toggle")
		self.inputEntity.self:ClearToggleItems()
		-- A slider has too many for that, and looks up the one it shows.
		for i = 0, self.pcSlider and -1 or self.numOptions - 1 do
			self.inputEntity.self:AddToggleItem(stringTable.lookup("pcvideo:label " .. name .. " " .. i))
		end
		self.inputEntity.properties.Color = SidecarUI_VISIBLE
		if self.pcSlider then
			self.inputEntity = self.__entity:findChild("meter")
			self.inputEntity.properties.Color = SidecarUI_VISIBLE
			self.pcStep = 100 / (self.numOptions - 1)
			self:PC_SetStep(self.originalValue)
			self.originalValue = self.originalValue * self.pcStep
			self.defaultValue = self.defaultValue * self.pcStep
			self:PC_ShowDegrees()
			return
		end
		self.__entity:findChild("meter").properties.Color = SidecarUI_INVISIBLE
		self.inputEntity.properties.SettingValue = self.originalValue
		self.inputEntity.self.toggleTextChild.properties.String = self.inputEntity.self.togglers[self.originalValue]
		if name == "Upscaling" then
			_G.PC_upscalerRow = self
		elseif name == "Antialiasing" then
			_G.PC_smoothingRow = self
		end
		self:PC_ShowUpscaler()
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
    "		elseif self.pcSetting == \"FieldOfView\" then\n"
    "			self:PC_WidenCamera()\n"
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
           "function " NAME ":PC_WidenCamera()\n"                                                \
           "	local camera = _G.director.self.scriptCamera\n"                                     \
           "	if camera and camera.self.PC_ShowFieldOfView then\n"                                \
           "		camera.self:PC_ShowFieldOfView()\n"                                                \
           "	end\n"                                                                              \
           "end\n\n"                                                                            \
           "function " NAME ":SendEventToFlowMgr(event)\n"                                       \
           "	if self.pcSetting then\n"                                                            \
           "		stringTable.lookup(\"pcvideo:preview \" .. self.pcSetting .. \" \" .. "             \
           "self.inputEntity.self:GetSetting())\n"                                               \
           "		self:PC_ShowUpscaler()\n"                                                          \
           "		if self.pcSlider then\n"                                                          \
           "			self:PC_ShowDegrees()\n"                                                          \
           "		end\n"                                                                             \
           "		if self.pcSetting == \"FieldOfView\" then\n"                                       \
           "			self:PC_WidenCamera()\n"                                                          \
           "		end\n"                                                                             \
           "		return\n"                                                                           \
           "	end\n"}

inline constexpr std::array kFrontEndRow = {IRONMAN_ROW_EDITS("Settings_menuItem")};
inline constexpr std::array kPauseRow = {IRONMAN_ROW_EDITS("IGSettings_menuItem")};
#undef IRONMAN_ROW_EDITS

// The brightness test picture is off screen until the Brightness row is
// selected. It fits above the title of the page at 42% size, and under the last row
// in the pause menu at 35%.
inline constexpr std::array kFrontEndVideo = {
    Edit{R"lua(				self.settingsCalloutChild.properties.ButtonName1 = "sUI_SETTINGS_VideoMenu_ButtonName1"
				for i = 2, 4 do
					self.settingsCalloutChild.properties["ButtonName" .. i] = "sUI_GLOBALS_Empty"
				end
)lua",
         R"lua(				self.settingsCalloutChild.self:SetPCList(_G.PC_page == "RayTracing" and {
					{"sPC_RAYS_PATHS", "PC/PathTracing"},
					{"sPC_RAYS_OCCLUSION", "PC/RayTracing"},
					{"sPC_RAYS_SHADOWS", "PC/RayShadows"},
					{"sPC_RAYS_REFLECTIONS", "PC/RayReflections"},
					{"sPC_RAYS_LIGHT", "PC/RayLight"},
					{"sPC_RAYS_QUALITY", "PC/RayQuality"},
				} or _G.PC_page == "HDR" and {
					{"sPC_HDR", "PC/Hdr"},
					{"sPC_HDR_PAPER", "PC/HdrPaper"},
					{"sPC_HDR_PEAK", "PC/HdrPeak"},
					{"sPC_HDR_SHADOWS", "PC/HdrShadows"},
					{"sPC_HDR_UI", "PC/HdrUi"},
				} or _G.PC_page == "Graphics" and {
					{"sPC_VIDEO_DISTANCE", "PC/Distance"},
					{"sPC_VIDEO_UPSCALING", "PC/Upscaling"},
					{"sPC_VIDEO_UPSCALING_QUALITY", "PC/UpscalingQuality"},
					{"sPC_VIDEO_ANTIALIASING", "PC/Antialiasing"},
					{"sPC_VIDEO_ANISOTROPY", "PC/Anisotropy"},
					{"sPC_VIDEO_SHADOWS", "PC/Shadows"},
					{"sPC_VIDEO_LIGHTING", "PC/Lighting"},
				} or {
					{"sPC_VIDEO_RESOLUTION", "PC/Resolution"},
					{"sPC_VIDEO_ASPECT", "PC/Aspect"},
					{"sPC_VIDEO_FRAMERATE", "PC/FrameRate"},
					{"sPC_VIDEO_VSYNC", "PC/VSync"},
					{"sPC_VIDEO_FOV", "PC/FieldOfView"},
					{"sPC_VIDEO_SHARPENING", "PC/Sharpening"},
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
			{"sPC_VIDEO_VSYNC", "PC/VSync"},
			{"sPC_VIDEO_FOV", "PC/FieldOfView"},
			{"sPC_VIDEO_SHARPENING", "PC/Sharpening"},
			{"sUI_SETTINGS_VideoMenu_ButtonName1", "Video/Brightness"},
		}
		if _G.PC_page == "Keyboard" then
			stringTable.lookup("pcvideo:edit start 1")
			self.settingsMenu.properties.MenuName = "sPC_KEYBOARD"
			self.settingsMenu.self.pcKeyFirst = nil
			self.settingsMenu.self.pcKeyPage = true
			rows = {}
			for k = 0, 6 do rows[k+1] = {"sPC_BIND" .. k, "PC/Key" .. k} end
		elseif _G.PC_page == "HDR" then
			self.settingsMenu.properties.MenuName = "sPC_HDR_SETTINGS"
			rows = {
				{"sPC_HDR", "PC/Hdr"},
				{"sPC_HDR_PAPER", "PC/HdrPaper"},
				{"sPC_HDR_PEAK", "PC/HdrPeak"},
				{"sPC_HDR_SHADOWS", "PC/HdrShadows"},
				{"sPC_HDR_UI", "PC/HdrUi"},
			}
		elseif _G.PC_page == "Graphics" then
			self.settingsMenu.properties.MenuName = "sPC_GRAPHICS"
			rows = {
				{"sPC_VIDEO_DISTANCE", "PC/Distance"},
				{"sPC_VIDEO_UPSCALING", "PC/Upscaling"},
				{"sPC_VIDEO_UPSCALING_QUALITY", "PC/UpscalingQuality"},
				{"sPC_VIDEO_ANTIALIASING", "PC/Antialiasing"},
				{"sPC_VIDEO_ANISOTROPY", "PC/Anisotropy"},
				{"sPC_VIDEO_SHADOWS", "PC/Shadows"},
				{"sPC_VIDEO_LIGHTING", "PC/Lighting"},
			}
		elseif _G.PC_page == "RayTracing" then
			self.settingsMenu.properties.MenuName = "sPC_RAY_TRACING"
			rows = {
				{"sPC_RAYS_PATHS", "PC/PathTracing"},
				{"sPC_RAYS_OCCLUSION", "PC/RayTracing"},
				{"sPC_RAYS_SHADOWS", "PC/RayShadows"},
				{"sPC_RAYS_REFLECTIONS", "PC/RayReflections"},
				{"sPC_RAYS_LIGHT", "PC/RayLight"},
				{"sPC_RAYS_QUALITY", "PC/RayQuality"},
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
			if i > 5 then
				self.settingsMenu.self["pcName" .. i] = stringTable.lookup(rows[i][1])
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

// The page of the front end has four rows. Pages with a fifth to a seventh have those from a
// second one of the title's own blocks of four. That block is 80, 128 or 154 high instead of 224,
// and its panel starts where the fourth row ends. The panel of the first block moves up to end
// there: its height is animated, so it can not get smaller. The other rows and lines of the
// second block are hidden, and what is in it keeps its size.
inline constexpr std::string_view kMoreRows = R"lua(function Settings_callout:SetPCList(list)
	self:PC_SetRows(#list)
	for i, item in ipairs(list) do
		local owner = i > 4 and self.pcMore or self.__entity
		local name = "ButtonName" .. (i > 4 and i - 4 or i)
		owner.properties[name] = item[1]
		local row = self["menuItem" .. i .. "Child"]
		row.properties.ButtonName = owner.properties[name]
		self:PC_ClearRow(row)
		row.self.settingKeyName = item[2]
		row:SetSettingsWidget(item[2])
	end
	for i = #list + 1, 4 do
		self.__entity.properties["ButtonName" .. i] = "sUI_GLOBALS_Empty"
		self["menuItem" .. i .. "Child"].properties.ButtonName = self.__entity.properties["ButtonName" .. i]
		self:PC_ClearRow(self["menuItem" .. i .. "Child"])
	end
	self.pcPlaced = true
end

-- A row takes its setting a little after it is asked to. What the last page had
-- in it must not show until then.
function Settings_callout:PC_ClearRow(row)
	row:findChild("meter").properties.Color = SidecarUI_INVISIBLE
	row:findChild("toggle").properties.Color = SidecarUI_INVISIBLE
end

function Settings_callout:PC_SetRows(count)
	local extra = math.max(0, count - 4)
	self.pcExtra = extra
	if not self.pcMore then
		if extra == 0 then
			return
		end
		local more = _createEntity("Settings_callout", nil, "calloutMore")
		self.__entity:addChild(more)
		more.self.pcPart = true
		more.properties.Size = vector2.new(1280, 224)
		for i = 1, 4 do
			more.self["menuItem" .. i .. "Child"].properties.State = 0
		end
		for i = 1, 3 do
			more.self:PC_Decorate("horiz" .. i, false)
		end
		more.self:PC_Decorate("image", false)
		more:findChild("settings_brightness").properties.Color = SidecarUI_INVISIBLE
		self.menuItem5Child = more.self.menuItem1Child
		self.menuItem6Child = more.self.menuItem2Child
		self.menuItem7Child = more.self.menuItem3Child
		self.pcMore = more
	end
	local more = self.pcMore
	if extra > 0 then
		-- with three, the names of the buttons are close below
		local high = 48 * extra + (extra > 2 and 10 or 32)
		local size = high / 224
		more.properties.Scale = vector2.new(1, size)
		more.properties.Position = vector2.new(640, 206 + high / 2)
		more:findChild("menu").properties.Scale = vector2.new(1, 1 / size)
		-- it is hidden 1000 above, which is on the screen in a lower block
		more:findChild("settings_brightness").properties.Position = vector2.new(640, -1000 / size)
		-- from the middle of that block's menu, which is 2 above that of the block
		local top = 206 - (206 + high / 2 - 2 * size)
		for i = 1, 4 do
			more.properties["ButtonName" .. i] = "sUI_GLOBALS_Empty"
			local row = more.self["menuItem" .. i .. "Child"]
			row.properties.Color = i <= extra and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
			row.properties.Position = vector2.new(0, top + 48 * i - 24)
		end
		more.self:PC_Decorate("horiz4", extra > 1, top + 48)
		more.self:PC_Decorate("horiz3", extra > 2, top + 96)
		more.self:PC_Decorate("horiz5", true, top + 48 * extra)
	end
	more.properties.Color = extra > 0 and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
	self:PC_Decorate("image", extra == 0)
	local back = self.__entity:findChild("back")
	if back then
		back.properties.Position = vector2.new(640, extra > 0 and 94 or 112.31)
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
    Edit{"function Settings_callout:ResetMenuItem()\n", kMoreRows},
    // The pages of the title do not call SetPCList.
    Edit{"		self.numMenuItems = 0\n",
         "		if self.__entity.properties.State == 1 and not self.pcPlaced and not self.pcPart then\n"
         "			self:PC_SetRows(4)\n"
         "		end\n"
         "		self.pcPlaced = false\n"
         "		self.numMenuItems = 0\n"},
    Edit{"		self:ResetMenuItem()\n		UI_IntroOutroAnimationDelay_PropertyChange(",
         "		if (self.pcExtra or 0) > 0 then\n"
         "			self.numMenuItems = 4 + self.pcExtra\n"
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
		brightnessChild.properties.Position = vector2.new(640,-168)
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

// The pause panel shows seven rows. The list of settings can have nine, and scrolls. Brightness still reserves two rows for its preview.
inline constexpr std::array kPauseCallout = {
    // The lines between the rows are pictures of the page, and scripts can not make a picture.
    // The brightness test has the same one, so the line above the sixth row is one of these with
    // everything else hidden. The one above the seventh is another.
    Edit{"function IGCSettingsMenu:OnEntityPropertyChanged(event)\n",
         R"lua(function IGCSettingsMenu:PC_AddLine(name, y)
	local line = _createEntity("IGSettings_brightness", nil, name)
	self.__entity:addChild(line)
	-- of its corner, and its middle is at 500, 150
	line.properties.Position = vector2.new(0, y)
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
	self[name] = line
end

function IGCSettingsMenu:OnEntityPropertyChanged(event)
)lua"},
    Edit{"	self.menuItem5Child = menuChild:findChild(\"menuItem5\")\n",
         R"lua(	self.menuItem5Child = menuChild:findChild("menuItem5")
	for i = 6, 9 do
		local row = _createEntity("IGSettings_menuItem", nil, "menuItem" .. i)
		menuChild:addChild(row)
		row.properties.Size = vector2.new(1000, 50)
		row.properties.Position = vector2.new(0, 48 * i - 120)
		self["menuItem" .. i .. "Child"] = row
	end
	for i = 8, 9 do
		local row = self["menuItem" .. i .. "Child"]
		row.self.active = false
		row.properties.Color = SidecarUI_INVISIBLE
	end
	self:PC_AddLine("pcLine", 89.75)
	self:PC_AddLine("pcLine2", 137.75)
)lua"},
    Edit{"				local buttonName = self.__entity.properties[\"ButtonName\" .. i];\n",
         "				local buttonName = i > 5 and (self[\"pcName\" .. i] or \"\") or self.__entity.properties[\"ButtonName\" .. i];\n"},
    Edit{R"lua(	self.menuChild:findChild("menuItem" .. self.currentMenuItem).properties.State = 1
)lua",
         R"lua(	self.menuChild:findChild("menuItem" .. self.currentMenuItem).properties.State = 1
	local brightnessChild = self.__entity:findChild("igsettings_brightness")
	if self.menuChild:findChild("menuItem" .. num).self.settingKeyName == "Video/Brightness" then
		brightnessChild.properties.Position = vector2.new(500,299)
		self:PC_RaiseRows(self.numMenuItems - 5)
	else
		brightnessChild.properties.Position = vector2.new(500,-1000)
		-- The list only moves as far as it has to.
		local first = math.min(self.pcRaised or 0, math.max(0, self.numMenuItems - 7))
		self:PC_RaiseRows(math.max(num - 7, math.min(first, num - 1)))
	end
)lua"},
    Edit{"	self.screenType = screenType\n",
         R"lua(	self.screenType = screenType
	_G.PC04_menuActive = true
	stringTable.lookup("pcvideo:edit open")
	self.pcRaised = 0
	local screens = self.pauseParent.self.SCREENS
	local settings = screenType == screens.PauseSettings
	for i = 8, 9 do
		local row = self["menuItem" .. i .. "Child"]
		if settings and i <= DEVICE_SELECTOR then
			row.self:EnableMenuItem()
		else
			row.self.active = false
			row.properties.Color = SidecarUI_INVISIBLE
		end
	end
	if screenType ~= screens.PauseSettingsVideo then
		for i = 6, 7 do
			local row = self["menuItem" .. i .. "Child"]
			if settings then
				row.self:EnableMenuItem()
			else
				row.self.active = false
			end
		end
	end
)lua"},
    Edit{"function IGCSettingsMenu:ResetDefaultSettingsConfirmed()\n",
         R"lua(function IGCSettingsMenu:PC_RaiseRows(count)
	self.pcRaised = count
	local last = math.min(self.numMenuItems, count + 7)
	for i = 1, 9 do
		local row = self["menuItem" .. i .. "Child"]
		row.properties.Position = vector2.new(0, 48 * (i - count) - 120)
		row.properties.Color = i > count and i <= last and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
	end
	self.pcLine.properties.Color = self.numMenuItems - count > 5 and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
	self.pcLine2.properties.Color = self.numMenuItems - count > 6 and SidecarUI_VISIBLE or SidecarUI_INVISIBLE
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
	if name == "ui_missionsuccess" then
		-- The report and its reward cards share this root. Loading the
		-- package alone does not mean that the report has been shown.
		self.pcResults = entity
		stringTable.lookup("pcvideo:edit results")
	elseif name == "ui_hud" or name == "hud" then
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
	if self.pcResults and self.pcResults == UIEntity then
		self.pcResults = nil
		stringTable.lookup("pcvideo:edit resultsEnd")
	end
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
