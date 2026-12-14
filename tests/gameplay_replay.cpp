#include "src/runtime/gameplay_format.h"
#include "src/runtime/flight_steering.h"

#include <bit>
#include <sstream>

using namespace ironman::replay;
static_assert(ironman::ResolveFlightPitch("", false) == ironman::FlightPitch::Guest);
static_assert(ironman::ResolveFlightPitch("", true) == ironman::FlightPitch::DownAscends);
static_assert(ironman::ResolveFlightPitch("Guest", true) == ironman::FlightPitch::Guest);
static_assert(ironman::ResolveFlightPitch("DownAscends", false) == ironman::FlightPitch::DownAscends);

static_assert(CheckStop(true, false, 0, 0, 0, 0, false, false) ==
              StopReason::Cancelled);
static_assert(CheckStop(false, true, 0, 0, 0, 0, false, false) ==
              StopReason::Timeout);
static_assert(CheckStop(false, false, 9, 9, 0, 0, false, false) ==
              StopReason::Checkpoint);
static_assert(CheckStop(false, false, 0, 0, 19, 20, false, false) ==
              StopReason::None);
static_assert(CheckStop(false, false, 0, 0, 20, 20, false, false) ==
              StopReason::Checkpoint);
static_assert(CheckStop(false, false, 0, 0, 0, 0, true, true) ==
              StopReason::RendererReject);
static_assert(Compare({100, Kind::Poll, 256}, {112, Kind::Poll, 256}) == Match::Ok);
static_assert(Compare({100, Kind::Poll, 256}, {113, Kind::Poll, 256}) ==
              Match::TickDivergence);
static_assert(Compare({100, Kind::Poll, 256}, {100, Kind::Motion, 1}) ==
              Match::BoundaryMismatch);
constexpr Event kStick{6822, Kind::Stick, 0, {18, 1, 3, 32767, 0}};
constexpr Event kFollowingPoll{6823, Kind::Poll, 256};
static_assert(CanRepeatStick(kStick, {6822, Kind::Stick, 0}, kFollowingPoll));
static_assert(!CanRepeatStick(kStick, {6823, Kind::Stick, 0}, kFollowingPoll));
static_assert(!CanRepeatStick(kStick, {6822, Kind::Motion, 1}, kFollowingPoll));
static_assert(CanSkipDuplicateStick(kStick, kStick, kFollowingPoll));
static_assert(!CanSkipDuplicateStick(kStick, {6822, Kind::Stick, 0}, kFollowingPoll));
constexpr Event kSameFreshness{6822, Kind::Stick, 0, {18, 4, 3, 32767, 0}};
constexpr Event kStale{6822, Kind::Stick, 0, {18, 251, 3, 32767, 0}};
static_assert(CanSkipDuplicateStick(kStick, kSameFreshness, kFollowingPoll));
static_assert(!CanSkipDuplicateStick(kStick, kStale, kFollowingPoll));

int main() {
  {
    const auto mark = Mark(1, 20, 100, 60, true);
    const Event expected{100, Kind::ActorCheckpoint, 1,
                         {0, 0, 0, 4, std::bit_cast<uint32_t>(3.13f)}};
    auto actual = expected;
    actual.data[4] = std::bit_cast<uint32_t>(-3.13f);
    if (!BelongsToMarker(mark, actual) || !MatchesActorCheckpoint(expected, actual))
      return 1; // Equivalent yaw across the wrap.
    actual.data[0] = std::bit_cast<uint32_t>(3.0f);
    if (MatchesActorCheckpoint(expected, actual))
      return 1; // Same tick/readiness, wrong position.
    actual = expected;
    ++actual.data[3];
    if (MatchesActorCheckpoint(expected, actual))
      return 1;
    actual = expected;
    actual.data[4] = std::bit_cast<uint32_t>(0.0f);
    if (MatchesActorCheckpoint(expected, actual))
      return 1;
    ++actual.channel;
    if (BelongsToMarker(mark, actual) || !Valid(expected))
      return 1;
    std::stringstream recording;
    std::vector<Event> observed;
    if (!Write(recording, {mark, expected}) || !Read(recording, observed) ||
        observed != std::vector<Event>{mark, expected})
      return 1;
  }
  // Includes repeated guest polls at one tick, an opaque guest packet with
  // analog extremes, finite signed pointer motion and high tick bits.
  const std::vector<Event> source{
      {1, Kind::Poll, 256, {0, 0x12345678, 0xff0080ff, 0x0080ff7f, 0xff7f0080}},
      {1, Kind::Poll, 256},
      {2, Kind::Motion, 1, {std::bit_cast<uint32_t>(-5.25f), std::bit_cast<uint32_t>(3.5f)}},
      {3, Kind::Stick, 0, {27, 16, 3, 0x8000, 0x7fff}},
      {uint64_t{1} << 33, Kind::Marker, 0, {90, 10, 1}}};
  std::stringstream buffer;
  std::vector<Event> decoded;
  if (!Write(buffer, source) || !Read(buffer, decoded) || decoded != source)
    return 1;
  auto bytes = buffer.str();
  for (const auto& corrupt : {bytes.substr(0, bytes.size() - 1), bytes + "x",
                              std::string("X") + bytes.substr(1)}) {
    std::stringstream bad(corrupt);
    if (Read(bad, decoded) || decoded != source)
      return 2;
  }
  auto reversed = source;
  reversed.back().tick = 0;
  std::stringstream out_of_order;
  if (!Write(out_of_order, reversed) || Read(out_of_order, decoded))
    return 3;
  constexpr Event nonfinite{0, Kind::Motion, 1, {0x7fc00000, 0}};
  if (Valid(nonfinite))
    return 4;
  std::stringstream long_take;
  EventWriter writer(long_take);
  const auto marker1 = Mark(1, 1234, 160, 180, true);
  const auto marker2 = Mark(2, (uint64_t{1} << 32) + 23, 161, 181, true);
  for (uint32_t i = 0; i < 1'000'001; ++i)
    if (!writer.Append(source.front()))
      return 5;
  if (!writer.Append(marker1) || !writer.Append(marker2) || !writer.Finish())
    return 6;
  EventReader reader(long_take);
  if (reader.Count() != 1'000'003)
    return 7;
  Event event;
  for (uint32_t i = 0; i < 1'000'001; ++i)
    if (!reader.Next(event) || event != source.front())
      return 8;
  if (!reader.Next(event) || event != marker1 || SelectedMarker(2, event.data[1]) ||
      !reader.Next(event) || event != marker2 || !SelectedMarker(2, event.data[1]) ||
      reader.Next(event))
    return 9;
  std::stringstream incomplete;
  EventWriter pending(incomplete);
  pending.Append(source.front());
  EventReader interrupted(incomplete);
  if (interrupted.Next(event))
    return 10;
  using ironman::FlightPitch;
  using ironman::FlightSteeringOverride;
  if (FlightSteeringOverride(FlightPitch::Guest, 1, false, 1) ||
      FlightSteeringOverride(FlightPitch::DownAscends, 1, false, 1) != -1 ||
      FlightSteeringOverride(FlightPitch::DownAscends, -0.75f, false, -0.75f) != 0.75f ||
      FlightSteeringOverride(FlightPitch::DownAscends, 1, true, -1) ||
      FlightSteeringOverride(FlightPitch::DownAscends, 1, false, -1) ||
      FlightSteeringOverride(FlightPitch::DownAscends, 0, false, 0))
    return 11;
  const std::array history{kStick, Mark(3, 500, kStick.tick, 40, true)};
  if (LastInputBoundary(history) != &history.front() ||
      !CanSkipDuplicateStick(*LastInputBoundary(history), kSameFreshness, kFollowingPoll) ||
      LastInputBoundary(std::array{history.back()}))
    return 12;
}
