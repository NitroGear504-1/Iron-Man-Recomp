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
// Player video options that apply while the game runs.
struct IronManVideoOptions {
  bool vsync = false, keep_aspect = true;
  uint32_t anisotropy = 1;
  float brightness = 1;
  // 0 is off, 1 FXAA, 2 SMAA, 3 TAA and 4 FSR 3, which makes a scene large that was `upscaling`
  // times less wide and high. MSAA is `samples`: 1, 2, 4 or 8.
  uint32_t smoothing = 0, samples = 1;
  float upscaling = 1;
  // With FSR 3, `upscaling` changes by itself for so many frames per second, see auto_scale.h.
  // 0 is off.
  float upscaling_rate = 0;
  // How much the scene is sharpened, see kSharpenPS. 0 is off.
  float sharpening = 0;
  // Ray-traced ambient occlusion, and shadows of the sun, see ray_tracing.h.
  bool rays = false, ray_shadows = false;
  // The shadows that are part of the light of a level too.
  bool ray_level_shadows = false;
  // Reflections on suits.
  bool ray_reflections = false;
  // The light that surfaces give to each other.
  bool ray_light = false;
  // How many rays all of these have for each pixel, from 0 to 3.
  uint32_t ray_quality = 1;
  // All but the light straight from the sun comes from paths of rays, see path_tracing.h.
  bool paths = false;
  // Repulsors, eyes and other things that glow light up what is around them, see lamps.h.
  bool lamps = false;
  // A picture for HDR, where that is on in Windows, see hdr.h. In nits: white in the scene, the
  // brightest of it, where 0 is what the display can do, and white in the HUD and the menus.
  bool hdr = false;
  float hdr_paper = 200, hdr_peak = 0, hdr_hud = 200;
  float hdr_shadows = 0.5f;  // How bright dark parts are, from 0 to 1.
};
struct IronManHdrStatus {
  bool possible = false, on = false;  // What the display can do, and whether it is on in Windows.
  float most = 0;                     // The brightest it gets, in nits, or 0.
};
struct IronManDisplayMode {
  uint32_t width, height;
};
struct IronManVideoStatus {
  uint32_t render_width = 0, render_height = 0, output_width = 0,
           output_height = 0;
  uint32_t scene_width = 0, scene_height = 0;  // Before upscaling.
};
// One frame of the in-game menus. Pointers are only read during the call.
struct IronManOverlayVertex {
  float x, y, u, v;
  uint32_t color;
};
struct IronManOverlayDraw {
  uint32_t index_count, first_index;
  int32_t base_vertex;
  uint64_t texture;
  float clip[4];
};
struct IronManOverlayTexture {
  uint64_t id;
  uint32_t width, height;
  const uint8_t *rgba;
};
struct IronManOverlayFrame {
  const IronManOverlayVertex *vertices;
  const uint16_t *indices;
  const IronManOverlayDraw *draws;
  const IronManOverlayTexture *created;
  const uint64_t *destroyed;
  uint32_t vertex_count, index_count, draw_count, created_count,
      destroyed_count;
  float width, height;
};
// A pipeline that can be made before the title draws with it, see PrepareShaders.
struct IronManPipeline {
  uint64_t name = 0, vs_key = 0, ps_key = 0;
  uint32_t geometry = 0;
  alignas(8) uint8_t setup[704]{};  // For the renderer.
};
// How a draw is set up, see LibraryState.
struct IronManPipelineState {
  uint32_t blend = 0, mask = 15;
  bool cull_back = false, counter_clockwise = false, depth_test = false, depth_write = false,
       depth_target = false, not_twice = false;
};
extern "C" {
// Those that the title drew with in an earlier run and that have to be made again. Returns how
// many there are. After IronManInitialize, as all of these.
IRONMAN_BACKEND_API uint32_t IronManMissingPipelines(IronManPipeline *pipelines, uint32_t capacity);
// Fills in the rest from the keys. False if it is there already.
IRONMAN_BACKEND_API bool IronManPlanPipeline(IronManPipeline *pipeline,
                                             const IronManPipelineState *state);
// Makes and stores one. From any thread.
IRONMAN_BACKEND_API bool IronManMakePipeline(const IronManPipeline *pipeline, const uint8_t *vertex,
                                             size_t vertex_size, const uint8_t *pixel,
                                             size_t pixel_size);
// Returns once all of them are on disk.
IRONMAN_BACKEND_API void IronManPipelinesMade();
// Whether the shaders of the title were all made already with `key`, which names its files.
IRONMAN_BACKEND_API bool IronManPrepared(uint64_t key);
IRONMAN_BACKEND_API void IronManSetPrepared(uint64_t key);
// Shows how many of them are made, and keeps the window of the game alive. Nothing with 0 of 0.
IRONMAN_BACKEND_API void IronManShowProgress(uint32_t done, uint32_t total);
// Keeps the microcode of a shader for the next time, and reads it. Returns its size.
IRONMAN_BACKEND_API void IronManKeepShader(uint64_t key, const uint8_t *data, size_t size);
IRONMAN_BACKEND_API size_t IronManKeptShader(uint64_t key, uint8_t *data, size_t capacity);
// Chooses the size to render with and the shape of the picture, as width over height. The
// picture is as large as fits in that size. 0 takes those of the display that the window is
// on. Call before IronManInitialize.
IRONMAN_BACKEND_API void IronManSelectRenderSize(void *hwnd, uint32_t width, uint32_t height,
                                                 double aspect);
// Another size or shape from the next frame on. From any thread. IronManPictureAspect() has
// the new shape at once.
IRONMAN_BACKEND_API void IronManChangeShape(double aspect);
IRONMAN_BACKEND_API void IronManChangeRenderSize(uint32_t width, uint32_t height);
IRONMAN_BACKEND_API void IronManRenderSize(uint32_t *width, uint32_t *height);
IRONMAN_BACKEND_API double IronManPictureAspect();
// Whether the graphics card and this build have FSR 3. After IronManInitialize.
IRONMAN_BACKEND_API bool IronManCanUpscale();
// Whether the graphics card and this build can trace rays. After IronManInitialize.
IRONMAN_BACKEND_API bool IronManCanTraceRays();
IRONMAN_BACKEND_API void IronManGetHdrStatus(IronManHdrStatus *status);
// Where the sun is, if its shadows are made with rays. From any thread.
IRONMAN_BACKEND_API bool IronManRaySun(float *direction);
// For how many frames in a row rays made the shadows of the sun, and nothing was left of those
// from the title's shadow maps. Frames without such shadows do not count. From any thread.
IRONMAN_BACKEND_API uint32_t IronManSunTraced();
// Where the camera is, if rays look for what suits reflect, or for light. From any thread.
IRONMAN_BACKEND_API bool IronManRayEye(float *place);
// How high the water in view is, if there is any and rays look for what it reflects.
IRONMAN_BACKEND_API bool IronManRayWater(float *height);
// The sizes that the display can show, from small to large. Returns how many there are.
IRONMAN_BACKEND_API uint32_t IronManDisplayRate();  // How often it shows a picture in a second, or 0.
IRONMAN_BACKEND_API uint32_t IronManDisplayModes(IronManDisplayMode *modes, uint32_t capacity);
// The mean color, 0 to 1, of the image the title measures its exposure from.
// False until a frame has one.
IRONMAN_BACKEND_API bool IronManSceneMeter(float mean[4]);
IRONMAN_BACKEND_API void IronManSetVideoOptions(const IronManVideoOptions *options);
IRONMAN_BACKEND_API void IronManGetVideoStatus(IronManVideoStatus *status);
// A null frame hides the menus.
IRONMAN_BACKEND_API void IronManSubmitOverlay(const IronManOverlayFrame *frame);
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
// Frames the title has finished since the start.
IRONMAN_BACKEND_API uint64_t IronManFramesEnded();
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
  // Reading the clock for each part of thousands of draws takes longer than
  // some of the parts. Sampled measures one draw of 16 and counts it 16 times.
  struct Sampled {};
  uint32_t weight = 1;
  explicit IronManCpuScope(uint32_t value) : stage(value) {}
  IronManCpuScope(uint32_t value, Sampled) : stage(value), start{} {
    static thread_local uint32_t draw = 0;
    weight = draw++ % 16 ? 0 : 16;
    if (weight) start = std::chrono::steady_clock::now();
  }
  // From here on the time is measured whether this draw is sampled or not.
  void Exact(uint32_t value) {
    Next(value);
    weight = 1;
    start = std::chrono::steady_clock::now();
  }
  void Next(uint32_t value) {
    if (!weight) {
      stage = value;
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    IronManCpuMetric(
        stage, weight * std::chrono::duration<double, std::milli>(now - start).count());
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
