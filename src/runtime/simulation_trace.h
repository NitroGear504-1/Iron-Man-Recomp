#pragma once
#include "bridge.h"
#include "tick_clock.h"
#include <chrono>
#include <iomanip>

namespace ironman_sim {
inline bool TraceEnabled() {
  static const bool value =
      rex::platform::GetEnvironmentValue("IRONMAN_SIM_TRACE").value_or("0") ==
      "1";
  return value;
}
inline double Seconds() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();
}
inline uint32_t U32(const uint8_t *base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return std::byteswap(value);
}
inline float F32(const uint8_t *base, uint32_t address) {
  return std::bit_cast<float>(U32(base, address));
}
inline std::ofstream Open(const char *name) {
  return std::ofstream(std::filesystem::path(rex::platform::GetEnvironmentValue(
                                                 "IRONMAN_NATIVE_OUTPUT")
                                                 .value_or(".")) /
                       name);
}
struct WorldTrace {
  const uint8_t *base;
  uint32_t world = 0, simulation = 0;
  float requested = 0, before = 0;
  WorldTrace(const uint8_t *memory, uint32_t object, float delta)
      : base(memory) {
    if (!TraceEnabled())
      return;
    world = object;
    simulation = U32(base, world + 8);
    requested = delta;
    before = simulation ? F32(base, simulation + 20) : 0;
    static bool methods_dumped = false;
    if (simulation && !methods_dumped) {
      methods_dumped = true;
      auto methods = Open("simulation-vtable.csv");
      methods << "simulation,vtable,offset,function,host_base\n";
      const auto vtable = U32(base, simulation);
      for (uint32_t offset = 0; offset < 64; offset += 4)
        methods << simulation << ',' << vtable << ',' << offset << ','
                << U32(base, vtable + offset) << ',' << uintptr_t(base) << '\n';
    }
  }
  ~WorldTrace() {
    if (!world)
      return;
    static thread_local auto out = Open("world-step.csv");
    static thread_local bool header = false;
    if (!header) {
      out << "seconds,tick,world,requested_ms,global_ms,stored_ms,integrated_"
             "ms,phase\n";
      header = true;
    }
    out << std::setprecision(9) << Seconds() << ','
        << ironman_tick::sequence.load(std::memory_order_relaxed) / 2 << ','
        << world << ',' << requested * 1000 << ','
        << F32(base, 0x8282BBF8) * 1000 << ','
        << (simulation ? F32(base, simulation + 24) * 1000 : 0) << ','
        << (simulation ? (F32(base, simulation + 20) - before) * 1000 : 0)
        << ',' << (simulation ? unsigned(base[simulation + 36]) : 0) << '\n';
  }
};
inline void Entity(const uint8_t *base, uint32_t object,
                   uint32_t function = 0x82219058) {
  if (!TraceEnabled())
    return;
  const uint64_t tick =
      ironman_tick::sequence.load(std::memory_order_relaxed) / 2;
  if (tick % 15)
    return;
  static thread_local auto out = Open("entities.csv");
  static thread_local bool header = false;
  if (!header) {
    out << "seconds,tick,object,vtable,x,y,z,inactive,skip,component,function,"
           "aux272,aux276,aux280\n";
    header = true;
  }
  out << std::setprecision(9) << Seconds() << ',' << tick << ',' << object
      << ',' << U32(base, object) << ',' << F32(base, object + 256) << ','
      << F32(base, object + 260) << ',' << F32(base, object + 264) << ','
      << unsigned(base[object + 20]) << ',' << U32(base, object + 56) << ','
      << U32(base, object + 544) << ',' << function << ','
      << F32(base, object + 272) << ',' << F32(base, object + 276) << ','
      << F32(base, object + 280) << '\n';
}
// One step of the physics is never longer than a frame of the console, since fast
// bodies can go through walls otherwise. A longer frame gets several steps.
inline constexpr float kPhysicsStep = 1.0f / 60.0f;
inline int PhysicsSteps(float delta) {
  if (!ironman_tick::SafeSimulation() || !std::isfinite(delta))
    return 1;
  // A frame at 59 FPS does not need two.
  return std::clamp(int(std::ceil(delta / kPhysicsStep - 0.1f)), 1, 8);
}
inline float PhysicsDelta(float requested, uint32_t pc) {
  const float safe =
      ironman_tick::SafeSimulation()
          ? std::clamp(std::isfinite(requested) ? requested : 0.0f, 0.0f,
                       kPhysicsStep * 1.1f)
          : requested;
  IronManManualPhysicsGuard(pc, requested, safe);
  if (TraceEnabled()) {
    static thread_local auto out = Open("physics-prepare.csv");
    out << std::setprecision(9) << Seconds() << ',' << pc << ','
        << requested * 1000 << ',' << safe * 1000 << '\n';
  }
  return safe;
}
} // namespace ironman_sim
