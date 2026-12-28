#include "gameplay_replay.h"

#include "bridge.h"
#include "gameplay_format.h"
#include "tick_clock.h"
#include "src/native_camera_probe.h"

#include <rex/app/title_app.h>
#include <rex/chrono.h>
#include <rex/platform/process.h>
#include <windows.h>

#include <bit>
#include <charconv>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <optional>
#include <string>

namespace ironman::replay {
namespace {
using namespace std::chrono_literals;
enum class Mode { Off, Record, Raw, Guest };
Mode CurrentMode() {
  static const auto mode = [] {
    const auto name = rex::platform::GetEnvironmentValue("IRONMAN_GRD_MODE");
    if (name == "record") return Mode::Record;
    if (name == "raw") return Mode::Raw;
    if (name == "guest") return Mode::Guest;
    return Mode::Off;
  }();
  return mode;
}

struct Session {
  std::mutex mutex;
  std::ofstream recording, marker_log, checkpoint_log;
  std::ifstream playback;
  std::optional<EventWriter> writer;
  std::optional<EventReader> reader;
  std::optional<Event> next;
  std::deque<Event> recent;
  size_t cursor = 0;
  const char* reason = nullptr;
  std::filesystem::path file, result;
  std::filesystem::path cancel;
  std::filesystem::path mark, finish;
  std::string condition;
  uint64_t stop_frame = 0, stop_tick = 0;
  uint64_t stop_marker = 0;
  uint64_t reject_start = 0, markers = 0;
  uint64_t actor_checkpoints = 0;
  uint64_t repeated_stick_reads = 0, skipped_duplicate_stick_reads = 0;
  Event observed{};
  bool ready = false;
  bool capture_markers = false;
  bool observed_player_ready = false;
  std::chrono::steady_clock::time_point start;
};

Session& State() {
  static Session session;
  return session;
}

uint64_t Tick() {
  return ironman_tick::sequence.load(std::memory_order_relaxed) / 2;
}

struct ActorSample {
  std::mutex mutex;
  Event value{};
  uint64_t revision = 0;
};

ActorSample& LatestActor() {
  static ActorSample sample;
  return sample;
}

std::optional<Event> ActorAtMarker(const Event& marker) {
  auto& sample = LatestActor();
  std::lock_guard lock(sample.mutex);
  if (!camera_probe::PlayerIdentityReady() ||
      sample.revision != camera_probe::PlayerIdentityRevision() ||
      sample.value.kind != Kind::ActorCheckpoint || sample.value.tick > marker.tick ||
      marker.tick - sample.value.tick > 2)
    return std::nullopt;
  Event observed = sample.value;
  observed.channel = marker.data[1];
  observed.tick = marker.tick;
  return observed;
}

void LogCheckpoint(Session& session, uint64_t ordinal, const char* status,
                   const std::optional<Event>& observed) {
  session.checkpoint_log << ordinal << ',' << status;
  if (observed) {
    for (size_t i = 0; i < 3; ++i)
      session.checkpoint_log << ',' << std::bit_cast<float>(observed->data[i]);
    session.checkpoint_log << ',' << observed->data[3] << ','
                           << std::bit_cast<float>(observed->data[4]);
  } else {
    session.checkpoint_log << ",,,,,";
  }
  session.checkpoint_log << '\n';
}

void Stop(Session& session, const char* reason) {
  if (!session.reason) {
    session.reason = reason;
    IronManReplayCapture();
  }
}

void Remember(Session& session, const Event& event) {
  if (session.recent.size() == 8)
    session.recent.pop_front();
  session.recent.push_back(event);
}

bool Consume(Session& session) {
  Remember(session, *session.next);
  ++session.cursor;
  session.next.reset();
  if (session.cursor < session.reader->Count()) {
    Event event;
    if (!session.reader->Next(event)) {
      Stop(session, "invalid_recording");
      return false;
    }
    session.next = event;
  }
  return true;
}

// Must hold the session lock. A stopped playback supplies only neutral
// states, even while the renderer is finishing its diagnostic frame.
bool Exchange(Session& session, Event& event) {
  if (Playback() && IronManReplayFatal())
    Stop(session, "renderer_fatal");
  if (!session.ready || session.reason)
    return false;
  event.tick = Tick();
  if (CurrentMode() == Mode::Record) {
    if (!session.writer->Append(event)) {
      Stop(session, session.writer->Count() == UINT32_MAX ? "event_limit" : "record_write_failed");
      return false;
    }
    Remember(session, event);
    return true;
  }
  session.observed = event;
  while (session.next) {
    const auto expected = *session.next;
    if (expected.kind == Kind::Marker) {
      Event actual = event;
      actual.kind = Kind::Marker;
      actual.channel = 0;
      session.observed_player_ready = camera_probe::PlayerIdentityReady();
      if (Compare(expected, actual) != Match::Ok ||
          bool(expected.data[2]) != session.observed_player_ready) {
        Stop(session, "marker_checkpoint_mismatch");
        return false;
      }
      if (!Consume(session)) return false;
      actual.data = expected.data;
      const auto actor = ActorAtMarker(actual);
      if (session.next && session.next->kind == Kind::ActorCheckpoint) {
        if (!BelongsToMarker(expected, *session.next)) {
          Stop(session, "invalid_recording");
          return false;
        }
        if (!actor || !MatchesActorCheckpoint(*session.next, *actor)) {
          LogCheckpoint(session, session.markers + 1,
                        actor ? "actor_mismatch" : "actor_unavailable", actor);
          Stop(session, actor ? "marker_actor_state_mismatch"
                              : "marker_actor_state_unavailable");
          return false;
        }
        if (!Consume(session)) return false;
        ++session.actor_checkpoints;
        LogCheckpoint(session, session.markers + 1, "actor_match", actor);
      } else {
        LogCheckpoint(session, session.markers + 1, "readiness_only", actor);
      }
      ++session.markers;
      if (session.capture_markers && session.markers <= 24) {
        session.marker_log << session.markers << ',' << expected.tick << ','
                           << event.tick << ',' << IronManReplayFrame() << '\n';
        IronManReplayCapture();
      }
      if (SelectedMarker(session.stop_marker, session.markers)) {
        Stop(session, "marker");
        return false;
      }
      continue;
    }
    if (expected.kind == Kind::ActorCheckpoint) {
      Stop(session, "invalid_recording");
      return false;
    }
    if (CurrentMode() == Mode::Guest && expected.kind != Kind::Poll) {
      if (!Consume(session)) return false;
      continue;
    }
    if (const auto* previous = CurrentMode() == Mode::Raw
                                  ? LastInputBoundary(session.recent) : nullptr) {
      if (CanRepeatStick(*previous, event, expected)) {
        event = *previous;
        ++session.repeated_stick_reads;
        return true;
      }
      if (CanSkipDuplicateStick(*previous, expected, event)) {
        ++session.skipped_duplicate_stick_reads;
        if (!Consume(session)) return false;
        continue;
      }
    }
    const auto match = Compare(expected, event);
    if (match != Match::Ok) {
      Stop(session, match == Match::TickDivergence ? "tick_divergence" : "input_order_mismatch");
      return false;
    }
    event = expected;
    return Consume(session);
  }
  Stop(session, session.stop_marker > session.markers ? "marker_not_reached" : "completed");
  return false;
}

uint64_t StopArgument(std::string_view value, std::string_view prefix) {
  if (!value.starts_with(prefix))
    return 0;
  value.remove_prefix(prefix.size());
  uint64_t result = 0;
  const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
  return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() ? result : 0;
}

bool Focused() {
  DWORD pid = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &pid);
  return pid == GetCurrentProcessId();
}

bool TakeSignal(const std::filesystem::path& path) {
  std::error_code error;
  return !path.empty() && std::filesystem::remove(path, error);
}
}  // namespace

bool Active() { return CurrentMode() != Mode::Off; }
bool Playback() { return CurrentMode() == Mode::Raw || CurrentMode() == Mode::Guest; }

void ObserveActor(const std::array<float, 3>& position, uint32_t mode, float yaw,
                  uint64_t identity_revision) {
  Event observed{Tick(), Kind::ActorCheckpoint, 1,
                 {std::bit_cast<uint32_t>(position[0]), std::bit_cast<uint32_t>(position[1]),
                  std::bit_cast<uint32_t>(position[2]), mode, std::bit_cast<uint32_t>(yaw)}};
  auto& sample = LatestActor();
  std::lock_guard lock(sample.mutex);
  sample.value = Valid(observed) ? observed : Event{};
  sample.revision = identity_revision;
}

std::jthread Start() {
  if (!Active())
    return {};
  auto& session = State();
  {
    std::lock_guard lock(session.mutex);
    session.file = rex::platform::GetEnvironmentValue("IRONMAN_GRD_EVENTS").value_or("");
    session.result = rex::platform::GetEnvironmentValue("IRONMAN_GRD_SUMMARY").value_or("");
    session.cancel = rex::platform::GetEnvironmentValue("IRONMAN_GRD_CANCEL").value_or("");
    if (!session.cancel.empty()) {
      session.mark = session.cancel.parent_path() / "mark";
      session.finish = session.cancel.parent_path() / "finish";
    }
    session.condition = rex::platform::GetEnvironmentValue("IRONMAN_GRD_STOP").value_or("");
    session.capture_markers = Playback() &&
        rex::platform::GetEnvironmentValue("IRONMAN_GRD_CAPTURE_MARKERS").value_or("") == "1";
    session.stop_frame = StopArgument(session.condition, "frame:");
    session.stop_tick = StopArgument(session.condition, "tick:");
    session.stop_marker = session.condition == "marker" ? 1 :
                          StopArgument(session.condition, "marker:");
    session.start = std::chrono::steady_clock::now();
    IronManReplayArm();
    session.reject_start = IronManReplayRejects();
    if (Playback()) {
      session.playback.open(session.file, std::ios::binary);
      session.reader.emplace(session.playback);
      Event event;
      if (!session.reader->Next(event))
        Stop(session, "invalid_recording");
      else
        session.next = event;
      session.checkpoint_log.open(session.result.parent_path() / "checkpoint-state.csv");
      session.checkpoint_log << std::setprecision(9)
                             << "index,status,x,y,z,actor_mode,camera_yaw_rad\n";
      if (session.capture_markers) {
        session.marker_log.open(session.result.parent_path() / "replayed-markers.csv");
        session.marker_log << "index,recorded_tick,replayed_tick,last_frame\n";
      }
    } else {
      session.recording.open(session.file, std::ios::binary);
      session.marker_log.open(session.result.parent_path() / "markers.csv");
      session.marker_log << "index,elapsed_ms,guest_tick,frame\n";
      session.writer.emplace(session.recording);
      if (!session.recording || !session.marker_log)
        Stop(session, "record_write_failed");
      std::fprintf(stderr, "GRD recording active | F7 mark, F8 save and exit\n");
    }
    session.ready = true;
  }
  return std::jthread([&session](std::stop_token token) {
    bool previous_marker = false;
    auto next_status = session.start + 5s;
    while (!token.stop_requested()) {
      {
        std::lock_guard lock(session.mutex);
        if (Playback() && IronManReplayFatal())
          Stop(session, "renderer_fatal");
        const bool focused = Focused();
        const bool marker = focused && (GetAsyncKeyState(VK_F7) & 0x8000);
        const auto now = std::chrono::steady_clock::now();
        const auto ms = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                     now - session.start).count());
        if (!Playback() && ((marker && !previous_marker) || TakeSignal(session.mark))) {
          auto event = Mark(session.markers + 1, ms, Tick(), uint32_t(IronManReplayFrame()),
                            camera_probe::PlayerIdentityReady());
          if (Exchange(session, event)) {
            ++session.markers;
            if (event.data[2])
              if (const auto actor = ActorAtMarker(event)) {
                if (session.writer->Append(*actor)) {
                  Remember(session, *actor);
                  ++session.actor_checkpoints;
                } else {
                  Stop(session, "record_write_failed");
                }
              }
            session.marker_log << session.markers << ',' << ms << ',' << event.tick
                               << ',' << event.data[0] << '\n';
            if (!session.marker_log.flush() || !session.recording.flush())
              Stop(session, "record_write_failed");
            std::fprintf(stderr, "GRD marker %llu | %llu ms | frame %u\n",
                         static_cast<unsigned long long>(session.markers),
                         static_cast<unsigned long long>(ms), event.data[0]);
          }
        }
        previous_marker = marker;
        if ((focused && (GetAsyncKeyState(VK_F8) & 0x8000)) ||
            (!Playback() && TakeSignal(session.finish)))
          Stop(session, Playback() ? "cancelled" : "recorded");
        if (!Playback() && !session.reason && now >= next_status) {
          next_status = now + 5s;
          if (!session.recording.flush())
            Stop(session, "record_write_failed");
          std::fprintf(stderr, "GRD recording | %llu s | %u events | %llu markers\n",
                       static_cast<unsigned long long>(ms / 1000), session.writer->Count(),
                       static_cast<unsigned long long>(session.markers));
        }
        std::error_code error;
        const bool cancelled = !session.cancel.empty() && std::filesystem::exists(session.cancel, error);
        switch (CheckStop(cancelled, false, IronManReplayFrame(), session.stop_frame,
                          Tick(), session.stop_tick, session.condition == "renderer-reject",
                          IronManReplayRejects() != session.reject_start)) {
          case StopReason::Cancelled: Stop(session, "cancelled"); break;
          case StopReason::Checkpoint: Stop(session, "checkpoint"); break;
          case StopReason::RendererReject: Stop(session, "renderer_reject"); break;
          default: break;
        }
        if (session.reason)
          break;
      }
      std::this_thread::sleep_for(20ms);
    }
    // Give an active renderer one bounded opportunity to present the evidence.
    if (!token.stop_requested()) {
      for (int i = 0; i < 10 && !token.stop_requested(); ++i)
        std::this_thread::sleep_for(20ms);
      if (!token.stop_requested())
        rex::app::RequestShutdown(0);
    }
  });
}

void Finish() {
  if (!Active())
    return;
  auto& session = State();
  std::lock_guard lock(session.mutex);
  session.ready = false;
  if (!session.reason)
    session.reason = Playback() ? "ended_before_recording" : "recorded";
  if (!Playback()) {
    if (!session.writer->Finish())
      session.reason = "record_write_failed";
  }
  std::ofstream result(session.result);
  result << "{\"schema\":1,\"reason\":\"" << session.reason
         << "\",\"events\":" << (Playback() ? session.reader->Count() : session.writer->Count())
         << ",\"cursor\":" << session.cursor << ",\"markers\":" << session.markers
         << ",\"actor_checkpoints\":" << session.actor_checkpoints
         << ",\"readiness_only_markers\":" << session.markers - session.actor_checkpoints
         << ",\"frame\":" << IronManReplayFrame()
         << ",\"tick\":" << Tick()
         << ",\"renderer_rejects\":" << IronManReplayRejects()
         << ",\"repeated_stick_reads\":" << session.repeated_stick_reads
         << ",\"skipped_duplicate_stick_reads\":" << session.skipped_duplicate_stick_reads
         << ",\"observed_kind\":" << uint32_t(session.observed.kind)
         << ",\"observed_channel\":" << session.observed.channel
         << ",\"observed_tick\":" << session.observed.tick;
  if (session.next) {
    const auto& next = *session.next;
    result << ",\"next_kind\":" << uint32_t(next.kind)
           << ",\"next_channel\":" << next.channel << ",\"next_tick\":" << next.tick;
    if (next.kind == Kind::Marker)
      result << ",\"expected_player_ready\":" << bool(next.data[2])
             << ",\"observed_player_ready\":" << session.observed_player_ready;
  }
  result << ",\"recent\":[";
  const size_t end = Playback() ? session.cursor : session.writer->Count();
  size_t i = end - session.recent.size();
  for (const auto& e : session.recent) {
    if (i != end - session.recent.size()) result << ',';
    result << "{\"i\":" << i << ",\"kind\":" << uint32_t(e.kind)
           << ",\"tick\":" << e.tick << ",\"channel\":" << e.channel << '}';
    ++i;
  }
  result << "]}\n";
}

void Timeout() {
  if (Active()) {
    auto& session = State();
    std::lock_guard lock(session.mutex);
    Stop(session, "timeout");
  }
}

uint32_t Poll(uint32_t user, uint32_t result, rex::xam::X_INPUT_STATE* state) {
  auto& session = State();
  std::lock_guard lock(session.mutex);
  Event event{0, Kind::Poll, user | (state ? 0x100u : 0u)};
  event.data[0] = result;
  if (!result && state)
    std::memcpy(event.data.data() + 1, state, sizeof(*state));
  if (!Exchange(session, event)) {
    if (!Playback())
      return result;
    if (state && (user == 0 || user == 255)) {
      *state = {};
      return 0;
    }
    return 1167;
  }
  if (Playback()) {
    if (!event.data[0] && state)
      std::memcpy(state, event.data.data() + 1, sizeof(*state));
    return event.data[0];
  }
  return result;
}

rex::PointerDelta Motion(rex::hid::IInputSystem* input, uint32_t site) {
  if (CurrentMode() == Mode::Off) {
    const auto motion = input->TakeMotion();
    return menu_owns_pointer.load(std::memory_order_relaxed) ? rex::PointerDelta{} : motion;
  }
  if (CurrentMode() == Mode::Guest)
    return {};
  auto& session = State();
  std::lock_guard lock(session.mutex);
  const auto motion = Playback() ? rex::PointerDelta{} : input->TakeMotion();
  Event event{0, Kind::Motion, site, {std::bit_cast<uint32_t>(motion.dx),
                                    std::bit_cast<uint32_t>(motion.dy)}};
  if (!Exchange(session, event))
    return motion;
  return {std::bit_cast<float>(event.data[0]), std::bit_cast<float>(event.data[1])};
}

rex::hid::RightStickSnapshot Stick(rex::hid::IInputSystem* input) {
  if (CurrentMode() == Mode::Off)
    return input->GetRightStickSnapshot(0);
  if (CurrentMode() == Mode::Guest)
    return {};
  auto& session = State();
  std::lock_guard lock(session.mutex);
  auto stick = Playback() ? rex::hid::RightStickSnapshot{} : input->GetRightStickSnapshot(0);
  const uint64_t now = rex::Clock::QueryHostUptimeMillis();
  const uint32_t age = stick.timestamp && now >= stick.timestamp
                           ? uint32_t(std::min<uint64_t>(now - stick.timestamp, UINT32_MAX))
                           : UINT32_MAX;
  Event event{0, Kind::Stick, 0, {stick.sequence, age,
              unsigned(stick.valid) | (unsigned(stick.available) << 1),
              uint16_t(stick.thumb_rx), uint16_t(stick.thumb_ry)}};
  if (!Exchange(session, event) || !Playback())
    return stick;
  return {event.data[0], now > event.data[1] ? now - event.data[1] : 0,
          bool(event.data[2] & 1), bool(event.data[2] & 2),
          std::bit_cast<int16_t>(uint16_t(event.data[3])),
          std::bit_cast<int16_t>(uint16_t(event.data[4]))};
}
}  // namespace ironman::replay
