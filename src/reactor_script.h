// SPDX-License-Identifier: GPL-3.0-only
// The mission to save Pepper.
// Each hit on the reactor or a tower can ask for a warning, 11 or 8 seconds after the last
// one, and all that cannot be said at once wait in a queue. In a long fight the same four
// lines are said over and over, some of them long after the hit. These are now only said
// when nothing else is and in turns, the second one half a minute after the first, the
// third a minute after that, and so on.
#pragma once

#include <array>

#include "script_edit.h"

namespace ironman::reactor {

inline constexpr std::array kMission = {
    // What is said when the towers fire, and after that. Three of four times it was the same.
    Edit{R"lua(self:MissionDialogTrigger(teslaTriggerDialog[math.random(#teslaTriggerDialog)] ))lua",
         R"lua(self:MissionDialogTrigger( self:PC_Next( { "Scene12", "Scene19" } ) ))lua"},
    Edit{R"lua(self:MissionDialogTrigger( destroyedDialogIndex[dialogNum] ))lua",
         R"lua(self:MissionDialogTrigger( self:PC_Next( { "Scene13", "Scene15" } ) ))lua"},
    Edit{R"lua(				self:MissionDialogTrigger( damageDialog[math.random(2)] )
				self.RTS_CoreDanger_Timer = self:SetTimer( 11.0,)lua",
         R"lua(				self.RTS_CoreDanger_Timer = self:PC_Warn( damageDialog ) and self:SetTimer( self.pcGap,)lua"},
    Edit{R"lua(					self:MissionDialogTrigger( damageDialog[math.random(2)] )
					self.RTS_Tesla_dialogTimer = self:SetTimer( 8.0,)lua",
         R"lua(					self.RTS_Tesla_dialogTimer = self:PC_Warn( damageDialog ) and self:SetTimer( self.pcGap,)lua"},
    Edit{R"lua(	if myString then --skip if coming from checker
)lua",
         R"lua(	for i = 1, dialogSize do
		if self.criticalDialogCue[i] == myString then myString = nil break end
	end
	if myString then --skip if coming from checker
)lua"},
    Edit{R"lua(function RescueTheScientist:OnAIHit( event )
)lua",
         R"lua(function RescueTheScientist:PC_Warn( lines )
	if self.playingDialog or #self.criticalDialogCue > 0 then return nil end
	self.pcSaid = self.pcSaid or {}
	self.pcSaid[lines[1]] = (self.pcSaid[lines[1]] or 0) + 1
	self.pcGap = 30.0 * self.pcSaid[lines[1]]
	self:MissionDialogTrigger( self:PC_Next( lines ) )
	return true
end

function RescueTheScientist:PC_Next( lines )
	self.pcTurns = self.pcTurns or {}
	local turn = (self.pcTurns[lines[1]] or math.random( #lines )) % #lines + 1
	self.pcTurns[lines[1]] = turn
	return lines[turn]
end

function RescueTheScientist:OnAIHit( event )
)lua"},
};

inline constexpr std::array<Script, 1> kScripts = {{
    {"local RescueTheScientist = {", kMission},
}};

}  // namespace ironman::reactor
