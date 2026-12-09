// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once
// Observes existing execution. No input injection, simulation edits, or debug
// layer.
class ManualTelemetry {
  using Time = std::chrono::steady_clock;
  std::atomic<bool> active{false};
  bool enabled = false, started = false, complete = false;
  bool keys[4]{};
  Time::time_point start;
  std::filesystem::path output;
  ironman_trace::Stream frames, calls, events, status;
  std::mutex mutex;
  std::atomic<uint64_t> entity_ns{0}, broadphase_ns{0};
  std::atomic<uint64_t> gpu_sequence{0}, gpu_ns{0}, gpu_source{0};
  uint64_t frame_count = 0;
  double Seconds() const {
    return std::chrono::duration<double>(Time::now() - start).count();
  }
  void Status(const char *state) {
    status << "{\"state\":\"" << state << "\",\"duration_seconds\":30,"
           << "\"frames\":" << frame_count
           << ",\"scripted_input\":false,\"debug_layer\":false,"
              "\"enemy_ai_routine\":\"unidentified; entity timings are "
              "inclusive\","
              "\"barrel_callback\":\"unidentified; events are manual "
              "annotations\"}\n";
    status.flush();
  }

public:
  void Open(const std::filesystem::path &folder) {
    char value[8]{};
    GetEnvironmentVariableA("IRONMAN_MANUAL_TELEMETRY", value, sizeof(value));
    enabled = value[0] == '1';
    if (!enabled)
      return;
    output = folder;
    frames.open(output / "manual-frames.csv");
    calls.open(output / "manual-guest-calls.csv");
    events.open(output / "manual-events.csv");
    status.open(output / "manual-status.jsonl");
    frames
        << "seconds,frame,interval_ms,entity_update_inclusive_ms,broadphase_ms,"
           "enemy_ai_ms,gpu_ms,gpu_source_frame\n";
    calls << "seconds,site,target,object,depth,inclusive_ms\n";
    events << "seconds,event,source,pc,requested_ms,safe_ms\n";
    Status("armed");
    std::fprintf(stderr, "MANUAL_TELEMETRY armed: press F6 in gameplay for 30 "
                         "seconds; F7=AI anomaly, F8=unprovoked barrel "
                         "explosion, F9=shot/hit barrel explosion.\n");
  }
  bool Active() const { return active.load(std::memory_order_relaxed); }
  void GpuSample(double ms, uint64_t frame) {
    if (!Active())
      return;
    gpu_sequence.fetch_add(1, std::memory_order_acq_rel);
    gpu_ns.store(uint64_t(std::max(0.0, ms) * 1e6), std::memory_order_relaxed);
    gpu_source.store(frame, std::memory_order_relaxed);
    gpu_sequence.fetch_add(1, std::memory_order_release);
  }
  void Call(uint32_t site, uint32_t target, uint32_t object, uint32_t depth,
            double ms) {
    if (!Active())
      return;
    if (target == 0x82219058)
      entity_ns.fetch_add(uint64_t(ms * 1e6), std::memory_order_relaxed);
    if (target == 0x82597878)
      broadphase_ns.fetch_add(uint64_t(ms * 1e6), std::memory_order_relaxed);
    // Keep only calls relevant to a hitch, without a per-call allocation.
    if (ms < 0.25)
      return;
    std::lock_guard lock(mutex);
    if (!Active())
      return;
    calls << Seconds() << ',' << std::hex << site << ',' << target << ','
          << object << std::dec << ',' << depth << ',' << ms << '\n';
  }
  void PhysicsGuard(uint32_t pc, float requested, float safe) {
    if (!Active() || (std::isfinite(requested) && requested == safe))
      return;
    std::lock_guard lock(mutex);
    if (Active())
      events << Seconds() << ",physics_step_clamped,automatic," << std::hex
             << pc << std::dec << ',' << requested * 1000 << ',' << safe * 1000
             << '\n';
  }
  void Poll(uint64_t frame, double interval) {
    if (!enabled || complete)
      return;
    DWORD foreground_pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground_pid);
    const bool foreground = foreground_pid == GetCurrentProcessId();
    bool pressed[4]{};
    for (unsigned i = 0; i < 4; ++i) {
      const bool down = foreground && (GetAsyncKeyState(VK_F6 + i) & 0x8000);
      pressed[i] = down && !keys[i];
      keys[i] = down;
    }
    if (!started && pressed[0]) {
      start = Time::now();
      started = true;
      entity_ns.store(0);
      broadphase_ns.store(0);
      active.store(true, std::memory_order_release);
      Status("recording");
      std::fprintf(stderr, "MANUAL_TELEMETRY recording 30 seconds; real "
                           "controls remain active.\n");
      return;
    }
    if (!Active())
      return;
    if (Seconds() >= 30) {
      Close("complete");
      return;
    }
    uint64_t before = 0, after = 1, gpu_frame = 0, gpu_value = 0;
    do {
      before = gpu_sequence.load(std::memory_order_acquire);
      if (before & 1)
        continue;
      gpu_value = gpu_ns.load(std::memory_order_relaxed);
      gpu_frame = gpu_source.load(std::memory_order_relaxed);
      after = gpu_sequence.load(std::memory_order_acquire);
    } while (before != after || (before & 1));
    frames << Seconds() << ',' << frame << ',' << interval << ','
           << entity_ns.exchange(0) * 1e-6 << ','
           << broadphase_ns.exchange(0) * 1e-6 << ",," << gpu_value * 1e-6
           << ',' << gpu_frame << '\n';
    ++frame_count;
    if (pressed[1] || pressed[2] || pressed[3]) {
      std::lock_guard lock(mutex);
      for (unsigned i = 1; i < 4; ++i)
        if (pressed[i])
          events << Seconds() << ','
                 << (i == 1   ? "ai_anomaly"
                     : i == 2 ? "barrel_unprovoked"
                              : "barrel_shot_or_hit")
                 << ",manual_annotation,,,\n";
    }
    if (frame_count % 60 == 0) {
      frames.flush();
      std::lock_guard lock(mutex);
      calls.flush();
      events.flush();
    }
  }
  void Close(const char *reason = "interrupted") {
    if (!enabled || complete)
      return;
    active.store(false, std::memory_order_release);
    std::lock_guard lock(mutex);
    frames.close();
    calls.close();
    events.close();
    complete = true;
    Status(reason);
    status.close();
    std::fprintf(stderr,
                 "MANUAL_TELEMETRY %s: %llu frames; game remains open.\n",
                 reason, static_cast<unsigned long long>(frame_count));
  }
};
inline ManualTelemetry manual_telemetry;
