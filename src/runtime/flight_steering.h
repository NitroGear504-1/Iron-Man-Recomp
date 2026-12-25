#pragma once

#include <cmath>
#include <optional>
#include <string_view>
#include <atomic>

namespace ironman {
enum class FlightPitch { Guest, DownAscends };
inline std::atomic<FlightPitch> host_flight_pitch{FlightPitch::Guest};

constexpr FlightPitch ResolveFlightPitch(std::string_view explicit_mode, bool saved) {
  if (explicit_mode == "Guest") return FlightPitch::Guest;
  if (explicit_mode == "DownAscends") return FlightPitch::DownAscends;
  return saved ? FlightPitch::DownAscends : FlightPitch::Guest;
}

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
