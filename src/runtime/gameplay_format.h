#pragma once
#include "stick_freshness.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <istream>
#include <ostream>
#include <limits>
#include <utility>
#include <vector>

namespace ironman::replay {

enum class Kind : uint32_t { Poll = 1, Motion, Stick, Marker, ActorCheckpoint };
struct Event {
  uint64_t tick = 0;
  Kind kind{};
  uint32_t channel = 0;
  std::array<uint32_t, 5> data{};
  bool operator==(const Event&) const = default;
};

constexpr uint64_t kTickTolerance = 12;

inline bool Valid(const Event& event) {
  switch (event.kind) {
    case Kind::Poll: return (event.channel & ~0x1ffu) == 0;
    case Kind::Motion:
      return event.channel > 0 && event.channel < 15 &&
             std::isfinite(std::bit_cast<float>(event.data[0])) &&
             std::isfinite(std::bit_cast<float>(event.data[1]));
    case Kind::Stick:
      return event.channel == 0 && event.data[2] <= 3 &&
             event.data[3] <= UINT16_MAX && event.data[4] <= UINT16_MAX;
    case Kind::Marker: return event.channel == 0 && event.data[2] <= 1;
    case Kind::ActorCheckpoint:
      return event.channel != 0 &&
             std::isfinite(std::bit_cast<float>(event.data[0])) &&
             std::isfinite(std::bit_cast<float>(event.data[1])) &&
             std::isfinite(std::bit_cast<float>(event.data[2])) &&
             std::isfinite(std::bit_cast<float>(event.data[4])) &&
             std::abs(std::bit_cast<float>(event.data[4])) <= 3.142f;
  }
  return false;
}

inline void WriteWord(std::ostream& output, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i)
    output.put(char((value >> (i * 8)) & 255));
}

inline uint32_t ReadWord(std::istream& input) {
  uint32_t value = 0;
  for (unsigned i = 0; i < 4; ++i)
    value |= uint32_t(uint8_t(input.get())) << (i * 8);
  return value;
}

class EventWriter {
 public:
  explicit EventWriter(std::ostream& output) : output_(output) {
    output_.write("IMGRD001", 8);
    WriteWord(output_, 0); // Incomplete recordings are not replayable.
  }
  bool Append(const Event& event) {
    if (!output_ || count_ == UINT32_MAX)
      return false;
    auto& output = output_;
    WriteWord(output, uint32_t(event.tick));
    WriteWord(output, uint32_t(event.tick >> 32));
    WriteWord(output, uint32_t(event.kind));
    WriteWord(output, event.channel);
    for (auto word : event.data)
      WriteWord(output, word);
    if (!output)
      return false;
    ++count_;
    return true;
  }
  uint32_t Count() const { return count_; }
  bool Finish() {
    if (!count_ || !output_.flush())
      return false;
    output_.seekp(8);
    WriteWord(output_, count_);
    return bool(output_.flush());
  }

 private:
  std::ostream& output_;
  uint32_t count_ = 0;
};

class EventReader {
 public:
  explicit EventReader(std::istream& input) : input_(input) {
    std::array<char, 8> magic{};
    input.read(magic.data(), magic.size());
    constexpr std::array<char, 8> expected{'I','M','G','R','D','0','0','1'};
    const auto count = ReadWord(input);
    if (input && magic == expected)
      count_ = count;
  }
  uint32_t Count() const { return count_; }
  bool Next(Event& event) {
    if (read_ >= count_)
      return false;
    auto& input = input_;
    event.tick = ReadWord(input);
    event.tick |= uint64_t(ReadWord(input)) << 32;
    event.kind = Kind(ReadWord(input));
    event.channel = ReadWord(input);
    for (auto& word : event.data)
      word = ReadWord(input);
    if (!input || !Valid(event) || event.tick < tick_)
      return false;
    if (read_ + 1 == count_ && input.peek() != std::char_traits<char>::eof())
      return false;
    tick_ = event.tick;
    ++read_;
    return true;
  }

 private:
  std::istream& input_;
  uint32_t count_ = 0, read_ = 0;
  uint64_t tick_ = 0;
};

inline bool Write(std::ostream& output, const std::vector<Event>& events) {
  EventWriter writer(output);
  for (const auto& event : events)
    if (!writer.Append(event))
      return false;
  return writer.Finish();
}

inline bool Read(std::istream& input, std::vector<Event>& events) {
  EventReader reader(input);
  if (!reader.Count())
    return false;
  std::vector<Event> staging;
  for (uint32_t i = 0; i < reader.Count(); ++i) {
    Event event;
    if (!reader.Next(event))
      return false;
    staging.push_back(event);
  }
  events = std::move(staging);
  return true;
}

inline Event Mark(uint64_t index, uint64_t ms, uint64_t tick, uint32_t frame, bool ready) {
  return {tick, Kind::Marker, 0,
          {frame, uint32_t(index), uint32_t(ready), uint32_t(ms), uint32_t(ms >> 32)}};
}

inline bool BelongsToMarker(const Event& marker, const Event& state) {
  return marker.kind == Kind::Marker && marker.data[2] == 1 &&
         state.kind == Kind::ActorCheckpoint && state.tick == marker.tick &&
         state.channel == marker.data[1];
}

inline bool MatchesActorCheckpoint(const Event& expected, const Event& actual) {
  if (expected.kind != Kind::ActorCheckpoint || actual.kind != expected.kind ||
      !Valid(expected) || !Valid(actual) || expected.data[3] != actual.data[3])
    return false;
  // Quantify the acceptance margins rather than treating a matched input
  // tick or an exactly equal transform as proof of state equivalence.
  double distance_squared = 0;
  for (size_t axis = 0; axis < 3; ++axis) {
    const double delta = double(std::bit_cast<float>(actual.data[axis])) -
                         std::bit_cast<float>(expected.data[axis]);
    distance_squared += delta * delta;
  }
  const double yaw_delta = double(std::bit_cast<float>(actual.data[4])) -
                           std::bit_cast<float>(expected.data[4]);
  return distance_squared <= 1.0 &&
         std::abs(std::remainder(yaw_delta, 6.283185307179586)) <= 0.0872665;
}

constexpr bool SelectedMarker(uint64_t requested, uint64_t ordinal) {
  return requested != 0 && requested == ordinal;
}

enum class Match { Ok, BoundaryMismatch, TickDivergence };
// The physical right-stick snapshot is a read-only SDK sample, not a poll.
// Never reuse across a guest tick or an intervening consumed boundary.
constexpr bool CanRepeatStick(const Event& previous, const Event& observed,
                              const Event& next) {
  return previous.kind == Kind::Stick && observed.kind == Kind::Stick &&
         previous.channel == observed.channel && previous.tick == observed.tick &&
         next.kind == Kind::Poll && next.tick > observed.tick;
}

constexpr bool CanSkipDuplicateStick(const Event& previous, const Event& next,
                                     const Event& observed) {
  return previous.kind == Kind::Stick && next.kind == Kind::Stick &&
         previous.tick == next.tick && previous.channel == next.channel &&
         previous.data[0] == next.data[0] && previous.data[2] == next.data[2] &&
         previous.data[3] == next.data[3] && previous.data[4] == next.data[4] &&
         FreshStickAge(previous.data[1]) == FreshStickAge(next.data[1]) &&
         observed.kind == Kind::Poll && observed.tick > next.tick;
}

template <typename History>
const Event* LastInputBoundary(const History& history) {
  // A successfully checked marker is an observation, not a device access.
  for (auto it = history.rbegin(); it != history.rend(); ++it)
    if (it->kind != Kind::Marker && it->kind != Kind::ActorCheckpoint)
      return &*it;
  return nullptr;
}

constexpr Match Compare(const Event& expected, const Event& actual) {
  if (actual.kind != expected.kind || actual.channel != expected.channel)
    return Match::BoundaryMismatch;
  const auto low = actual.tick < expected.tick ? actual.tick : expected.tick;
  const auto high = actual.tick > expected.tick ? actual.tick : expected.tick;
  return high - low <= kTickTolerance ? Match::Ok : Match::TickDivergence;
}

enum class StopReason { None, Cancelled, Timeout, Checkpoint, RendererReject };
constexpr StopReason CheckStop(bool cancelled, bool timeout,
                               uint64_t frame, uint64_t stop_frame,
                               uint64_t tick, uint64_t stop_tick,
                               bool stop_on_reject, bool renderer_rejected) {
  if (cancelled) return StopReason::Cancelled;
  if (timeout) return StopReason::Timeout;
  if ((stop_frame && frame >= stop_frame) || (stop_tick && tick >= stop_tick))
    return StopReason::Checkpoint;
  if (stop_on_reject && renderer_rejected)
    return StopReason::RendererReject;
  return StopReason::None;
}

}  // namespace ironman::replay
