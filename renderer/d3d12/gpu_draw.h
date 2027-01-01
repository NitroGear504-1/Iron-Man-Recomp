#pragma once
#include <rex/guest.h>
#include <rex/xenos/register.h>
#include <rex/xenos/texture.h>

#include <array>
#include <span>
#include <vector>

#include "bridge.h"
#include "gpu/xenos/draw_state.h"
#include "gpu/xenos/pipeline/shader/dxbc.h"

enum class NativeAliasClearKind : uint8_t {
  kNone,
  kBase720,
  kHud1440,
  kHud1440Pitch200,
  kUniformDepth,
  kUi1440,
  kUi1440Strip
};
enum class NativeAliasClearReject : uint8_t {
  kNone,
  kStateMismatch,
  kGeometry,
  kSampleCoverage,
  kPartialTile,
  kNoCoverage,
  kDepthClip,
  kOutsideDestination
};

// Synchronous hand-off from the PM4 thread. All guest spans are consumed/copied
// before this call returns; no asynchronous work retains guest pointers.
struct NativeStream {
  uint32_t fetch, address, size;
  const uint8_t *data;
  // Leading bytes this draw reads; dynamic buffers are bound much longer.
  uint32_t used = 0;
};
enum class ShineKind : uint8_t { kNone, kSuit, kMetal, kWater };
// The registers of what reflections need, or none. For all: objectSpaceEyePos,
// exposureAndWhiteBalance, groundEmission and skyEmission. For suits then StealthFactor. For
// metal SpecularSharpness, FresnelReflectanceParams, ColoredSpecularAmount and
// SpecularMultiplierValue. For water ReflectanceCurveMinMaxSpecularSharpness,
// WaveScaleSpeedSteepnessTiling, the four DirectionXYSteepnessTiling and frameTime.
inline constexpr uint32_t kNoRegister = 256;
inline constexpr uint32_t kShineConstants[4][11] = {
    {256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256},
    {18, 25, 40, 41, 72, 256, 256, 256, 256, 256, 256},
    {18, 25, 40, 41, 72, 79, 75, 84, 256, 256, 256},
    {18, 25, 40, 41, 72, 70, 73, 74, 75, 76, 32}};
struct NativeTexture {
  uint64_t fetch_key = 0;
  uint8_t swizzled_signs = 0;
  rex::gpu::DXBCShader::TextureBinding binding;
  rex::xenos::TextureFetch fetch;
  rex::xenos::TextureInfo info;
  const uint8_t *data = nullptr;
  uint32_t size = 0;
};
// Something that gives off light, see glow.h: a point, or a line as a beam is, before the
// matrices of the draw. `power` is its size times how bright it is. Eyes and a chest look to `to`.
// What could be a missile has only its two ends here and the name of its mesh, see missiles.h.
enum class GlowKind : uint8_t { kPiece, kEyes, kChest, kMissile };
struct NativeGlow {
  std::array<float, 3> from{}, to{}, color{};
  float power = 0;
  GlowKind kind = GlowKind::kPiece;
  uint64_t name = 0;
};
// What a pair of shaders has to be given for the color of a surface without any light, see
// unlit.h: other values for some places in vs_constants and ps_constants, and textures by their
// fetch constant that are all white then.
struct UnlitShader {
  struct Value {
    uint32_t place;  // Of four floats.
    std::array<float, 4> value;
  };
  std::vector<Value> vertex, pixel;
  uint32_t white = 0;
  uint32_t lit_by = 0;  // Textures that only have light, also by their fetch constant.
  // Takes the fog away, or leaves it and makes it black.
  std::vector<Value> no_fog, black_fog;
  // For path tracing, see path_tracing.h: what takes the light of the sky and of the level away
  // but leaves that of the sun, and what leaves only that which glows, if anything does. The
  // textures in `white` are black for that.
  std::vector<Value> dark_vertex, dark_pixel, glow_pixel;
  bool glows = false;
  // Grass draws one small mesh many times, and this place in vs_constants has how many vertices
  // that has: instanceParams.
  uint32_t repeats_at = UINT32_MAX;
};
struct NativeIronManDraw {
  uint64_t vs_key = 0, ps_key = 0, vs_hash = 0;
  const std::vector<uint8_t> *vs = nullptr;
  const std::vector<uint8_t> *ps = nullptr;
  const rex::xenos::RegisterFile *registers = nullptr;
  rex::gpu::DXBCShaderTranslator::SystemConstants system{};
  rex::gpu::draw_state::HostViewport viewport{};
  rex::gpu::draw_state::Scissor scissor{};
  std::vector<float> vs_constants, ps_constants;
  std::vector<NativeStream> streams;
  std::span<const uint32_t> indices;
  uint64_t index_key = 0;
  std::vector<NativeTexture> textures;
  std::vector<rex::gpu::DXBCShader::SamplerBinding> samplers;
  bool rectangle = false;
  bool point = false, point_size = false;
  bool direct_particle = false;
  bool hud_alpha = false;
  // The vertex shader has the matrices of an object in the world, see scene_motion.h.
  bool world = false;
  // It has at least the matrix that puts an object on the screen, in c0 to c3.
  bool placed = false;
  // Names what bends the object: its bones, or how far the ground is between two forms.
  uint64_t shape_key = 0;
  // One of its textures has the light of the sun that is part of the level, and it reads the
  // shadow mask too: which one, and which of the components.
  uint32_t sun_slot = UINT32_MAX, sun_component = 0;
  // Its shader leaves pixels out, where the texture of a fence or a plant has holes.
  bool holes = false;
  // A flat picture of something far away, that turns to the camera. Its shader puts what is
  // not a part of the picture behind everything else.
  bool impostor = false;
  // A patch of the ground: terrainMorph and terrainScale, see ShapeKey.
  bool ground = false;
  // Its light comes from around it and not from the level, as that of all that moves.
  bool moves = false;
  // Something shiny, which textures it takes that from, and where in ps_constants what it needs
  // is. See kShineConstants.
  ShineKind shine = ShineKind::kNone;
  std::array<uint32_t, 3> shine_slots{};
  std::array<uint32_t, 11> shine_constants{};
  // Where in ps_constants exposureAndWhiteBalance, groundEmission, skyEmission, worldSunHueSat
  // and localSunIntensity are, for a shader that has all of these.
  bool lit = false;
  std::array<uint32_t, 5> light_constants{};
  std::vector<NativeGlow> glows;
  // Of a material that has light, or null. It stays where it is.
  const UnlitShader *unlit = nullptr;
  // Makes the shadows of what moves, for all materials.
  bool shadow_mask = false;
  // Puts the finished scene on the screen. Only the HUD comes after it.
  bool composite = false;
  // A picture of a film, which covers all that is below it.
  bool film = false;
  uint32_t color_targets_written = 1;
  bool alias_clear = false;
  NativeAliasClearKind alias_clear_kind = NativeAliasClearKind::kNone;
  NativeAliasClearReject alias_clear_reject = NativeAliasClearReject::kNone;
  uint32_t alias_clear_rect[4]{};
  std::array<int32_t, 4> alias_clear_guest_rect{};
  std::vector<std::array<uint32_t, 4>> alias_clear_mapped_rects;
  float alias_clear_depth = 0;
  uint32_t alias_clear_stencil = 0;
};
struct NativeHudAliasProbe {
  uint64_t raw_vs_hash = 0, translated_vs_key = 0;
  uint32_t stream_count = 0, index_count = 0, guest_pitch = 0, msaa = 0,
           msaa_samples = 0, depth_format = 0;
  bool rectangle = false;
  bool cond_vs_hash = false, cond_no_ps = false, cond_stream_count = false,
       cond_pitch = false, cond_msaa = false, cond_depth_base = false,
       cond_depth_format = false, cond_shape = false, cond_state = false,
       strict_candidate = false;
};
enum class NativeHudAliasCoverageFail : uint8_t {
  kNone = 0,
  kGeometry = 1,
  kNoCoverage = 2,
  kSampleCoverage = 3,
  kPartialTile = 4,
  kDepthClip = 5,
};
struct NativeHudAliasCoverage {
  float geometry[4]{};
  float geometry_pixels[4]{};
  int32_t viewport[4]{};
  int32_t scissor[4]{};
  float covered[4]{};
  int32_t covered_rect[4]{};
  uint32_t mapped[4]{};
  bool accepted = false;
  uint32_t fail = uint32_t(NativeHudAliasCoverageFail::kNone);
};
struct NativeHud03ClearProbe {
  uint64_t raw_vs_hash = 0, translated_vs_key = 0;
  uint32_t stream_count = 0, index_count = 0, guest_pitch = 0, msaa = 0,
           msaa_samples = 0, depth_format = 0, depth_base = 0;
  uint32_t depth_control = 0, stencil_refmask = 0, depth_info = 0,
           surface_info = 0;
  float geometry[4]{};
  float geometry_pixels[4]{};
  int32_t viewport[4]{};
  int32_t scissor[4]{};
  float covered[4]{};
  int32_t covered_rect[4]{};
  uint32_t mapped_rect[4]{};
  float clear_depth = 0;
  float normalized_depth = 0;
  float depth_tolerance = 0;
  uint32_t stencil = 0, packed = 0;
  uint32_t depth_pitch_tiles = 0, depth_tile_rows = 0, depth_first_tile = 0,
           depth_last_tile = 0;
  uint32_t color_pitch_tiles = 0, color_tile_rows = 0, color_first_tile = 0,
           color_last_tile = 0;
  uint32_t depth_covered_tile_columns = 0, depth_covered_tile_rows = 0,
           depth_covered_first_tile = 0, depth_covered_last_tile = 0;
  uint32_t color_covered_tile_columns = 0, color_covered_tile_rows = 0,
           color_covered_first_tile = 0, color_covered_last_tile = 0;
  bool rectangle = false, clear_shape = false, clear_state = false;
  bool sample_coverage = false, tile_coverage = false, within_bounds = false;
  bool depth_valid = false, alias_candidate = false,
       correction_enabled = false, coverage_accepted = false;
  uint32_t reject_reason = 0;
  bool cond_vs_hash = false, cond_no_ps = false, cond_stream_count = false,
       cond_pitch = false, cond_msaa = false, cond_depth_base = false,
       cond_depth_format = false;
};
struct NativeIronManResolve {
  rex::gpu::draw_state::ResolveRequest request;
  uint32_t pitch = 0, source_x = 0, source_y = 0, dest_base = 0, dest_width = 0,
           dest_height = 0;
};
extern "C" IRONMAN_BACKEND_API void IronManDraw(const NativeIronManDraw *draw);
// Draws the last one again with other shader constants and, in the slots with a bit in
// textures, other textures, and gives 0. If that is not
// possible (1), something came between them (2) or the guest wrote near the vertices (3),
// the draw has to go to IronManDraw.
extern "C" IRONMAN_BACKEND_API uint32_t IronManRepeatDraw(const NativeIronManDraw *draw,
                                                          const IronManDrawInfo *info,
                                                          uint32_t textures);
extern "C" IRONMAN_BACKEND_API void IronManHudAliasProbeRecord(const NativeHudAliasProbe *probe);
extern "C" IRONMAN_BACKEND_API bool IronManHudAliasProbeEnabled();
extern "C" IRONMAN_BACKEND_API void
IronManHudAliasCoverageRecord(const NativeHudAliasCoverage *coverage);
extern "C" IRONMAN_BACKEND_API void IronManHud03ClearProbeRecord(
    const NativeHud03ClearProbe *probe);
extern "C" IRONMAN_BACKEND_API bool IronManHud03ProbeEnabled();
extern "C" IRONMAN_BACKEND_API bool IronManHud03AliasClearEnabled();
extern "C" IRONMAN_BACKEND_API bool IronManHud03RadarReadbackEnabled();
extern "C" IRONMAN_BACKEND_API void IronManPreparationTime(double ms, double translation_ms);
extern "C" IRONMAN_BACKEND_API void IronManAttachWriteWatch(rex::IPhysicalWriteWatch *watch);
extern "C" IRONMAN_BACKEND_API bool IronManResolve(const NativeIronManResolve *request);
