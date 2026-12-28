// SPDX-License-Identifier: GPL-3.0-only
// What the title's scripts did in each frame, or did differently at 30 FPS, is now the
// same at every frame rate, and as it was at 60 FPS. See runtime/even_frames.h for the
// title's own code.
#pragma once

#include <array>

#include "script_edit.h"

namespace ironman::frame_rate_script {

// The flamethrower used energy in each frame, and burned what it hit in every second one.
inline constexpr std::array kBody = {
    Edit{"				self.aiHook:SubtractEnergy(attack.energyDrain, false)\n",
         "				self.aiHook:SubtractEnergy(attack.energyDrain * timeUtil.GetSecondsPerFrame() * 60, false)\n"},
    Edit{"		if self.flameThrowerRayTicks <= 0 then\n",
         R"lua(		self.flameThrowerRayTicks = self.flameThrowerRayTicks - dt * 60
		if self.flameThrowerRayTicks <= 0.01 then
)lua"},
    Edit{"				self.flameThrowerRayTicks = 1 -- cast every other frame",
         "				self.flameThrowerRayTicks = math.max(self.flameThrowerRayTicks, -2) + 2 -- cast every other frame"},
    Edit{R"lua(		else
			self.flameThrowerRayTicks = self.flameThrowerRayTicks - 1
		end
)lua",
         "		end\n"},
};

// At 30 FPS the title turned the camera at 70 % of the speed and nearly stopped it from
// following the hero's body, and halved how fast a hit can move his limbs. That was to
// keep the console's physics steady, which has shorter steps here.
inline constexpr std::array kUtilities = {
    Edit{"	return timeUtil.GetSecondsPerFrame() > (1.0 / 40.0)\n", "	return false\n"},
};

// How often places look for who is in them: every 5 or 10 frames of the rate that there
// was when the level loaded.
inline constexpr std::array kPlaces = {
    Edit{"timeUtil.GetSecondsPerFrame()", "(1 / 60)", true},
};

inline constexpr std::array<Script, 7> kScripts = {{
    {"function EntityValid( entity )", kUtilities},
    {"local WayPoint = {", kPlaces},
    {"local AIAvoidanceZone = {", kPlaces},
    {"local AmbienceEmitter = {", kPlaces},
    {"local AmbienceRegion = {", kPlaces},
    {"local RegionSphere = {", kPlaces},
    {"local RegionBox = {", kPlaces},
}};

}  // namespace ironman::frame_rate_script
