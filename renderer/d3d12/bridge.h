#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#if defined(IRONMAN_BACKEND_BUILD)
#define IRONMAN_BACKEND_API __declspec(dllexport)
#else
#define IRONMAN_BACKEND_API __declspec(dllimport)
#endif
struct IronManDrawInfo {
  uint32_t primitive, indices, vertex_bindings, textures;
  uint64_t vs_hash, ps_hash;
  uint32_t indexed, vertex_format_mask, memexport;
};
extern "C" {
IRONMAN_BACKEND_API bool IronManInitialize(void *hwnd);
IRONMAN_BACKEND_API void IronManShutdown();
IRONMAN_BACKEND_API void IronManHook(uint32_t address, const uint32_t *args, uint32_t lr,
                       const uint8_t *payload, uint32_t payload_bytes);
IRONMAN_BACKEND_API void IronManObserveDraw(const IronManDrawInfo *info,
                              const uint32_t *registers,
                              const uint8_t *index_data, uint32_t index_bytes);
IRONMAN_BACKEND_API void IronManResource(uint32_t kind, uint32_t slot, uint32_t address,
                           const uint32_t *descriptor, uint32_t words,
                           const uint8_t *bytes, uint32_t byte_count);
IRONMAN_BACKEND_API void IronManSkip(uint32_t reason);
IRONMAN_BACKEND_API void IronManPresent(uint32_t address, uint32_t width, uint32_t height,
                          const uint32_t *gamma);
IRONMAN_BACKEND_API void IronManCpuWait(bool entering);
IRONMAN_BACKEND_API void IronManGuestTiming(uint32_t address, double milliseconds);
IRONMAN_BACKEND_API void IronManCpuMetric(uint32_t stage, double milliseconds);
IRONMAN_BACKEND_API bool IronManMetadataEnabled();
IRONMAN_BACKEND_API void IronManTestInput(double seconds, uint32_t phase, uint64_t tick);
IRONMAN_BACKEND_API void IronManReplayArm();
IRONMAN_BACKEND_API uint64_t IronManReplayFrame();
IRONMAN_BACKEND_API uint64_t IronManReplayRejects();
IRONMAN_BACKEND_API bool IronManReplayFatal();
IRONMAN_BACKEND_API void IronManReplayCapture();
IRONMAN_BACKEND_API bool IronManManualTelemetryActive();
IRONMAN_BACKEND_API void IronManManualCall(uint32_t site, uint32_t target, uint32_t object,
                             uint32_t depth, double milliseconds);
IRONMAN_BACKEND_API void IronManManualPhysicsGuard(uint32_t pc, float requested, float safe);
}
struct IronManCpuScope {
  uint32_t stage;
  std::chrono::steady_clock::time_point start =
      std::chrono::steady_clock::now();
  explicit IronManCpuScope(uint32_t value) : stage(value) {}
  void Next(uint32_t value) {
    const auto now = std::chrono::steady_clock::now();
    IronManCpuMetric(
        stage, std::chrono::duration<double, std::milli>(now - start).count());
    start = now;
    stage = value;
  }
  ~IronManCpuScope() { Next(stage); }
};
struct IRONMAN_BACKEND_API IronManGuestScope {
  uint32_t address;
  uint64_t start;
  double cpu_start;
  explicit IronManGuestScope(uint32_t address);
  ~IronManGuestScope();
};
