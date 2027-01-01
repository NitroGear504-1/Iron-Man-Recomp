// SPDX-License-Identifier: GPL-3.0-only
// Edits to the title's own scripts that finish a mission left out of the game:
// a sixth One Man Army mission over Long Beach, in the Stark Industries level.
// The disc has its player start, its 76 enemy spawners and its place in the
// registry of the level. It has no objectives, no menu entry, and its only
// ending is a failure, so it borrows those of the Maggia mission: 80 enemies in
// 10 minutes. Four of its enemies have no model in the level and are replaced.
// It also turns on the title's own debug mission list.
#pragma once

#include <array>
#include <string_view>

#include "cheat_script.h"
#include "exit_script.h"
#include "script_edit.h"

namespace ironman::long_beach {

inline constexpr std::array<Label, 2> kLabels = {{
    {"sPC_OMA_LONGBEACH_NAME", "One Man Army vs. Home Defense"},
    {"sPC_OMA_LONGBEACH",
     "Stand as a one man army over Long Beach. Defeat 80 Advanced Idea Mechanics enemies within "
     "10 minutes to unlock the Iron Monger suit."},
}};

// ---- The mission ------------------------------------------------------------

inline constexpr std::array kLevelMgr = {
    Edit{R"lua(		local entityName = self.levelRegTree:getChildAsString( "MissionEntity", self.levelName )
)lua",
         R"lua(		local entityName = self.levelRegTree:getChildAsString( "MissionEntity", self.levelName )
		if entityName == "OMALongBeach" then
			entityName = "MaggiaBattleOMA1"
		end
)lua"},
};

inline constexpr std::array kMission = {
    Edit{R"lua(	local hsmName = _G.director.self.levelMgr.self.levelRegTree:getChildAsString( "MissionHSM", levelName .. "HSM")
)lua",
         R"lua(	local hsmName = _G.director.self.levelMgr.self.levelRegTree:getChildAsString( "MissionHSM", levelName .. "HSM")
	if hsmName == "OMALongBeachHSM" then
		hsmName = "MaggiaBattleOMA1HSM"
	end
)lua"},
    // The registry has placeholder rewards. The other missions have none.
    Edit{R"lua(function Mission:GetNewAssetsEarned( )
	local newAssetsEarned = 0
)lua",
         R"lua(function Mission:GetNewAssetsEarned( )
	local newAssetsEarned = 0
	if _G.director.self.levelMgr.self.levelRegTree and _G.director.self.levelMgr.self.levelRegTree:getChildAsString( "MissionEntity", "" ) == "OMALongBeach" then
		return newAssetsEarned
	end
)lua"},
};

inline constexpr std::array kObjective = {
    Edit{R"lua(	self.objRegTree = registryTree.new( _G.director.self.levelMgr.self.levelRegTree, "Objectives\\" .. objectiveName )
)lua",
         R"lua(	if _G.director.self.levelMgr.self.levelRegTree:getChildAsString( "MissionEntity", "" ) == "OMALongBeach" then
		self.objRegTree = registryTree.new( debugTool.getResource( "MaggiaBattleRegistry" ), "OMA1\\Objectives\\" .. objectiveName )
	else
		self.objRegTree = registryTree.new( _G.director.self.levelMgr.self.levelRegTree, "Objectives\\" .. objectiveName )
	end
)lua"},
};

// The achievement belongs to the mission against the Maggia.
inline constexpr std::array kMaggiaMission = {
    Edit{R"lua(	if self.ironManDeath == nil then --iron man didn't die
)lua",
         R"lua(	if self.ironManDeath == nil and _G.director.self.CurrentLevelLoadEvent.LevelName ~= "StarkIndustriesBattle" then --iron man didn't die
)lua"},
};

// For the log: what was created when and where, to find what a long frame was spent on, and
// trucks that are above the ground.
inline constexpr std::array kUnits = {
    Edit{R"lua(function UnitMgr:_CreateUnit( spawner, m, unitID )
)lua",
         R"lua(local function PC_Place( p )
	return string.format( "%.1f %.1f %.1f", p.x, p.y, p.z )
end

function UnitMgr:PC_NoteTrucks()
	for id, unit in pairs( self.__units ) do
		local ai = unit and unit.AI and unit.AI.self
		local name = ai and _G.Enum.Enemy[ai.type]
		if name and ai.physicsHook and (string.find( name, "Truck" ) or string.find( name, "Convoy" )) then
			local p = vector.new( ai.physicsHook.position )
			local ground = _G.physicsHook.pollGroundHeightBelow( p )
			if ground ~= -1 and p.y - ground > 4 and (self.pcTruckNotes or 0) < 60 then
				self.pcTruckNotes = (self.pcTruckNotes or 0) + 1
				stringTable.lookup( "pcvideo:note high " .. name .. " " .. tostring( ai.group ) .. " at " .. PC_Place( p ) .. ", ground " .. string.format( "%.1f", ground ) )
			end
		end
	end
end

function UnitMgr:_CreateUnit( spawner, m, unitID )
	stringTable.lookup("pcvideo:note new " .. tostring(_G.Enum.Enemy[spawner.properties.Type]) .. " from " .. tostring(spawner.name) .. " at " .. PC_Place( m.position ) .. ", carries " .. tostring(spawner.properties.DropShipSoldierCount) .. " " .. tostring(spawner.properties.DropShipVehicleValid))
)lua"},
    Edit{R"lua(function UnitMgr:OnTimer( event )
)lua",
         R"lua(function UnitMgr:OnTimer( event )
	self:PC_NoteTrucks()
)lua"},
    Edit{R"lua(function UnitMgr:OnUnitDestroyed( event )
)lua",
         R"lua(function UnitMgr:OnUnitDestroyed( event )
	stringTable.lookup( "pcvideo:note lost " .. tostring(_G.Enum.Enemy[event.Unit.self.type]) .. " of " .. tostring(event.Unit.self.group) )
)lua"},
    // The title creates one waiting unit on each of its steps. After a long frame it makes
    // up for the lost steps at once, and then creates several in one frame, which makes that
    // one long too. Here each waits for its turn, see AnswerSpawn in graphics_menu.cpp. The
    // queue stays as it is, and the mission is still told when the last one is there.
    Edit{R"lua(function UnitMgr:OnUnitMgrSpawnCachedUnit( event )
)lua",
         R"lua(function UnitMgr:OnUnitMgrSpawnCachedUnit( event )
	if not self.serializedSpawningQueue.self:empty() and stringTable.lookup( "pcvideo:spawn next" ) == "0" then
		return
	end
)lua"},
    Edit{"\n\t\tspawnRecord.spawner.self:CachedUnitHasSpawned(newUnit, spawnRecord.index)\n",
         "\n\t\tspawnRecord.spawner.self:CachedUnitHasSpawned(newUnit, spawnRecord.index)\n"
         "\t\tstringTable.lookup( \"pcvideo:spawn done\" )\n"},
};

// For the log: when a mission goes on to its next state and how long each part of that
// takes, and when a line of dialogue starts.
inline constexpr std::array kState = {
    Edit{R"lua(function BasicState:OnBasicState_EntryEnter( event )
	if (self:BasicState_EntryEnterPreSpawn()) then
		self.waitingForSpawns = true
	else
		self:BasicState_EntryEnterPostSpawn()
	end
)lua",
         R"lua(function BasicState:OnBasicState_EntryEnter( event )
	local pcName = tostring( _G.director.self.mission.self.hsm.currentStateName )
	stringTable.lookup( "pcvideo:note state " .. pcName .. " begins" )
	if (self:BasicState_EntryEnterPreSpawn()) then
		self.waitingForSpawns = true
		stringTable.lookup( "pcvideo:note state " .. pcName .. " waits for units" )
	else
		self:BasicState_EntryEnterPostSpawn()
		stringTable.lookup( "pcvideo:note state " .. pcName .. " entered" )
	end
)lua"},
    Edit{R"lua(function BasicState:OnBasicState_EntryExit( event )
)lua",
         R"lua(function BasicState:OnBasicState_EntryExit( event )
	stringTable.lookup( "pcvideo:note state left, waiting for units " .. tostring( self.waitingForSpawns ) )
)lua"},
};

// The steps before a film, and after it.
inline constexpr std::array kFilm = {
    Edit{R"lua(	if _G.director.self.sidecarMgr.self.flow then
		_G.director.self.sidecarMgr.self.flow:FlowMovieStart( )
	end
)lua",
         R"lua(	stringTable.lookup( "pcvideo:note film " .. tostring( self.__entity.properties.MovieName ) )
	if _G.director.self.sidecarMgr.self.flow then
		_G.director.self.sidecarMgr.self.flow:FlowMovieStart( )
	end
	stringTable.lookup( "pcvideo:note film has the game paused" )
)lua"},
    Edit{R"lua(		_G.director.self.mission.self:NotifyMissionOfStateChange( _G.HSMStateType_Movie )
	end
)lua",
         R"lua(		_G.director.self.mission.self:NotifyMissionOfStateChange( _G.HSMStateType_Movie )
	end
	stringTable.lookup( "pcvideo:note film asked for" )
)lua"},
    Edit{R"lua(function MovieState:MovieDone( )
)lua",
         R"lua(function MovieState:MovieDone( )
	stringTable.lookup( "pcvideo:note film over" )
)lua"},
};

inline constexpr std::array kDialogue = {
    Edit{R"lua(		if self.audioHook:playDialog( self.audio.bankName, self.audio.cueName ) then
			_G.director.self.HUDMgr.self:ShowDialogue( self.cineRegTree )
)lua",
         R"lua(		stringTable.lookup( "pcvideo:note line " .. tostring( self.CinematicName ) )
		if self.audioHook:playDialog( self.audio.bankName, self.audio.cueName ) then
			stringTable.lookup( "pcvideo:note line has its sound" )
			_G.director.self.HUDMgr.self:ShowDialogue( self.cineRegTree )
			stringTable.lookup( "pcvideo:note line has its picture" )
)lua"},
};

inline constexpr std::array kSpawner = {
    Edit{R"lua(function UnitSpawner:OnCreateEntity( event )
)lua",
         R"lua(function UnitSpawner:OnCreateEntity( event )
	if _G.director.self.CurrentLevelLoadEvent.LevelName == "StarkIndustriesBattle" and _G.director.self.CurrentLevelLoadEvent.MissionName == "OMA1" then
		local enemy = _G.Enum.Enemy
		local type = self.__entity.properties.Type
		if type == enemy.TurretAIMMissile then
			self.__entity.properties.Type = enemy.SAMAIM
		elseif type == enemy.FireworksAIM then
			self.__entity.properties.Type = enemy.HowitzerAIM
		elseif type == enemy.TurretAIMEnergy or type == enemy.BattleSuitAIM then
			self.__entity.properties.Type = enemy.ArmoredSoldierAIM
		end
	end
)lua"},
};

// ---- The profile ------------------------------------------------------------

// The save game has no place for the mission, and gets none, so that it stays
// one of the title. The mission is there once the last one of the story is
// completed. A new game forgets that, but keeps that the story was completed.
// It is the last one in the list, as it is the last one to unlock.
inline constexpr std::array kProfile = {
    Edit{R"lua(function ProfileMgr:GetUnlockedOMALevels()
)lua",
         R"lua(function ProfileMgr:PC_IsOMA( levelName )
	return levelName == "StarkIndustriesBattle" or self:GetCurrentProfile():hasChild("Missions/" .. levelName .. "/OMA1")
end

function ProfileMgr:PC_IsLongBeachUnlocked()
	local profile = self:GetCurrentProfile()
	return profile:getChildAsBool("Missions/IronMonger/DefaultMission/Completed", false) == true or profile:getChildAsBool("StoryModeCompleted", false) == true
end

function ProfileMgr:GetUnlockedOMALevels()
)lua"},
    Edit{R"lua(		if currentProfile:hasChild(omaKeyPath) then
)lua",
         R"lua(		if missionName ~= "StarkIndustriesBattle" and currentProfile:hasChild(omaKeyPath) then
)lua"},
    Edit{R"lua(	end	
	
	return completedLevels;

end

-- ++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
-- SetSettings)lua",
         R"lua(	end	
	if self:PC_IsLongBeachUnlocked() then
		completedLevels[#completedLevels + 1] = "StarkIndustriesBattle";
	end
	
	return completedLevels;

end

-- ++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
-- SetSettings)lua"},
    Edit{R"lua(function ProfileMgr:GetOMAIndex(levelName)
)lua",
         R"lua(function ProfileMgr:GetOMAIndex(levelName)
	if levelName == "StarkIndustriesBattle" then
		return math.max(#self:GetUnlockedOMALevels(), 1)
	end
)lua"},
    Edit{R"lua(	local key = self:GetCurrentProfile():getChild( "Missions\\" .. levelName .. "\\" .. missionName )

	self.oldValueForAAR = {}
)lua",
         R"lua(	local key = self:GetCurrentProfile():getChild( "Missions\\" .. levelName .. "\\" .. missionName )
	if not key:isValid() then
		key = self:GetCurrentProfile():getChild( "Missions\\MaggiaBattle\\OMA1" )
	end

	self.oldValueForAAR = {}
)lua"},
    Edit{R"lua(	if _G.Enum.Levels[levelName] == self.totalNumberOfLevels and key:getChildAsBool("Completed", false) == false then
)lua",
         R"lua(	if not key:isValid() then
		return
	end

	if _G.Enum.Levels[levelName] == self.totalNumberOfLevels and key:getChildAsBool("Completed", false) == false then
)lua"},
    Edit{R"lua(	if missionName == "DefaultMission" then
		local key = self:GetCurrentProfile():getChild("Missions\\" .. levelName .. "\\OMA1\\Unlocked")
)lua",
         R"lua(	if missionName == "DefaultMission" then
		if levelName == "IronMonger" and not self.oldValueForAAR.completed then
			self.omaUnlocked = true
		end
		local key = self:GetCurrentProfile():getChild("Missions\\" .. levelName .. "\\OMA1\\Unlocked")
)lua"},
    Edit{R"lua(		if (self:IsCurrentLevelOMA()) then
)lua",
         R"lua(		if self:IsCurrentLevelOMA() and self:GetCurrentProfile():hasChild("Missions/" .. levelName .. "/OMA1") then
)lua"},
};

// ---- Menus ------------------------------------------------------------------

inline constexpr std::array kReward = {
    Edit{R"lua(		elseif currentLevel == "FrozenShip" then
)lua",
         R"lua(		elseif currentLevel == "IronMonger" then
			msgID = "sPC_OMA_LONGBEACH_NAME"
		elseif currentLevel == "FrozenShip" then
)lua"},
};

// The briefing. These go with the edits to the suit screen, which has it.
inline constexpr std::array kBriefing = {
    Edit{R"lua(			nameOfMission = tree:getChildAsStringId("OMAName")
)lua",
         R"lua(			nameOfMission = missionName == "StarkIndustriesBattle" and "sPC_OMA_LONGBEACH_NAME" or tree:getChildAsStringId("OMAName")
)lua"},
    Edit{R"lua(			desc = tree:getChildAsStringId("OMADescription")
)lua",
         R"lua(			desc = missionName == "StarkIndustriesBattle" and "sPC_OMA_LONGBEACH" or tree:getChildAsStringId("OMADescription")
)lua"},
};

// X in the main menu turns "Mission Archive" into "Debug Archive".
inline constexpr std::array kDebugArchive = {
    Edit{"	self.allowDebug = (debugTool.isBuildFinalDVD() == false)\n",
         "	self.allowDebug = true\n"},
};
// The same script draws the list of settings, and has "Exit to desktop".
inline constexpr auto kMainMenu =
    Join(Join(kDebugArchive, cheats::kFrontEndList), exit_menu::kMainMenu);

inline constexpr std::array kArchive = {
    // The menu sends one of the two and leaves the other out.
    Edit{"	self:DisplayDebugMissionInfo(event.xItemIndex, event.yItemIndex);\n",
         "	self:DisplayDebugMissionInfo(event.xItemIndex or 0, event.yItemIndex or 0);\n"},
    Edit{R"lua(		self.missionNameChild.properties.String = tree:getChildFromStringTable("OMAName")
		local desc = tree:getChildAsStringId("OMADescription");
)lua",
         R"lua(		local longBeach = self.keyName == "StarkIndustriesBattle"
		self.missionNameChild.properties.String = longBeach and stringTable.lookup("sPC_OMA_LONGBEACH_NAME") or tree:getChildFromStringTable("OMAName")
		local desc = longBeach and "sPC_OMA_LONGBEACH" or tree:getChildAsStringId("OMADescription");
)lua"},
    // The debug list has five groups. Only "OMA" (1) and "Worlds" (4) have levels
    // that are on the disc, and not every level has a One Man Army mission.
    Edit{"	self.yItemIndex = 3;\n", "	self.yItemIndex = 4;\n"},
    Edit{R"lua(	if((yItemIndex == 0) or (yItemIndex < 0 and self.yItemIndex >= 1) or (yItemIndex > 0 and self.yItemIndex < debugTreeMembers)) then
)lua",
         "	do\n"},
    Edit{"		self.yItemIndex = self.yItemIndex + yItemIndex;		\n",
         R"lua(		if yItemIndex ~= 0 then
			self.yItemIndex = self.yItemIndex == 4 and 1 or 4
		end
)lua"},
    Edit{"			self.xItemIndex = self.xItemIndex + xItemIndex;		\n",
         R"lua(			local index = self.xItemIndex + xItemIndex
			if self.subTree:getKeyName() == "OMA" then
				local step = xItemIndex < 0 and -1 or 1
				while index >= 0 and index <= debugTreeMembers and not _G.director.self.ProfileMgr.self:PC_IsOMA(self.subTree:getChildAt(index):getKeyName()) do
					index = index + step
				end
				if index < 0 or index > debugTreeMembers then
					index = self.xItemIndex
				end
			end
			self.xItemIndex = index
)lua"},
};

inline constexpr std::array<Script, 12> kScripts = {{
    {"local LevelMgr = {", kLevelMgr},
    {"local Mission = {", kMission},
    {"local MissionObjective = {", kObjective},
    {"local MaggiaBattleOMA1 = {", kMaggiaMission},
    {"local UnitSpawner = {", kSpawner},
    {"local UnitMgr = {", kUnits},
    {"local BasicState = {", kState},
    {"local AudioCinematic = {", kDialogue},
    {"local MovieState = {", kFilm},
    {"local UI_Reward_Movie = {", kReward},
    {"local menu = {", kMainMenu},
    {"local MissionArchive_callout = {", kArchive},
}};

}  // namespace ironman::long_beach
