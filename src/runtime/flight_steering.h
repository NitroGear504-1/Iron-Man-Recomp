#pragma once

#include <cmath>
#include <optional>

namespace ironman {
enum class FlightPitch { Guest, DownAscends };

// The guest has already applied the saved inversion to the scratch vector
// passed to the body-steering damper. Verify it before overriding that one
// component. Guest mode never changes a saved preference.
inline std::optional<float> FlightSteeringOverride(FlightPitch mode,
                                                   float raw_scaled,
                                                   bool guest_inverts,
                                                   float current) {
  if (mode != FlightPitch::DownAscends || guest_inverts ||
      !std::isfinite(raw_scaled) || raw_scaled == 0 || current != raw_scaled)
    return std::nullopt;
  return -raw_scaled;
}
}
