#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#if defined(STAGE8_BUILD)
#define S6_API __declspec(dllexport)
#else
#define S6_API __declspec(dllimport)
#endif
struct Stage8DrawInfo {
  uint32_t primitive, indices, vertex_bindings, textures;
  uint64_t vs_hash, ps_hash;
  uint32_t indexed, vertex_format_mask, memexport;
};
extern "C" {
S6_API bool Stage8Initialize(void *hwnd);
S6_API void Stage8Shutdown();
S6_API void Stage8Hook(uint32_t address, const uint32_t *args, uint32_t lr,
                       const uint8_t *payload, uint32_t payload_bytes);
S6_API void Stage8ObserveDraw(const Stage8DrawInfo *info,
                              const uint32_t *registers,
                              const uint8_t *index_data, uint32_t index_bytes);
S6_API void Stage8Resource(uint32_t kind, uint32_t slot, uint32_t address,
                           const uint32_t *descriptor, uint32_t words,
                           const uint8_t *bytes, uint32_t byte_count);
S6_API void Stage8Skip(uint32_t reason);
S6_API void Stage8Present(uint32_t address, uint32_t width, uint32_t height,
                          const uint32_t *gamma);
S6_API void Stage8CpuWait(bool entering);
S6_API void Stage8GuestTiming(uint32_t address, double milliseconds);
S6_API void Stage8CpuMetric(uint32_t stage, double milliseconds);
S6_API bool Stage8MetadataEnabled();
S6_API void Stage8TestInput(double seconds, uint32_t phase, uint64_t tick);
S6_API bool Stage8ManualTelemetryActive();
S6_API void Stage8ManualCall(uint32_t site, uint32_t target, uint32_t object,
                             uint32_t depth, double milliseconds);
S6_API void Stage8ManualPhysicsGuard(uint32_t pc, float requested, float safe);
}
struct Stage8CpuScope {
  uint32_t stage;
  std::chrono::steady_clock::time_point start =
      std::chrono::steady_clock::now();
  explicit Stage8CpuScope(uint32_t value) : stage(value) {}
  void Next(uint32_t value) {
    const auto now = std::chrono::steady_clock::now();
    Stage8CpuMetric(
        stage, std::chrono::duration<double, std::milli>(now - start).count());
    start = now;
    stage = value;
  }
  ~Stage8CpuScope() { Next(stage); }
};
struct S6_API Stage8GuestScope {
  uint32_t address;
  uint64_t start;
  double cpu_start;
  explicit Stage8GuestScope(uint32_t address);
  ~Stage8GuestScope();
};
