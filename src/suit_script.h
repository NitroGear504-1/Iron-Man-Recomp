// SPDX-License-Identifier: GPL-3.0-only
// Edits to the title's own scripts for the suit selection screen:
//  - Hulkbuster is always unlocked.
//  - The Mark I of the first mission ("escapesuit") is a suit to choose, with
//    flight and repulsors. The first mission itself does not change.
//  - The screen is there from the third mission on, not only after the story.
//  - The Ultimate suit is there when the player gave its PlayStation 3 file. The
//    title has all its data, but the Xbox 360 disc has no model. See added_files.h.
//  - Iron Monger and Titanium Man are suits, unlocked by a mission each. To the
//    title and in the save game they are the Hulkbuster and the Classic Mark I,
//    whose package is replaced by one with the model of the boss. Titanium Man
//    has the weapons and the armor of the Ultimate suit. See suit_converter.h.
//  - The suits in the folder Suits are there too, always unlocked. Each is a
//    changed package of a suit of the title, which it is to the title and in the
//    save game. The host keeps which one is worn. See suit_mods.h.
#pragma once

#include <array>
#include <string_view>

#include "long_beach_script.h"
#include "cheat_script.h"
#include "frame_rate_script.h"
#include "script_edit.h"

namespace ironman::suits {

inline constexpr std::array<Label, 18> kLabels = {{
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
    {"sPC_SUIT_MONGER",
     "Obadiah Stane's answer to Iron Man, built by Stark Industries from the salvaged Mark I. It has "
     "been brought back from the last battle and answers to a new pilot."},
    {"sPC_SUIT_MONGER_Armor", "Heavy industrial plating, made to take punishment rather than avoid it."},
    {"sPC_SUIT_MONGER_MainWeapon", "Hulkbuster repulsors in the arms of the Iron Monger."},
    {"sPC_SUIT_MONGER_PowerPlant", "A full-size arc reactor in the chest."},
    {"sPC_SUIT_MONGER_SpecialWeapon", "Hulkbuster auxiliary weapon on the Iron Monger frame."},
    {"sPC_SUIT_MONGER_Thrusters", "Jets that can just about lift a machine of this weight."},
    {"sPC_SUIT_TITANIUM",
     "The armor of Boris Bullski, sent against Stark Industries. Captured after the attack and "
     "rebuilt to fight for the other side."},
    {"sPC_SUIT_TITANIUM_Armor", "Thick titanium plating with an armored power pack on the back."},
    {"sPC_SUIT_TITANIUM_MainWeapon", "Rapid repulsors in the arms of the Titanium Man."},
    {"sPC_SUIT_TITANIUM_PowerPlant", "The reactor in the pack drives everything in the armor."},
    {"sPC_SUIT_TITANIUM_SpecialWeapon", "Missiles from the Ultimate armor on the Titanium Man frame."},
    {"sPC_SUIT_TITANIUM_Thrusters", "Powerful jets that hide how much this armor weighs."},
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

-- The bosses have the pictures and the film of the suit in "look", which are on
-- every disc (a film of the player comes before it), and the stats of the one in "stats".
local PC_BOSSES = {}
local PC_MODS = {}
local function PC_AddBoss(key, label, name, look, stats)
	local names = {
		["DisplayName"] = name,
		["Slots/Armor/DisplayName"] = name .. " Armor",
		["Slots/MainWeapon/DisplayName"] = name .. " Repulsors",
		["Slots/PowerPlant/DisplayName"] = name .. " Power System",
		["Slots/SpecialWeapon/DisplayName"] = name .. " Auxiliary Weapon",
		["Slots/Thrusters/DisplayName"] = name .. " Thrusters",
	}
	local tree = { stats = stats }
	function tree:getChildFromStringTable(key)
		return names[key]
	end
	function tree:getChildAsStringId(key)
		local _, _, slotName = string.find(key, "^Slots/(%a+)/")
		if slotName then
			return label .. "_" .. slotName
		end
		return label
	end
	function tree:getChildAsString(key)
		return _G.director.self.sidecarMgr.self.suitRegTree:getChildAsString(look .. "/" .. key)
	end
	PC_BOSSES[key] = tree
end
PC_AddBoss("mongersuit", "sPC_SUIT_MONGER", "Iron Monger", "hulksuit", "hulksuit")
PC_AddBoss("titaniumsuit", "sPC_SUIT_TITANIUM", "Titanium Man", "tinsuit", "ultimatesuit")

-- The suits of the player, "pcmod0" and so on. Each of the parts can be from
-- another suit, in the order of the stats in the menu.
local PC_PARTS = { "Armor", "MainWeapon", "PowerPlant", "SpecialWeapon", "Thrusters" }
local function PC_Registry(suit)
	return _G.director.self.sidecarMgr.self.suitRegTree:getChild(suit)
end
-- The menu knows the Mark III by another name, and has nothing for the Mark I.
local function PC_MenuKey(suit, mark1)
	if suit == "Base" then
		return SUIT_DEFAULT
	end
	return suit == PC_MARK1 and mark1 or suit
end
-- The parts of the Mark III have no stats of their own. The Mark II has the same.
local function PC_PartKey(mod, part)
	local suit = PC_MenuKey(mod.parts[part], "flightsuit")
	return suit == SUIT_DEFAULT and "flightsuit" or suit
end
for i = 0, (tonumber(stringTable.lookup("pcvideo:mod count")) or 0) - 1 do
	local function Value(what)
		return stringTable.lookup("pcvideo:mod " .. what .. " " .. i)
	end
	local key = "pcmod" .. i
	PC_AddBoss(key, "sPC_MOD_" .. i, Value("name"), PC_MenuKey(Value("picture"), "tinsuit"), "")
	local mod = PC_BOSSES[key]
	mod.film, mod.base, mod.look, mod.parts, mod.numbers, mod.upgraded = Value("film"), Value("base"), Value("picture"), {}, {}, true
	for _, part in ipairs(PC_PARTS) do
		mod.parts[part] = Value(part)
		mod.numbers[part] = tonumber(Value(part .. "Stat"))
		mod.upgraded = mod.upgraded and mod.parts[part] == "Base"
	end
	local getId = mod.getChildAsStringId
	function mod:getChildAsStringId(key)
		local _, _, part = string.find(key, "^Slots/(%a+)/")
		if part then
			return PC_Registry(PC_PartKey(mod, part)):getChildAsStringId(key)
		end
		return getId(mod, key)
	end
	PC_MODS[key] = mod
	PC_MODS[i + 1] = key
end

-- The five stats of a suit, each from the suit that the part is from. It answers
-- like a part of the registry.
local function PC_Stats(mod)
	local at = 1
	local stats = {}
	local function Tree()
		return PC_Registry(PC_MenuKey(mod.parts[PC_PARTS[at]], "flightsuit")), "DisplayStats/Stat" .. at .. "/"
	end
	function stats:goFirstChild()
		at = 1
	end
	function stats:goNextSibling()
		at = at + 1
	end
	function stats:isValid()
		return at <= table.getn(PC_PARTS)
	end
	function stats:getChildFromStringTable(key)
		local tree, path = Tree()
		return tree:getChildFromStringTable(path .. key)
	end
	function stats:getChild(key)
		local number = mod.numbers[PC_PARTS[at]]
		if number and key == "Value" then
			return { getValueAsNum = function() return number end }
		end
		local tree, path = Tree()
		return tree:getChild(path .. key)
	end
	return stats
end

local function PC_SplitBoss(path)
	local _, _, key, rest = string.find(path, "^(%w+)/(.*)$")
	return key and PC_BOSSES[key], rest
end

_G.PC_suitRegTree = {}
function _G.PC_suitRegTree:getChild(path)
	if PC_BOSSES[path] then
		return PC_BOSSES[path]
	end
	local boss, rest = PC_SplitBoss(path)
	if boss and boss.parts then
		local _, _, part = string.find(rest, "^Slots/(%a+)/")
		if not part then
			return PC_Stats(boss)
		end
		path = PC_PartKey(boss, part) .. "/" .. rest
	elseif boss then
		path = boss.stats .. "/" .. rest
	end
	if path == PC_MARK1 then
		return PC_mark1Tree
	end
	if string.sub(path, 1, 11) == PC_MARK1 .. "/" then
		path = "flightsuit" .. string.sub(path, 11)
	end
	return _G.director.self.sidecarMgr.self.suitRegTree:getChild(path)
end
-- The suit in the name of the picture of a part.
function _G.PC_suitRegTree:partPicture(key, part)
	local mod = PC_MODS[key]
	if mod then
		return PC_Registry(PC_PartKey(mod, part)):getChildAsString("EntityName")
	end
	return self:getChildAsString(key .. "/EntityName")
end
function _G.PC_suitRegTree:getChildAsString(path)
	local boss, rest = PC_SplitBoss(path)
	if boss then
		return boss:getChildAsString(rest)
	end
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
	local mod = PC_MODS[suitKeyName]
	if mod and mod.film ~= "" then
		movieName = mod.film
	elseif (mod and mod.look or suitKeyName) == "ultimatesuit" then
		if stringTable.lookup("pcvideo:ultimatefilm") == "1" then
			movieName = "pc\\" .. movieName
		else
			movieName = _G.PC_suitRegTree:getChildAsString("defaultsuit/MovieName")
		end
	elseif not mod then
		local film = stringTable.lookup("pcvideo:suit film " .. suitKeyName)
		if film ~= "" then
			movieName = film
		end
	end
)lua"},
    Edit{R"lua(	local imageName = SUIT_STATIC_IMAGE_PREFIX .. entityName
)lua",
         R"lua(	local imageName = SUIT_STATIC_IMAGE_PREFIX .. entityName
	if stringTable.lookup("pcvideo:suit picture " .. PC_MenuKey(mod and mod.look or suitKeyName, PC_MARK1)) == "1" then
		imageName = SUIT_STATIC_IMAGE_PREFIX .. "hulksuit"
	end
)lua"},
    Edit{"					_G.director.self.ProfileMgr.self:GetCurrentSuitRegTree():setValue( suitKeyName )\n",
         R"lua(					if suitKeyName == "mongersuit" or suitKeyName == "titaniumsuit" then
						stringTable.lookup("pcvideo:suit set " .. suitKeyName)
						suitKeyName = suitKeyName == "mongersuit" and "hulksuit" or "tinsuit"
					elseif PC_MODS[suitKeyName] then
						stringTable.lookup("pcvideo:suit set " .. suitKeyName)
						suitKeyName = PC_MenuKey(PC_MODS[suitKeyName].base)
					else
						stringTable.lookup("pcvideo:suit set none")
					end
					_G.director.self.ProfileMgr.self:GetCurrentSuitRegTree():setValue( suitKeyName )
)lua"},
    // A mod with nothing but parts of the Mark III is upgraded like it.
    Edit{R"lua(						if self.CurrentSuit == 1 then
							self.configurable = true
)lua",
         R"lua(						if self.CurrentSuit == 1 or (PC_MODS[suitKeyName] and PC_MODS[suitKeyName].upgraded) then
							self.configurable = true
)lua"},
    Edit{R"lua(		local moduleClass = suitTree:getChildAsString(self.suits[self.CurrentSuit] .. "/EntityName")
)lua",
         R"lua(		local moduleClass = suitTree:partPicture(self.suits[self.CurrentSuit], slotKeyName)
)lua"},
    // There can be eleven suits now, and any number with mods. The menu has eight buttons, but the panel is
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
	-- Also for a mission that was completed before there was this suit.
	if _G.director.self.ProfileMgr.self:GetCurrentProfile():getChildAsBool("Missions/StarkIndustriesBattle/DefaultMission/Completed", false) then
		stringTable.lookup("pcvideo:suit unlock titaniumsuit")
	end
	if stringTable.lookup("pcvideo:suit has titaniumsuit") == "1" then
		table.insert(self.suits, "titaniumsuit")
	end
	if stringTable.lookup("pcvideo:suit has mongersuit") == "1" then
		table.insert(self.suits, "mongersuit")
	end
	for _, key in ipairs(PC_MODS) do
		table.insert(self.suits, key)
	end
	self.totalNumSuits = table.getn(self.suits)
)lua"},
};

// The popup for a new suit looks it up in the registry of the title.
inline constexpr std::array kReward = {
    Edit{R"lua(	local suitNode = regTree:findChild(rewardSuit[1]);
)lua",
         R"lua(	if rewardSuit[1] == "mongersuit" or rewardSuit[1] == "titaniumsuit" then
		self.suitText.properties.String = rewardSuit[1] == "mongersuit" and "Iron Monger" or "Titanium Man"
		self.suitImage.properties.Color = SidecarUI_INVISIBLE
		return
	end

	local suitNode = regTree:findChild(rewardSuit[1]);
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
	if (self.__entity.properties.PackageName == "IronMan_Escape" or self.__entity.properties.PackageName == _G.PC_mark1Mod) and self.__entity.properties.Action == ACTION_LOAD and _G.director.self.CurrentLevelLoadEvent.LevelName ~= "Escape" then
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
    // The files of the next level are read ahead, see warm_files.h. The menu is one too.
    Edit{R"lua(function Director:LaunchLevel()
)lua",
         R"lua(-- The number of the mod that is worn in place of this suit, or nothing. The
-- first two missions bring their own suits.
function _G.PC_SuitMod( suitName )
	local level = _G.director.self.CurrentLevelLoadEvent.LevelName
	local mod = stringTable.lookup("pcvideo:mod worn")
	if mod == "none" or level == "Escape" or level == "FirstFlight" then
		return nil
	end
	if stringTable.lookup("pcvideo:mod base " .. mod) ~= suitName then
		return nil
	end
	return mod
end

function Director:LaunchLevel()
	stringTable.lookup("pcvideo:note loading " .. tostring(self.NextLevelLoadEvent.LevelName))
)lua"},
    // For the log, so that a report can be matched to a level.
    Edit{R"lua(	self.ironMan.self:IronManSetup( id, m, suitRegTree:getValueAsString() )
)lua",
         R"lua(	self.ironMan.self:IronManSetup( id, m, suitRegTree:getValueAsString() )
	stringTable.lookup("pcvideo:note level " .. tostring(self.CurrentLevelLoadEvent.LevelName) .. " " .. tostring(self.CurrentLevelLoadEvent.MissionName) .. ", suit " .. tostring(suitRegTree:getValueAsString()) .. ", start " .. tostring(m.position.x) .. " " .. tostring(m.position.y) .. " " .. tostring(m.position.z))
)lua"},
    Edit{R"lua(	if suitName == "" then
		suitName = "Base"
	elseif not IMRsrcRegTree)lua",
         R"lua(	if suitName == "ultimatesuit" and stringTable.lookup("pcvideo:ultimate") ~= "1" and not _G.PC_SuitMod( suitName ) then
		suitName = ""
	end
	-- Titanium Man was the Hulkbuster at first.
	local boss = stringTable.lookup("pcvideo:suit get")
	if suitName == "hulksuit" and boss == "titaniumsuit" then
		suitName = "tinsuit"
	end
	if suitName == "" then
		suitName = "Base"
	elseif not IMRsrcRegTree)lua"},
    Edit{R"lua(	event.Properties.PackageName = IMRsrcRegTree:getChildAsString( suitName .. "/PackageName" )
)lua",
         R"lua(	event.Properties.PackageName = IMRsrcRegTree:getChildAsString( suitName .. "/PackageName" )
	if suitName == "ultimatesuit" then
		event.Properties.PackageName = "pc\\IronMan_Ultimate"
	elseif suitName == "hulksuit" and boss == "mongersuit" then
		event.Properties.PackageName = "pc\\IronMan_Monger"
	elseif suitName == "tinsuit" and boss == "titaniumsuit" then
		event.Properties.PackageName = "pc\\IronMan_Titanium"
	end
	local mod = _G.PC_SuitMod( suitName )
	_G.PC_mark1Mod = nil
	if mod then
		event.Properties.PackageName = stringTable.lookup("pcvideo:mod package " .. mod)
		if suitName == "escapesuit" then
			_G.PC_mark1Mod = event.Properties.PackageName
		end
		stringTable.lookup("pcvideo:note suit from the Suits folder, " .. event.Properties.PackageName)
	end
	stringTable.lookup("pcvideo:suit worn " .. (event.Properties.PackageName == "pc\\IronMan_Titanium" and "titaniumsuit" or "none"))
)lua"},
};

// The camera asks for the player's place here in every frame. A place that is
// not a number would end up in the camera, see camera_guard.h.
inline constexpr std::string_view kPlayerGuard = R"lua(local function PC_IsGood( v )
	local sum = v.x + v.y + v.z
	return sum - sum == 0 and sum > -1000000 and sum < 1000000
end

local function PC_Text( v )
	return tostring(v.x) .. " " .. tostring(v.y) .. " " .. tostring(v.z)
end

local function PC_IsGoodMatrix( m )
	return PC_IsGood( m.xAxis ) and PC_IsGood( m.yAxis ) and PC_IsGood( m.zAxis )
end

function IronManBody:PC_Report( what )
	self.pcReports = (self.pcReports or 0) + 1
	if self.pcReports <= 10 then
		stringTable.lookup("pcvideo:note " .. what .. ", last good place " .. (self.pcPosition and PC_Text(self.pcPosition) or "none") .. ", speed " .. (self.pcVelocity and PC_Text(self.pcVelocity) or "none"))
	end
end

function IronManBody:OnCameraRequestEntityParameters( event )
	local place, speed = self.physicsHook.position, self.physicsHook.velocity
	if PC_IsGood( place ) and PC_IsGood( speed ) then
		self.pcPosition = vector.new( place.x, place.y, place.z )
		self.pcVelocity = vector.new( speed.x, speed.y, speed.z )
	else
		self:PC_Report( "player is at " .. PC_Text( place ) .. " with speed " .. PC_Text( speed ) )
		self.physicsHook.velocity = vector.new( 0, 0, 0 )
		if self.pcPosition then
			self.physicsHook.position = self.pcPosition
		end
	end
	if not PC_IsGoodMatrix( self.aiHook.desiredFacing ) then
		self:PC_Report( "player faces " .. PC_Text( self.aiHook.desiredFacing.zAxis ) )
		self.aiHook.desiredFacing = matrix.new( self.physicsHook.position )
	end
)lua";

// The unibeam of Titanium Man. The disc has it in green: the same effects as the
// ones of the suits, but for the colors. Only the look changes, and it is put back
// for another suit, since the Classic suit fires the same weapon.
inline constexpr std::string_view kGreenBeam = R"lua(local function PC_IsTitanium()
	return stringTable.lookup("pcvideo:suit worn") == "titaniumsuit"
end

local function PC_ColorBeam( weaponNum )
	local weapons = _G.director.self.weaponManager.self
	local titanium = PC_IsTitanium()
	local function Color( weapon, part, effect )
		if weapon == nil then
			return
		end
		local visual = weapon.fx.visual
		if visual.pcOriginal == nil then
			visual.pcOriginal = visual[part]
		end
		visual[part] = titanium and effect or visual.pcOriginal
	end
	local beam = weapons:GetWeaponFromEnum( weaponNum )
	Color( beam, "beam", "TitaniumMan_RT_Chestbeam_Beam_VFX" )
	if beam ~= nil and beam.explosion ~= nil then
		Color( weapons:GetWeaponFromEnum( beam.explosion ), "impact", "TitaniumMan_Beam_Main_Impact_VFX" )
	end
end

function IronManBody:SetupChestBeamEvolution( regTree )
)lua";

// The ability of a suit is a part of its armor. A suit of the player can have that
// of another armor at the same tech level. The scripts do all of it but for the
// shield, which the title sets up with the armor. So it gets an armor with a
// shield then, and the health of the right one afterwards.
inline constexpr std::string_view kAbility = R"lua(local PC_ABILITIES = { Stealth = "extremissuit_T", Chaff = "flightsuit_T", Shield = "tinsuit_T", None = "Base" }

function IronManBody:PC_AbilityTree( armor )
	local suit = _G.director.self.ProfileMgr.self:GetCurrentSuitRegTree():getValueAsString()
	local mod = _G.PC_SuitMod and _G.PC_SuitMod( suit )
	local ability = mod and stringTable.lookup("pcvideo:mod ability " .. mod) or ""
	local donor = PC_ABILITIES[ability]
	if not donor or armor:getChildAsNum("Auxiliary/Type") == _G.Enum.AuxiliaryType[ability] then
		return armor
	end
	if ability ~= "None" then
		donor = donor .. armor:getChildAsNum("TechLevel", 1)
	end
	stringTable.lookup("pcvideo:note ability " .. ability .. " from " .. donor)
	return self:EvolutionGetTree( _G.aiPlayerHook.EvolutionType.Armor, donor ), ability == "Shield"
end

-- The number of a part makes it stronger or weaker than it is by itself.
function IronManBody:PC_ScalePart( type, tree )
	local suit = _G.director.self.ProfileMgr.self:GetCurrentSuitRegTree():getValueAsString()
	local mod = _G.PC_SuitMod and _G.PC_SuitMod( suit )
	local parts = _G.aiPlayerHook.EvolutionType
	local function Scale( part )
		return mod and tonumber( stringTable.lookup("pcvideo:mod " .. part .. "Scale " .. mod) ) or 1
	end
	if type == parts.Armor then
		local scale = Scale( "Armor" )
		if scale ~= 1 then
			self.__entity.properties.HealthMax = tree:getChildAsNum("Health/Max") * scale
			self.aiHook.health = self.__entity.properties.HealthMax
		end
	elseif type == parts.PowerPlant then
		local scale = Scale( "PowerPlant" )
		if scale ~= 1 then
			self.__entity.properties.EnergyMax = tree:getChildAsNum("Energy/Max") * scale
			self.aiHook.energy = self.__entity.properties.EnergyMax
			self.RTBeam.minDamageMult = self.RTBeam.minDamageMult * scale
			self.RTBeam.maxDamageMult = self.RTBeam.maxDamageMult * scale
		end
	elseif type == parts.MainWeapon then
		self.attacks.main.pcDamage = Scale( "MainWeapon" )
	elseif type == parts.SpecialWeapon then
		self.attacks.special.pcDamage = Scale( "SpecialWeapon" )
	end
end

function IronManBody:EvolutionSetup( type, name, noUpdate )
)lua";

inline constexpr std::array kSuitBody = {
    Edit{"	if not noUpdate then\n", "	self:PC_ScalePart( type, tree )\n\n	if not noUpdate then\n"},
    Edit{"		attackParams.damageMult = 1\n", "		attackParams.damageMult = attack.pcDamage or 1\n"},
    Edit{"function IronManBody:EvolutionSetup( type, name, noUpdate )\n", kAbility},
    Edit{R"lua(		self:SetAuxiliaryEvolution( tree:getChild("Auxiliary") )
		self.aiHook:SetEvolution( type, tree )
)lua",
         R"lua(		local ability, shield = self:PC_AbilityTree( tree )
		self:SetAuxiliaryEvolution( ability:getChild("Auxiliary") )
		self.aiHook:SetEvolution( type, shield and ability or tree )
		if ability ~= tree then
			self.__entity.properties.AuxiliaryCost = ability:getChildAsNum("Auxiliary/Cost/Cost", 0)
		end
		if shield then
			self.__entity.properties.HealthMax = tree:getChildAsNum("Health/Max")
			self.aiHook.health = self.__entity.properties.HealthMax
		end
)lua"},
    Edit{"function IronManBody:OnCameraRequestEntityParameters( event )\n", kPlayerGuard},
    Edit{"function IronManBody:SetupChestBeamEvolution( regTree )\n", kGreenBeam},
    Edit{R"lua(regTree:getChildAsString("ChestBeam\\FX\\Charging"))lua",
         R"lua(PC_IsTitanium() and "TitaniumMan_RT_Chestbeam_Charging_VFX" or regTree:getChildAsString("ChestBeam\\FX\\Charging"))lua"},
    Edit{R"lua(regTree:getChildAsString("ChestBeam\\FX\\Buildup"))lua",
         R"lua(PC_IsTitanium() and "TitaniumMan_RT_Chestbeam_Charging_Hold_VFX" or regTree:getChildAsString("ChestBeam\\FX\\Buildup"))lua"},
    Edit{"	weaponFireParams.weaponNum = self.RTBeam.type\n",
         "	PC_ColorBeam( self.RTBeam.type )\n	weaponFireParams.weaponNum = self.RTBeam.type\n"},
    Edit{R"lua(	event.Facing = desiredFacing 
	event.Override = overrideFacing
)lua",
         R"lua(	if not PC_IsGoodMatrix( desiredFacing ) then
		self:PC_Report( "camera faces " .. PC_Text( desiredFacing.zAxis ) )
		desiredFacing = matrix.new( self.aiHook.desiredFacing )
	end
	if not PC_IsGoodMatrix( overrideFacing ) or not PC_IsGood( overrideFacing.position ) then
		self:PC_Report( "camera bone is at " .. PC_Text( overrideFacing.position ) )
		overrideFacing = matrix.new( desiredFacing )
		overrideFacing.position = self.physicsHook.position
	end
	event.Facing = desiredFacing 
	event.Override = overrideFacing
)lua"},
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
    Edit{R"lua(	local suit = self:GetCurrentSuitRegTree():getValueAsString( )
	local levelName)lua",
         R"lua(	local suit = self:GetCurrentSuitRegTree():getValueAsString( )
	if suit == "tinsuit" and stringTable.lookup("pcvideo:suit get") == "titaniumsuit" then
		suit = "ultimatesuit"
	end
	local mod = _G.PC_SuitMod and _G.PC_SuitMod( suit )
	local levelName)lua"},
    // Each part of a suit of the player can be from another suit.
    Edit{R"lua(				local slot = _G.aiPlayerHook.EvolutionType[ evoRegTree:getKeyName() ]
)lua",
         R"lua(				local slot = _G.aiPlayerHook.EvolutionType[ evoRegTree:getKeyName() ]
				if mod then
					suit = stringTable.lookup("pcvideo:mod " .. evoRegTree:getKeyName() .. " " .. mod)
				end
)lua"},
    // The rewards of the mission that was just completed.
    Edit{R"lua(				self.suitsUnlocked[#self.suitsUnlocked + 1] = suitsToUnlock[i]
			end
		end
	end
)lua",
         R"lua(				self.suitsUnlocked[#self.suitsUnlocked + 1] = suitsToUnlock[i]
			end
		end
	end
	local load = _G.director.self.CurrentLevelLoadEvent
	if load.LevelName == "StarkIndustriesBattle" then
		local boss = load.MissionName == "OMA1" and "mongersuit" or "titaniumsuit"
		if stringTable.lookup("pcvideo:suit unlock " .. boss) == "1" then
			self.suitsUnlocked[#self.suitsUnlocked + 1] = boss
		end
	end
)lua"},
    Edit{R"lua(					ironman.self:EvolutionSetup( slot, moduleName )
)lua",
         R"lua(					if suit == "escapesuit" and slot ~= _G.aiPlayerHook.EvolutionType.Armor and slot ~= _G.aiPlayerHook.EvolutionType.Thrusters then
						moduleName = "flightsuit_T" .. evoRegTree:getChildAsNum( "TechLevel" )
					end
					ironman.self:EvolutionSetup( slot, moduleName )
)lua"},
};

// One script takes one list of edits, and these have some for other features.
inline constexpr auto kBody = Join(Join(kSuitBody, cheats::kBody), frame_rate_script::kBody);
inline constexpr auto kScreen = Join(kSuitScreen, long_beach::kBriefing);
inline constexpr auto kProfile = Join(kSuitProfile, long_beach::kProfile);

inline constexpr std::array<Script, 9> kScripts = {{
    {"local Evolution = {", kScreen},
    {"local Evolution_panelStatsModule = {", kPanel},
    {"local Evolution_panelSuitDescription = {", kPanel},
    {"local Flow = {", kFlow},
    {"local PackageLoader = {", kPackageLoader},
    {"local Director = {", kDirector},
    {"local IronManBody = {", kBody},
    {"local ProfileMgr = {", kProfile},
    {"local UI_Reward_Suit = {", kReward},
}};

}  // namespace ironman::suits
