// SPDX-License-Identifier: GPL-3.0-only
// Edits to the title's own scripts for the suit selection screen:
//  - Hulkbuster is always unlocked.
//  - The Mark I of the first mission ("escapesuit") is a suit to choose, with
//    flight and repulsors. The first mission itself does not change.
//  - The screen is there from the third mission on, not only after the story.
//  - The Ultimate suit is there when the player gave its PlayStation 3 file. The
//    title has all its data, but the Xbox 360 disc has no model. See added_files.h.
#pragma once

#include <array>
#include <string_view>

#include "long_beach_script.h"
#include "script_edit.h"

namespace ironman::suits {

inline constexpr std::array<Label, 6> kLabels = {{
    {"sPC_SUIT_MARK1",
     "The first suit, built in a cave from whatever was at hand. This one has been refitted with "
     "repulsors and flight stabilizers, so it can take on any mission."},
    {"sPC_SUIT_MARK1_Armor", "Hand-beaten plating from the original Mark I. Slow to dent, quick to repair."},
    {"sPC_SUIT_MARK1_MainWeapon",
     "A pair of repulsors takes the place of the flamethrower."},
    {"sPC_SUIT_MARK1_PowerPlant", "The first arc reactor, now wired for the uni-beam."},
    {"sPC_SUIT_MARK1_SpecialWeapon", "Mark II auxiliary weapon on the Mark I frame."},
    {"sPC_SUIT_MARK1_Thrusters",
     "Boot jets that stay lit. The Mark I flies, but it is heavier and slower than later suits."},
}};

// ---- Suit selection screen --------------------------------------------------

// The title's suit registry has no display data for the Mark I. This stands in
// for the registry: it answers for the Mark I and passes on the rest. The
// pictures are those of the Classic Mark I, the stats those of the Mark II,
// whose weapons it has.
inline constexpr std::string_view kSuitRegistry = R"lua(local SUIT_DEFAULT = "defaultsuit"

local PC_SUIT_ROWS = 7
local PC_MARK1 = "escapesuit"
local PC_MARK1_NAMES = {
	["DisplayName"] = "Mark I",
	["Slots/Armor/DisplayName"] = "Mark I Armor",
	["Slots/MainWeapon/DisplayName"] = "Mark I Repulsor",
	["Slots/PowerPlant/DisplayName"] = "Mark I Power System",
	["Slots/SpecialWeapon/DisplayName"] = "Mark I Auxiliary Weapon",
	["Slots/Thrusters/DisplayName"] = "Mark I Thrusters",
}

local PC_mark1Tree = {}
function PC_mark1Tree:getChildFromStringTable(key)
	return PC_MARK1_NAMES[key]
end
function PC_mark1Tree:getChildAsStringId(key)
	local _, _, slotName = string.find(key, "^Slots/(%a+)/")
	if slotName then
		return "sPC_SUIT_MARK1_" .. slotName
	end
	return "sPC_SUIT_MARK1"
end
function PC_mark1Tree:getChildAsString(key)
	return _G.director.self.sidecarMgr.self.suitRegTree:getChildAsString("tinsuit/" .. key)
end

_G.PC_suitRegTree = {}
function _G.PC_suitRegTree:getChild(path)
	if path == PC_MARK1 then
		return PC_mark1Tree
	end
	if string.sub(path, 1, 11) == PC_MARK1 .. "/" then
		path = "flightsuit" .. string.sub(path, 11)
	end
	return _G.director.self.sidecarMgr.self.suitRegTree:getChild(path)
end
function _G.PC_suitRegTree:getChildAsString(path)
	if string.sub(path, 1, 11) == PC_MARK1 .. "/" then
		return PC_mark1Tree:getChildAsString(string.sub(path, 12))
	end
	return _G.director.self.sidecarMgr.self.suitRegTree:getChildAsString(path)
end
)lua";

inline constexpr Edit kUseSuitRegistry = {"_G.director.self.sidecarMgr.self.suitRegTree",
                                          "_G.PC_suitRegTree", true};

inline constexpr std::array kSuitScreen = {
    kUseSuitRegistry,  // First, so that it does not change the text added below.
    Edit{"local SUIT_DEFAULT = \"defaultsuit\"\n", kSuitRegistry},
    // The story kept the default suit until it was completed.
    Edit{R"lua(	if not _G.director.self.ProfileMgr.self:IsCurrentLevelOMA() and storyModeCompleted == false then
		self.totalNumSuits = 1
	end
)lua",
         ""},
    Edit{R"lua(		if self.profileSuitTree:getChildAsBool("Available", false) then
)lua",
         R"lua(		local ultimate = stringTable.lookup("pcvideo:ultimate") == "1"
		if self.profileSuitTree:getChildAsBool("Available", false) or self.profileSuitTree:getKeyName() == "hulksuit" or (ultimate and self.profileSuitTree:getKeyName() == "ultimatesuit") then
)lua"},
    Edit{R"lua(					if suitKeyName == "ultimatesuit" then
)lua",
         R"lua(					if suitKeyName == "ultimatesuit" and not ultimate then
)lua"},
    Edit{R"lua(	local movieName = suitTree:getChildAsString("MovieName")
)lua",
         R"lua(	local movieName = suitTree:getChildAsString("MovieName")
	if suitKeyName == "ultimatesuit" then
		if stringTable.lookup("pcvideo:ultimatefilm") == "1" then
			movieName = "pc\\" .. movieName
		else
			movieName = _G.PC_suitRegTree:getChildAsString("defaultsuit/MovieName")
		end
	end
)lua"},
    // There can be nine suits now. The menu has eight buttons, but the panel is
    // cut off below the seventh, so the list scrolls through seven.
    Edit{R"lua(	for i = 1, self.totalNumSuits do
		local suitKeyName = self.suits[i]
)lua",
         R"lua(	local rows = math.min(self.totalNumSuits, PC_SUIT_ROWS)
	self.suitsAbove = math.max(math.min(self.suitsAbove or 0, self.CurrentSuit - 1), self.CurrentSuit - rows)
	if self.totalNumSuits > PC_SUIT_ROWS then
		menuChild.properties.MenuName = stringTable.lookup("sUI_EVOLUTION_SUIT_SELECTION") .. " " .. self.CurrentSuit .. "/" .. self.totalNumSuits
	end
	for i = 1, rows do
		local suitKeyName = self.suits[self.suitsAbove + i]
)lua"},
    Edit{R"lua(	for i =  self.totalNumSuits + 1, self.maxButtons do
)lua",
         R"lua(	for i = rows + 1, self.maxButtons do
)lua"},
    Edit{R"lua(						self.screenMenu[self.SCREENS.Suit]:SetSelection(self.CurrentSuit)
)lua",
         R"lua(						if self.totalNumSuits > PC_SUIT_ROWS then
							self:DisplaySuits()
						end
						self.screenMenu[self.SCREENS.Suit]:SetSelection(self.CurrentSuit - (self.suitsAbove or 0))
)lua"},
    Edit{R"lua(		screenMenuChild:SetSelection(self.CurrentSuit)
)lua",
         R"lua(		screenMenuChild:SetSelection(self.CurrentSuit - (self.suitsAbove or 0))
)lua"},
    // The Mark I goes above the Mark II, or where the Mark II will be.
    Edit{R"lua(	self.totalNumSuits = table.getn(self.suits)
)lua",
         R"lua(	local place = table.getn(self.suits) + 1
	for i = table.getn(self.suits), 2, -1 do
		local name = self.suits[i]
		if name == PC_MARK1 then
			place = nil
			break
		elseif name ~= "classicsuit" and name ~= "extremissuit" then
			place = i
		end
	end
	if place then
		table.insert(self.suits, place, PC_MARK1)
	end
	self.totalNumSuits = table.getn(self.suits)
)lua"},
};

inline constexpr std::array kPanel = {kUseSuitRegistry};

// Both ways into the suit screens skipped it before the end of the story.
inline constexpr std::array kFlow = {
    Edit{R"lua(--	if _G.director.self.ProfileMgr.self:IsCurrentLevelSinglePlayerMode() and storyModeCompleted == false then
	if not _G.director.self.ProfileMgr.self:IsCurrentLevelOMA() and storyModeCompleted == false then
		self.__entity:_FlowToScreen("Slot")
	else
		-- if not, check for suits.
		-- if only MKIII is available, go directly to slots
		local numSuits = 0
)lua",
         R"lua(	do
		local numSuits = 1
)lua"},
    Edit{R"lua(	if not _G.director.self.ProfileMgr.self:IsCurrentLevelOMA() and storyModeCompleted == false then
--	if _G.director.self.ProfileMgr.self:IsCurrentLevelSinglePlayerMode() and storyModeCompleted == false then
		--self.__entity:_FlowBack()
		self.currentScreenInfo.screenEntity.self:PlayAnimationToBriefing()
	else
		local numSuits = 0
)lua",
         R"lua(	do
		local numSuits = 1
)lua"},
};

// ---- Mark I outside the first mission ---------------------------------------

// Its own package has the model, but no flight animations. The body comes from
// the Classic Mark I, which has the same bones, so both packages are loaded.
inline constexpr std::array kPackageLoader = {
    Edit{R"lua(	self.URL = "file:\\" ..  self.__entity.properties.PackageName .. ".pkg"
)lua",
         R"lua(	self.URL = "file:\\" ..  self.__entity.properties.PackageName .. ".pkg"
	if self.__entity.properties.PackageName == "IronMan_Escape" and self.__entity.properties.Action == ACTION_LOAD and _G.director.self.CurrentLevelLoadEvent.LevelName ~= "Escape" then
		self.nextURL = "file:\\IronMan_TinCan.pkg"
	end
)lua"},
    Edit{R"lua(function PackageLoader:OnPackageRequest( event )
)lua",
         R"lua(function PackageLoader:OnPackageRequest( event )
	if self.nextURL then
		self.URL = self.nextURL
		self.nextURL = nil
		if debugTool.isPackageLoaded( self.URL ) then
			self.__entity:postEvent( "PackageRequest", self.URL, "Load", "", false, true )
		else
			systemRequest.loadPackage( self.URL, self.__entity )
		end
		return
	end
)lua"},
};

// The Ultimate suit's package is not in the folder of the title. A save game can
// still name the suit when the package is gone.
inline constexpr std::array kDirector = {
    Edit{R"lua(	if suitName == "" then
		suitName = "Base"
	elseif not IMRsrcRegTree)lua",
         R"lua(	if suitName == "ultimatesuit" and stringTable.lookup("pcvideo:ultimate") ~= "1" then
		suitName = ""
	end
	if suitName == "" then
		suitName = "Base"
	elseif not IMRsrcRegTree)lua"},
    Edit{R"lua(	event.Properties.PackageName = IMRsrcRegTree:getChildAsString( suitName .. "/PackageName" )
)lua",
         R"lua(	event.Properties.PackageName = IMRsrcRegTree:getChildAsString( suitName .. "/PackageName" )
	if suitName == "ultimatesuit" then
		event.Properties.PackageName = "pc\\IronMan_Ultimate"
	end
)lua"},
};

inline constexpr std::array kBody = {
    Edit{R"lua(	self.havokAnimationHook = _G.havokAnimationHook.new( self.__entity, 
										suitRsrcTree:getChildAsResource("Character"),
										suitRsrcTree:getChildAsResource("Behavior"),
										suitRsrcTree:getChildAsResource("Ragdoll"))
)lua",
         R"lua(	local bodyRsrcTree = suitRsrcTree
	if suitName == "escapesuit" and _G.director.self.CurrentLevelLoadEvent.LevelName ~= "Escape" then
		bodyRsrcTree = self.regTree:getChild( "Resources/tinsuit" )
	end
	self.havokAnimationHook = _G.havokAnimationHook.new( self.__entity, 
										bodyRsrcTree:getChildAsResource("Character"),
										bodyRsrcTree:getChildAsResource("Behavior"),
										bodyRsrcTree:getChildAsResource("Ragdoll"))
)lua"},
};

// The title has armor and thrusters, flight included, for a Mark I at every
// tech level, but no weapons. Those are the Mark II's.
inline constexpr std::array kSuitProfile = {
    Edit{R"lua(					ironman.self:EvolutionSetup( slot, moduleName )
)lua",
         R"lua(					if suit == "escapesuit" and slot ~= _G.aiPlayerHook.EvolutionType.Armor and slot ~= _G.aiPlayerHook.EvolutionType.Thrusters then
						moduleName = "flightsuit_T" .. evoRegTree:getChildAsNum( "TechLevel" )
					end
					ironman.self:EvolutionSetup( slot, moduleName )
)lua"},
};

// One script takes one list of edits, and these two have some for Long Beach.
inline constexpr auto kScreen = Join(kSuitScreen, long_beach::kBriefing);
inline constexpr auto kProfile = Join(kSuitProfile, long_beach::kProfile);

inline constexpr std::array<Script, 8> kScripts = {{
    {"local Evolution = {", kScreen},
    {"local Evolution_panelStatsModule = {", kPanel},
    {"local Evolution_panelSuitDescription = {", kPanel},
    {"local Flow = {", kFlow},
    {"local PackageLoader = {", kPackageLoader},
    {"local Director = {", kDirector},
    {"local IronManBody = {", kBody},
    {"local ProfileMgr = {", kProfile},
}};

}  // namespace ironman::suits
