#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <rex/hash.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "antialiasing_shaders.h"
#include "auto_scale.h"
#include "even_submit.h"
#include "ray_tracing_built.h"
#include "fsr3_built.h"
#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include "missiles.h"
#include "ray_tracing_shaders.h"
#include "async_trace.h"
#include "edram_layout.h"
#include "geometry_arena.h"
#include "mesh_check.h"
#include "gpu_draw.h"
#include "frame_store.h"
#include "gpu_texture_upload.h"
#include "guest_upload_format.h"
#include "hdr.h"
#include "helpers.h"
#include "manual_telemetry.h"
#include "overlay.h"
#include "pipeline_cache.h"
#include "progress_window.h"
#include "pso_workers.h"
#include "ranges.h"
#include "scene_motion.h"
#include "smaa/AreaTex.h"
#include "smaa/SearchTex.h"
#include "smaa/smaa_library.h"
#include "texture_content.h"
#include "texture_heaps.h"
#include "video_memory.h"
using Microsoft::WRL::ComPtr;
using namespace rex;
namespace {
namespace edram = ironman::edram;
using Clock = std::chrono::steady_clock;
std::atomic<bool> replay_armed{false}, replay_capture{false};
std::atomic<uint64_t> replay_frame{0}, replay_rejects{0};
std::atomic<uint64_t> frames_ended{0};
std::atomic<bool> renderer_failed{false};
// The size in host pixels that the title's picture of 1280x720 is rendered with. Guest
// coordinates, EDRAM layout and CachedResource/target sizes stay in guest pixels
// everywhere; only host resource sizes, copy boxes, clear rectangles and raster state are
// scaled, each axis by its own factor. Written before Init and in ChangeSize(), where
// nothing else is at work.
constexpr uint32_t Width = 1280, Height = 720;
uint32_t render_width = Width, render_height = Height;
// Width over height of the finished picture. The game shows more or less at the sides for
// it, see src/screen_shape.cpp.
std::atomic<double> picture_aspect{double(Width) / Height};
// The first host pixel whose center is not left of a guest coordinate. An area from a to b
// covers exactly the pixels from HostPixel(a) up to HostPixel(b), at any factor.
constexpr uint32_t HostPixel(uint32_t guest, uint32_t host_size, uint32_t guest_size) {
  return uint32_t((uint64_t(guest) * host_size * 2 + guest_size - 1) / (guest_size * 2));
}
static_assert(HostPixel(1280, 1366, 1280) == 1366 && HostPixel(90, 810, 720) == 101 &&
              HostPixel(90, 900, 720) == 112 && HostPixel(7, 720, 720) == 7);
// With upscaling, the scene has a smaller size of its own: the targets with the width of the
// screen, until the scene is finished. Everything else keeps the size above, as the shadow maps,
// the radar and the HUD. Written where that is.
// The thread that reads the draws and the one that records them can be at different frames, and
// so at different sizes.
thread_local uint32_t scene_width = Width, scene_height = Height;
// The size of its images. With Upscaling Quality > Auto the scene is only in the first
// scene_width and scene_height pixels of them, and that changes while the images stay. What
// samples them has to know, see SetParts. Changed only with nothing in flight.
uint32_t room_width = Width, room_height = Height;
// Whether this thread works on something of the scene's size at the moment.
thread_local bool scene_size = false;
struct SceneSize {
  explicit SceneSize(bool on) : before(std::exchange(scene_size, on)) {}
  ~SceneSize() { scene_size = before; }
  SceneSize(const SceneSize &) = delete;
  const bool before;
};
// The picture of a small scene. With HDR it goes on above white, see wide_scene.h. Changed only
// with nothing in flight.
DXGI_FORMAT scene_format = DXGI_FORMAT_R8G8B8A8_UNORM;
DXGI_FORMAT SceneFormat() { return scene_format; }
bool SceneIsWide() { return scene_format != DXGI_FORMAT_R8G8B8A8_UNORM; }
uint32_t RenderWidth() { return scene_size ? scene_width : render_width; }
uint32_t RenderHeight() { return scene_size ? scene_height : render_height; }
uint32_t RoomWidth() { return scene_size ? room_width : render_width; }
uint32_t RoomHeight() { return scene_size ? room_height : render_height; }
uint32_t HostX(uint32_t guest) { return HostPixel(guest, RenderWidth(), Width); }
uint32_t HostY(uint32_t guest) { return HostPixel(guest, RenderHeight(), Height); }
// The size of an image. The smallest ones must not vanish below 1280x720.
uint32_t RoomWide(uint32_t guest) {
  return std::max(1u, HostPixel(guest, RoomWidth(), Width));
}
uint32_t RoomHigh(uint32_t guest) {
  return std::max(1u, HostPixel(guest, RoomHeight(), Height));
}
// What is in use of it.
uint32_t HostWide(uint32_t guest) { return std::max(1u, HostX(guest)); }
uint32_t HostHigh(uint32_t guest) { return std::max(1u, HostY(guest)); }
// The host pixels of a copy of `size` guest pixels between two places.
uint32_t CopyWide(uint32_t from, uint32_t to, uint32_t size) {
  return std::min(HostX(from + size) - HostX(from), HostX(to + size) - HostX(to));
}
uint32_t CopyHigh(uint32_t from, uint32_t to, uint32_t size) {
  return std::min(HostY(from + size) - HostY(from), HostY(to + size) - HostY(to));
}
bool Scaled() { return RenderWidth() != Width || RenderHeight() != Height; }
// Direct3D 9 places a quad half a pixel to the right and down. These are the pixels that a
// pass over a whole target then leaves empty at its left or top.
uint32_t EmptyEdge(uint32_t host_size, uint32_t guest_size) {
  return host_size > guest_size ? (host_size + guest_size) / (2 * guest_size) : 0;
}
// Whether two shapes are as good as the same, as 1366x768 and 16:9 are.
bool SameShape(double a, double b) { return std::abs(a / b - 1) < 0.01; }
// The largest size of a shape inside another size.
std::pair<uint32_t, uint32_t> FitShape(uint32_t width, uint32_t height, double aspect) {
  if (SameShape(double(width) / height, aspect)) return {width, height};
  return {std::max(1u, std::min(width, uint32_t(std::lround(height * aspect)))),
          std::max(1u, std::min(height, uint32_t(std::lround(width / aspect))))};
}
struct VideoOptions {
  std::atomic<bool> vsync{false}, keep_aspect{true};
  std::atomic<uint32_t> anisotropy{1};
  std::atomic<float> brightness{1.0f};
  std::atomic<uint32_t> smoothing{0}, samples{1};
  std::atomic<float> upscaling{1.0f};  // How many times the scene gets as wide and high.
  std::atomic<float> upscaling_rate{0.0f};  // See IronManVideoOptions.
  std::atomic<uint64_t> scene_shown{0};     // The size of the scene, for the overlay.
  std::atomic<bool> upscaling_possible{false};
  std::atomic<float> sharpening{0.0f};
  // See IronManVideoOptions.
  std::atomic<bool> hdr{false};
  std::atomic<bool> hdr_shown{false};  // Whether the display gets it, for the thread of the draws.
  std::atomic<float> hdr_paper{200}, hdr_peak{0}, hdr_hud{200}, hdr_shadows{0.5f};
  // 1 for the occlusion, 2 for the shadows of the sun, 4 for those of the level, 8 for
  // reflections and 16 for the light between surfaces.
  std::atomic<uint32_t> rays{0};
  std::atomic<bool> lamps{false};
  std::atomic<bool> sun_known{false};
  std::atomic<uint32_t> sun_traced{0};  // See IronManSunTraced.
  std::array<std::atomic<float>, 3> sun{}, eye{};
  std::atomic<bool> eye_known{false}, water_known{false};
  std::atomic<float> water{0};
  std::atomic<bool> rays_possible{false};
  std::atomic<uint32_t> output_width{0}, output_height{0};
} video_options;
// The mean color of the title's exposure meter image, as the last finished
// frame left it. The title reads this image from guest memory, which resolves
// never reach here.
struct SceneMeter {
  std::atomic<bool> valid{false};
  std::array<std::atomic<float>, 4> mean{};
} scene_meter;
// The title's meter image is 20x11 texels in a surface of pitch 32.
constexpr uint32_t MeterPitch = 32, MeterWidth = 20, MeterHeight = 11;
ironman::d3d12::OverlayRenderer overlay_renderer;
struct GeometryArenaExhausted : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// The view with the most scenery (5,292 pieces) needed more than 32,768 texture
// descriptors in a frame. Every D3D12 device takes a million, at 32 bytes each.
constexpr uint32_t DescriptorCount = 262144, SamplerCount = 2048;
// The first descriptors of a heap are written new in each frame. The others hold
// texture tables that stay valid until a texture is replaced.
constexpr uint32_t FrameDescriptorCount = 65536;
void Check(HRESULT hr, const char *what) {
  if (FAILED(hr))
    throw std::runtime_error(std::string(what) +
                             " HRESULT=" + std::to_string(uint32_t(hr)));
}
uint64_t Hash(const void *p, size_t n) {
  return HashXXH3(std::span<const uint8_t>(static_cast<const uint8_t *>(p), n));
}
uint64_t Mix(uint64_t a, uint64_t b) {
  return a ^ (b + 0x9e3779b97f4a7c15ull + (a << 6) + (a >> 2));
}
uint64_t Align(uint64_t n, uint64_t a) { return (n + a - 1) & ~(a - 1); }
constexpr size_t Align16(size_t n) { return (n + 15) & ~size_t(15); }
double ThreadCpuMs() {
  FILETIME created, exited, kernel, user;
  if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user))
    return 0;
  return double((uint64_t(kernel.dwHighDateTime) << 32 | kernel.dwLowDateTime) +
                (uint64_t(user.dwHighDateTime) << 32 | user.dwLowDateTime)) *
         0.0001;
}
std::array<std::atomic<uint64_t>, 5> guest_micros{};
std::array<std::atomic<uint64_t>, 5> guest_calls{};
std::array<std::atomic<uint64_t>, 5> guest_cpu_micros{};
std::atomic<double> test_seconds{0};
std::atomic<uint32_t> test_phase{0};
std::atomic<uint64_t> test_tick{0};
D3D12_HEAP_PROPERTIES Heap(D3D12_HEAP_TYPE t) {
  D3D12_HEAP_PROPERTIES p{};
  p.Type = t;
  return p;
}
D3D12_RESOURCE_DESC BufferDesc(uint64_t size) {
  D3D12_RESOURCE_DESC d{};
  d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  d.Width = size;
  d.Height = 1;
  d.DepthOrArraySize = 1;
  d.MipLevels = 1;
  d.SampleDesc.Count = 1;
  d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  return d;
}
D3D12_RECT ScaleRect(const D3D12_RECT &r) {
  const auto x = [](LONG guest) { return LONG(HostX(uint32_t(std::max(guest, LONG(0))))); };
  const auto y = [](LONG guest) { return LONG(HostY(uint32_t(std::max(guest, LONG(0))))); };
  return {x(r.left), y(r.top), x(r.right), y(r.bottom)};
}
ComPtr<ID3D12Resource> Buffer(ID3D12Device *dev, uint64_t size,
                              D3D12_HEAP_TYPE type,
                              D3D12_RESOURCE_STATES state) {
  auto heap = Heap(type);
  auto d = BufferDesc(size);
  ComPtr<ID3D12Resource> r;
  Check(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state,
                                     nullptr, IID_PPV_ARGS(&r)),
        "Buffer");
  return r;
}
void Barrier(ID3D12GraphicsCommandList *list, ID3D12Resource *r,
             D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
  D3D12_RESOURCE_BARRIER x{};
  x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  x.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b};
  list->ResourceBarrier(1, &x);
}
// GPU storage is keyed by the guest allocation, not by resolve generation.
// Logical snapshots keep immutable metadata; the one recording queue orders
// their reads/writes. Resource state belongs to the shared GPU storage.
struct NativeImageBacking {
  uint64_t key = 0, size = 0, last_frame = 0;
  uint64_t view_id = 0;
  bool scene_size = false;  // See SceneSize.
  uint64_t width = 0, height = 0;  // Of the image itself.
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
  ComPtr<ID3D12Resource> gpu;
  ComPtr<ID3D12DescriptorHeap> clear_uav;
  D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COPY_DEST;
};
// Copies of the vertices that were uploaded, to compare with guest memory. A
// level can replace over 100 of them in each frame, and the first write to newly
// allocated memory takes longer than the copy, so the memory is used again.
class ShadowMemory {
  std::mutex mutex_;
  std::vector<std::vector<uint8_t>> free_;
  size_t bytes_ = 0;
  static constexpr size_t kLimit = size_t{64} << 20;

public:
  // Never destroyed: resources return their memory at any time until exit.
  static ShadowMemory &Get() {
    static auto *memory = new ShadowMemory;
    return *memory;
  }
  std::vector<uint8_t> Copy(const uint8_t *data, size_t size) {
    std::vector<uint8_t> result;
    {
      std::scoped_lock lock(mutex_);
      for (size_t i = free_.size(); i-- > 0;) {
        const size_t capacity = free_[i].capacity();
        if (capacity < size || capacity / 4 > size)
          continue;
        result = std::move(free_[i]);
        free_[i] = std::move(free_.back());
        free_.pop_back();
        bytes_ -= capacity;
        break;
      }
    }
    result.assign(data, data + size);
    return result;
  }
  void Return(std::vector<uint8_t> &&memory) noexcept {
    const size_t capacity = memory.capacity();
    if (capacity < 4096)
      return;
    std::scoped_lock lock(mutex_);
    if (free_.size() >= 512 || bytes_ + capacity > kLimit)
      return;
    try {
      free_.push_back(std::move(memory));
      bytes_ += capacity;
    } catch (...) {
    }
  }
};
struct CachedResource {
  std::shared_ptr<NativeImageBacking> backing;
  std::shared_ptr<NativeTextureHeaps::Block> texture_heap, staging_heap;
  ComPtr<ID3D12Resource> gpu, upload;
  // Different for each texture made. The address of a freed one can come back.
  uint64_t view_id = 0;
  // The same for all that is made, buffers too.
  uint64_t serial = [] {
    static std::atomic<uint64_t> last{0};
    return ++last;
  }();
  ComPtr<ID3D12Resource> staging;
  ComPtr<ID3D12DescriptorHeap> clear_uav;
  uint8_t *staging_mapped = nullptr;
  uint32_t width = 0, height = 0;
  uint32_t layers = 1;
  std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints;
  uint32_t guest_format = 0;
  uint32_t physical_begin = 0, physical_end = 0;
  ~CachedResource() {
    if (staging_mapped)
      staging->Unmap(0, nullptr);
    ShadowMemory::Get().Return(std::move(shadow));
  }
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
  uint64_t size = 0, last_frame = 0;
  uint64_t kept_by = 0;  // The last frame that keeps it, see keep_serial.
  uint64_t staging_size = 0;
  bool gpu_untile = false;
  std::array<uint32_t, 16> untile_constants{};
  uint32_t untile_layer_stride = 0, validation_row_bytes = 0,
           validation_rows = 0;
  std::vector<uint8_t> decode_reference;
  // Content guard for the BC1 producer suppression workaround (Phase 8): true
  // only when the CPU-decoded base-level compressed block array was entirely
  // zero at decode time (no meaningful content). Recomputed on every decode,
  // so cache hits (same content key), pool reuse, and guest-memory changes
  // (which re-decode via the write-watch) stay correct. The GPU untile path
  // has no CPU-side linear data and always leaves this false.
  bool blocks_zero = false;
  uint64_t offset = 0;
  bool texture = false, ready = false;
  std::vector<uint8_t> shadow;
  bool native_resolve = false, swap_rb = false;
  // Holds the title's own resolution, interpolated up to the storage size.
  bool guest_resolution = false;
  bool scene_size = false;  // See SceneSize.
  // The size that the scene had for this one, and that of its images then, see room_width.
  uint32_t scene_width = 0, scene_height = 0, room_width = 0, room_height = 0;
  bool compact = false;
  uint64_t sparse_key = 0, sparse_sequence = 0;
  uint32_t logical_width = 0, logical_height = 0, tile_x = 0, tile_y = 0;
  uint64_t alias_version = 0;
  uint64_t resolve_generation = 0;
  uint64_t texture_content_key = 0;
  D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COPY_DEST;
  D3D12_RESOURCE_STATES &State() { return backing ? backing->state : state; }
};
// Only resources whose sole owner is the pool are handed off here. Frame.keep
// has already released them after its GPU fence, so driver destruction can run
// away from the command-processor thread without shortening GPU lifetimes.
using ResourceMap =
    std::unordered_map<uint64_t, std::shared_ptr<CachedResource>>;
struct ResourceReclaimer {
  std::mutex mutex;
  std::condition_variable_any ready;
  std::vector<std::shared_ptr<CachedResource>> pending;
  std::vector<ComPtr<ID3D12Resource>> pending_buffers;
  std::vector<ResourceMap::node_type> pending_nodes;
  std::jthread worker;
  void Start() {
    worker = std::jthread([this](std::stop_token stop) {
      std::vector<std::shared_ptr<CachedResource>> batch;
      std::vector<ComPtr<ID3D12Resource>> buffers;
      std::vector<ResourceMap::node_type> nodes;
      for (;;) {
        {
          std::unique_lock lock(mutex);
          ready.wait(lock, stop, [&] {
            return !pending.empty() || !pending_buffers.empty() ||
                   !pending_nodes.empty();
          });
          if (pending.empty() && pending_buffers.empty() &&
              pending_nodes.empty())
            return;
          batch.swap(pending);
          buffers.swap(pending_buffers);
          nodes.swap(pending_nodes);
        }
        batch.clear();
        buffers.clear();
        nodes.clear();
      }
    });
  }
  void Retire(std::shared_ptr<CachedResource> resource) {
    {
      std::lock_guard lock(mutex);
      pending.push_back(std::move(resource));
    }
    ready.notify_one();
  }
  void RetireNode(ResourceMap::node_type node) {
    {
      std::lock_guard lock(mutex);
      pending_nodes.push_back(std::move(node));
    }
    ready.notify_one();
  }
  // Call only after the owning frame fence has completed. Move COM references,
  // rather than releasing driver allocations on the recording thread.
  void RetireBuffers(std::vector<ComPtr<ID3D12Resource>> &resources) {
    if (resources.empty())
      return;
    {
      std::lock_guard lock(mutex);
      for (auto &resource : resources)
        pending_buffers.push_back(std::move(resource));
      resources.clear();
    }
    ready.notify_one();
  }
  void Finish() {
    if (worker.joinable()) {
      worker.request_stop();
      ready.notify_all();
      worker.join();
    }
  }
  ~ResourceReclaimer() { Finish(); }
};
struct DepthTarget {
  ComPtr<ID3D12Resource> image;
  uint32_t samples = 1;
  // The second view in `dsv` only tests.
  ComPtr<ID3D12DescriptorHeap> dsv;
  uint64_t initialized_frame = 0;
  uint32_t width = 0, height = 0, pitch = 0;
  bool scene_size = false;  // See SceneSize.
};
struct ColorTarget {
  ComPtr<ID3D12Resource> image;
  // With MSAA, what the samples of `image` come to. Also a render target between uses.
  uint32_t samples = 1;
  ComPtr<ID3D12Resource> single;
  ComPtr<ID3D12DescriptorHeap> rtv;
  DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
  uint32_t width = 0, height = 0, pitch = 0, base = 0, guest_format = 0;
  bool scene_size = false;  // See SceneSize.
  uint64_t initialized_frame = 0;
  D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_RENDER_TARGET;
};
edram::Surface ColorSurface(const ColorTarget &target, xenos::MSAASamples msaa) {
  return {target.base, target.pitch, target.guest_format,
          xenos::IsColorRenderTargetFormat64bpp(
              xenos::ColorRenderTargetFormat(target.guest_format)) ? 2u : 1u,
          edram::Samples(msaa), edram::Plane::kColor};
}
struct Draw {
  std::shared_ptr<ColorTarget> alias_clear_target;
  std::vector<D3D12_RECT> alias_clear_rects;
  float alias_clear_color[4]{};
  NativeAliasClearKind alias_clear_kind = NativeAliasClearKind::kNone;
  uint32_t hud03_packed = 0;
  xenos::MSAASamples guest_msaa = xenos::MSAASamples::k1X;
  uint32_t guest_packet = 0;
  uint64_t vs_key = 0, ps_key = 0;
  uint64_t pipeline_key = 0;
  ComPtr<ID3D12PipelineState> pipeline;
  NativePsoWorkers::Future pending_pipeline;
  // An effect that only adds to the picture, such as smoke or sparks. While its pipeline is made
  // the first time ever, the frame goes on without it. All others are waited for.
  bool can_miss = false, left_out = false;
  // Draw-packet dump fields (for IRONMAN_DUMP_DRAWS=1 diagnostic).
  bool dump_screen_space = false;
  uint32_t dump_msaa_samples = 0;
  uint32_t dump_blend_value = 0;
  uint32_t dump_color_mask = 0;
  uint32_t dump_color_control_value = 0;
  uint32_t dump_depth_control_value = 0;
  uint32_t dump_depth_base = 0;
  bool dump_depth_only = false;
  std::shared_ptr<CachedResource> vertices, indices;
  std::vector<std::shared_ptr<CachedResource>> textures;
  std::optional<edram::Surface> alias_clear_surface;
  edram::Rect alias_clear_coverage{};
  std::optional<edram::Surface> depth_write_surface;
  uint32_t color_write_mask = 0;
  edram::Rect guest_scissor{};
  std::vector<uint32_t> swizzles;
  std::vector<xenos::FetchOpDimension> texture_dimensions;
  std::vector<D3D12_SAMPLER_DESC> samplers;
  std::array<ironman::d3d12::ConstantBlock, 6> constants;
  std::array<uint32_t, 6> constant_offsets{};
  // The names of its constants, textures and samplers in the tables of the frame, see NameDraws.
  // `plain_names` are those of the textures where some are black or white for unlit.h.
  std::array<uint64_t, 6> constant_names{};
  uint64_t texture_name = 0, sampler_name = 0;
  std::array<uint64_t, 2> plain_names{};
  // Where its textures and samplers are, for RecordRun. None if it is left out.
  D3D12_GPU_DESCRIPTOR_HANDLE texture_table{}, sampler_table{};
  D3D12_VIEWPORT viewport{};
  D3D12_RECT scissor{};
  float blend[4]{};
  uint32_t index_count = 0, stencil_ref = 0;
  uint64_t vertex_offset = 0;
  bool point = false;
  bool snapshot_capture = false;
  // Set in Add() for the black-polygon producer draw (zero-filled 32x32 BC1
  // at 0x171F2000 -> EDRAM base 1440, pitch 160); its submission is skipped at
  // execute time when IRONMAN_NATIVE_SUPPRESS_BC1_PRODUCER=1.
  bool bc1_producer = false;
  std::shared_ptr<DepthTarget> depth_target;
  std::array<std::shared_ptr<ColorTarget>, 4> colors;
  uint32_t color_count = 1;
  bool composite = false;
  bool film = false;  // See NativeIronManDraw.
  // Part of the solid world, with what is needed to find it in the last frame.
  bool world = false;
  uint64_t mesh = 0;
  ID3D12PipelineState *stream = nullptr;
  // What rays can hit, with the name of its form. `matrices` says that it has its place in
  // the world too.
  bool solid = false, stops_rays = false, matrices = false, bends = false;
  // Draws what has holes in its texture for the shadows of the sun.
  ID3D12PipelineState *cutout = nullptr;
  uint32_t outline = UINT32_MAX;  // The texture with that of an impostor.
  // Finds which way a shiny suit reflects, with its normals, its mask and what it reflects
  // among the textures. See NativeIronManDraw for the constants.
  ID3D12PipelineState *shine = nullptr;
  bool can_shine = false;
  bool lit = false;  // See NativeIronManDraw.
  bool in_world = false;  // The same, whether or not that is of use to anything but lamps.h.
  std::vector<NativeGlow> glows;
  std::array<uint32_t, 5> light_constants{};
  // Draws what moves as water has it.
  ID3D12PipelineState *mirror = nullptr;
  // Draws its color without light, and which of the textures are white for that. See unlit.h.
  ID3D12PipelineState *plain = nullptr;
  // The same into the image of paint.h. `look` names its form there, and `holed` says that it has
  // holes. Grass has its place in the world in a way of its own.
  ID3D12PipelineState *paint = nullptr;
  uint64_t look = 0;
  uint32_t lit_by = 0;  // Which of the textures only have light, so that they do not count.
  bool holed = false, grass = false;
  const UnlitShader *unlit = nullptr;
  uint32_t white = 0;
  ironman::d3d12::ConstantBlock sunny;  // Its constants[2] with all light, if that changed.
  // For the ground, whether its upper side has its vertices the other way around on the screen.
  bool ground = false, turned = false;
  std::array<uint32_t, 3> shine_textures{};
  std::array<uint32_t, 11> shine_constants{};
  ShineKind shine_kind = ShineKind::kNone;
  bool moves = false;
  uint64_t shape = 0, straight_shape = 0;
  // Of a draw of the shadow mask, the number of the texture that has the depths.
  uint32_t mask_depth = UINT32_MAX;
  // Which of the textures are the light of the level.
  uint32_t light_maps = 0, sun_component = 0;
  void Release() {
    composite = film = world = solid = can_miss = left_out = false;
    mask_depth = UINT32_MAX;
    light_maps = 0;
    stream = cutout = shine = mirror = plain = paint = nullptr;
    sunny = {};
    unlit = nullptr;
    pipeline.Reset();
    pending_pipeline = {};
    alias_clear_target.reset();
    vertices.reset();
    indices.reset();
    depth_target.reset();
    colors.fill({});
    textures.clear();
    swizzles.clear();
    texture_dimensions.clear();
    samplers.clear();
    constants.fill({});
    vertex_offset = 0;
  }
};
using DrawList = ironman::d3d12::DrawList<Draw>;
struct Frame {
  ComPtr<ID3D12Resource> untile_scratch;
  ComPtr<ID3D12Resource> untile_source;
  uint64_t untile_source_size = 0;
  bool untile_source_readable = false;
  uint64_t untile_size = 0;
  struct Validation {
    ComPtr<ID3D12Resource> readback;
    std::shared_ptr<CachedResource> texture;
  };
  std::vector<Validation> validations;
  ComPtr<ID3D12Resource> meter;
  bool meter_recorded = false;
  D3D12_SUBRESOURCE_FOOTPRINT meter_footprint{};
  ComPtr<ID3D12Resource> color, depth, constants;
  ComPtr<ID3D12DescriptorHeap> views, samplers;
  ComPtr<ID3D12CommandAllocator> allocator;
  std::vector<ComPtr<ID3D12CommandAllocator>> run_allocators;  // See RecordRun.
  std::vector<std::shared_ptr<CachedResource>> keep;
  std::vector<ComPtr<ID3D12Resource>> uploads;
  uint8_t *mapped = nullptr;
  uint64_t constant_size = 0, fence = 0, number = 0;
  float scene_scale = 0;  // That of its scene with Upscaling Quality > Auto, or 0.
};
HRESULT MakeTarget(ID3D12Device *device, const D3D12_RESOURCE_DESC &desc,
                   D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE *clear, REFIID id,
                   void **to) {
  const auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
  return device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, clear, id, to);
}
// A copy of the picture of the scene, for passes that read it and draw to it. Each of them makes
// the copy right before, so one image is enough for all.
ComPtr<ID3D12Resource> shared_picture;
ComPtr<ID3D12Resource> SharedPicture(ID3D12Device *device, uint32_t width, uint32_t height) {
  if (shared_picture) {
    const auto old = shared_picture->GetDesc();
    if (old.Width == width && old.Height == height && old.Format == SceneFormat())
      return shared_picture;
  }
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  desc.Width = width;
  desc.Height = height;
  desc.DepthOrArraySize = desc.MipLevels = 1;
  desc.SampleDesc.Count = 1;
  desc.Format = SceneFormat();
  ComPtr<ID3D12Resource> made;
  Check(MakeTarget(device, desc,
                   D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                   nullptr, IID_PPV_ARGS(&made)),
        "Copy of the scene");
  shared_picture = made;
  return made;
}
// Where nothing else has it. Only with nothing in flight.
void DropSharedPicture() {
  if (!shared_picture)
    return;
  shared_picture->AddRef();
  if (shared_picture->Release() == 1)
    shared_picture.Reset();
}
#include "antialiasing.h"
#include "gpu_times.h"
#include "surfaces.h"
#include "unlit.h"
#include "ray_tracing.h"
#include "paint.h"
#include "lamps.h"
#include "path_tracing.h"
#include "wide_scene.h"
#include "upscaler.h"
// Descriptor counts already have hard D3D12 heap bounds. Reuse a bounded flat
// table on the recording worker instead of allocating hash-map nodes per draw.
template <size_t Capacity> class FrameDescriptorCache {
  static_assert((Capacity & (Capacity - 1)) == 0);
  struct Slot {
    uint64_t key = 0;
    uint32_t value = 0, generation = 0;
  };
  std::array<Slot, Capacity> slots{};
  uint32_t generation = 0, used = 0;
  static size_t Index(uint64_t key) {
    return size_t(key ^ (key >> 33)) & (Capacity - 1);
  }

public:
  bool Full() const { return used >= Capacity / 4 * 3; }
  void Begin() {
    used = 0;
    if (++generation == 0) {
      slots.fill({});
      generation = 1;
    }
  }
  uint32_t Find(uint64_t key) const {
    size_t i = Index(key);
    for (size_t n = 0; n < Capacity; ++n, i = (i + 1) & (Capacity - 1)) {
      const auto &slot = slots[i];
      if (slot.generation != generation)
        break;
      if (slot.key == key)
        return slot.value;
    }
    return UINT32_MAX;
  }
  // A full table only loses reuse. The heaps have their own checks.
  void Insert(uint64_t key, uint32_t value) {
    if (Full())
      return;
    size_t i = Index(key);
    for (size_t n = 0; n < Capacity; ++n, i = (i + 1) & (Capacity - 1)) {
      auto &slot = slots[i];
      if (slot.generation != generation || slot.key == key) {
        used += slot.generation != generation;
        slot = {key, value, generation};
        return;
      }
    }
  }
};
// The same physical invalidation service used by the SDK's texture/shared-
// memory caches. Page versions avoid re-reading tens of MB of unchanged tiles.
// Callbacks only update plain state under the runtime's leaf watch lock.
struct TextureWatch final : IPhysicalWriteListener {
  IPhysicalWriteWatch *watch = nullptr;
  ScopeGuard registration;
  std::array<uint64_t, 131072> versions{};
  std::array<bool, 131072> armed{};
  uint64_t serial = 1;
  std::atomic<uint64_t> epoch{1};
  // The last write in each MB. The game writes something in memory all the
  // time, so with one number for all of it nothing stayed valid for long.
  std::array<std::atomic<uint64_t>, 512> region_epochs{};
  // Changes with each write seen in the range. Needs no lock. Read it before
  // the pages, so that a write in between makes the result old, not new.
  uint64_t RangeEpoch(uint32_t address, uint32_t size) const {
    if (!size || uint64_t(address) + size > 0x20000000)
      return epoch.load(std::memory_order_acquire);
    uint64_t latest = 0;
    for (uint32_t r = address >> 20, last = (address + size - 1) >> 20;
         r <= last; ++r)
      latest = std::max(latest,
                        region_epochs[r].load(std::memory_order_acquire));
    return latest;
  }
  PhysicalRange OnPhysicalWrite(PhysicalRange range, bool) override {
    if (!range.length || range.address >= 0x20000000)
      return {0, UINT32_MAX};
    uint32_t first = range.address >> 12,
             last = uint32_t(std::min(uint64_t(0x20000000),
                                      uint64_t(range.address) + range.length) -
                             1) >>
                    12;
    ++serial;
    epoch.store(serial, std::memory_order_release);
    for (uint32_t r = first >> 8; r <= last >> 8; ++r)
      region_epochs[r].store(serial, std::memory_order_release);
    for (uint32_t p = first; p <= last; ++p) {
      versions[p] = serial;
      armed[p] = false;
    }
    return {first << 12, (last - first + 1) << 12};
  }
  ScopeGuard Lock(uint32_t address, uint32_t size, uint64_t &version) {
    const uint32_t first = address >> 12, last = (address + size - 1) >> 12;
    for (;;) {
      auto lock = watch->LockWriteWatches();
      bool need = false;
      for (uint32_t p = first; p <= last; ++p)
        if (!armed[p]) {
          need = true;
          armed[p] = true;
        }
      if (need) {
        lock.Reset();
        watch->WatchPhysicalWrites({first << 12, (last - first + 1) << 12});
        lock = watch->LockWriteWatches();
      }
      bool stable = true;
      version = 1;
      for (uint32_t p = first; p <= last; ++p) {
        stable &= armed[p];
        version = std::max(version, versions[p]);
      }
      if (stable)
        return lock;
    }
  }
  ScopeGuard LockStreams(std::span<const NativeStream> streams,
                         uint64_t &version) {
    for (;;) {
      // Arm each range independently; a sparse multi-stream layout must not
      // protect the unrelated pages between its streams.
      for (const auto &stream : streams) {
        uint64_t ignored;
        auto armed_range = Lock(stream.address, stream.size, ignored);
      }
      auto lock = watch->LockWriteWatches();
      bool stable = true;
      version = 1;
      for (const auto &stream : streams)
        for (uint32_t p = stream.address >> 12,
                      last = (stream.address + stream.size - 1) >> 12;
             p <= last; ++p) {
          stable &= armed[p];
          version = std::max(version, versions[p]);
        }
      if (stable)
        return lock;
    }
  }
} texture_watch;
D3D12_BLEND Factor(uint32_t v) {
  switch (v) {
  case 0:
    return D3D12_BLEND_ZERO;
  case 1:
    return D3D12_BLEND_ONE;
  case 4:
    return D3D12_BLEND_SRC_COLOR;
  case 5:
    return D3D12_BLEND_INV_SRC_COLOR;
  case 6:
    return D3D12_BLEND_SRC_ALPHA;
  case 7:
    return D3D12_BLEND_INV_SRC_ALPHA;
  case 8:
    return D3D12_BLEND_DEST_COLOR;
  case 9:
    return D3D12_BLEND_INV_DEST_COLOR;
  case 10:
    return D3D12_BLEND_DEST_ALPHA;
  case 11:
    return D3D12_BLEND_INV_DEST_ALPHA;
  case 12:
  case 14:
    return D3D12_BLEND_BLEND_FACTOR;
  case 13:
  case 15:
    return D3D12_BLEND_INV_BLEND_FACTOR;
  case 16:
    return D3D12_BLEND_SRC_ALPHA_SAT;
  default:
    return D3D12_BLEND_ZERO;
  }
}
D3D12_BLEND AlphaFactor(uint32_t v) {
  if (v == 4)
    v = 6;
  if (v == 5)
    v = 7;
  if (v == 8)
    v = 10;
  if (v == 9)
    v = 11;
  return Factor(v);
}
D3D12_BLEND_OP BlendOp(uint32_t v) {
  const D3D12_BLEND_OP ops[] = {D3D12_BLEND_OP_ADD, D3D12_BLEND_OP_SUBTRACT,
                                D3D12_BLEND_OP_MIN, D3D12_BLEND_OP_MAX,
                                D3D12_BLEND_OP_REV_SUBTRACT};
  return ops[std::min(v, 4u)];
}
D3D12_TEXTURE_ADDRESS_MODE Address(uint32_t c) {
  switch (c) {
  case 0:
    return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
  case 1:
    return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
  case 2:
  case 4:
    return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
  case 3:
  case 5:
  case 7:
    return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
  default:
    return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
  }
}
struct HudAliasProbeLog {
  std::ofstream file;
  std::mutex mutex;
  std::unordered_set<std::string> seen;
  uint32_t count = 0;
  static constexpr uint32_t kMaxRecords = 64;

  void Open(const std::filesystem::path &dir) {
    file.open(dir / "hud-alias-probe.jsonl");
  }
  void WriteInit(bool hud_alias_clear, bool alias_clears, bool no_depth,
                 bool suppress_bc1_producer) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!file.is_open())
      return;
    file << "{\"event\":\"hud_alias_probe_init\",\"hud_alias_clear\":"
         << (hud_alias_clear ? 1 : 0)
         << ",\"alias_clears\":" << (alias_clears ? 1 : 0)
         << ",\"no_depth\":" << (no_depth ? 1 : 0)
         << ",\"suppress_bc1_producer\":"
         << (suppress_bc1_producer ? 1 : 0) << "}\n";
    file.flush();
  }
  void Record(uint32_t frame, uint32_t packet, const NativeHudAliasProbe &p) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!file.is_open() || count >= kMaxRecords)
      return;
    std::string key;
    auto append = [&](uint64_t value) {
      key += std::to_string(value);
      key += ':';
    };
    append(p.raw_vs_hash);
    append(p.translated_vs_key);
    append(p.stream_count);
    append(p.index_count);
    append(p.rectangle);
    append(p.guest_pitch);
    append(p.msaa);
    append(p.msaa_samples);
    append(p.depth_format);
    append(p.cond_vs_hash);
    append(p.cond_no_ps);
    append(p.cond_stream_count);
    append(p.cond_pitch);
    append(p.cond_msaa);
    append(p.cond_depth_base);
    append(p.cond_depth_format);
    append(p.cond_shape);
    append(p.cond_state);
    append(p.strict_candidate);
    if (!seen.insert(key).second)
      return;
    ++count;
    file << "{\"event\":\"hud_alias_probe\",\"frame\":" << frame
         << ",\"packet\":" << packet << ",\"raw_vs_hash\":" << p.raw_vs_hash
         << ",\"translated_vs_key\":" << p.translated_vs_key
         << ",\"stream_count\":" << p.stream_count
         << ",\"index_count\":" << p.index_count
         << ",\"rectangle\":" << (p.rectangle ? 1 : 0)
         << ",\"guest_pitch\":" << p.guest_pitch << ",\"msaa\":" << p.msaa
         << ",\"msaa_samples\":" << p.msaa_samples
         << ",\"depth_format\":" << p.depth_format
         << ",\"cond_vs_hash\":" << (p.cond_vs_hash ? 1 : 0)
         << ",\"cond_no_ps\":" << (p.cond_no_ps ? 1 : 0)
         << ",\"cond_stream_count\":" << (p.cond_stream_count ? 1 : 0)
         << ",\"cond_pitch\":" << (p.cond_pitch ? 1 : 0)
         << ",\"cond_msaa\":" << (p.cond_msaa ? 1 : 0)
         << ",\"cond_depth_base\":" << (p.cond_depth_base ? 1 : 0)
         << ",\"cond_depth_format\":" << (p.cond_depth_format ? 1 : 0)
         << ",\"cond_shape\":" << (p.cond_shape ? 1 : 0)
         << ",\"cond_state\":" << (p.cond_state ? 1 : 0)
         << ",\"strict_candidate\":" << (p.strict_candidate ? 1 : 0) << "}\n";
    file.flush();
  }
  void RecordCoverage(uint32_t frame, uint32_t packet,
                       const NativeHudAliasCoverage &c) {
    static std::unordered_set<std::string> coverage_seen;
    static uint32_t coverage_count = 0;
    std::lock_guard<std::mutex> lock(mutex);
    if (!file.is_open() || coverage_count >= kMaxRecords)
      return;
    std::string key;
    auto append = [&](uint64_t value) {
      key += std::to_string(value);
      key += ':';
    };
    auto append_float = [&](float value) {
      uint32_t bits = 0;
      std::memcpy(&bits, &value, sizeof(bits));
      append(bits);
    };
    for (float value : c.geometry)
      append_float(value);
    for (float value : c.geometry_pixels)
      append_float(value);
    for (int32_t value : c.viewport)
      append(uint32_t(value));
    for (int32_t value : c.scissor)
      append(uint32_t(value));
    for (float value : c.covered)
      append_float(value);
    for (int32_t value : c.covered_rect)
      append(uint32_t(value));
    for (uint32_t value : c.mapped)
      append(value);
    append(c.accepted);
    append(c.fail);
    if (!coverage_seen.insert(key).second)
      return;
    ++coverage_count;
    const char *fail_name = "none";
    switch (c.fail) {
    case uint32_t(NativeHudAliasCoverageFail::kGeometry):
      fail_name = "geometry";
      break;
    case uint32_t(NativeHudAliasCoverageFail::kNoCoverage):
      fail_name = "no_coverage";
      break;
    case uint32_t(NativeHudAliasCoverageFail::kSampleCoverage):
      fail_name = "sample_coverage";
      break;
    case uint32_t(NativeHudAliasCoverageFail::kPartialTile):
      fail_name = "partial_tile";
      break;
    case uint32_t(NativeHudAliasCoverageFail::kDepthClip):
      fail_name = "depth_clip";
      break;
    default:
      break;
    }
    auto write_floats = [&](const float *values) {
      for (unsigned i = 0; i < 4; ++i) {
        if (i)
          file << ',';
        file << std::setprecision(9) << values[i];
      }
    };
    file << "{\"event\":\"hud_alias_coverage\",\"frame\":" << frame
         << ",\"packet\":" << packet << ",\"geometry\":[";
    write_floats(c.geometry);
    file << "],\"geometry_pixels\":[";
    write_floats(c.geometry_pixels);
    file << "],\"viewport\":[" << c.viewport[0] << ',' << c.viewport[1] << ','
         << c.viewport[2] << ',' << c.viewport[3] << "],\"scissor\":["
         << c.scissor[0] << ',' << c.scissor[1] << ',' << c.scissor[2] << ','
         << c.scissor[3] << "],\"covered\":[";
    write_floats(c.covered);
    file << "],\"covered_rect\":[" << c.covered_rect[0] << ','
         << c.covered_rect[1] << ',' << c.covered_rect[2] << ','
         << c.covered_rect[3] << "],\"mapped\":[" << c.mapped[0] << ','
         << c.mapped[1] << ',' << c.mapped[2] << ',' << c.mapped[3]
         << "],\"accepted\":" << (c.accepted ? 1 : 0) << ",\"fail_code\":"
         << c.fail << ",\"fail\":\"" << fail_name << "\"}\n";
    file.flush();
  }
};
HudAliasProbeLog g_hud_alias_probe_log;

struct Hud03ProbeLog {
  std::ofstream file;
  std::mutex mutex;
  std::atomic<uint64_t> sequence{0};

  void Open(const std::filesystem::path &dir) {
    file.open(dir / "hud03-probe.jsonl");
    if (!file.is_open())
      throw std::runtime_error("failed to open hud03-probe.jsonl");
  }
  void WriteInit(bool alias_clear, bool radar_readback) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!file.is_open())
      return;
    file << "{\"event\":\"hud03_probe_init\",\"alias_clear\":"
         << (alias_clear ? 1 : 0) << ",\"radar_readback\":"
         << (radar_readback ? 1 : 0) << "}\n";
    file.flush();
  }
  void RecordEvent(uint32_t frame, uint32_t packet, const char *event,
                   const std::string &fields) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!file.is_open())
      return;
    file << "{\"sequence\":" << sequence.fetch_add(1) << ",\"event\":\""
         << event << "\",\"frame\":" << frame << ",\"packet\":" << packet
         << fields << "}\n";
    file.flush();
  }
  void RecordClear(uint32_t frame, uint32_t packet,
                   const NativeHud03ClearProbe &p) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!file.is_open())
      return;
    file << "{\"sequence\":" << sequence.fetch_add(1)
         << ",\"event\":\"candidate\",\"frame\":" << frame
         << ",\"packet\":" << packet << ",\"raw_vs_hash\":" << p.raw_vs_hash
         << ",\"translated_vs_key\":" << p.translated_vs_key
         << ",\"stream_count\":" << p.stream_count
         << ",\"index_count\":" << p.index_count
         << ",\"guest_pitch\":" << p.guest_pitch << ",\"msaa\":" << p.msaa
         << ",\"msaa_samples\":" << p.msaa_samples
         << ",\"depth_format\":" << p.depth_format
         << ",\"depth_base\":" << p.depth_base << ",\"depth_control\":"
         << p.depth_control << ",\"stencil_refmask\":" << p.stencil_refmask
         << ",\"depth_info\":" << p.depth_info << ",\"surface_info\":"
         << p.surface_info << ",\"rectangle\":" << (p.rectangle ? 1 : 0)
         << ",\"geometry\":[";
    for (unsigned i = 0; i < 4; ++i)
      file << (i ? "," : "") << std::setprecision(9) << p.geometry[i];
    file << "],\"geometry_pixels\":[";
    for (unsigned i = 0; i < 4; ++i)
      file << (i ? "," : "") << std::setprecision(9) << p.geometry_pixels[i];
    file << "],\"viewport\":[" << p.viewport[0] << ',' << p.viewport[1] << ','
         << p.viewport[2] << ',' << p.viewport[3] << "],\"scissor\":["
         << p.scissor[0] << ',' << p.scissor[1] << ',' << p.scissor[2] << ','
         << p.scissor[3] << "],\"covered\":[";
    for (unsigned i = 0; i < 4; ++i)
      file << (i ? "," : "") << std::setprecision(9) << p.covered[i];
    file << "],\"covered_rect\":[" << p.covered_rect[0] << ','
         << p.covered_rect[1] << ',' << p.covered_rect[2] << ','
         << p.covered_rect[3] << "],\"mapped_rect\":[" << p.mapped_rect[0]
         << ',' << p.mapped_rect[1] << ',' << p.mapped_rect[2] << ','
         << p.mapped_rect[3] << "],\"clear_depth\":"
         << std::setprecision(12) << p.clear_depth
         << ",\"normalized_depth\":" << p.normalized_depth
         << ",\"depth_tolerance\":" << p.depth_tolerance
         << ",\"stencil\":" << p.stencil << ",\"packed\":" << p.packed
         << ",\"depth_tiles\":{\"pitch_tiles\":" << p.depth_pitch_tiles
         << ",\"rows\":" << p.depth_tile_rows << ",\"first\":"
         << p.depth_first_tile << ",\"last\":" << p.depth_last_tile
         << "},\"color_tiles\":{\"pitch_tiles\":" << p.color_pitch_tiles
         << ",\"rows\":" << p.color_tile_rows << ",\"first\":"
         << p.color_first_tile << ",\"last\":" << p.color_last_tile
         << "},\"clear_shape\":" << (p.clear_shape ? 1 : 0)
         << ",\"clear_state\":" << (p.clear_state ? 1 : 0)
         << ",\"sample_coverage\":" << (p.sample_coverage ? 1 : 0)
         << ",\"tile_coverage\":" << (p.tile_coverage ? 1 : 0)
         << ",\"within_bounds\":" << (p.within_bounds ? 1 : 0)
         << ",\"depth_valid\":" << (p.depth_valid ? 1 : 0)
         << ",\"depth_covered_tiles\":{\"columns\":"
         << p.depth_covered_tile_columns << ",\"rows\":"
         << p.depth_covered_tile_rows << ",\"first\":"
         << p.depth_covered_first_tile << ",\"last\":"
         << p.depth_covered_last_tile << "}"
         << ",\"color_covered_tiles\":{\"columns\":"
         << p.color_covered_tile_columns << ",\"rows\":"
         << p.color_covered_tile_rows << ",\"first\":"
         << p.color_covered_first_tile << ",\"last\":"
         << p.color_covered_last_tile << "}"
         << ",\"alias_candidate\":" << (p.alias_candidate ? 1 : 0)
         << ",\"coverage_accepted\":" << (p.coverage_accepted ? 1 : 0)
         << ",\"reject_reason\":" << p.reject_reason
         << ",\"correction_enabled\":" << (p.correction_enabled ? 1 : 0)
         << "}\n";
    if (p.coverage_accepted) {
      file << "{\"sequence\":" << sequence.fetch_add(1)
           << ",\"event\":\"coverage_accepted\",\"frame\":" << frame
           << ",\"packet\":" << packet << ",\"guest_rect\":["
           << p.covered_rect[0] << ',' << p.covered_rect[1] << ','
           << p.covered_rect[2] << ',' << p.covered_rect[3]
           << "],\"mapped_rect\":[" << p.mapped_rect[0] << ','
           << p.mapped_rect[1] << ',' << p.mapped_rect[2] << ','
           << p.mapped_rect[3] << "],\"packed\":" << p.packed << "}\n";
    }
    file.flush();
  }
};
Hud03ProbeLog g_hud03_probe_log;

// The display that the game is on, or the main one before it has a window.
std::atomic<HWND> game_window{nullptr};
bool DisplayOf(HWND window, MONITORINFOEXW &info) {
  const HMONITOR monitor = window ? MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY)
                                  : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
  info = {};
  info.cbSize = sizeof(info);
  return GetMonitorInfoW(monitor, &info);
}
std::pair<uint32_t, uint32_t> DisplaySize() {
  MONITORINFOEXW info;
  if (!DisplayOf(game_window, info))
    return {Width, Height};
  return {uint32_t(std::max(1L, info.rcMonitor.right - info.rcMonitor.left)),
          uint32_t(std::max(1L, info.rcMonitor.bottom - info.rcMonitor.top))};
}
// The size to render with, for one that was chosen. 0 is that of the display.
std::pair<uint32_t, uint32_t> PictureSize(uint32_t width, uint32_t height) {
  if (!width || !height)
    std::tie(width, height) = DisplaySize();
  std::tie(width, height) = FitShape(width, height, picture_aspect);
  const double factor =
      std::min({1.0, 4.0 * Width / width, 4.0 * Height / height});
  return {std::max(Width / 4, uint32_t(std::lround(width * factor))),
          std::max(Height / 4, uint32_t(std::lround(height * factor)))};
}
// The size that was chosen, width and height, and whether it or the shape is new. The
// renderer looks at the end of a frame.
std::atomic<uint64_t> requested_size{0};
std::atomic<bool> size_requested{false};
struct Renderer {
  VideoMemoryTrace memory_trace;
  ironman::d3d12::Helpers helpers;
  NativeTextureHeaps texture_heaps;
  NativeTextureHeaps texture_upload_heaps{D3D12_HEAP_TYPE_UPLOAD};
  ComPtr<ID3D12Device> device;
  ComPtr<ID3D12CommandQueue> queue;
  ComPtr<IDXGISwapChain3> swap;
  ComPtr<ID3D12DescriptorHeap> rtv, dsv;
  ComPtr<ID3D12RootSignature> root;
  ComPtr<ID3D12GraphicsCommandList> list;
  // What the frame that is recorded changed so far, in case it is lost.
  struct Undo {
    std::shared_ptr<CachedResource> resource;
    D3D12_RESOURCE_STATES state;
    ComPtr<ID3D12Resource> upload;
  };
  std::vector<Undo> undo;
  std::vector<std::shared_ptr<ColorTarget>> undo_colors;
  std::vector<ComPtr<ID3D12GraphicsCommandList>> spare_lists;  // Of the recording thread.
  uint32_t lost_in_row = 0, lost_frames = 0, rejected_notes = 0;
  ComPtr<ID3D12Fence> fence;
  ComPtr<ID3D12QueryHeap> queries;
  ComPtr<ID3D12Resource> times;
  uint64_t *ticks = nullptr;
  ComPtr<ID3D12Resource> unused_uav;
  ComPtr<ID3D12Resource> buffer_arena, buffer_staging;
  ResourceReclaimer reclaimer;
  FrameDescriptorCache<4096> worker_sampler_tables;
  FrameDescriptorCache<262144> worker_texture_tables;
  FrameDescriptorCache<262144> worker_constant_blocks;
  NativePipelineCache pipeline_cache;
  ProgressWindow progress_window;
  NativePsoWorkers pso_workers;
  std::unordered_map<uint64_t, NativePsoWorkers::Future> pending_pipelines;
  uint8_t *buffer_mapped = nullptr;


  // A frame can need 160 MiB with all the scenery drawn, and what it replaces is
  // free only when the GPU is done with it, a few frames later.
  // For the meshes, once on the graphics card and once to upload them. Levels with 12000 draws
  // had 57 MiB in use at most.
  static constexpr uint64_t ArenaSize = 256ull * 1024 * 1024;
  bool geometry_test = false;
  uint64_t geometry_waits = 0, geometry_skips = 0;
  uint64_t geometry_capacity = ArenaSize;
  ironman::GeometryArena geometry_arena{ArenaSize};
  static uint32_t TargetHeight(uint32_t pitch) {
    // Shadow surfaces use a 320-pixel pitch for a 256-row viewport, and with a
    // higher shadow resolution 560 for 512 rows or 1040 for 1024 rows. Small
    // post-process targets still need the existing 128-row minimum capacity.
    if (pitch == LargestShadowPitch)
      return pitch;
    return pitch >= 640 ? Height : std::max(128u, pitch);
  }
  static constexpr uint32_t LargestShadowPitch = 1040;
  static bool IsShadowPitch(uint32_t pitch) {
    return pitch <= 320 || pitch == 560 || pitch == LargestShadowPitch;
  }
  ComPtr<ID3DBlob> rectangle_gs;
  ComPtr<ID3D12RootSignature> resolve_root;
  ComPtr<ID3D12PipelineState> resolve_depth_pipeline, resolve_color_pipeline,
      resolve_depth_samples_pipeline;
  ComPtr<ID3D12PipelineState> presentation_pipeline;
  // Settings > HDR Settings, see hdr.h. All of it belongs to the recording thread.
  static constexpr DXGI_FORMAT kHdrFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
  ComPtr<ID3D12RootSignature> hdr_root;
  ComPtr<ID3D12PipelineState> hdr_pipeline;
  ComPtr<ID3D12Resource> hdr_scene;  // The picture before the HUD, only while it is on.
  ComPtr<IDXGIFactory1> hdr_factory;
  ironman::d3d12::DisplayHdr hdr_display;
  bool hdr_on = false, hdr_refused = false;
  float hdr_described = 0;  // The peak that the display knows of.
  uint32_t hdr_checks = 0;
  ComPtr<ID3D12RootSignature> untile_root;
  ComPtr<ID3D12PipelineState> untile_pipeline;
  bool gpu_untile_enabled = true, verify_untile = false;
  ironman_trace::Stream untile_validation;
  std::array<ComPtr<ID3DBlob>, 2> point_gs;
  std::array<Frame, 3> frames;
  // The lasting texture tables in the heap of each frame. What a table holds is
  // described in full by its key, so nothing has to be taken out of date.
  struct ViewIdentity {
    uint64_t view = 0;
    uint32_t swizzle = 0, dimension = 0, format = 0, layers = 0;
  };
  static_assert(sizeof(ViewIdentity) == 24);
  // An image of the scene that is another one after the size of that changed. Almost all draws
  // read one, and only that place in their tables is written again.
  struct MovingView {
    uint64_t now = 0, frame = 0;  // The image that the tables have, and when they were used.
    std::vector<std::pair<uint32_t, ViewIdentity>> places;
  };
  struct ViewTables {
    FrameDescriptorCache<131072> cache;
    uint32_t end = DescriptorCount;
    std::unordered_map<uint64_t, MovingView> moving;
  };
  std::array<ViewTables, 3> view_tables;
  std::vector<ViewIdentity> view_identity;
  std::atomic<uint64_t> next_view_id{0};
  HANDLE event = nullptr;
  uint64_t frame = 1, next_fence = 1, frequency = 0, last_gpu_frame = 0;
  uint32_t rtv_step = 0, dsv_step = 0, view_step = 0, sampler_step = 0;
  std::filesystem::path output;
  ironman_trace::Stream csv, resources, hook_log, shader_log;
  ironman_trace::Stream camera_constants;
  ironman_trace::Stream texture_trace;
  std::mutex texture_trace_mutex;
  ironman_trace::Stream timeline, cpu_profile;
  ironman_trace::Stream snapshot_log;
  std::unordered_set<uint64_t> snapshot_chunks;
  uint64_t snapshot_frame = 0, snapshot_bytes = 0;
  bool snapshot_key_down = false, snapshot_truncated = false,
       snapshot_enabled = false;
  // Bytecode cache for the IRONMAN_DUMP_DRAWS / F10 radar+shadow shader dump.
  std::unordered_map<uint64_t, std::vector<uint8_t>> dump_shader_vs,
      dump_shader_ps;
  std::string SnapshotBytes(const void *data, size_t size) {
    if (!data || !size)
      return {};
    const uint64_t hash = Mix(Hash(data, size), size);
    const std::string name =
        std::to_string(hash) + "-" + std::to_string(size) + ".bin";
    if (snapshot_chunks.contains(hash))
      return name;
    if (snapshot_bytes + size > (24ull << 20)) {
      snapshot_truncated = true;
      return {};
    }
    snapshot_bytes += size;
    snapshot_chunks.insert(hash);
    ironman_trace::Stream file;
    file.open(output / ("manual-frame-" + std::to_string(snapshot_frame)) /
                  name,
              std::ios::binary);
    file.write(static_cast<const char *>(data), std::streamsize(size));
    file.close();
    return name;
  }
  void SnapshotDraw(const NativeIronManDraw &in, Draw &draw) {
    if (frame != snapshot_frame)
      return;
    const auto control = in.registers->Get<xenos::reg::RB_DEPTHCONTROL>();
    if (!in.ps ||
        (control.z_enable && control.zfunc != xenos::CompareFunction::kAlways))
      return;
    draw.snapshot_capture = true;
    const auto &r = *in.registers;
    const uint32_t state[] = {r.Get<xenos::reg::PA_SU_SC_MODE_CNTL>().value,
                              control.value,
                              r.Get<xenos::reg::RB_STENCILREFMASK>().value,
                              r.Get<xenos::reg::RB_COLOR_MASK>().value,
                              r.Get<xenos::reg::RB_COLORCONTROL>().value,
                              r.values[uint32_t(xenos::Register::RB_ALPHA_REF)],
                              r.Get<xenos::reg::PA_CL_VTE_CNTL>().value,
                              r.Get<xenos::reg::PA_CL_CLIP_CNTL>().value,
                              r.Get<xenos::reg::SQ_PROGRAM_CNTL>().value,
                              r.Get<xenos::reg::SQ_CONTEXT_MISC>().value,
                              r.Get<xenos::reg::RB_SURFACE_INFO>().value,
                              r.Get<xenos::reg::RB_COLOR_INFO>().value,
                              r.Get<xenos::reg::RB_BLENDCONTROL>().value,
                              r.Get<xenos::reg::PA_SC_WINDOW_OFFSET>().value};
    snapshot_log
        << "{\"packet\":" << guest_draws << ",\"vs\":" << in.vs_key
        << ",\"ps\":" << in.ps_key << ",\"pso_key\":" << draw.pipeline_key
        << ",\"rectangle\":" << in.rectangle << ",\"point\":" << in.point
        << ",\"direct_particle\":" << in.direct_particle << ",\"state_u32\":\""
        << SnapshotBytes(state, sizeof(state)) << "\",\"viewport\":\""
        << SnapshotBytes(&draw.viewport, sizeof(draw.viewport))
        << "\",\"scissor\":\""
        << SnapshotBytes(&draw.scissor, sizeof(draw.scissor))
        << "\",\"vs_dxbc\":\"" << SnapshotBytes(in.vs->data(), in.vs->size())
        << "\",\"ps_dxbc\":\"" << SnapshotBytes(in.ps->data(), in.ps->size())
        << "\",\"gs_dxbc\":\""
        << (in.rectangle ? SnapshotBytes(rectangle_gs->GetBufferPointer(),
                                         rectangle_gs->GetBufferSize())
            : in.point
                ? SnapshotBytes(point_gs[in.point_size]->GetBufferPointer(),
                                point_gs[in.point_size]->GetBufferSize())
                : std::string{})
        << "\",\"indices_u32\":\""
        << SnapshotBytes(in.indices.data(), in.indices.size_bytes())
        << "\",\"native_vertices\":\""
        << SnapshotBytes(buffer_mapped + draw.vertices->offset +
                             draw.vertex_offset,
                         draw.vertices->size - draw.vertex_offset)
        << "\",\"samplers\":\""
        << SnapshotBytes(draw.samplers.data(),
                         draw.samplers.size() * sizeof(D3D12_SAMPLER_DESC))
        << "\",\"blend_constant\":\""
        << SnapshotBytes(draw.blend, sizeof(draw.blend))
        << "\",\"constants\":[";
    for (unsigned i = 0; i < 6; ++i) {
      if (i)
        snapshot_log << ',';
      snapshot_log << '\"'
                   << SnapshotBytes(draw.constants[i].data(),
                                    draw.constants[i].size())
                   << '\"';
    }
    snapshot_log << "],\"streams\":[";
    for (size_t i = 0; i < in.streams.size(); ++i) {
      const auto &s = in.streams[i];
      if (i)
        snapshot_log << ',';
      snapshot_log << "{\"fetch\":" << s.fetch << ",\"address\":" << s.address
                   << ",\"bytes\":" << s.size << '}';
    }
    snapshot_log << "],\"textures\":[";
    for (size_t i = 0; i < in.textures.size(); ++i) {
      const auto &t = in.textures[i];
      const auto &r = draw.textures[i];
      if (i)
        snapshot_log << ',';
      snapshot_log << "{\"fetch\":" << t.binding.fetch_constant
                   << ",\"signed\":" << t.binding.is_signed
                   << ",\"dimension\":" << uint32_t(t.binding.dimension)
                   << ",\"descriptor\":\""
                   << SnapshotBytes(&t.fetch, sizeof(t.fetch))
                   << "\",\"native_resolve\":" << (r && r->native_resolve)
                   << ",\"host_swizzle\":" << draw.swizzles[i]
                   << ",\"physical_begin\":" << (r ? r->physical_begin : 0)
                   << ",\"raw_guest_bytes\":\""
                   << (r && r->native_resolve ? std::string{}
                                              : SnapshotBytes(t.data, t.size))
                   << "\"}";
    }
    snapshot_log << "]}\n";
  }
  std::array<double, 10> cpu_metrics{};
  Clock::time_point previous_present{}, idle_start{};
  double previous_cpu = 0, idle_ms = 0, previous_native_ms = 0,
         previous_gc_ms = 0;
  std::unordered_map<uint64_t, std::shared_ptr<CachedResource>> buffers,
      textures;
  // With what has to be the same to use one again. There can be thousands, and only those
  // have to be looked at.
  struct PooledTexture {
    uint64_t shape = 0;
    std::shared_ptr<CachedResource> texture;
  };
  std::vector<PooledTexture> texture_pool;
  // Memory for the constants of a frame, made ahead. All three frames come to have as much.
  struct ConstantMemory {
    ComPtr<ID3D12Resource> buffer;
    uint8_t *mapped = nullptr;
    uint64_t size = 0;
  };
  std::mutex constant_lock;
  std::vector<ConstantMemory> constant_spare;
  uint64_t constant_goal = uint64_t(4) << 20;
  struct TextureFrameEntry {
    std::shared_ptr<CachedResource> resource;
    uint64_t epoch;
  };
  std::unordered_map<uint64_t, TextureFrameEntry> frame_textures;
  struct TextureVersion {
    uint64_t version;
    std::shared_ptr<CachedResource> resource;
  };
  std::unordered_map<uint64_t, TextureVersion> texture_versions;
  // Vertices are also compared with guest memory, since a page version can miss
  // a write. A mesh that did not change in many frames is not compared in each
  // of its draws. Dynamic vertices never get there. See mesh_check.h.
  struct BufferVersion : TextureVersion {
    uint64_t region_epoch = 0;
    ironman::d3d12::MeshCheck check;
  };
  std::unordered_map<uint64_t, BufferVersion> buffer_versions;
  std::unordered_map<uint64_t, ComPtr<ID3D12PipelineState>> pipelines;
  struct PipelineSlot {
    uint64_t key = 0;
    ID3D12PipelineState *pipeline = nullptr;
  };
  std::array<PipelineSlot, 256> pipeline_slots{};
  std::unordered_set<uint64_t> observed, frame_buffers, texture_views;
  std::map<uint32_t, uint64_t> primitive_counts;
  // ---- Anti-aliasing ----
  Antialiasing antialiasing;
  // Sharpens the finished picture with upscaling, which has another size than the scene.
  Antialiasing finishing;
  Upscaler upscaler;
  bool upscaling = false;      // Whether scenes are smaller, with the settings of now,
  bool scene_is_small = false;  // and whether that of this frame is, on the thread of the draws.
  float applied_upscaling = 1;
  ironman::d3d12::AutoScale auto_scale;
  float applied_rate = 0;  // Of Auto, or 0.
  uint64_t last_texture_misses = 0;  // Of the last frame. Many come with a level.
  // When the scene last came back after a loading screen, see ApplyAutoScale.
  uint64_t seen_composite = 0, scene_back = 0;
  float room_scale = 1;    // The scale that the images of the scene have room for.
  // What the graphics card was done with, for that: the time and the scale.
  std::mutex done_lock;
  std::vector<std::pair<ironman::d3d12::AutoScale::Frame, float>> done_frames;
  double last_queue_wait = 0;  // How long this thread waited for the one that records.
  Clock::time_point last_frame_end{};
  Clock::time_point last_upscaled{};
  std::shared_ptr<ColorTarget> upscaled_target;
  ComPtr<IDXGIAdapter3> memory_adapter;
  // What the settings asked for when it was last applied, and the samples that came of it.
  uint32_t applied_smoothing = 0, applied_samples = 1, samples = 1;
  float applied_sharpening = 0;
  uint32_t applied_rays = 0;
  GpuTimes gpu_times;
  Surfaces surfaces;
  Unlit unlit;
  RayTracing ray_tracing;
  Lamps lamps;
  PathTracing path_tracing;
  WideScene wide_scene;
  uint64_t wide_drawn = 0;  // The last frame whose scene, and not only its shadows, was drawn to.
  Paint paint;
  // Of the frame that is being recorded, each for a part of its draws.
  std::array<ironman::d3d12::ConstantStore, 8> dark_constants;
  uint64_t keep_serial = 0;  // One more with each frame that is recorded.
  bool applied_lamps = false;
  Clock::time_point lamps_time{};
  // The last frame that had a finished scene. The one after it most likely has one too.
  uint64_t composite_frame = 0;
  bool wide_failed = false;  // See SetWide.
  uint64_t plain_frame = 0;  // See UnlitOf.
  double plain_left = 0;     // In milliseconds.
  uint64_t scene_frames = 0;  // How many there were with a scene, one after the other.
  std::array<float, 2> scene_jitter{};
  struct StreamPipeline {
    NativePsoWorkers::Future pending;
    ComPtr<ID3D12PipelineState> pipeline;
  };
  std::unordered_map<uint64_t, StreamPipeline> stream_pipelines, cutout_pipelines, shine_pipelines,
      mirror_pipelines, unlit_pipelines, paint_pipelines;
  // Of the recording thread: the last ones that were known.
  std::array<float, 3> held_sun{}, held_exposure{};
  // From below, above and the sun, for View.
  std::array<std::array<float, 3>, 3> held_light{};
  bool light_known = false;
  struct MeshContent {
    uint64_t content = 0, frame = 0;
    uint32_t changes = 0;
  };
  std::unordered_map<uint64_t, MeshContent> mesh_contents;
  ironman::d3d12::SceneHistory scene_history;  // Of the recording thread.
  struct ScenePlan {
    size_t composite = SIZE_MAX;  // The command that finishes the scene,
    size_t end = SIZE_MAX;        // and the first one after the last draw in the scene.
    std::shared_ptr<DepthTarget> depth;
    std::optional<ironman::d3d12::Matrix> motion;
    ironman::d3d12::Lens lens;
    std::vector<Antialiasing::Object> objects;
    uint64_t constant_bytes = 0;
    size_t rays_at = SIZE_MAX;    // The first command after everything that rays can hit.
    size_t shine_at = SIZE_MAX;   // The same, and after the water.
    size_t sun_at = SIZE_MAX;     // The copy of the shadow mask, for all materials.
    CachedResource *sun_depth = nullptr;
    ColorTarget *sun_mask = nullptr;
    std::vector<RayTracing::Model> models;
    struct Cutout {
      size_t draw;
      std::array<float, 16> to_sun;  // From the model to the last of the maps.
    };
    std::vector<Cutout> cutouts;
    struct Shiny {
      size_t draw;
      RayTracing::ShineObject object;
    };
    std::vector<Shiny> shiny;
    struct Mirrored {
      size_t draw;
      std::array<float, 16> to_screen;     // Of the image in the water.
      std::optional<std::array<float, 3>> eye;  // Of its camera, from the model.
    };
    std::vector<Mirrored> mirrored;
    std::vector<Paint::Job> painted;
    std::vector<size_t> plain;  // The draws for unlit.h, of so many solid ones.
    size_t solid = 0;
    RayTracing::Mirror mirror;
    std::array<float, 3> exposure{1, 1, 1};
    std::array<double, 3> eye{};  // For the lights of lamps.h.
    RayTracing::View view;
    RayTracing::Plan rays;
    const Draw *reference = nullptr;
  };
  DrawList draws;
  ironman::d3d12::ConstantStore constant_store;
  struct Command {
    size_t draw = SIZE_MAX;
    uint32_t guest_packet = 0;
    std::optional<edram::Surface> copy_source_surface;
    std::optional<edram::Surface> depth_clear_surface;
    xenos::MSAASamples color_samples = xenos::MSAASamples::k1X;
    uint32_t copy_dest_base = 0;
    std::shared_ptr<CachedResource> resolve;
    bool clear_color = false, clear_depth = false;
    float color[4]{};
    float depth = 1;
    uint32_t depth_clear_stencil = 0;
    std::shared_ptr<DepthTarget> depth_target;
    std::shared_ptr<ColorTarget> color_target;
    // The same one of the small scene. The title clears it for the next frame too.
    std::shared_ptr<ColorTarget> color_twin;
    std::shared_ptr<DepthTarget> depth_source;
    std::shared_ptr<CachedResource> previous;
    std::shared_ptr<CachedResource> crop_source;
    uint32_t sx = 0, sy = 0, dx = 0, dy = 0, width = 0, height = 0;
    edram::Rect clear_region{};
    float exposure = 1;
    bool clear_sparse = false;
  };
  std::vector<Command> commands;
  std::vector<size_t> uniform_depth_candidates;
  std::vector<size_t> hud03_candidates;
  struct FrameJob {
    DrawList draws;
    ironman::d3d12::ConstantStore constants;
    std::vector<Command> commands;
    std::vector<size_t> uniform_depth_candidates;
    std::vector<size_t> hud03_candidates;
    std::shared_ptr<CachedResource> front;
    std::shared_ptr<ColorTarget> main;
    uint64_t number = 0;
    bool capture = false, audit = false, snapshot = false, capture_bindings = false;
    std::string csv_prefix, csv_suffix;
    std::array<uint64_t, 5> geometry_stats{};
    std::array<float, 2> jitter{};
    float scene_scale = 0;                  // See Frame.
    uint32_t scene_width = 0, scene_height = 0;
    bool scene_size = false;                // Whether the scene is small,
    std::shared_ptr<ColorTarget> upscaled;  // and what it is made large in.
    std::array<std::array<float, 4>, 256> gamma{};
  } job;
  // One prepared frame may be in flight on the recording thread.
  // Release/acquire publication owns every CPU packet and referenced resource,
  // never guest spans.
  std::atomic<unsigned> submit_state{
      0}; // idle, queued/working, completed, stop
  std::thread submit_worker;
  std::exception_ptr submit_error;
  bool async_submit = true;
  uint64_t render_frame = 0;
  ironman_trace::Stream worker_profile, queue_profile;
  std::unordered_map<uint32_t, std::shared_ptr<CachedResource>> resolved_images;
  uint64_t resolve_generation = 0;
  std::vector<std::shared_ptr<CachedResource>> resolve_pool;
  std::unordered_map<uint64_t, std::shared_ptr<NativeImageBacking>>
      native_images;
  struct SparseAtlas {
    uint64_t identity = 0, last_frame = 0;
    uint32_t width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    std::shared_ptr<CachedResource> base_snapshot;
    std::unordered_map<uint64_t, std::shared_ptr<CachedResource>> tiles;
  };
  std::unordered_map<uint64_t, SparseAtlas> sparse_atlases;
  uint64_t sparse_sequence = 0;
  uint64_t resolve_pool_budget = 128ull * 1024 * 1024;
  uint64_t title_pool_budget = resolve_pool_budget;  // At 1280x720.
  HWND output_window = nullptr;
  uint32_t output_width = Width, output_height = Height;
  std::unordered_map<uint64_t, std::shared_ptr<CachedResource>> cropped_images;
  std::unordered_map<uint64_t, std::shared_ptr<DepthTarget>> depth_targets;
  std::unordered_map<uint64_t, std::shared_ptr<ColorTarget>> color_targets;
  std::shared_ptr<ColorTarget> last_main_color;
  ironman_trace::Stream target_log;
  ironman_trace::Stream audit_log;
  // Read-only producer-to-consumer diagnostics (IRONMAN_PTC_TRACE=1). All
  // ptc_* events and the seq field on the targeted 1440/160 resolve events go
  // to target_log, which is only written from the single guest packet-
  // processing thread (Add/Resolve/GetTexture). ptc_seq is a monotonic
  // CPU-side event-order counter incremented once per emitted diagnostic
  // event; it is not a guest packet counter and does not indicate GPU
  // completion.
  bool ptc_trace = false;
  uint64_t ptc_seq = 0;
  // Opt-in (IRONMAN_F10_TARGET_INPUTS=1): narrow the F10 GPU-input readbacks
  // to the black-polygon consumer draw (VS 10741307512514386394, PS
  // 15764042926804656159) and its native-resolved 160x160 RGBA8 textures, so
  // unrelated snapshot draws cannot exhaust the readback budget first.
  // Diagnostic-only; unset leaves default F10 behavior unchanged.
  bool f10_target_inputs = false;
  // Opt-in (IRONMAN_NATIVE_SUPPRESS_BC1_PRODUCER=1): skip submission of the
  // black-polygon producer draw identified in Add() by shader keys + zero
  // 32x32 BC1 at 0x171F2000 + EDRAM base 1440 + pitch 160. Reversible
  // causality test; unset leaves rendering unchanged.
  bool suppress_bc1_producer = false;
  bool audit = false, no_depth = false, no_cull = false;
  bool suppress_reticle = false;
  std::atomic<uint64_t> suppress_reticle_count{0};
  // Opt-in draw-range isolation diagnostic: suppress draws whose guest packet
  // falls in [skip_packet_start, skip_packet_end] across consecutive frames
  // starting at skip_frame_start. Requires explicit enabled flag.
  bool skip_range_enabled = false;
  uint32_t skip_frame_start = 0, skip_packet_start = 0, skip_packet_end = 0;
  bool alias_clears = true;
  bool texture_probe = false;
  bool hud_alias_clear = true;
  bool hud_alias_probe = false;
  bool hud03_probe = false;
  bool hud03_alias_clear = true;
  bool hud03_radar_readback = false;
  bool camera_probe = false;
  bool combat_capture = false;
  uint32_t capture_interval = 0;
  uint32_t capture_first = 0, capture_count = 0;
  uint32_t ui_readback_width = 320, ui_readback_height = 32;
  uint32_t capture_once = 0;
  bool metadata = false;
  bool AuditFrame() const { return audit && frame >= 1200 && frame % 600 == 0; }
  uint32_t offscreen_draws = 0, native_depth_resolves = 0,
           native_color_conversions = 0;
  uint32_t alias_invalidations = 0;
  uint32_t last_color_base = UINT32_MAX, last_depth_base = UINT32_MAX,
           native_color_resolves = 0;
  struct StreamRange {
    uint32_t address, size;
    std::shared_ptr<CachedResource> resource;
    uint64_t version = 0;
  };
  std::vector<StreamRange> frame_streams;
  std::array<uint32_t, 8> skipped{};
  uint32_t guest_draws = 0, indexed_draws = 0, buffer_hits = 0,
           buffer_misses = 0, texture_hits = 0, texture_misses = 0,
           unsupported_textures = 0;
  uint64_t reticle_colorkey_count = 0;
  uint64_t index_count = 0, upload_bytes = 0;
  double prepare_ms = 0, translation_ms = 0, cache_ms = 0, last_gpu = -1,
         pso_ms = 0;
  double buffer_cpu_ms = 0, texture_cpu_ms = 0;
  uint64_t hash_bytes = 0, compare_bytes = 0;
  uint64_t buffer_version_hits = 0;
  bool buffer_watch = true;
  double texture_decode_ms = 0, texture_allocate_ms = 0;
  std::atomic<bool> initialized = false;

  bool Capture() const {
    if (capture_once && frame == capture_once)
      return true;
    if (AuditFrame())
      return true;
    return capture_interval && (frame == 1 || frame == 60 || frame == 300 ||
                                frame % capture_interval == 0);
  }
  bool CaptureWindow() const {
    return capture_count && frame >= capture_first &&
           frame - capture_first < capture_count;
  }
  // Why the display driver gave up, if it did.
  void DescribeRemoval(std::ostream &to) {
    const HRESULT reason = device ? device->GetDeviceRemovedReason() : S_OK;
    if (SUCCEEDED(reason))
      return;
    to << "removed HRESULT=" << uint32_t(reason) << '\n';
    ComPtr<ID3D12DeviceRemovedExtendedData> data;
    if (FAILED(device.As(&data)))
      return;
    D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT crumbs{};
    if (SUCCEEDED(data->GetAutoBreadcrumbsOutput(&crumbs)))
      for (auto *node = crumbs.pHeadAutoBreadcrumbNode; node; node = node->pNext) {
        const UINT count = node->BreadcrumbCount,
                   done = node->pLastBreadcrumbValue ? *node->pLastBreadcrumbValue : 0;
        if (done >= count)
          continue;
        to << "stopped at " << done << " of " << count << ':';
        for (UINT i = done > 40 ? done - 40 : 0; i < std::min(count, done + 20); ++i)
          to << (i == done ? " >" : " ") << uint32_t(node->pCommandHistory[i]);
        to << '\n';
      }
    D3D12_DRED_PAGE_FAULT_OUTPUT fault{};
    if (SUCCEEDED(data->GetPageFaultAllocationOutput(&fault))) {
      to << "fault at " << fault.PageFaultVA << '\n';
      for (auto *node = fault.pHeadRecentFreedAllocationNode; node; node = node->pNext)
        to << "freed " << uint32_t(node->AllocationType) << ' '
           << (node->ObjectNameA ? node->ObjectNameA : "") << '\n';
      for (auto *node = fault.pHeadExistingAllocationNode; node; node = node->pNext)
        to << "there " << uint32_t(node->AllocationType) << ' '
           << (node->ObjectNameA ? node->ObjectNameA : "") << '\n';
    }
  }
  void Fail(const char *stage, const char *error, uint64_t failed_frame,
            uint32_t packet) noexcept {
    if (renderer_failed.exchange(true))
      return;
    std::fprintf(stderr, "NATIVE_FATAL %s: %s\n", stage, error);
    try {
      std::ofstream record(output / "native-fatal.txt");
      record << "stage=" << stage << " frame=" << failed_frame
             << " packet=" << packet << '\n' << error << '\n';
      DescribeRemoval(record);
    } catch (...) {
      // The original fatal error remains available on stderr.
    }
  }
  void Wait(uint64_t n) {
    if (n && fence->GetCompletedValue() < n) {
      Check(fence->SetEventOnCompletion(n, event), "Fence event");
      if (WaitForSingleObject(event, 15000) != WAIT_OBJECT_0)
        throw std::runtime_error("Native fence timeout");
    }
  }
  bool WindowSize(uint32_t &width, uint32_t &height) const {
    RECT client{};
    if (!GetClientRect(output_window, &client) || client.right <= 0 ||
        client.bottom <= 0)
      return false;
    width = uint32_t(client.right);
    height = uint32_t(client.bottom);
    return true;
  }
  // What puts the finished picture on the screen, for a display with HDR or without it.
  void MakePresentation(bool hdr) {
      // Both the resolved front image and the main-target fallback use this
      // pixel grid and tone-transfer contract.
      constexpr char presentation_vs[] = R"hlsl(
float4 main(uint vertex : SV_VertexID) : SV_Position {
  // The first three corners of a quad twice the viewport size cover it
  // without a diagonal inside the pixel grid. Positive clip Y is the top.
  uint2 corner = uint2(vertex >> 1, vertex) & 1u;
  float2 clip = float2(-1, 1) + float2(corner) * float2(4, -4);
  return float4(clip, 0, 1);
}
)hlsl";
      constexpr char presentation_common[] = R"hlsl(
cbuffer ToneSettings : register(b1) {
  float lift;
  float roll;
  float exposure;
  float gamma_enabled;
  float4 gamma[256];
  float4 output_rect;   // Left, top, width and height in output pixels.
  float2 source_size;   // Texels shown.
  float inverse_brightness;
  float unused;
  float paper_nits;     // The rest is for HDR, see hdr.h.
  float peak_nits;
  float hud_nits;
  float shadows;        // From 0 to 1. A half leaves them as they are.
  uint scene_known;
};
Texture2D<float4> source : register(t1);

// Averages the source area under one output pixel. The area is never smaller
// than one texel, so this is exact at 1:1, bilinear when enlarging and an
// area average when reducing.
float4 SampleSource(Texture2D<float4> image, float2 position) {
  float2 ratio = source_size / output_rect.zw;
  float2 center = (position - output_rect.xy) * ratio;
  float2 extent = max(ratio, 1.0);
  float2 low = center - extent * 0.5, high = center + extent * 0.5;
  int2 first = int2(floor(low + 0.0005)), last = int2(ceil(high - 0.0005)) - 1;
  // The title leaves the outer column on both sides black. A television hid
  // it. Repeat the column beside it.
  int2 border = int2(ceil(source_size.x * (1.5 / 1280.0) - 0.5), 0);
  int2 limit = int2(source_size) - 1 - border;
  float4 sum = 0;
  float total = 0;
  [loop] for (int y = first.y; y <= last.y; ++y) {
    float wy = min(high.y, y + 1.0) - max(low.y, float(y));
    [loop] for (int x = first.x; x <= last.x; ++x) {
      float weight = wy * (min(high.x, x + 1.0) - max(low.x, float(x)));
      sum += image.Load(int3(clamp(int2(x, y), border, limit), 0)) * weight;
      total += weight;
    }
  }
  return sum / total;
}

float3 Finish(float3 color) {
  return inverse_brightness == 1.0 ? color
                                   : pow(saturate(color), inverse_brightness);
}

float TransferChannel(float intensity) {
  float power = pow(max(0.0, intensity), lift);
  float shoulder = 1.0 + power * roll;
  float compressed = power / shoulder;
  return saturate(compressed * exposure);
}

// As a display without HDR gets it.
float3 Display(float4 color) {
  if (gamma_enabled < -0.5)
    return Finish(color.rgb);
  if (gamma_enabled > 0.5) {
    // Filtered colors fall between the title's 256 gamma entries.
    float3 s = saturate(color.rgb) * 255.0;
    uint3 a = (uint3)floor(s + 0.0005), b = min(a + 1, 255);
    float3 t = saturate(s - float3(a));
    float3 low = float3(gamma[a.r].r, gamma[a.g].g, gamma[a.b].b);
    float3 high = float3(gamma[b.r].r, gamma[b.g].g, gamma[b.b].b);
    return Finish(lerp(low, high, t));
  }
  return Finish(float3(TransferChannel(color.r), TransferChannel(color.g),
                       TransferChannel(color.b)));
}
)hlsl";
      constexpr char presentation_ps[] = R"hlsl(
float4 main(float4 position : SV_Position) : SV_Target {
  float4 color = SampleSource(source, position.xy);
  return float4(Display(color), max(0.0, color.a));
}
)hlsl";
      const std::string code = hdr ? std::string(presentation_common) + ironman::d3d12::kHdrSignal +
                                         ironman::d3d12::kHdrPS
                                   : std::string(presentation_common) + presentation_ps;
      ComPtr<ID3DBlob> vertex, pixel, error;
      if (hdr) {
        const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 1, 0, 0};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 1;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = {1, &range};
        D3D12_ROOT_SIGNATURE_DESC desc{};
        desc.NumParameters = 2;
        desc.pParameters = params;
        ComPtr<ID3DBlob> blob;
        Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error),
              "HDR root serialization");
        Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&hdr_root)),
              "HDR root");
      }
      Check(D3DCompile(presentation_vs, sizeof(presentation_vs) - 1, nullptr,
                       nullptr, nullptr, "main", "vs_5_0",
                       D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vertex, &error),
            "Presentation vertex shader");
      const HRESULT compiled = D3DCompile(code.data(), code.size(), nullptr,
                                          nullptr, nullptr, "main", "ps_5_0",
                                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &pixel, &error);
      if (FAILED(compiled) && error)
        throw std::runtime_error(
            "Presentation shader: " +
            std::string(static_cast<const char *>(error->GetBufferPointer()),
                        error->GetBufferSize()));
      Check(compiled, "Title gamma presentation shader");
      D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
      p.pRootSignature = hdr ? hdr_root.Get() : root.Get();
      p.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
      p.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
      p.SampleMask = UINT_MAX;
      p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      p.RasterizerState.DepthClipEnable = TRUE;
      p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
      p.DepthStencilState.FrontFace = {
          D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
          D3D12_COMPARISON_FUNC_ALWAYS};
      p.DepthStencilState.BackFace = p.DepthStencilState.FrontFace;
      auto &b = p.BlendState.RenderTarget[0];
      b.RenderTargetWriteMask = 15;
      b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE;
      b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ZERO;
      b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
      p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      p.NumRenderTargets = 1;
      p.RTVFormats[0] = hdr ? kHdrFormat : DXGI_FORMAT_R8G8B8A8_UNORM;
      p.SampleDesc.Count = 1;
      ComPtr<ID3D12PipelineState> &made = hdr ? hdr_pipeline : presentation_pipeline;
      Check(device->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&made)),
            "Title gamma presentation PSO");
  }
  // Whether the next picture is for HDR: the player wants it, and it is on in Windows.
  bool WantsHdr() {
    if (!video_options.hdr.load(std::memory_order_relaxed)) {
      hdr_display = {};
      hdr_factory.Reset();
      hdr_refused = false;
      return false;
    }
    // The factory knows when something about the displays has changed.
    if (!hdr_factory || (++hdr_checks % 30 == 0 && !hdr_factory->IsCurrent())) {
      if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(hdr_factory.ReleaseAndGetAddressOf()))))
        return false;
      hdr_display = ironman::d3d12::ReadDisplayHdr(output_window);
      hdr_refused = false;
    }
    return hdr_display.on && !hdr_refused;
  }
  float HdrPeak() const {
    float peak = video_options.hdr_peak.load(std::memory_order_relaxed);
    if (!(peak > 0))
      peak = hdr_display.most >= 100 ? hdr_display.most : 1000.0f;
    return std::clamp(peak, video_options.hdr_paper.load(std::memory_order_relaxed), 10000.0f);
  }
  // The display can go by this for what it can not show.
  void DescribeHdr() {
    const float peak = HdrPeak();
    if (!hdr_on || peak == hdr_described)
      return;
    hdr_described = peak;
    ComPtr<IDXGISwapChain4> newer;
    if (FAILED(swap.As(&newer)))
      return;
    DXGI_HDR_METADATA_HDR10 data{};
    data.RedPrimary[0] = 35400, data.RedPrimary[1] = 14600;
    data.GreenPrimary[0] = 8500, data.GreenPrimary[1] = 39850;
    data.BluePrimary[0] = 6550, data.BluePrimary[1] = 2300;
    data.WhitePoint[0] = 15635, data.WhitePoint[1] = 16450;
    data.MaxMasteringLuminance = UINT(peak);
    data.MinMasteringLuminance = 1;
    data.MaxContentLightLevel = UINT16(peak);
    data.MaxFrameAverageLightLevel =
        UINT16(video_options.hdr_paper.load(std::memory_order_relaxed));
    newer->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(data), &data);
  }
  // Recording thread only, before the frame takes a back buffer.
  void ResizeOutput() {
    uint32_t width = 0, height = 0;
    const bool hdr = WantsHdr();
    // The thread of the draws makes the scene for it from one of the next frames on.
    video_options.hdr_shown.store(hdr && hdr_on, std::memory_order_relaxed);
    if (!WindowSize(width, height))
      return;
    if (width == output_width && height == output_height && hdr == hdr_on) {
      DescribeHdr();
      return;
    }
    Wait(next_fence - 1);
    for (auto &f : frames)
      f.color.Reset();
    const auto change = [&](bool to_hdr) {
      Check(swap->ResizeBuffers(3, width, height,
                                to_hdr ? kHdrFormat : DXGI_FORMAT_R8G8B8A8_UNORM, 0),
            "Resize swapchain");
      const auto space = to_hdr ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020
                                : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
      UINT support = 0;
      return SUCCEEDED(swap->CheckColorSpaceSupport(space, &support)) &&
             (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) &&
             SUCCEEDED(swap->SetColorSpace1(space));
    };
    bool now_hdr = false;
    std::string why;
    if (hdr) {
      try {
        if (!hdr_pipeline)
          MakePresentation(true);
        now_hdr = change(true);
      } catch (const std::exception &e) {
        why = std::string(", ") + e.what();
      }
      hdr_refused = !now_hdr;
    }
    if (!now_hdr)
      change(false);
    if (now_hdr != hdr_on || hdr_refused)
      std::ofstream(output / "hdr.txt", std::ios::app)
          << (now_hdr ? "on" : hdr_refused ? "refused" : "off") << ", the display has "
          << hdr_display.most << " nits" << why << '\n';
    hdr_on = now_hdr;
    hdr_described = 0;
    if (!hdr_on)
      hdr_scene.Reset();
    DescribeHdr();
    for (unsigned i = 0; i < 3; ++i) {
      Check(swap->GetBuffer(i, IID_PPV_ARGS(&frames[i].color)), "Backbuffer");
      auto h = rtv->GetCPUDescriptorHandleForHeapStart();
      h.ptr += i * rtv_step;
      device->CreateRenderTargetView(frames[i].color.Get(), nullptr, h);
    }
    output_width = width;
    output_height = height;
    video_options.output_width = width;
    video_options.output_height = height;
  }
  void Init(HWND hwnd) {
    char path[32768]{};
    GetEnvironmentVariableA("IRONMAN_NATIVE_OUTPUT", path, sizeof(path));
    output = path[0] ? path : "ironman_capture";
    char metadata_option[8]{};
    GetEnvironmentVariableA("IRONMAN_NATIVE_METADATA", metadata_option,
                            sizeof(metadata_option));
    metadata = metadata_option[0] == '1';
    char combat_option[8]{};
    GetEnvironmentVariableA("IRONMAN_TEST_COMBAT", combat_option,
                            sizeof(combat_option));
    combat_capture = combat_option[0] == '1';
    char capture_option[16]{};
    GetEnvironmentVariableA("IRONMAN_NATIVE_CAPTURE_EVERY", capture_option,
                            sizeof(capture_option));
    capture_interval =
        uint32_t(std::min(36000ul, std::strtoul(capture_option, nullptr, 10)));
    std::memset(capture_option, 0, sizeof(capture_option));
    GetEnvironmentVariableA("IRONMAN_NATIVE_CAPTURE_FRAME", capture_option,
                            sizeof(capture_option));
    capture_once = uint32_t(std::strtoul(capture_option, nullptr, 10));
    char window[32]{};
    const auto window_length = GetEnvironmentVariableA(
        "IRONMAN_NATIVE_CAPTURE_WINDOW", window, sizeof(window));
    if (window_length && window_length < sizeof(window)) {
      const char *end = window + window_length;
      uint32_t first = 0, count = 0;
      const auto start = std::from_chars(window, end, first);
      if (start.ec == std::errc{} && first && start.ptr != end && *start.ptr == ':') {
        const auto length = std::from_chars(start.ptr + 1, end, count);
        if (length.ec == std::errc{} && length.ptr == end && count && count <= 32) {
          capture_first = first;
          capture_count = count;
        }
      }
    }
    char pool_option[16]{};
    if (GetEnvironmentVariableA("IRONMAN_NATIVE_RESOLVE_POOL_MIB", pool_option,
                                sizeof(pool_option)))
      resolve_pool_budget =
          uint64_t(
              std::clamp(std::strtoul(pool_option, nullptr, 10), 96ul, 768ul)) *
          1024 * 1024;
    title_pool_budget = resolve_pool_budget;
    SizePools();
    char watch_option[8]{};
    GetEnvironmentVariableA("IRONMAN_NATIVE_BUFFER_WATCH", watch_option,
                            sizeof(watch_option));
    buffer_watch = watch_option[0] != '0';
    char alias_option[8]{};
    GetEnvironmentVariableA("IRONMAN_NATIVE_ALIAS_CLEARS", alias_option,
                            sizeof(alias_option));
    alias_clears = alias_option[0] != '0';
    auto option = [](const char *name) {
      char value[8]{};
      GetEnvironmentVariableA(name, value, sizeof(value));
      return value[0] == '1';
    };
    audit = option("IRONMAN_NATIVE_AUDIT");
    // The pitch-80 HUD alias-clear correction is validated and enabled by
    // default; IRONMAN_NATIVE_HUD_ALIAS_CLEAR=0 restores the previous
    // behavior. BC1 producer suppression stays opt-in and disabled by default.
    {
      char hud_alias_option[8]{};
      GetEnvironmentVariableA("IRONMAN_NATIVE_HUD_ALIAS_CLEAR",
                              hud_alias_option, sizeof(hud_alias_option));
      hud_alias_clear = hud_alias_option[0] != '0';
    }
    // The HUD alias probe is diagnostic-only and opt-in, so normal gameplay
    // pays no logging or dedupe cost.
    hud_alias_probe = option("IRONMAN_NATIVE_HUD_ALIAS_PROBE");
    hud03_probe = option("IRONMAN_NATIVE_HUD03_PROBE");
    // The HUD-03 pitch-200 radar alias correction is gameplay-validated and
    // enabled by default; IRONMAN_NATIVE_HUD03_ALIAS_CLEAR=0 restores the
    // uncorrected behavior for regression testing.
    {
      char hud03_alias_option[8]{};
      GetEnvironmentVariableA("IRONMAN_NATIVE_HUD03_ALIAS_CLEAR",
                              hud03_alias_option, sizeof(hud03_alias_option));
      hud03_alias_clear = hud03_alias_option[0] != '0';
    }
    hud03_radar_readback = option("IRONMAN_NATIVE_HUD03_RADAR_READBACK");
    // Camera constant capture is diagnostic-only: it records the float4
    // constant-bank uploads so the guest view matrix can be identified and
    // measured without touching camera state.
    camera_probe = option("IRONMAN_CAMERA_PROBE");
    snapshot_enabled = option("IRONMAN_VISUAL_SNAPSHOT");
    if (snapshot_enabled) {
      char size[16]{};
      const auto length = GetEnvironmentVariableA("IRONMAN_NATIVE_UI_COPY_SIZE", size,
                                                  sizeof(size));
      if (length && length < sizeof(size)) {
        const auto end = size + length;
        uint32_t width{}, height{};
        const auto first = std::from_chars(size, end, width);
        if (first.ec == std::errc{} && first.ptr != end && *first.ptr == 'x') {
          const auto second = std::from_chars(first.ptr + 1, end, height);
          if (second.ec == std::errc{} && second.ptr == end && width && height) {
            ui_readback_width = width;
            ui_readback_height = height;
          }
        }
      }
    }
    no_depth = option("IRONMAN_NATIVE_NO_DEPTH");
    no_cull = option("IRONMAN_NATIVE_NO_CULL");
    suppress_reticle = option("IRONMAN_NATIVE_SUPPRESS_RETICLE");
    skip_range_enabled = option("IRONMAN_NATIVE_SKIP_RANGE");
    ptc_trace = option("IRONMAN_PTC_TRACE");
    texture_probe = option("IRONMAN_NATIVE_TEXTURE_PROBE") || ptc_trace;
    f10_target_inputs = option("IRONMAN_F10_TARGET_INPUTS");
    suppress_bc1_producer = option("IRONMAN_NATIVE_SUPPRESS_BC1_PRODUCER");
    {
      char skip_frame_opt[16]{}, skip_start_opt[16]{}, skip_end_opt[16]{};
      GetEnvironmentVariableA("IRONMAN_NATIVE_SKIP_FRAME", skip_frame_opt,
                              sizeof(skip_frame_opt));
      GetEnvironmentVariableA("IRONMAN_NATIVE_SKIP_PACKET_START",
                              skip_start_opt, sizeof(skip_start_opt));
      GetEnvironmentVariableA("IRONMAN_NATIVE_SKIP_PACKET_END", skip_end_opt,
                              sizeof(skip_end_opt));
      skip_frame_start =
          uint32_t(std::strtoul(skip_frame_opt, nullptr, 10));
      skip_packet_start =
          uint32_t(std::strtoul(skip_start_opt, nullptr, 10));
      skip_packet_end = uint32_t(std::strtoul(skip_end_opt, nullptr, 10));
    }
    std::filesystem::create_directories(output);
    if (hud_alias_probe) {
      g_hud_alias_probe_log.Open(output);
      g_hud_alias_probe_log.WriteInit(hud_alias_clear, alias_clears, no_depth,
                                      suppress_bc1_producer);
    }
    if (hud03_probe) {
      g_hud03_probe_log.Open(output);
      g_hud03_probe_log.WriteInit(hud03_alias_clear, hud03_radar_readback);
    }
    manual_telemetry.Open(output);
    csv.open(output / "frames.csv");
    resources.open(output / "resources.jsonl");
    hook_log.open(output / "hooks.jsonl");
    shader_log.open(output / "shaders.jsonl");
    texture_trace.open(output / "texture-cache.jsonl");
    target_log.open(output / "targets.jsonl");
    audit_log.open(output / "draw-audit.jsonl");
    if (camera_probe) {
      camera_constants.open(output / "camera-constants.csv");
      camera_constants << "frame,pc,bytes,values\n";
    }
    timeline.open(output / "timeline.csv");
    timeline
        << "frame,interval_ms,cp_cpu_ms,cp_idle_ms,previous_native_ms,previous_"
           "gc_ms,current_prepare_ms,frontend_remainder_ms,guest_update_ms,"
           "guest_render_ms,guest_swap_ms,guest_flush_ms,guest_havok_ms,guest_"
           "update_calls,"
           "guest_render_calls,guest_swap_calls,guest_flush_calls,guest_havok_"
           "calls,guest_update_cpu_ms,guest_render_cpu_ms,guest_swap_cpu_ms,"
           "guest_flush_cpu_ms,guest_havok_cpu_ms,test_seconds,test_phase,"
           "guest_tick\n";
    csv << "frame,guest_draws,indexed_draws,native_draws,indices,buffers,"
           "texture_views,buffer_hits,"
           "buffer_misses,texture_hits,texture_misses,unsupported_textures,"
           "unsupported_shader,"
           "unsupported_topology,invalid_geometry,skipped_resolves,offscreen_"
           "skips,vertex_cpu_ms,"
           "prepare_ms,translation_ms,cache_ms,pso_ms,upload_bytes,native_"
           "submit_ms,fence_wait_ms,"
           "present_ms,gpu_ms,gpu_source_frame,buffer_cpu_ms,texture_cpu_ms,"
           "hash_bytes,compare_"
           "bytes,native_color_resolves,buffer_version_hits,texture_decode_ms,"
           "texture_allocate_ms,offscreen_draws,native_depth_resolves,native_"
           "color_conversions,resolve_pool_mib,texture_pool_mib,resolved_views,"
           "alias_invalidations,empty_raster_draws,native_alias_clears,"
           "geometry_live_bytes,geometry_cursor_bytes,geometry_allocated_total,"
           "geometry_reused_total,geometry_retired_total\n";
    char debug_env[8]{};
    GetEnvironmentVariableA("IRONMAN_NATIVE_DEBUG", debug_env,
                            sizeof(debug_env));
    if (debug_env[0] == '1') {
      ComPtr<ID3D12Debug> debug;
      if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
        debug->EnableDebugLayer();
        std::fprintf(stderr, "NATIVE_DEBUG enabled\n");
      } else
        std::fprintf(stderr, "NATIVE_DEBUG unavailable\n");
    }
    ComPtr<IDXGIFactory6> factory;
    Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "DXGI factory");
    ComPtr<IDXGIAdapter1> adapter;
    std::string name;
    // For DescribeRemoval.
    ComPtr<ID3D12DeviceRemovedExtendedDataSettings> settings;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&settings)))) {
      settings->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    }
    for (UINT i = 0;
         factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
      DXGI_ADAPTER_DESC1 d{};
      adapter->GetDesc1(&d);
      if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
          SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                      IID_PPV_ARGS(&device)))) {
        for (wchar_t c : d.Description) {
          if (!c)
            break;
          name += c < 128 ? char(c) : '?';
        }
        break;
      }
      adapter.Reset();
    }
    if (!device)
      throw std::runtime_error("No hardware D3D12 device");
    memory_trace.Start(adapter.Get(), output);
    adapter.As(&memory_adapter);
    D3D12_COMMAND_QUEUE_DESC q{};
    Check(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)), "Queue");
    Check(queue->GetTimestampFrequency(&frequency), "Timestamp frequency");
    DXGI_SWAP_CHAIN_DESC1 sd{};
    output_window = hwnd;
    if (!WindowSize(output_width, output_height)) {
      output_width = Width;
      output_height = Height;
    }
    video_options.output_width = output_width;
    video_options.output_height = output_height;
    sd.Width = output_width;
    sd.Height = output_height;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferCount = 3;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> initial;
    Check(factory->CreateSwapChainForHwnd(queue.Get(), hwnd, &sd, nullptr,
                                          nullptr, &initial),
          "Swapchain");
    Check(initial.As(&swap), "Swapchain3");
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 3;
    Check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtv)), "RTV heap");
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    Check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsv)), "DSV heap");
    rtv_step = device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    dsv_step = device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    view_step = device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    sampler_step = device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    for (unsigned i = 0; i < 3; ++i) {
      auto &f = frames[i];
      Check(swap->GetBuffer(i, IID_PPV_ARGS(&f.color)), "Backbuffer");
      auto h = rtv->GetCPUDescriptorHandleForHeapStart();
      h.ptr += i * rtv_step;
      device->CreateRenderTargetView(f.color.Get(), nullptr, h);
      D3D12_RESOURCE_DESC dd{};
      dd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      dd.Width = Width;
      dd.Height = Height;
      dd.DepthOrArraySize = 1;
      dd.MipLevels = 1;
      dd.Format = DXGI_FORMAT_D32_FLOAT;
      dd.SampleDesc.Count = 1;
      dd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
      D3D12_CLEAR_VALUE cv{};
      cv.Format = dd.Format;
      cv.DepthStencil.Depth = 1;
      auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
      Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &dd,
                                            D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                            &cv, IID_PPV_ARGS(&f.depth)),
            "Native depth");
      h = dsv->GetCPUDescriptorHandleForHeapStart();
      h.ptr += i * dsv_step;
      device->CreateDepthStencilView(f.depth.Get(), nullptr, h);
      Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                           IID_PPV_ARGS(&f.allocator)),
            "Allocator");
      hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
      hd.NumDescriptors = DescriptorCount;
      hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
      Check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&f.views)),
            "View heap");
      hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
      hd.NumDescriptors = SamplerCount;
      Check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&f.samplers)),
            "Sampler heap");
    }
    Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                    frames[0].allocator.Get(), nullptr,
                                    IID_PPV_ARGS(&list)),
          "List");
    list->Close();
    Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)),
          "Fence");
    event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event)
      throw std::runtime_error("Fence event allocation failed");
    D3D12_QUERY_HEAP_DESC qh{};
    qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qh.Count = 6;
    Check(device->CreateQueryHeap(&qh, IID_PPV_ARGS(&queries)), "Query heap");
    times = Buffer(device.Get(), 48, D3D12_HEAP_TYPE_READBACK,
                   D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_RANGE range{0, 48};
    Check(times->Map(0, &range, reinterpret_cast<void **>(&ticks)),
          "Timestamp map");
    // System, float VS/PS, bool/loop, fetch, descriptor indices + raw vertex
    // address space. Guest VS loads raw bytes and applies the original endian,
    // packed-format, WVP and skinning instructions on the GPU.
    D3D12_ROOT_PARAMETER params[10]{};
    const unsigned registers[] = {0, 1, 1, 2, 3, 4};
    for (unsigned i = 0; i < 6; ++i) {
      params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      params[i].Descriptor.ShaderRegister = registers[i];
      params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[6].Descriptor.ShaderRegister = 0;
    D3D12_DESCRIPTOR_RANGE texture_range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 192,
                                         1, 0, 0};
    params[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[7].DescriptorTable = {1, &texture_range};
    params[7].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_DESCRIPTOR_RANGE sampler_range{D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,
                                         32, 0, 0, 0};
    params[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[8].DescriptorTable = {1, &sampler_range};
    params[8].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    // The translator declares both shared-memory access variants. Memexport is
    // rejected and the read-only flag is selected, but the unused UAV must
    // still exist in the shader/root-signature contract.
    params[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[9].Descriptor.ShaderRegister = 0;
    auto ud = BufferDesc(65536);
    ud.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    auto uh = Heap(D3D12_HEAP_TYPE_DEFAULT);
    Check(device->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &ud,
                                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                          nullptr, IID_PPV_ARGS(&unused_uav)),
          "Unused shared-memory UAV binding");
    D3D12_ROOT_SIGNATURE_DESC rs{};
    rs.NumParameters = 10;
    rs.pParameters = params;
    rs.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> blob, error;
    Check(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob,
                                      &error),
          "Serialize root");
    Check(device->CreateRootSignature(0, blob->GetBufferPointer(),
                                      blob->GetBufferSize(),
                                      IID_PPV_ARGS(&root)),
          "Root signature");
    antialiasing.Start(device.Get(), rs);
    finishing.Start(device.Get(), rs);
    upscaler.Start(device.Get());
    video_options.upscaling_possible.store(upscaler.Possible(), std::memory_order_relaxed);
    ray_tracing.Start(device.Get(), frequency, output, rs);
    lamps.Start(device.Get(), output);
    surfaces.Start(device.Get());
    gpu_times.Start(device.Get(), frequency, output);
    unlit.Start(device.Get(), output);
    path_tracing.Start(device.Get(), output);
    wide_scene.Start(device.Get());
    paint.Start(device.Get(), output);
    video_options.rays_possible.store(ray_tracing.Possible(), std::memory_order_relaxed);
    DXGI_ADAPTER_DESC1 memory{};
    if (SUCCEEDED(adapter->GetDesc1(&memory)) &&
        memory.DedicatedVideoMemory < 2ull * 1024 * 1024 * 1024)
      geometry_capacity = ArenaSize / 2;
    // A private replay can stress reclamation and the fatal path without
    // changing the normal capacity or touching anyone's profile.
    char replay_mode[16]{}, arena_mib[16]{};
    GetEnvironmentVariableA("IRONMAN_GRD_MODE", replay_mode, sizeof(replay_mode));
    if ((std::strcmp(replay_mode, "raw") == 0 || std::strcmp(replay_mode, "guest") == 0) &&
        GetEnvironmentVariableA("IRONMAN_GRD_ARENA_MIB", arena_mib, sizeof(arena_mib))) {
      const auto mib = std::strtoul(arena_mib, nullptr, 10);
      if (mib >= 1 && mib < ArenaSize / (1024 * 1024)) {
        geometry_capacity = uint64_t(mib) * 1024 * 1024;
        geometry_test = true;
      }
    }
    geometry_arena = ironman::GeometryArena(geometry_capacity);
    buffer_arena = Buffer(device.Get(), geometry_capacity, D3D12_HEAP_TYPE_DEFAULT,
                          D3D12_RESOURCE_STATE_GENERIC_READ);
    buffer_staging = Buffer(device.Get(), geometry_capacity, D3D12_HEAP_TYPE_UPLOAD,
                            D3D12_RESOURCE_STATE_GENERIC_READ);
    D3D12_RANGE none{0, 0};
    Check(buffer_staging->Map(0, &none,
                              reinterpret_cast<void **>(&buffer_mapped)),
          "Persistent buffer staging");
    std::string gs = "struct V{";
    for (unsigned i = 0; i < 16; ++i)
      gs += "float4 t" + std::to_string(i) + ":TEXCOORD" + std::to_string(i) +
            ";";
    gs += R"hlsl(
  float4 p : SV_Position;
};

float4 FourthCorner(float4 adjacent1, float4 adjacent2, float4 origin) {
  // Extend in clip/varying space, not in the projected space used for choosing
  // the diagonal. Summing the endpoints first preserves rounding.
  return (adjacent1 + adjacent2) - origin;
}

[maxvertexcount(4)]
void main(triangle V input[3], inout TriangleStream<V> strip) {
  float2 screen[3];
  [unroll]
  for (uint i = 0; i < 3; ++i) {
    float4 clip = input[i].p;
    screen[i] = (clip.xy / clip.w) * float2(1280.0 / 720.0, 1.0);
  }
  float3 diagonal;
  [unroll]
  for (uint vertex = 0; vertex < 3; ++vertex) {
    float2 delta = screen[(vertex + 2) % 3] - screen[(vertex + 1) % 3];
    diagonal[vertex] = dot(delta, delta);
  }
  // Pick the corner opposite the longest edge. Strict tests preserve the
  // original tie priority (2, 1, 0) and behavior of unordered comparisons.
  uint anchor = 2;
  if (diagonal.y > diagonal.z)
    anchor = 1;
  if (all(diagonal.x > diagonal.yz))
    anchor = 0;
  V origin = input[anchor];
  V adjacent1 = input[(anchor + 1) % 3];
  V adjacent2 = input[(anchor + 2) % 3];
  V opposite;
  opposite.p = FourthCorner(adjacent1.p, adjacent2.p, origin.p);
)hlsl";
    for (unsigned i = 0; i < 16; ++i)
      gs += "  opposite.t" + std::to_string(i) + " = FourthCorner(adjacent1.t" +
            std::to_string(i) + ", adjacent2.t" + std::to_string(i) +
            ", origin.t" + std::to_string(i) + ");\n";
    gs += R"hlsl(
  strip.Append(origin);
  strip.Append(adjacent1);
  strip.Append(adjacent2);
  strip.Append(opposite);
}
)hlsl";
    Check(D3DCompile(gs.data(), gs.size(), nullptr, nullptr, nullptr, "main",
                     "gs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &rectangle_gs,
                     &error),
          "Rectangle GS");
    using System = rex::gpu::DXBCShaderTranslator::SystemConstants;
    auto sysfield = [](size_t offset) {
      return "sys[" + std::to_string(offset / 16) + "]." +
             std::string(1, "xyzw"[(offset % 16) / 4]);
    };
    for (unsigned variant = 0; variant < 2; ++variant) {
      std::string h = "cbuffer S:register(b0){float4 sys[" +
                      std::to_string((sizeof(System) + 15) / 16) +
                      "];};struct V{";
      for (unsigned i = 0; i < 16; ++i)
        h += "float4 t" + std::to_string(i) + ":TEXCOORD" + std::to_string(i) +
             ";";
      h += "float4 p:SV_Position;";
      if (variant)
        h += "float size:XEPSIZE;";
      h += "};struct O{";
      for (unsigned i = 0; i < 16; ++i)
        h += "float4 t" + std::to_string(i) + ":TEXCOORD" + std::to_string(i) +
             ";";
      h += R"hlsl(
  float2 uv : XESPRITETEXCOORD;
  float4 p : SV_Position;
};

// Clip-space corner directions in triangle-strip order, with Y up.
static const float2 sprite_corners[4] = {
  float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, -1)
};

[maxvertexcount(4)]
void main(point V input[1], inout TriangleStream<O> strip) {
  float4 center = input[0].p;
)hlsl";
      h +=
          "  float2 diameter = " +
          (variant
               ? std::string("input[0].size.xx")
               : "float2(" +
                     sysfield(offsetof(System, point_constant_diameter)) + "," +
                     sysfield(offsetof(System, point_constant_diameter) + 4) +
                     ")") +
          ";\n";
      h += "  float2 pixel_to_ndc = float2(" +
           sysfield(offsetof(System, point_screen_diameter_to_ndc_radius)) +
           "," +
           sysfield(offsetof(System, point_screen_diameter_to_ndc_radius) + 4) +
           ");\n";
      h += R"hlsl(
  // Scale by W before applying the diameter so the half-size is fixed in
  // screen pixels after the perspective divide.
  float2 clip_radius = diameter * (pixel_to_ndc * center.w);
  O corner;
  corner.p.zw = center.zw;
)hlsl";
      for (unsigned i = 0; i < 16; ++i)
        h += "  corner.t" + std::to_string(i) + " = input[0].t" +
             std::to_string(i) + ";\n";
      h += R"hlsl(
  [unroll]
  for (uint i = 0; i < 4; ++i) {
    float2 direction = sprite_corners[i];
    corner.p.xy = center.xy + direction * clip_radius;
    // Transform from the Y-up corner directions to top-left texture space.
    corner.uv = float2(0.5, 0.5) + direction * float2(0.5, -0.5);
    strip.Append(corner);
  }
}
)hlsl";
      Check(D3DCompile(h.data(), h.size(), nullptr, nullptr, nullptr, "main",
                       "gs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                       &point_gs[variant], &error),
            "Point sprite GS");
    }
    D3D12_ROOT_PARAMETER copy_params[3]{};
    copy_params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    copy_params[0].Constants = {0, 0, 10};
    D3D12_DESCRIPTOR_RANGE copy_ranges[] = {
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0}};
    for (unsigned i = 1; i < 3; ++i) {
      copy_params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      copy_params[i].DescriptorTable = {1, &copy_ranges[i - 1]};
    }
    D3D12_ROOT_SIGNATURE_DESC copy_rs{};
    copy_rs.NumParameters = 3;
    copy_rs.pParameters = copy_params;
    Check(D3D12SerializeRootSignature(&copy_rs, D3D_ROOT_SIGNATURE_VERSION_1,
                                      &blob, &error),
          "Resolve root serialization");
    Check(device->CreateRootSignature(0, blob->GetBufferPointer(),
                                      blob->GetBufferSize(),
                                      IID_PPV_ARGS(&resolve_root)),
          "Resolve root");
    MakePresentation(false);
    {
      char option[8]{};
      GetEnvironmentVariableA("IRONMAN_NATIVE_GPU_UNTILE", option,
                              sizeof(option));
      gpu_untile_enabled = option[0] != '0';
      std::memset(option, 0, sizeof(option));
      GetEnvironmentVariableA("IRONMAN_NATIVE_VERIFY_UNTILE", option,
                              sizeof(option));
      verify_untile = option[0] == '1';
      untile_validation.open(output / "untile-validation.jsonl");
      D3D12_ROOT_PARAMETER params[3]{};
      params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
      params[0].Constants = {0, 0, 16};
      params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      params[1].Descriptor.ShaderRegister = 0;
      params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      params[2].Descriptor.ShaderRegister = 0;
      D3D12_ROOT_SIGNATURE_DESC desc{};
      desc.NumParameters = 3;
      desc.pParameters = params;
      ComPtr<ID3DBlob> blob, error, shader;
      Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1,
                                        &blob, &error),
            "Untile root serialization");
      Check(device->CreateRootSignature(0, blob->GetBufferPointer(),
                                        blob->GetBufferSize(),
                                        IID_PPV_ARGS(&untile_root)),
            "Untile root");
      const auto hr =
          D3DCompile(kNativeUntileCS, std::strlen(kNativeUntileCS), nullptr,
                     nullptr, nullptr, "main", "cs_5_0",
                     D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &shader, &error);
      if (FAILED(hr) && error)
        std::fprintf(stderr, "UNTILE_SHADER %s\n",
                     (char *)error->GetBufferPointer());
      Check(hr, "GPU texture untile shader");
      D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
      p.pRootSignature = untile_root.Get();
      p.CS = {shader->GetBufferPointer(), shader->GetBufferSize()};
      Check(device->CreateComputePipelineState(&p,
                                               IID_PPV_ARGS(&untile_pipeline)),
            "GPU untile pipeline");
    }
    constexpr char resolve_code[] = R"hlsl(
cbuffer ResolveRegion : register(b0) {
  uint2 extent;
  uint2 source_origin;
  uint2 destination_origin;
  float exposure;
  uint options;
  float2 scale;  // Pixels for each one of the guest.
};
// Keep one value for each pixel of the guest.
#define guest_texels (options >> 16)
// Pixels at the left and top that a full-size quad of the title leaves empty.
#define gap uint2(options & 0xff, (options >> 8) & 0xff)
#ifdef RESOLVE_SAMPLES
// Depths have no average, so the first sample stands for all.
Texture2DMS<RESOLVE_TEXEL> source : register(t0);
RESOLVE_TEXEL Read(int2 pixel) { return source.Load(pixel, 0); }
#else
Texture2D<RESOLVE_TEXEL> source : register(t0);
RESOLVE_TEXEL Read(int2 pixel) { return source.Load(int3(pixel, 0)); }
#endif
RWTexture2D<RESOLVE_TEXEL> destination : register(u0);

// The average of the pixels that a block covers, by how much of them it does.
RESOLVE_TEXEL Block(int2 block) {
  block = clamp(block, 0, int2(float2(extent) / scale + 0.5) - 1);
  float2 low = block * scale, high = min(low + scale, float2(extent));
  int2 first = int2(floor(low)), last = int2(ceil(high)) - 1;
  RESOLVE_TEXEL sum = 0;
  float total = 0;
  [loop] for (int y = first.y; y <= last.y; ++y)
    [loop] for (int x = first.x; x <= last.x; ++x) {
      float2 covered = min(high, float2(x, y) + 1) - max(low, float2(x, y));
      float weight = covered.x * covered.y;
      // Keep the block weights, but sample the first covered pixel for
      // the half-pixel gap at the top and left of a scaled glow pass.
      int2 tap = max(int2(x, y), int2(gap));
      sum += Read(int2(source_origin) + tap) * weight;
      total += weight;
    }
  return sum / total;
}

[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
  // Map the half-open destination rectangle into the source at mip zero.
  if (any(thread.xy >= extent))
    return;
  uint2 pixel = destination_origin + thread.xy;
  if (guest_texels) {
    // The same surface that a bilinear read of the small image gives.
    float2 position = (float2(thread.xy) + 0.5) / scale - 0.5;
    int2 low = int2(floor(position));
    float2 t = position - float2(low);
    RESOLVE_TEXEL top = lerp(Block(low), Block(low + int2(1, 0)), t.x);
    RESOLVE_TEXEL bottom =
        lerp(Block(low + int2(0, 1)), Block(low + int2(1, 1)), t.x);
    destination[pixel] = lerp(top, bottom, t.y) * exposure;
    return;
  }
  RESOLVE_TEXEL texel = Read(int2(source_origin + max(thread.xy, gap)));
  destination[pixel] = texel * exposure;
}
)hlsl";
    for (unsigned depth = 0; depth < 3; ++depth) {
      const D3D_SHADER_MACRO defines[] = {
          {"RESOLVE_TEXEL", depth ? "float" : "float4"},
          {depth == 2 ? "RESOLVE_SAMPLES" : nullptr, "1"}, {nullptr, nullptr}};
      ComPtr<ID3DBlob> shader;
      Check(D3DCompile(resolve_code, sizeof(resolve_code) - 1, nullptr, defines,
                       nullptr, "main", "cs_5_0",
                       D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &shader, &error),
            "Native resolve shader");
      ComPtr<ID3D12PipelineState> temporary_resolve_pipeline;
      D3D12_COMPUTE_PIPELINE_STATE_DESC state{};
      state.pRootSignature = resolve_root.Get();
      state.CS = {shader->GetBufferPointer(), shader->GetBufferSize()};
      Check(device->CreateComputePipelineState(
                &state, IID_PPV_ARGS(&temporary_resolve_pipeline)),
            "Native resolve PSO");
      if (depth == 2)
        resolve_depth_samples_pipeline = temporary_resolve_pipeline;
      else if (depth)
        resolve_depth_pipeline = temporary_resolve_pipeline;
      else
        resolve_color_pipeline = temporary_resolve_pipeline;
    }
    std::ofstream info(output / "backend.json");
    info << "{\"backend\":\"D3D12 native RTV experimental\",\"adapter\":\""
         << name
         << "\",\"xenos_rov\":false,\"cpu_vertex_interpreter\":false,\"guest_"
            "shader_gpu_"
            "translation\":true,\"draw_cap\":null,\"depth\":\"D32_FLOAT\","
            "\"full_game_renderer\":"
            "false,\"float_intermediates\":"
         << "false,\"tone_mapping\":false,\"color_pipeline\":\"stage5_"
            "passthrough\"}";
    std::fprintf(
        stderr,
        "IRONMAN_NATIVE_RENDERER hardware=%s ROV=false CPU_VERTEX_INTERPRETER=false "
        "native_guest_VS_PS=true no_draw_cap=true\n",
        name.c_str());
    cpu_profile.open(output / "cpu.csv");
    {
      char cache_root[32768]{};
      GetEnvironmentVariableA("IRONMAN_NATIVE_PIPELINE_CACHE", cache_root,
                              sizeof(cache_root));
      DXGI_ADAPTER_DESC1 desc{};
      adapter->GetDesc1(&desc);
      LARGE_INTEGER driver{};
      adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver);
      const std::string fingerprint = std::to_string(desc.VendorId) + "-" +
                                      std::to_string(desc.DeviceId) + "-" +
                                      std::to_string(driver.HighPart) + "-" +
                                      std::to_string(driver.LowPart);
      const std::filesystem::path all = cache_root[0] ? cache_root : "cache/pipelines";
      const auto folder = all / IRONMAN_PSO_CACHE_ABI / fingerprint;
      pipeline_cache.Open(all, folder);
      std::ofstream warm(output / "pso-warm.json");
      warm << "{\"stored\":" << pipeline_cache.Count() << ",\"cache\":\""
           << folder.generic_string() << "\"}";
    }
    pso_workers.Start(device.Get(), &pipeline_cache);
    cpu_profile << "frame,driver_metadata_ms,driver_state_ms,driver_constants_"
                   "ms,driver_indices_ms,driver_textures_ms,backend_add_ms,"
                   "driver_resolve_ms,packet_inclusive_ms,resolve_image_"
                   "allocations,resolve_image_allocation_ms\n";
    queue_profile.open(output / "queue.csv");
    queue_profile << "frame,queue_wait_ms,async\n";
    worker_profile.open(output / "worker.csv");
    worker_profile << "frame,worker_wall_ms,worker_cpu_ms,record_submit_ms,"
                      "present_ms,fence_wait_ms,upload_record_ms,resolve_"
                      "record_ms,constant_copy_ms,descriptor_record_ms,"
                      "recycle_ms,constant_capacity_ms,constant_capacity_bytes,"
                      "pso_wait_ms,constant_upload_bytes,constant_reuses,root_"
                      "binding_skips,plan_ms,pass_ms,helpers_ms,runs,run_draws,left_out,motion_ms";
    for (const char *name : kPasses)
      worker_profile << ',' << name << "_ms";
    worker_profile << ",scene_ms,tracing_ms,dark_ms,names_ms,hold_ms\n";
    char async_option[8]{};
    GetEnvironmentVariableA("IRONMAN_NATIVE_ASYNC", async_option,
                            sizeof(async_option));
    async_submit = async_option[0] != '0' && !audit;
    if (async_submit) {
      submit_worker = std::thread([this] {
        for (;;) {
          auto state = submit_state.load(std::memory_order_acquire);
          while (state != 1 && state != 3) {
            submit_state.wait(state, std::memory_order_acquire);
            state = submit_state.load(std::memory_order_acquire);
          }
          if (state == 3)
            return;
          try {
            RecordFrame();
          } catch (const std::exception &e) {
            Fail("worker", e.what(), job.number, 0);
            submit_error = std::current_exception();
          } catch (...) {
            Fail("worker", "unknown exception", job.number, 0);
            submit_error = std::current_exception();
          }
          submit_state.store(2, std::memory_order_release);
          submit_state.notify_one();
        }
      });
    }
    reclaimer.Start();
    helpers.Start();
    initialized = true;
  }
  std::shared_ptr<CachedResource> GetBuffer(uint64_t key, const void *bytes,
                                            size_t size, const char *kind,
                                            bool keep = false) {
    auto it = buffers.find(key);
    if (it != buffers.end()) {
      ++buffer_hits;
      it->second->last_frame = frame;
      return it->second;
    }
    ++buffer_misses;
    auto r = std::make_shared<CachedResource>();
    r->size = Align(size + 16, 256);
    r->last_frame = frame;
    auto offset = geometry_arena.Allocate(r->size);
    const auto reclaim = [&] {
      // Remove stale CPU cache owners; frame references still pin live ranges.
      for (auto it = buffer_versions.begin(); it != buffer_versions.end();)
        if (it->second.resource->last_frame < frame)
          it = buffer_versions.erase(it);
        else
          ++it;
      for (auto it = buffers.begin(); it != buffers.end();)
        if (ironman::CanRetireGeometry(frame, it->second->last_frame, 0,
                                      it->second.use_count())) {
          geometry_arena.Retire(it->second->offset, it->second->size);
          auto expired = it++;
          reclaimer.RetireNode(buffers.extract(expired));
        } else
          ++it;
      geometry_arena.Reclaim();
      offset = geometry_arena.Allocate(r->size);
    };
    if (!offset)
      reclaim();
    if (!offset) {
      // The frames before this one still hold the rest. Let the GPU finish them.
      // That takes a few milliseconds, once, and then only this frame counts.
      ++geometry_waits;
      DrainRecording();
      for (auto &f : frames) {
        Wait(f.fence);
        f.keep.clear();
      }
      job.draws.clear();
      reclaim();
    }
    if (!offset) {
      std::ostringstream evidence;
      evidence << "Native buffer arena exhausted"
               << " kind=" << kind << " request=" << size
               << " aligned=" << r->size << " alignment=" << ironman::GeometryArena::kAlignment
               << " bump_offset=" << geometry_arena.Cursor() << " capacity=" << geometry_capacity
               << " free_total=" << geometry_arena.TotalFree()
               << " largest_free=" << geometry_arena.LargestFree()
               << " completed_fence=" << fence->GetCompletedValue();
      throw GeometryArenaExhausted(evidence.str());
    }
    r->offset = *offset;
    r->gpu = buffer_arena;
    r->upload = buffer_staging;
    // With `keep` the bytes stay here as well, to compare with, and a large mesh goes to the
    // graphics card from there. The title can write to its own memory again at any time.
    if (keep)
      r->shadow = ShadowMemory::Get().Copy(static_cast<const uint8_t *>(bytes), size);
    if (keep && size >= ironman::d3d12::Helpers::kLater)
      helpers.Later(frame, [r, to = buffer_mapped + r->offset, size] {
        std::memcpy(to, r->shadow.data(), size);
      });
    else
      std::memcpy(buffer_mapped + r->offset, bytes, size);
    // Guest bytes are overwritten by the copy; clear only fetch padding.
    std::memset(buffer_mapped + r->offset + size, 0, r->size - size);
    upload_bytes += r->size;
    buffers.emplace(key, r);
    return r;
  }
  // Addresses traced by the producer-to-consumer diagnostics: the three
  // resolved-copy destinations observed in capture 20261122-215705 plus the
  // suspect BC1 source texture.
  bool PtcWatched(uint64_t address) const {
    return ptc_trace &&
           (address == 0x10DFB000ull || address == 0x0C47E000ull ||
            address == 0x0C497000ull || address == 0x171F2000ull);
  }
  uint64_t PtcSeq() { return ++ptc_seq; }
  std::shared_ptr<CachedResource> GetTexture(const NativeTexture &t) {
    const uint32_t ptc_addr = t.fetch.base_address << 12;
    const bool ptc_watch = PtcWatched(ptc_addr);
    const auto signs = t.swizzled_signs;
    // A 3D fetch instruction has both volume and stacked-2D SRV variants.
    // The shader selects one using the fetch descriptor. An unused variant
    // must not poison the active 2D-array cache entry or count as a failure.
    if (t.binding.dimension == xenos::FetchOpDimension::k3DOrStacked &&
        t.fetch.dimension != xenos::DataDimension::k3D) {
      if (ptc_watch)
        target_log << "{\"event\":\"ptc_tex_unsupported\",\"seq\":" << PtcSeq()
                   << ",\"frame\":" << frame << ",\"packet\":" << guest_draws
                   << ",\"addr\":" << ptc_addr
                   << ",\"reason\":\"unused_3d_variant\"}\n";
      return nullptr;
    }
    if ((t.binding.is_signed && !xenos::HasSignedComponent(signs)) ||
        (!t.binding.is_signed && !xenos::HasNonSignedComponent(signs))) {
      if (ptc_watch)
        target_log << "{\"event\":\"ptc_tex_unsupported\",\"seq\":" << PtcSeq()
                   << ",\"frame\":" << frame << ",\"packet\":" << guest_draws
                   << ",\"addr\":" << ptc_addr
                   << ",\"reason\":\"sign_mismatch\"}\n";
      return nullptr;
    }
    const auto begin = texture_probe || CaptureWindow() ? Clock::now() : Clock::time_point{};
    // Linear byte planes can be updated through physical mappings that do
    // not raise the SDK's virtual write-watch callbacks. Neither a matching
    // descriptor epoch nor a matching page version proves their bytes are
    // current; validate the upload contents at the point of sampling.
    const bool verify_live_content =
        !t.info.is_tiled && t.info.format == xenos::TextureFormat::k_8;
    const uint64_t descriptor =
        Mix(Mix(t.fetch_key, t.binding.is_signed),
            uint32_t(t.binding.dimension));
    const uint32_t texture_base = t.fetch.base_address << 12;
    const auto epoch =
        texture_base == t.info.memory.base_address
            ? texture_watch.RangeEpoch(texture_base, t.size)
            : texture_watch.epoch.load(std::memory_order_acquire);
    // Lightweight reticle diagnostics: trace the path taken for small 2D
    // textures so we can see whether the 58x58 reticle is decoded (gt_decode),
    // served from a render-target resolve (gt_resolve), and its green/keyed
    // counts (reticle_key_check). Gated to small textures to avoid spam.
    const bool diag_small =
        texture_probe && t.binding.dimension == xenos::FetchOpDimension::k2D &&
        t.fetch.size_2d.width + 1 <= 128 && t.fetch.size_2d.height + 1 <= 128;
    const bool diag_tick = (frame % 60 == 0);
    if (auto it = verify_live_content ? frame_textures.end() : frame_textures.find(descriptor);
        it != frame_textures.end() &&
        ironman::TextureVersionMatches(verify_live_content, it->second.epoch, epoch)) {
      ++texture_hits;
      if (ptc_watch)
        target_log << "{\"event\":\"ptc_tex_frame_hit\",\"seq\":" << PtcSeq()
                   << ",\"frame\":" << frame << ",\"packet\":" << guest_draws
                   << ",\"addr\":" << ptc_addr << ",\"cached_null\":"
                   << (it->second.resource ? 0 : 1) << "}\n";
      if (texture_probe && it->second.resource && it->second.resource->width == 58 &&
          it->second.resource->height == 58) {
        std::lock_guard<std::mutex> lock(texture_trace_mutex);
        texture_trace << "{\"event\":\"gt_frame\",\"dxgi\":"
                      << int(it->second.resource->format) << "}\n";
      }
      return it->second.resource;
    }
    auto fail = [&]() -> std::shared_ptr<CachedResource> {
      ++unsupported_textures;
      if (ptc_watch)
        target_log << "{\"event\":\"ptc_tex_unsupported\",\"seq\":" << PtcSeq()
                   << ",\"frame\":" << frame << ",\"packet\":" << guest_draws
                   << ",\"addr\":" << ptc_addr
                   << ",\"w\":" << (t.fetch.size_2d.width + 1)
                   << ",\"h\":" << (t.fetch.size_2d.height + 1)
                   << ",\"fmt\":" << uint32_t(t.fetch.format)
                   << ",\"signed\":" << (t.binding.is_signed ? 1 : 0)
                   << ",\"data\":" << (t.data ? 1 : 0) << "}\n";
      if (AuditFrame())
        audit_log << "{\"event\":\"unsupported_texture\",\"frame\":" << frame
                  << ",\"packet\":" << guest_draws
                  << ",\"address\":" << (t.fetch.base_address << 12)
                  << ",\"format\":" << uint32_t(t.fetch.format)
                  << ",\"dimension\":" << uint32_t(t.binding.dimension)
                  << ",\"data\":" << bool(t.data) << ",\"bytes\":" << t.size
                  << ",\"base_address\":" << t.info.memory.base_address
                  << "}\n";
      if ((metadata || audit) && frame == 1800)
        target_log << "{\"kind\":\"unsupported_texture\",\"address\":"
                   << (t.fetch.base_address << 12)
                   << ",\"width\":" << (t.fetch.size_2d.width + 1)
                   << ",\"height\":" << (t.fetch.size_2d.height + 1)
                   << ",\"format\":" << uint32_t(t.fetch.format)
                   << ",\"signed\":" << t.binding.is_signed << "}\n";
      frame_textures[descriptor] = {nullptr, epoch};
      return nullptr;
    };
    const auto physical = t.fetch.base_address << 12;
    if (auto it = resolved_images.find(physical);
        it != resolved_images.end()) {
      // Float texels have no separate signed encoding, so a signed fetch of
      // a k_32_FLOAT resolve must still read the resolved image. Guest memory
      // does not receive native resolves.
      const bool ptc_shape_ok =
          (!t.binding.is_signed ||
           it->second->guest_format ==
               uint32_t(xenos::TextureFormat::k_32_FLOAT)) &&
          t.binding.dimension == xenos::FetchOpDimension::k2D &&
          t.fetch.size_2d.width + 1 <= (it->second->compact
                                            ? it->second->logical_width
                                            : it->second->width) &&
          t.fetch.size_2d.height + 1 <= (it->second->compact
                                             ? it->second->logical_height
                                             : it->second->height) &&
          uint32_t(xenos::GetBaseFormat(t.fetch.format)) ==
              it->second->guest_format;
      if (!ptc_shape_ok) {
        // Map entry exists but the fetch cannot consume it as-is.
        if (ptc_watch)
          target_log << "{\"event\":\"ptc_tex_mismatch\",\"seq\":" << PtcSeq()
                     << ",\"frame\":" << frame << ",\"packet\":" << guest_draws
                     << ",\"addr\":" << physical
                     << ",\"signed\":" << (t.binding.is_signed ? 1 : 0)
                     << ",\"dim\":" << uint32_t(t.binding.dimension)
                     << ",\"w\":" << (t.fetch.size_2d.width + 1)
                     << ",\"h\":" << (t.fetch.size_2d.height + 1)
                     << ",\"bf\":"
                     << uint32_t(xenos::GetBaseFormat(t.fetch.format))
                     << ",\"tgf\":" << it->second->guest_format
                     << ",\"res_w\":" << it->second->width
                     << ",\"res_h\":" << it->second->height << "}\n";
      } else {
        bool valid = true;
        if (texture_watch.watch && t.size) {
          uint64_t version = 0;
          auto lock = texture_watch.Lock(physical, t.size, version);
          if (it->second->alias_version &&
              it->second->alias_version != version) {
            valid = false;
            if (ptc_watch)
              target_log << "{\"event\":\"ptc_tex_alias_reject\",\"seq\":"
                         << PtcSeq() << ",\"frame\":" << frame
                         << ",\"packet\":" << guest_draws << ",\"addr\":"
                         << physical << ",\"snapshot_version\":"
                         << it->second->alias_version
                         << ",\"watch_version\":" << version << "}\n";
          } else
            it->second->alias_version = version;
        }
        if (valid) {
          ++texture_hits;
          it->second->last_frame = frame;
          auto view =
              it->second->compact
                  ? MaterializeSparse(it->second, t.fetch.size_2d.width + 1,
                                      t.fetch.size_2d.height + 1)
                  : CropTexture(it->second, t.fetch.size_2d.width + 1,
                                t.fetch.size_2d.height + 1);
          if (ptc_watch)
            target_log << "{\"event\":\"ptc_tex_resolved\",\"seq\":"
                       << PtcSeq() << ",\"frame\":" << frame
                       << ",\"packet\":" << guest_draws << ",\"addr\":"
                       << physical << ",\"w\":" << (t.fetch.size_2d.width + 1)
                       << ",\"h\":" << (t.fetch.size_2d.height + 1)
                       << ",\"tgf\":" << it->second->guest_format
                       << ",\"vw\":" << view->width << ",\"vh\":" << view->height
                       << ",\"res_fmt\":" << int(view->format)
                       << ",\"phys_begin\":" << it->second->physical_begin
                       << ",\"phys_end\":" << it->second->physical_end
                       << "}\n";
          if (texture_probe && ((diag_small && diag_tick) ||
                                (view->width == 58 && view->height == 58))) {
            std::lock_guard<std::mutex> lock(texture_trace_mutex);
            texture_trace << "{\"event\":\"gt_resolve\",\"w\":"
                          << (t.fetch.size_2d.width + 1) << ",\"h\":"
                          << (t.fetch.size_2d.height + 1) << ",\"bf\":"
                          << uint32_t(xenos::GetBaseFormat(t.fetch.format))
                          << ",\"tgf\":" << it->second->guest_format
                          << ",\"vw\":" << view->width << ",\"vh\":"
                          << view->height << "}\n";
          }
          frame_textures[descriptor] = {view, epoch};
          return view;
        }
        resolved_images.erase(it);
      }
    }
    // Fallthrough marker: this fetch did not consume a native-resolved
    // snapshot and is heading toward the guest texture path. The decode
    // itself may still hit texture_versions/textures caches, complete, or
    // fail later; the returned-resource outcome is visible in ptc_bind.
    if (ptc_watch)
      target_log << "{\"event\":\"ptc_tex_fallback\",\"seq\":" << PtcSeq()
                 << ",\"frame\":" << frame << ",\"packet\":" << guest_draws
                 << ",\"addr\":" << ptc_addr
                 << ",\"w\":" << (t.fetch.size_2d.width + 1)
                 << ",\"h\":" << (t.fetch.size_2d.height + 1)
                 << ",\"bf\":" << uint32_t(xenos::GetBaseFormat(t.fetch.format))
                 << ",\"data\":" << (t.data ? 1 : 0) << ",\"bytes\":" << t.size
                 << "}\n";
    if (!t.data || t.binding.dimension != xenos::FetchOpDimension::k2D)
      return fail();

    const auto format = ironman::GuestUploadFormat(
        uint32_t(xenos::GetBaseFormat(t.info.format)), t.binding.is_signed);
    if (format == DXGI_FORMAT_UNKNOWN)
      return fail();
    const uint64_t storage =
        Mix(Hash(&t.info, sizeof(t.info)), uint32_t(format));
    const std::span<const uint8_t> source(t.data, t.size);
    const bool capture_texture = CaptureWindow();
    ScopeGuard memory_lock;
    uint64_t version = 0;
    if (texture_watch.watch) {
      memory_lock =
          texture_watch.Lock(t.info.memory.base_address, t.size, version);
      auto found = verify_live_content ? texture_versions.end() : texture_versions.find(storage);
      if (found != texture_versions.end() &&
          ironman::TextureVersionMatches(verify_live_content, found->second.version, version)) {
        if (capture_texture) {
          const uint64_t live = Mix(Mix(storage, t.size), ironman::TextureContentHash(source));
          std::lock_guard<std::mutex> lock(texture_trace_mutex);
          texture_trace << "{\"frame\":" << frame
                        << ",\"address\":" << t.info.memory.base_address
                        << ",\"size\":" << t.size
                        << ",\"format\":" << uint32_t(t.info.format)
                        << ",\"version\":" << version << ",\"version_hit\":1"
                        << ",\"content_key\":" << found->second.resource->texture_content_key
                        << ",\"live_content_key\":" << live << "}\n";
        }
        ++texture_hits;
        found->second.resource->last_frame = frame;
        frame_textures[descriptor] = {found->second.resource, epoch};
        return found->second.resource;
      }
    }
    auto after_watch = Clock::now();
    // Sampler state and SRV swizzles don't change texture storage identity.
    // Keep the owner/version fast path above, but after a write do not revive
    // an old upload just because the initial bytes are unchanged.
    hash_bytes += t.size;
    const uint64_t key = Mix(Mix(storage, t.size), ironman::TextureContentHash(source));
    const auto cached = textures.find(key);
    if ((texture_probe && diag_tick) || capture_texture) {
      std::lock_guard<std::mutex> lock(texture_trace_mutex);
      texture_trace << "{\"frame\":" << frame
                    << ",\"address\":" << t.info.memory.base_address
                    << ",\"size\":" << t.size
                    << ",\"format\":" << uint32_t(t.info.format)
                    << ",\"verify_live_content\":" << verify_live_content
                    << ",\"storage\":" << storage << ",\"version\":" << version
                    << ",\"content_key\":" << key
                    << ",\"cache_hit\":" << (cached != textures.end())
                    << ",\"watch_ms\":"
                    << std::chrono::duration<double, std::milli>(after_watch -
                                                                 begin)
                           .count()
                    << ",\"hash_ms\":"
                    << std::chrono::duration<double, std::milli>(Clock::now() -
                                                                 after_watch)
                           .count();
      if (capture_texture)
        texture_trace << ",\"legacy_prefix_key\":"
                      << Mix(Mix(storage, t.size),
                             ironman::TextureContentHash(
                                 source.first(std::min(source.size(), size_t{65536}))));
      texture_trace << "}\n";
    }
    if (auto it = cached; it != textures.end()) {
      ++texture_hits;
      it->second->last_frame = frame;
      if (texture_probe && it->second->width == 58 && it->second->height == 58) {
        std::lock_guard<std::mutex> lock(texture_trace_mutex);
        texture_trace << "{\"event\":\"gt_cache\",\"dxgi\":"
                      << int(it->second->format) << "}\n";
      }
      frame_textures[descriptor] = {it->second, epoch};
      if (texture_watch.watch)
        texture_versions[storage] = {version, it->second};
      return it->second;
    }
    const auto *fi = t.info.GetFormatInfo();
    const auto decode_start = Clock::now();
    const uint32_t bpb = fi->GetBytesPerBlock();
    const uint32_t width = t.info.width_minus_1 + 1,
                   height = t.info.height_minus_1 + 1;
    const uint32_t layers =
        (t.binding.dimension == xenos::FetchOpDimension::kCube)
            ? 6u
            : (t.info.is_stacked ? t.info.depth_or_array_size_minus_1 + 1 : 1);
    if (width > 4096 || height > 4096 || !bpb || layers > 64)
      return fail();
    uint32_t ox = 0, oy = 0, oz = 0;
    if (t.info.has_packed_mips)
      xenos::GetPackedMipOffset(width, height, 1, t.info.format, 0, ox, oy, oz);
    uint32_t nx = (width + fi->block_width - 1) / fi->block_width,
             ny = (height + fi->block_height - 1) / fi->block_height;
    std::vector<uint8_t> linear;
    const auto layout = xenos::GetGuestTextureLayout(
        t.info.dimension, t.fetch.pitch, width, height, layers, t.info.is_tiled,
        t.info.format, t.info.has_packed_mips, true, 0);
    const uint32_t block_log2 = std::countr_zero(bpb),
                   mode = uint32_t(t.info.endianness);
    const auto guest_format = uint32_t(xenos::GetBaseFormat(t.info.format));
    // Force small (<=128x128) textures through the CPU untile path so the reticle
    // colorkey below can rewrite their alpha. The GPU untile path uploads tiled
    // bytes directly from t.data and would bypass the colorkey entirely. The CPU
    // path is well-tested and cheap for small textures.
    const bool small_cpu_untile = width <= 128 && height <= 128;
    const bool decode_gpu = gpu_untile_enabled && t.size >= 256 * 1024 &&
                            bpb <= 16 && !small_cpu_untile;
    uint32_t native_row_bytes =
        (guest_format == 3 || guest_format == 15) ? width * 4 : nx * bpb;
    uint32_t native_rows =
        (guest_format == 3 || guest_format == 15 || guest_format == 58) ? height
                                                                        : ny;
    if (guest_format == 58)
      native_row_bytes = width;
    if (!decode_gpu || verify_untile) {
      linear.resize(size_t(nx) * ny * bpb * layers);
      for (uint32_t layer = 0; layer < layers; ++layer)
        for (uint32_t y = 0; y < ny; ++y)
          for (uint32_t x = 0; x < nx; ++x) {
            const uint32_t offset =
                layer * layout.base.array_layer_stride_bytes +
                (t.info.is_tiled
                     ? uint32_t(xenos::GetTiledOffset2D(
                           x + ox, y + oy, layout.base.row_pitch_bytes / bpb,
                           block_log2))
                     : (y + oy) * layout.base.row_pitch_bytes + (x + ox) * bpb);
            if (uint64_t(offset) + bpb > t.size) {
              if (texture_probe && diag_tick)
                texture_trace
                    << "{\"layout_failure\":true,\"address\":"
                    << t.info.memory.base_address << ",\"width\":" << width
                    << ",\"height\":" << height << ",\"size\":" << t.size
                    << ",\"offset\":" << offset << ",\"ox\":" << ox
                    << ",\"oy\":" << oy
                    << ",\"pitch_bytes\":" << layout.base.row_pitch_bytes
                    << "}\n";
              return fail();
            }
            uint8_t *dst =
                linear.data() + ((size_t(layer) * ny + y) * nx + x) * bpb;
            // Swap bytes in each 32-bit word. 8-bit formats still use the
            // original word lanes; xor selects source bytes before untile,
            // including 1/2 bpb.
            if (bpb >= 4) {
              for (unsigned b = 0; b < bpb; b += 4) {
                uint32_t word;
                std::memcpy(&word, t.data + offset + b, 4);
                word = xenos::GPUSwap(word, t.info.endianness);
                std::memcpy(dst + b, &word, 4);
              }
              continue;
            }
            for (unsigned b = 0; b < bpb; ++b) {
              uint32_t source = offset + b;
              source ^= mode == 1 ? 1u : mode == 2 ? 3u : mode == 3 ? 2u : 0u;
              if (source >= t.size)
                return fail();
              dst[b] = t.data[source];
            }
          }
      if (!decode_gpu)
        memory_lock.Reset();

      // Narrow, reversible diagnostic: decode the BC2 alpha block of the verified
      // reticle texture (gf19, 58x58) to prove whether the dark pentagon
      // background texels carry alpha=0 (and a coverage/discard op is failing)
      // or alpha=255 (genuinely opaque, requiring a real color-key/alpha op).
      // Raw untiled BC2 blocks live in `linear` (nx*bpb bytes per row, ny rows).
      // BC2 (DXT2/3): each 16-byte block = 8 alpha bytes (16 explicit 4-bit
      // alpha nibbles, pixel order row-major within the 4x4 block) then 8 color
      // bytes (BC1-style). Nibble for pixel p (0..15) is byte p/2, high/low nibble
      // p%2. Expand 4-bit alpha to 8-bit via *17. Reports alpha histogram +
      // corner texels. No render change.
      if (texture_probe && guest_format == 19 && width == 58 && height == 58 && layers == 1 &&
          !decode_gpu) {
        const uint32_t bpb2 = 16;
        const uint32_t nx2 = nx, ny2 = ny;
        uint32_t alpha0 = 0, alpha255 = 0, alpha_mid = 0, total2 = 0;
        uint32_t corner_a[4] = {~0u, ~0u, ~0u, ~0u};
        // Decode the 8-bit alpha for one pixel inside its 4x4 BC2 block.
        auto block_alpha = [&](uint32_t bx, uint32_t by, uint32_t px,
                               uint32_t py) -> uint32_t {
          const size_t off = (size_t(by) * nx2 + bx) * bpb2;
          if (off + 8 > linear.size())
            return ~0u;
          const unsigned p = (py & 3) * 4 + (px & 3);  // 0..15, row-major
          const uint8_t nib = linear[off + p / 2];
          const unsigned a4 = (nib >> ((p & 1) * 4)) & 0xF;
          return uint32_t(a4) * 17u;  // 4-bit -> 8-bit
        };
        for (uint32_t py = 0; py < height; ++py)
          for (uint32_t px = 0; px < width; ++px) {
            uint32_t a = block_alpha(px / 4, py / 4, px, py);
            if (a == 0)
              ++alpha0;
            else if (a == 255)
              ++alpha255;
            else
              ++alpha_mid;
            ++total2;
          }
        corner_a[0] = block_alpha(0, 0, 0, 0);
        corner_a[1] = block_alpha(nx2 - 1, 0, width - 1, 0);
        corner_a[2] = block_alpha(0, ny2 - 1, 0, height - 1);
        corner_a[3] = block_alpha(nx2 - 1, ny2 - 1, width - 1, height - 1);
        {
          std::lock_guard<std::mutex> lock(texture_trace_mutex);
          texture_trace << "{\"event\":\"reticle_bc2_alpha\",\"w\":" << width
                        << ",\"h\":" << height << ",\"total\":" << total2
                        << ",\"zero\":" << alpha0 << ",\"full\":" << alpha255
                        << ",\"mid\":" << alpha_mid << ",\"corners\":["
                        << corner_a[0] << "," << corner_a[1] << ","
                        << corner_a[2] << "," << corner_a[3] << "]}\n";
        }
        // Read-only spatial export: write the decoded BC2 alpha as a grayscale
        // PGM (exact 8-bit alpha) and the decoded BC2 color as a PPM (BC1-style
        // color block, alpha composited over black for visibility). Files are
        // named by content key + frame so animated reticle versions differ.
        // Gated to the verified 58x58 gf19 reticle texture only. No render change.
        {
          const std::string stem =
              (output /
               ("reticle_bc2_" + std::to_string(uint64_t(key)) + "_f" +
                std::to_string(frame)))
                  .string();
          std::string pgm = stem + "_alpha.pgm";
          std::string ppm = stem + "_rgb.ppm";
          std::ofstream pa(pgm, std::ios::binary);
          std::ofstream pc(ppm, std::ios::binary);
          if (pa && pc) {
            pa << "P5\n" << width << " " << height << "\n255\n";
            pc << "P6\n" << width << " " << height << "\n255\n";
            // BC1 color decode: bytes 8..15 = c0(2) c1(2) + 4 bytes of 2-bit
            // indices (16 pixels, row-major, each byte = 4 pixels).
            auto color_block = [&](uint32_t bx, uint32_t by, uint32_t px,
                                   uint32_t py,
                                   uint8_t out[3]) {
              const size_t off = (size_t(by) * nx2 + bx) * bpb2;
              if (off + 16 > linear.size()) {
                out[0] = out[1] = out[2] = 0;
                return;
              }
              const uint8_t *b = linear.data() + off + 8;
              auto unpack565 = [](uint16_t v, uint8_t c[3]) {
                const unsigned r = (v >> 11) & 31, g = (v >> 5) & 63,
                               b = v & 31;
                c[0] = uint8_t((r << 3) | (r >> 2));
                c[1] = uint8_t((g << 2) | (g >> 4));
                c[2] = uint8_t((b << 3) | (b >> 2));
              };
              uint16_t c0, c1;
              std::memcpy(&c0, b, 2);
              std::memcpy(&c1, b + 2, 2);
              uint8_t e0[3], e1[3];
              unpack565(c0, e0);
              unpack565(c1, e1);
              const unsigned p = (py & 3) * 4 + (px & 3);
              const uint8_t ib = b[4 + p / 4];
              const unsigned idx = (ib >> ((p % 4) * 2)) & 3;
              // BC2/DXT3 color blocks always use four-color interpolation,
              // regardless of c0 vs c1 ordering (unlike BC1 which falls back to
              // 3-color + transparent-black when c0 <= c1).
              if (idx == 0) {
                out[0] = e0[0];
                out[1] = e0[1];
                out[2] = e0[2];
              } else if (idx == 1) {
                out[0] = e1[0];
                out[1] = e1[1];
                out[2] = e1[2];
              } else if (idx == 2) {
                out[0] = uint8_t((2 * e0[0] + e1[0]) / 3);
                out[1] = uint8_t((2 * e0[1] + e1[1]) / 3);
                out[2] = uint8_t((2 * e0[2] + e1[2]) / 3);
              } else {
                out[0] = uint8_t((e0[0] + 2 * e1[0]) / 3);
                out[1] = uint8_t((e0[1] + 2 * e1[1]) / 3);
                out[2] = uint8_t((e0[2] + 2 * e1[2]) / 3);
              }
            };
            for (uint32_t py = 0; py < height; ++py) {
              for (uint32_t px = 0; px < width; ++px) {
                const uint32_t bx = px / 4, by = py / 4;
                const size_t off = (size_t(by) * nx2 + bx) * bpb2;
                uint8_t alpha = 0;
                if (off + 8 <= linear.size()) {
                  const unsigned p = (py & 3) * 4 + (px & 3);
                  const uint8_t nib = linear[off + p / 2];
                  const unsigned a4 = (nib >> ((p & 1) * 4)) & 0xF;
                  alpha = uint8_t(uint32_t(a4) * 17u);
                }
                pa.put(char(alpha));
                uint8_t rgb[3];
                color_block(bx, by, px, py, rgb);
                // Composite RGB over black using alpha for visibility.
                pc.put(char(uint8_t(uint32_t(rgb[0]) * alpha / 255)));
                pc.put(char(uint8_t(uint32_t(rgb[1]) * alpha / 255)));
                pc.put(char(uint8_t(uint32_t(rgb[2]) * alpha / 255)));
              }
            }
            pa.close();
            pc.close();
            {
              std::lock_guard<std::mutex> lock(texture_trace_mutex);
              // JSON-escape Windows paths: backslashes must be doubled, and any
              // characters below 0x20 (not expected in paths but safe) must be
              // \uXXXX-escaped. std::quoted only escapes quotes and backslashes
              // depending on the delimiter; do explicit escaping for correctness.
              auto json_escape = [](const std::string &s) {
                std::string out;
                out.reserve(s.size() + 8);
                for (unsigned char c : s) {
                  switch (c) {
                  case '\\': out += "\\\\"; break;
                  case '"':  out += "\\\""; break;
                  case '\b': out += "\\b"; break;
                  case '\f': out += "\\f"; break;
                  case '\n': out += "\\n"; break;
                  case '\r': out += "\\r"; break;
                  case '\t': out += "\\t"; break;
                  default:
                    if (c < 0x20) {
                      char buf[8];
                      std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                      out += buf;
                    } else {
                      out += char(c);
                    }
                  }
                }
                return out;
              };
              texture_trace << "{\"event\":\"reticle_bc2_export\",\"key\":"
                            << uint64_t(key) << ",\"frame\":" << frame
                            << ",\"alpha_pgm\":\"" << json_escape(pgm)
                            << "\",\"rgb_ppm\":\"" << json_escape(ppm) << "\"}\n";
            }
          }
        }
      }

      // Narrow, read-only diagnostic for the 32x32 BC1 (gf18) texture that the
      // defective black-polygon draw (PIX event 1668) samples as opaque black at
      // texel (20,8) -> block (5,2). Logs the endianness swap mode and the BC1
      // color0/color1 of that block BEFORE and AFTER the GPUSwap applied during
      // untile, plus whether the color0-vs-color1 ordering (which selects BC1
      // 3-color/1-bit-transparent vs 4-color/opaque mode) flips. A flip here
      // would turn a transparent 3-color background block into an opaque 4-color
      // block, producing the black pentagon. Also exports the post-swap (GPU-
      // visible) decode as PGM (alpha) + PPM (RGB over black) for visual
      // inspection. No render change.
      if (texture_probe && guest_format == 18 && width == 32 && height == 32 && layers == 1 &&
          !decode_gpu) {
        const uint32_t bpb1 = 8, nx1 = nx, ny1 = ny;
        // Block (5,2) covers texels x=20..23, y=8..11; texel (20,8) is px0 py0.
        const size_t soff = (size_t(2) * nx1 + 5) * bpb1;
        const bool have = soff + 8 <= linear.size();
        uint32_t w0_post = 0, w1_post = 0, w0_pre = 0, w1_pre = 0;
        if (have) {
          std::memcpy(&w0_post, linear.data() + soff, 4);
          std::memcpy(&w1_post, linear.data() + soff + 4, 4);
          // GPUSwap is its own inverse for every Endian mode, so re-applying it
          // to the post-swap word recovers the original guest word.
          w0_pre = xenos::GPUSwap(w0_post, t.info.endianness);
          w1_pre = xenos::GPUSwap(w1_post, t.info.endianness);
        }
        // Decode one BC1 texel (px,py within a 4x4 block) from (w0,w1).
        auto decode_px = [](uint32_t w0, uint32_t w1, uint32_t px, uint32_t py,
                            uint8_t out[4]) {
          const uint16_t c0 = uint16_t(w0 & 0xFFFF),
                          c1 = uint16_t(w0 >> 16);
          auto unpack565 = [](uint16_t v, uint8_t c[3]) {
            const unsigned r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
            c[0] = uint8_t((r << 3) | (r >> 2));
            c[1] = uint8_t((g << 2) | (g >> 4));
            c[2] = uint8_t((b << 3) | (b >> 2));
          };
          uint8_t e0[3], e1[3];
          unpack565(c0, e0);
          unpack565(c1, e1);
          const unsigned p = (py & 3) * 4 + (px & 3);
          const unsigned idx = (w1 >> (p * 2)) & 3;
          if (idx == 0) {
            out[0] = e0[0]; out[1] = e0[1]; out[2] = e0[2]; out[3] = 255;
          } else if (idx == 1) {
            out[0] = e1[0]; out[1] = e1[1]; out[2] = e1[2]; out[3] = 255;
          } else if (c0 > c1) {  // 4-color: always opaque
            if (idx == 2) {
              out[0] = uint8_t((2 * e0[0] + e1[0]) / 3);
              out[1] = uint8_t((2 * e0[1] + e1[1]) / 3);
              out[2] = uint8_t((2 * e0[2] + e1[2]) / 3);
            } else {
              out[0] = uint8_t((e0[0] + 2 * e1[0]) / 3);
              out[1] = uint8_t((e0[1] + 2 * e1[1]) / 3);
              out[2] = uint8_t((e0[2] + 2 * e1[2]) / 3);
            }
            out[3] = 255;
          } else {  // 3-color: idx 3 = transparent black
            if (idx == 2) {
              out[0] = uint8_t((e0[0] + e1[0]) / 2);
              out[1] = uint8_t((e0[1] + e1[1]) / 2);
              out[2] = uint8_t((e0[2] + e1[2]) / 2);
              out[3] = 255;
            } else {
              out[0] = out[1] = out[2] = out[3] = 0;
            }
          }
        };
        uint8_t post[4] = {0, 0, 0, 0}, pre[4] = {0, 0, 0, 0};
        if (have) {
          decode_px(w0_post, w1_post, 0, 0, post);
          decode_px(w0_pre, w1_pre, 0, 0, pre);
        }
        const uint16_t c0_post = uint16_t(w0_post & 0xFFFF),
                       c1_post = uint16_t(w0_post >> 16);
        const uint16_t c0_pre = uint16_t(w0_pre & 0xFFFF),
                        c1_pre = uint16_t(w0_pre >> 16);
        {
          std::lock_guard<std::mutex> lock(texture_trace_mutex);
          texture_trace << "{\"event\":\"reticle_bc1_block\",\"key\":"
                        << uint64_t(key) << ",\"addr\":"
                        << t.info.memory.base_address << ",\"endian_mode\":"
                        << mode << ",\"w0_post\":" << w0_post
                        << ",\"w1_post\":" << w1_post << ",\"w0_pre\":"
                        << w0_pre << ",\"w1_pre\":" << w1_pre
                        << ",\"c0_post\":" << c0_post << ",\"c1_post\":"
                        << c1_post << ",\"c0_pre\":" << c0_pre
                        << ",\"c1_pre\":" << c1_pre << ",\"mode_post\":"
                        << (c0_post <= c1_post ? 3 : 4) << ",\"mode_pre\":"
                        << (c0_pre <= c1_pre ? 3 : 4) << ",\"rgba_post\":["
                        << int(post[0]) << "," << int(post[1]) << ","
                        << int(post[2]) << "," << int(post[3])
                        << "],\"rgba_pre\":[" << int(pre[0]) << ","
                        << int(pre[1]) << "," << int(pre[2]) << ","
                        << int(pre[3]) << "]}\n";
        }
        // Full-texture export of the post-swap (GPU-visible) decode.
        {
          const std::string stem =
              (output /
               ("reticle_bc1_" + std::to_string(uint64_t(key)) + "_f" +
                std::to_string(frame)))
                  .string();
          const std::string pgm = stem + "_alpha.pgm";
          const std::string ppm = stem + "_rgb.ppm";
          std::ofstream pa(pgm, std::ios::binary);
          std::ofstream pc(ppm, std::ios::binary);
          if (pa && pc) {
            pa << "P5\n" << width << " " << height << "\n255\n";
            pc << "P6\n" << width << " " << height << "\n255\n";
            for (uint32_t py = 0; py < height; ++py) {
              for (uint32_t px = 0; px < width; ++px) {
                const uint32_t bx = px / 4, by = py / 4;
                const size_t off = (size_t(by) * nx1 + bx) * bpb1;
                uint8_t rgba[4] = {0, 0, 0, 0};
                if (off + 8 <= linear.size()) {
                  uint32_t w0, w1;
                  std::memcpy(&w0, linear.data() + off, 4);
                  std::memcpy(&w1, linear.data() + off + 4, 4);
                  decode_px(w0, w1, px, py, rgba);
                }
                pa.put(char(rgba[3]));
                pc.put(char(uint8_t(uint32_t(rgba[0]) * rgba[3] / 255)));
                pc.put(char(uint8_t(uint32_t(rgba[1]) * rgba[3] / 255)));
                pc.put(char(uint8_t(uint32_t(rgba[2]) * rgba[3] / 255)));
              }
            }
            pa.close();
            pc.close();
            std::lock_guard<std::mutex> lock(texture_trace_mutex);
            auto json_escape = [](const std::string &s) {
              std::string out;
              out.reserve(s.size() + 8);
              for (unsigned char c : s) {
                switch (c) {
                case '\\': out += "\\\\"; break;
                case '"':  out += "\\\""; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                  if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                  } else {
                    out += char(c);
                  }
                }
              }
              return out;
            };
            texture_trace << "{\"event\":\"reticle_bc1_export\",\"key\":"
                          << uint64_t(key) << ",\"frame\":" << frame
                          << ",\"alpha_pgm\":\"" << json_escape(pgm)
                          << "\",\"rgb_ppm\":\"" << json_escape(ppm) << "\"}\n";
          }
        }
      }

      if (guest_format == 3 || guest_format == 15) {
        std::vector<uint8_t> rgba(size_t(width) * height * 4 * layers);
        for (size_t i = 0; i < size_t(width) * height * layers; ++i) {
          uint16_t v;
          std::memcpy(&v, linear.data() + i * 2, 2);
          if (guest_format == 15)
            for (unsigned c = 0; c < 4; ++c)
              rgba[i * 4 + c] = uint8_t(((v >> (c * 4)) & 15) * 17);
          else {
            for (unsigned c = 0; c < 3; ++c) {
              auto n = (v >> (c * 5)) & 31;
              rgba[i * 4 + c] = uint8_t((n << 3) | (n >> 2));
            }
            rgba[i * 4 + 3] = (v & 0x8000) ? 255 : 0;
          }
        }
        linear = std::move(rgba);
        native_row_bytes = width * 4;
        native_rows = height;
      } else if (guest_format == 58) {
        std::vector<uint8_t> alpha(size_t(width) * height * layers);
        for (uint32_t layer = 0; layer < layers; ++layer)
          for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x) {
              const size_t block =
                  ((size_t(layer) * ny + y / 4) * nx + x / 4) * 8;
              const unsigned pixel = (y % 4) * 4 + x % 4;
              alpha[(size_t(layer) * height + y) * width + x] = uint8_t(
                  ((linear[block + pixel / 2] >> ((pixel & 1) * 4)) & 15) * 17);
            }
        linear = std::move(alpha);
        native_row_bytes = width;
        native_rows = height;
      }
    }
    if (diag_small) {
      std::lock_guard<std::mutex> lock(texture_trace_mutex);
      texture_trace << "{\"event\":\"gt_decode\",\"w\":" << width << ",\"h\":"
                    << height << ",\"gf\":" << guest_format << ",\"layers\":"
                    << layers << ",\"nrb\":" << native_row_bytes << "}\n";
    }
    // Reticle colorkey: the target-lock / missile-cursor texture (small,
    // e.g. 58x58 k_8_8_8_8) bakes its dark pentagon background with alpha=255.
    // The guest blend is ONE/INV_SRC_ALPHA (premultiplied), so an opaque dark
    // texel overwrites the scene as a black polygon. Real Xenos shows only the
    // green arc because the background is meant to be transparent. Surgically
    // clear dark non-green texels to fully-zero BGRA, but ONLY for small
    // (<=128x128) 32-bit textures that contain a real green arc (>=10% green
    // pixels). The pentagon can be dark-grey (not pure black), so the key
    // catches any non-green pixel with max(r,g,b) < 128 — green arc pixels
    // (G > R+20 && G > B+20) never satisfy G <= max(R,B)+12 and are preserved.
    // k_8_8_8_8 == 6 (DXGI R8G8B8A8). The previous guard tested guest_format
    // 0/1, which are the 1-bit formats (k_1_REVERSE/k_1), so it never matched
    // the 8_8_8_8 reticle and the colorkey never ran. Scope tightly to the
    // captured reticle's verified identity: it is the only 58x58 k_8_8_8_8
    // texture in-scene (guest packets 1311/1354). The reticle ps_key is shared
    // with other HUD draws, so shader identity is not usable here; dimensions +
    // format are the stable selector, and the green check below only confirms it.
    if (guest_format == 6 && width == 58 && height == 58 && layers == 1 &&
        native_rows == height) {
      uint64_t green_px = 0, total_px = uint64_t(width) * height;
      for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *row = linear.data() + size_t(y) * native_row_bytes;
        for (uint32_t x = 0; x < width; ++x) {
          // linear holds BGRA (byte0=B,1=G,2=R,3=A) for k_8_8_8_8 after GPUSwap.
          const uint8_t B = row[x * 4 + 0], G = row[x * 4 + 1],
                         R = row[x * 4 + 2];
          if (G > R + 20 && G > B + 20)
            ++green_px;
        }
      }
      if (texture_probe) {
        std::lock_guard<std::mutex> lock(texture_trace_mutex);
        texture_trace << "{\"event\":\"reticle_key_check\",\"w\":" << width
                      << ",\"h\":" << height << ",\"gf\":" << guest_format
                      << ",\"green\":" << green_px << ",\"total\":" << total_px
                      << "}\n";
      }
      // Content confirmation only: the reticle carries a green arc. This is not
      // a broad green-percentage heuristic — selection already happened by the
      // verified 58x58 + gf6 identity above; just require the arc to be present.
      if (green_px > 0) {
        uint64_t keyed = 0;
        for (uint32_t y = 0; y < height; ++y) {
          uint8_t *row = linear.data() + size_t(y) * native_row_bytes;
          for (uint32_t x = 0; x < width; ++x) {
            uint8_t *px = row + x * 4;
            const uint8_t B = px[0], G = px[1], R = px[2];
            // Green pixels (G > R+20 && G > B+20) never satisfy G <= max(R,B)+12,
            // so the arc is preserved. Everything else that is dark (max<128) and
            // not green-dominant becomes transparent (the pentagon background).
            if (G <= std::max(R, B) + 12 && std::max({R, G, B}) < 128) {
              // Zero all of BGRA, not just alpha. The reticle PS multiplies
              // RGB by alpha, but the guest blend is ONE/INV_SRC_ALPHA; a texel
              // with alpha 0 and nonzero RGB can still contribute its RGB on
              // other shader paths. A fully-zero texel is a no-op under any
              // blend, so clear the dark non-green pentagon background entirely.
              px[0] = px[1] = px[2] = px[3] = 0;
              ++keyed;
            }
          }
        }
        if (keyed) {
          reticle_colorkey_count++;
          // Captured diagnostic (texture-cache.jsonl), not stderr-only, so the
          // next F10 capture confirms the colorkey executed and shows counts.
          if (texture_probe) {
            std::lock_guard<std::mutex> lock(texture_trace_mutex);
            texture_trace << "{\"event\":\"reticle_colorkey\",\"width\":" << width
                          << ",\"height\":" << height
                          << ",\"guest_format\":" << guest_format
                          << ",\"green\":" << green_px << ",\"total\":"
                          << total_px << ",\"keyed\":" << keyed << "}\n";
            texture_trace.flush();
          }
        }
      }
    }
    texture_decode_ms +=
        std::chrono::duration<double, std::milli>(Clock::now() - decode_start)
            .count();
    const auto allocate_start = Clock::now();
    std::shared_ptr<CachedResource> r;
    const uint64_t shape =
        Mix((uint64_t(width) << 32) | height, (uint64_t(layers) << 32) | uint32_t(format));
    for (auto &[kind, candidate] : texture_pool)
      if (kind == shape && candidate.use_count() == 1 && candidate->width == width &&
          candidate->height == height && candidate->format == format &&
          candidate->layers == layers) {
        r = candidate;
        break;
      }
    const bool created = !r;
    if (created)
      r = std::make_shared<CachedResource>();
    r->texture = true;
    r->format = format;
    r->width = width;
    r->height = height;
    r->layers = layers;
    r->ready = false;
    r->last_frame = frame;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = width;
    d.Height = height;
    d.DepthOrArraySize = UINT16(layers);
    d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
    if (created) {
      static const bool placed = []() {
        char placed_option[8]{};
        GetEnvironmentVariableA("IRONMAN_NATIVE_TEXTURE_HEAPS", placed_option,
                                sizeof(placed_option));
        return placed_option[0] != '0';
      }();
      if (!placed || FAILED(texture_heaps.Create(device.Get(), d, r->gpu,
                                                 r->texture_heap))) {
        if (placed)
          texture_heaps.Fallback();
        Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d,
                                              D3D12_RESOURCE_STATE_COPY_DEST,
                                              nullptr, IID_PPV_ARGS(&r->gpu)),
              "Native texture");
      }
      r->view_id = ++next_view_id;
    }
    uint64_t bytes = 0;
    r->footprints.resize(layers);
    device->GetCopyableFootprints(&d, 0, layers, 0, r->footprints.data(),
                                  nullptr, nullptr, &bytes);
    r->footprint = r->footprints[0];
    r->size = bytes;
    const uint64_t staging_bytes =
        decode_gpu ? std::max(bytes, uint64_t(t.size) + 16) : bytes;
    if (created || r->staging_size < staging_bytes) {
      if (r->staging_mapped)
        r->staging->Unmap(0, nullptr);
      r->staging_mapped = nullptr;
      r->staging_size = staging_bytes;
      static const bool placed = []() {
        char placed_option[8]{};
        GetEnvironmentVariableA("IRONMAN_NATIVE_TEXTURE_HEAPS", placed_option,
                                sizeof(placed_option));
        return placed_option[0] != '0';
      }();
      if (!placed || FAILED(texture_upload_heaps.Create(
                         device.Get(), BufferDesc(staging_bytes), r->staging,
                         r->staging_heap))) {
        if (placed)
          texture_upload_heaps.Fallback();
        r->staging.Reset();
        r->staging_heap.reset();
        r->staging = Buffer(device.Get(), staging_bytes, D3D12_HEAP_TYPE_UPLOAD,
                            D3D12_RESOURCE_STATE_GENERIC_READ);
      }
      D3D12_RANGE none{0, 0};
      Check(r->staging->Map(0, &none,
                            reinterpret_cast<void **>(&r->staging_mapped)),
            "Texture staging");
    }
    if (created)
      texture_pool.push_back({shape, r});
    r->upload = r->staging;
    r->gpu_untile = decode_gpu;
    r->texture_content_key = key;
    r->physical_begin = t.info.memory.base_address;
    r->physical_end = r->physical_begin + t.size;
    r->guest_format = guest_format;
    // Content guard (Phase 8): for CPU-decoded BC1, flag resources whose
    // entire base-level block array (nx*ny blocks, 8 bytes each) is zero
    // bytes. All-zero BC1 blocks decode to opaque black with no content, and
    // the black targeting polygon was traced to exactly such a texture
    // (0x171F2000). Recomputed on every decode for both fresh and pooled
    // resources; nonzero content never sets it, so suppression can never
    // touch a texture carrying real data.
    r->blocks_zero = false;
    if (suppress_bc1_producer && !decode_gpu && guest_format == 18 && nx && ny &&
        linear.size() >= size_t(nx) * ny * bpb) {
      const size_t meaningful = size_t(nx) * ny * bpb;
      r->blocks_zero = true;
      for (size_t i = 0; i < meaningful; ++i)
        if (linear[i]) {
          r->blocks_zero = false;
          break;
        }
    }
    r->decode_reference.clear();
    if (decode_gpu) {
      helpers.Copy(r->staging_mapped, t.data, t.size);
      std::memset(r->staging_mapped + t.size, 0, 16);
      r->untile_constants = {nx,         ny,     layout.base.row_pitch_bytes,
                             block_log2, mode,   uint32_t(t.info.is_tiled),
                             ox,         oy,     0,
                             0,          0,      guest_format,
                             width,      height, t.size,
                             0};
      r->untile_layer_stride = layout.base.array_layer_stride_bytes;
      if (verify_untile) {
        r->decode_reference = std::move(linear);
        r->validation_row_bytes = native_row_bytes;
        r->validation_rows = native_rows;
      }
      memory_lock.Reset();
      upload_bytes += t.size;
    } else {
      const auto copy = [native_rows, native_row_bytes](const CachedResource &to,
                                                        const std::vector<uint8_t> &from) {
        for (uint32_t layer = 0; layer < to.layers; ++layer)
          for (uint32_t y = 0; y < native_rows; ++y)
            std::memcpy(to.staging_mapped + to.footprints[layer].Offset +
                            size_t(y) * to.footprints[layer].Footprint.RowPitch,
                        from.data() +
                            (size_t(layer) * native_rows + y) * native_row_bytes,
                        native_row_bytes);
      };
      if (linear.size() >= ironman::d3d12::Helpers::kLater)
        helpers.Later(frame, [r, copy, from = std::make_shared<std::vector<uint8_t>>(
                                           std::move(linear))] { copy(*r, *from); });
      else
        copy(*r, linear);
      upload_bytes += bytes;
    }
    ++texture_misses;
    textures[key] = r;
    frame_textures[descriptor] = {r, epoch};
    if (texture_watch.watch)
      texture_versions[storage] = {version, r};
    texture_allocate_ms +=
        std::chrono::duration<double, std::milli>(Clock::now() - allocate_start)
            .count();
    return r;
  }
  static uint64_t TargetKey(uint32_t base, uint32_t format, uint32_t pitch) {
    return uint64_t(base) | (uint64_t(format) << 16) | (uint64_t(pitch) << 32);
  }
  static DXGI_FORMAT ColorFormat(uint32_t f) {
    switch (f) {
    case 0:
      return DXGI_FORMAT_R8G8B8A8_UNORM;
    case 1:
      return DXGI_FORMAT_R8G8B8A8_UNORM;
    case 2:
    case 10:
      return DXGI_FORMAT_R10G10B10A2_UNORM;
    case 3:
    case 7:
    case 12:
      return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case 4:
      return DXGI_FORMAT_R16G16_SNORM;
    case 5:
      return DXGI_FORMAT_R16G16B16A16_SNORM;
    case 6:
      return DXGI_FORMAT_R16G16_FLOAT;
    case 14:
      return DXGI_FORMAT_R32_FLOAT;
    case 15:
      return DXGI_FORMAT_R32G32_FLOAT;
    default:
      throw std::runtime_error("Unsupported guest render-target format");
    }
  }
  // MSAA is for the targets with the width of the screen, which have the scene and the HUD.
  uint32_t SamplesOf(uint32_t pitch) const { return pitch == Width ? samples : 1; }
  // Whether a target of the title is one of a small scene that is not finished yet.
  bool OfScene(uint32_t pitch) const {
    return pitch == Width && scene_is_small && composite_frame != frame;
  }
  std::shared_ptr<ColorTarget> Color(
      uint32_t base, uint32_t format, uint32_t pitch,
      xenos::MSAASamples msaa = xenos::MSAASamples::k1X) {
    const SceneSize size(OfScene(pitch));
    const auto key = TargetKey(base, format, pitch) ^ uint64_t(scene_size) << 63;
    if (auto it = color_targets.find(key); it != color_targets.end())
      return it->second;
    auto r = std::make_shared<ColorTarget>();
    r->base = base;
    r->guest_format = format;
    r->pitch = pitch;
    r->width = pitch;
    r->height = TargetHeight(pitch);
    r->format = scene_size && format == 0 ? SceneFormat() : ColorFormat(format);
    r->samples = SamplesOf(pitch);
    r->scene_size = scene_size;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = RoomWide(r->width);
    desc.Height = RoomHigh(r->height);
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = r->samples;
    desc.Format = r->format;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = desc.Format;
    Check(MakeTarget(device.Get(), desc, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear,
                     IID_PPV_ARGS(&r->image)),
          "Native guest color target");
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 1;
    Check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&r->rtv)),
          "Native color RTV");
    device->CreateRenderTargetView(
        r->image.Get(), nullptr, r->rtv->GetCPUDescriptorHandleForHeapStart());
    color_targets[key] = r;
    const auto layout = ColorSurface(*r, msaa);
    target_log << "{\"kind\":\"color\",\"base\":" << base
               << ",\"guest_format\":" << format << ",\"pitch\":" << pitch
               << ",\"width\":" << r->width << ",\"height\":" << r->height
               << ",\"dxgi\":" << r->format << ",\"msaa\":"
               << uint32_t(msaa)
               << ",\"pitch_tiles\":" << layout.RowPitch()
               << ",\"tile_rows\":" << (r->height + layout.TileHeight() - 1) / layout.TileHeight()
               << "}\n";
    return r;
  }
  // Whether nothing later depends on a draw: it is blended into the scene behind what is in front
  // of it, and leaves no depth or stencil.
  static bool CanMiss(const NativeIronManDraw &in, const Draw &draw) {
    const auto &regs = *in.registers;
    const auto depth = regs.Get<xenos::reg::RB_DEPTHCONTROL>();
    const auto blend = regs.Get<xenos::reg::RB_BLENDCONTROL>();
    return depth.z_enable && !depth.z_write_enable && !depth.stencil_enable && !in.rectangle &&
           draw.color_count == 1 && draw.colors[0] && draw.colors[0]->scene_size &&
           (blend.value & 0x1fff1fff) != 0x00010001;
  }
  ComPtr<ID3D12PipelineState> Pipeline(const NativeIronManDraw &in, Draw &draw) {
    const auto &regs = *in.registers;
    auto depth = regs.Get<xenos::reg::RB_DEPTHCONTROL>();
    auto raster = regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>();
    auto blend = regs.Get<xenos::reg::RB_BLENDCONTROL>();
    uint32_t mask = regs.Get<xenos::reg::RB_COLOR_MASK>().value;
    uint64_t key =
        Mix(Mix(in.vs_key, in.ps_key),
            Mix(Mix(depth.value, raster.value),
                Mix(Mix(blend.value, mask),
                    uint32_t(in.rectangle) | (uint32_t(in.point) << 1) |
                        (uint32_t(in.point_size) << 2) |
                        (uint32_t(in.hud_alpha) << 3))));
    for (unsigned i = 0; i < draw.color_count; ++i) {
      key = Mix(key, draw.colors[i]->format);
      key = Mix(key, regs.Get<xenos::reg::RB_BLENDCONTROL>(
                             xenos::reg::RB_BLENDCONTROL::kRTRegisterIndices[i])
                         .value);
    }
    const auto stencil = regs.Get<xenos::reg::RB_STENCILREFMASK>();
    key = Mix(key, stencil.value & 0x00ffff00);
    if (draw.colors[0]->samples > 1)
      key = Mix(key, draw.colors[0]->samples);
    draw.pipeline_key = key;
    auto &slot = pipeline_slots[key & (pipeline_slots.size() - 1)];
    if (slot.pipeline && slot.key == key) {
      ComPtr<ID3D12PipelineState> result = slot.pipeline;
      return result;
    }
    if (auto it = pipelines.find(key); it != pipelines.end()) {
      slot = {key, it->second.Get()};
      return it->second;
    }
    if (auto it = pending_pipelines.find(key); it != pending_pipelines.end()) {
      if (it->second.wait_for(std::chrono::seconds(0)) ==
          std::future_status::ready) {
        auto result = it->second.get();
        pipelines.emplace(key, result);
        pending_pipelines.erase(it);
        slot = {key, result.Get()};
        return result;
      }
      draw.pending_pipeline = it->second;
      draw.can_miss = CanMiss(in, draw);
      return {};
    }
    auto start = Clock::now();
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = root.Get();
    p.VS = {in.vs->data(), in.vs->size()};
    if (in.ps)
      p.PS = {in.ps->data(), in.ps->size()};
    if (in.rectangle)
      p.GS = {rectangle_gs->GetBufferPointer(), rectangle_gs->GetBufferSize()};
    if (in.point) {
      auto *gs = point_gs[in.point_size].Get();
      p.GS = {gs->GetBufferPointer(), gs->GetBufferSize()};
    }
    p.SampleMask = UINT_MAX;
    p.PrimitiveTopologyType = in.point ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT
                                       : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.NumRenderTargets = draw.color_count;
    for (unsigned i = 0; i < draw.color_count; ++i)
      p.RTVFormats[i] = draw.colors[i]->format;
    p.DSVFormat = draw.depth_target ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT
                                    : DXGI_FORMAT_UNKNOWN;
    p.SampleDesc.Count = draw.colors[0]->samples;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = raster.cull_back    ? D3D12_CULL_MODE_BACK
                                 : raster.cull_front ? D3D12_CULL_MODE_FRONT
                                                     : D3D12_CULL_MODE_NONE;
    p.RasterizerState.FrontCounterClockwise = raster.face == 0;
    if (in.point)
      p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    if (no_cull)
      p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.DepthStencilState.DepthEnable = depth.z_enable;
    p.DepthStencilState.DepthWriteMask = depth.z_enable && depth.z_write_enable
                                             ? D3D12_DEPTH_WRITE_MASK_ALL
                                             : D3D12_DEPTH_WRITE_MASK_ZERO;
    p.DepthStencilState.DepthFunc =
        D3D12_COMPARISON_FUNC(uint32_t(depth.zfunc) + 1);
    p.DepthStencilState.StencilEnable = depth.stencil_enable;
    p.DepthStencilState.StencilReadMask = stencil.stencilmask;
    p.DepthStencilState.StencilWriteMask = stencil.stencilwritemask;
    p.DepthStencilState.FrontFace = {
        D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
        D3D12_COMPARISON_FUNC_ALWAYS};
    p.DepthStencilState.BackFace = p.DepthStencilState.FrontFace;
    if (depth.stencil_enable) {
      p.DepthStencilState.FrontFace = {
          D3D12_STENCIL_OP(uint32_t(depth.stencilfail) + 1),
          D3D12_STENCIL_OP(uint32_t(depth.stencilzfail) + 1),
          D3D12_STENCIL_OP(uint32_t(depth.stencilzpass) + 1),
          D3D12_COMPARISON_FUNC(uint32_t(depth.stencilfunc) + 1)};
      p.DepthStencilState.BackFace =
          depth.backface_enable
              ? D3D12_DEPTH_STENCILOP_DESC{D3D12_STENCIL_OP(
                                               uint32_t(depth.stencilfail_bf) +
                                               1),
                                           D3D12_STENCIL_OP(
                                               uint32_t(depth.stencilzfail_bf) +
                                               1),
                                           D3D12_STENCIL_OP(
                                               uint32_t(depth.stencilzpass_bf) +
                                               1),
                                           D3D12_COMPARISON_FUNC(
                                               uint32_t(depth.stencilfunc_bf) +
                                               1)}
              : p.DepthStencilState.FrontFace;
    }
    if (no_depth) {
      p.DepthStencilState.DepthEnable = FALSE;
      p.DepthStencilState.StencilEnable = FALSE;
    }
    p.BlendState.IndependentBlendEnable = draw.color_count > 1;
    for (unsigned i = 0; i < draw.color_count; ++i) {
      blend = regs.Get<xenos::reg::RB_BLENDCONTROL>(
          xenos::reg::RB_BLENDCONTROL::kRTRegisterIndices[i]);
      auto &b = p.BlendState.RenderTarget[i];
      b.RenderTargetWriteMask = (in.color_targets_written & (1u << i))
                                    ? UINT8((mask >> (i * 4)) & 15)
                                    : 0;
      b.BlendEnable = (blend.value & 0x1fff1fff) != 0x00010001;
      b.SrcBlend = Factor(uint32_t(blend.color_srcblend));
      b.DestBlend = Factor(uint32_t(blend.color_destblend));
      b.BlendOp = BlendOp(uint32_t(blend.color_comb_fcn));
      b.SrcBlendAlpha = AlphaFactor(uint32_t(blend.alpha_srcblend));
      b.DestBlendAlpha = AlphaFactor(uint32_t(blend.alpha_destblend));
      b.BlendOpAlpha = BlendOp(uint32_t(blend.alpha_comb_fcn));
      b.LogicOp = D3D12_LOGIC_OP_NOOP;
      if (i == 0 && in.hud_alpha) {
        // The reticle PS already outputs premultiplied RGBA (texRGB*vtxRGB*alpha,
        // alpha). The guest blend 0x07010701 is ONE/INV_SRC_ALPHA (premultiplied),
        // which is correct — forcing SRC_ALPHA here double-multiplies and darkens
        // the arc. Keep ONE as the source factor so the green arc stays bright.
        b.BlendEnable = TRUE;
        b.SrcBlend = D3D12_BLEND_ONE;
        b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.SrcBlendAlpha = D3D12_BLEND_ONE;
        b.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
      }
    }
    CanonicalPipeline(p);
    const uint32_t geometry =
        uint32_t(in.rectangle) | uint32_t(in.point) << 1 | uint32_t(in.point_size) << 2;
    const uint64_t name = NamePipeline(p, in.vs_key, in.ps_key, geometry);
    pipeline_cache.Record(name, in.vs_key, in.ps_key, geometry, p);
    const bool stored = pipeline_cache.Has(name);
    draw.pending_pipeline = pso_workers.Enqueue(key, p, true, name);
    pending_pipelines.emplace(key, draw.pending_pipeline);
    draw.can_miss = CanMiss(in, draw);
    if (audit) {
      for (unsigned stage = 0; stage < 2; ++stage) {
        auto *binary = stage ? in.ps : in.vs;
        if (!binary)
          continue;
        const auto name = std::string(stage ? "ps_" : "vs_") +
                          std::to_string(stage ? in.ps_key : in.vs_key);
        if (!std::filesystem::exists(output / (name + ".dxbc"))) {
          std::ofstream out(output / (name + ".dxbc"), std::ios::binary);
          out.write(reinterpret_cast<const char *>(binary->data()),
                    binary->size());
          ComPtr<ID3DBlob> disassembly;
          if (SUCCEEDED(D3DDisassemble(binary->data(), binary->size(), 0,
                                       nullptr, &disassembly))) {
            std::ofstream text(output / (name + ".txt"));
            text.write(
                static_cast<const char *>(disassembly->GetBufferPointer()),
                disassembly->GetBufferSize());
          }
        }
      }
    }
    pso_ms +=
        std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    shader_log << "{\"vs\":" << in.vs_key << ",\"ps\":" << in.ps_key
               << ",\"vs_bytes\":" << in.vs->size()
               << ",\"ps_bytes\":" << (in.ps ? in.ps->size() : 0)
               << ",\"rectangle\":" << in.rectangle
               << ",\"hud_alpha_fallback\":" << in.hud_alpha
               << ",\"depth_enable\":" << depth.z_enable
               << ",\"depth_write\":" << depth.z_write_enable
               << ",\"depth_func\":" << uint32_t(depth.zfunc)
               << ",\"depth_info\":"
               << regs.Get<xenos::reg::RB_DEPTH_INFO>().value
               << ",\"color_info\":"
               << regs.Get<xenos::reg::RB_COLOR_INFO>().value
               << ",\"color_mask\":" << mask << ",\"frame\":" << frame
               << ",\"stored\":" << stored << "}\n";
    return {};
  }
  // Those that the scene will have, before the first frame.
  uint32_t SamplesToCome() {
    return video_options.smoothing.load(std::memory_order_relaxed) ==
                   uint32_t(SmoothingMode::kUpscale)
               ? 1
               : PossibleSamples(video_options.samples.load(std::memory_order_relaxed));
  }
  // Whether the first scene will go on above white.
  bool WideToCome() {
    static const bool display_on = ironman::d3d12::ReadDisplayHdr(output_window).on;
    return display_on && video_options.hdr.load(std::memory_order_relaxed) &&
           video_options.smoothing.load(std::memory_order_relaxed) ==
               uint32_t(SmoothingMode::kUpscale);
  }
  // What PrepareShaders needs, see bridge.h.
  void PlanPipeline(IronManPipeline &to, const IronManPipelineState &state) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.SampleMask = UINT_MAX;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.NumRenderTargets = 1;
    p.RTVFormats[0] = state.depth_target && WideToCome() ? DXGI_FORMAT_R16G16B16A16_FLOAT
                                                         : DXGI_FORMAT_R8G8B8A8_UNORM;
    p.DSVFormat = state.depth_target ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT : DXGI_FORMAT_UNKNOWN;
    p.SampleDesc.Count = state.depth_target ? SamplesToCome() : 1;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = state.cull_back ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
    p.RasterizerState.FrontCounterClockwise = state.counter_clockwise;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.DepthStencilState.DepthEnable = state.depth_test;
    p.DepthStencilState.DepthWriteMask =
        state.depth_write ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
    if (state.not_twice) {
      p.DepthStencilState.StencilEnable = TRUE;
      p.DepthStencilState.StencilReadMask = p.DepthStencilState.StencilWriteMask = 255;
      p.DepthStencilState.FrontFace = p.DepthStencilState.BackFace = {
          D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_REPLACE,
          D3D12_COMPARISON_FUNC_NOT_EQUAL};
    }
    auto &b = p.BlendState.RenderTarget[0];
    b.RenderTargetWriteMask = UINT8(state.mask);
    b.BlendEnable = state.blend != 0;
    constexpr D3D12_BLEND kBlends[5][2] = {{D3D12_BLEND_ONE, D3D12_BLEND_ZERO},
                                           {D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_INV_SRC_ALPHA},
                                           {D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_ONE},
                                           {D3D12_BLEND_ONE, D3D12_BLEND_ONE},
                                           {D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA}};
    const auto &blend = kBlends[std::min(state.blend, 4u)];
    b.SrcBlend = b.SrcBlendAlpha = blend[0];
    b.DestBlend = b.DestBlendAlpha = blend[1];
    b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    CanonicalPipeline(p);
    to.geometry = 0;
    to.name = NamePipeline(p, to.vs_key, to.ps_key, 0);
    static_assert(sizeof(p) <= sizeof(to.setup));
    std::memcpy(to.setup, &p, sizeof(p));
  }
  bool MakePipeline(const IronManPipeline &from, D3D12_SHADER_BYTECODE vertex,
                    D3D12_SHADER_BYTECODE pixel) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p;
    std::memcpy(&p, from.setup, sizeof(p));
    p.pRootSignature = root.Get();
    p.VS = vertex;
    p.PS = pixel;
    if (from.geometry & 1)
      p.GS = {rectangle_gs->GetBufferPointer(), rectangle_gs->GetBufferSize()};
    if (from.geometry & 2) {
      auto *gs = point_gs[from.geometry >> 2 & 1].Get();
      p.GS = {gs->GetBufferPointer(), gs->GetBufferSize()};
    }
    ComPtr<ID3D12PipelineState> made;
    if (FAILED(device->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&made))))
      return false;
    pipeline_cache.Store(from.name, made.Get());
    return true;
  }
  void DebugMessages() {
    ComPtr<ID3D12InfoQueue> info;
    if (FAILED(device.As(&info)))
      return;
    for (uint64_t i = 0; i < info->GetNumStoredMessages(); ++i) {
      size_t size = 0;
      info->GetMessage(i, nullptr, &size);
      std::vector<uint8_t> data(size);
      auto *m = reinterpret_cast<D3D12_MESSAGE *>(data.data());
      if (SUCCEEDED(info->GetMessage(i, m, &size)) &&
          m->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
        std::fprintf(stderr, "NATIVE_D3D12_ERROR severity=%u id=%u %s\n",
                     m->Severity, m->ID, m->pDescription);
    }
    info->ClearStoredMessages();
  }
  // Where the shader finds the components of a texture.
  static uint32_t Swizzle(const NativeTexture &t, const CachedResource *image) {
    uint32_t swizzle = 0;
    const auto format = uint32_t(xenos::GetBaseFormat(t.info.format));
    for (unsigned c = 0; c < 4; ++c) {
      auto source = (t.fetch.swizzle >> (c * 3)) & 7;
      if (source < 4) {
        if (image && image->native_resolve && image->swap_rb) {
          if (source == 0)
            source = 2;
          else if (source == 2)
            source = 0;
        }
        if (format == 2 || format == 22 || format == 23 || format == 36 ||
            format == 58)
          source = 0;
        else if (format == 49)
          source = std::min(source, 1);
      }
      swizzle |= source << (c * 3);
    }
    return swizzle;
  }
  D3D12_SAMPLER_DESC Sampler(const rex::gpu::DXBCShader::SamplerBinding &s,
                             const xenos::RegisterFile &regs) const {
    auto f = regs.GetTextureFetch(s.fetch_constant);
    D3D12_SAMPLER_DESC sd{};
    auto filter = [&](xenos::TextureFilter i, xenos::TextureFilter v) {
      return uint32_t(i == xenos::TextureFilter::kUseFetchConst ? v : i) == 1;
    };
    sd.Filter = D3D12_ENCODE_BASIC_FILTER(
        filter(s.min_filter, f.min_filter) ? D3D12_FILTER_TYPE_LINEAR
                                           : D3D12_FILTER_TYPE_POINT,
        filter(s.mag_filter, f.mag_filter) ? D3D12_FILTER_TYPE_LINEAR
                                           : D3D12_FILTER_TYPE_POINT,
        D3D12_FILTER_TYPE_POINT, D3D12_FILTER_REDUCTION_TYPE_STANDARD);
    xenos::ClampMode clamp_x, clamp_y, clamp_z;
    xenos::GetClampModesForDimension(f, clamp_x, clamp_y, clamp_z);
    sd.AddressU = Address(uint32_t(clamp_x));
    sd.AddressV = Address(uint32_t(clamp_y));
    sd.AddressW = Address(uint32_t(clamp_z));
    sd.MaxAnisotropy = 1;
    // World materials repeat; menus, shadows and full-screen passes clamp
    // and keep the title's own filter.
    const auto repeats = [](D3D12_TEXTURE_ADDRESS_MODE mode) {
      return mode == D3D12_TEXTURE_ADDRESS_MODE_WRAP ||
             mode == D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
    };
    if (const uint32_t level =
            video_options.anisotropy.load(std::memory_order_relaxed);
        level > 1 && sd.Filter == D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT &&
        repeats(sd.AddressU) && repeats(sd.AddressV)) {
      sd.Filter = D3D12_FILTER_ANISOTROPIC;
      sd.MaxAnisotropy = level;
    }
    sd.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sd.MinLOD = 0;
    sd.MaxLOD = 0;
    if (uint32_t(f.border_color) == 1)
      std::fill_n(sd.BorderColor, 4, 1.0f);
    else if (uint32_t(f.border_color) == 2)
      sd.BorderColor[0] = sd.BorderColor[2] = 0.5f;
    else if (uint32_t(f.border_color) == 3)
      sd.BorderColor[1] = sd.BorderColor[2] = 0.5f;
    return sd;
  }
  // Changes when the guest writes near the vertices of a draw.
  uint64_t StreamsEpoch(const NativeIronManDraw &in) const {
    uint64_t latest = 0;
    for (const auto &stream : in.streams)
      latest = std::max(latest, texture_watch.RangeEpoch(stream.address, stream.size));
    return latest;
  }
  // Set while the last draw can be done again.
  bool repeat_possible = false;
  uint64_t repeat_epoch = 0;
  // The first and the last but one of the constants of the last draw.
  rex::gpu::DXBCShaderTranslator::SystemConstants repeat_system{};
  std::array<uint32_t, 192> repeat_fetch{};
  static bool ScaledImage(const CachedResource &image) {
    const SceneSize size(image.scene_size);
    return Scaled();
  }
  // Tells the shaders how much larger all is than for the title: by the target for the places of
  // pixels, and by what it samples for textures. The shadow maps keep their full size in a small
  // scene, and are what is sampled between texels, so they go first.
  void SetSizes(rex::gpu::DXBCShaderTranslator::SystemConstants &system, const NativeIronManDraw &in,
                const Draw &d) const {
    if (!upscaling)
      return;
    SetParts(system, in, d);
    bool of_scene = false, full = false;
    for (const auto &image : d.textures)
      if (image && image->native_resolve && !image->guest_resolution)
        (image->scene_size ? of_scene : full) = true;
    {
      const SceneSize size(d.colors[0] && d.colors[0]->scene_size);
      const float place[4] = {float(Width) / RenderWidth(), float(Height) / RenderHeight(), 1, 1};
      std::memcpy(system.edram_rt_clamp[3], place, sizeof(place));
    }
    const SceneSize size(of_scene && !full);
    const float wide = float(RenderWidth()) / Width, high = float(RenderHeight()) / Height;
    const float factors[2][4] = {{1 / wide, 1 / high, 1, 1}, {wide, high, 1, 1}};
    std::memcpy(system.edram_rt_clamp, factors, sizeof(factors));
    const uint32_t pixels[2] = {RenderWidth(), RenderHeight()};
    std::memcpy(system.edram_rt_clamp[2], pixels, sizeof(pixels));
  }
  // Tells the shaders which of their textures are images that the scene only has a part of. For
  // what Prepare-Dxbc.ps1 makes of the translator, in constants that nothing else here uses: the
  // size of each such image, and how much of it there is.
  void SetParts(rex::gpu::DXBCShaderTranslator::SystemConstants &system, const NativeIronManDraw &in,
                const Draw &d) const {
    using System = rex::gpu::DXBCShaderTranslator::SystemConstants;
    static_assert(offsetof(System, edram_poly_offset_front) % 16 == 0 &&
                  offsetof(System, edram_rt_clamp) - offsetof(System, edram_poly_offset_front) == 80 &&
                  offsetof(System, edram_blend_constant) - offsetof(System, edram_rt_keep_mask) == 48);
    auto *const bytes = reinterpret_cast<uint8_t *>(&system);
    const auto place_of = [&](uint32_t slot) {
      return bytes + (slot < 20 ? offsetof(System, edram_poly_offset_front) + slot * 4
                                : offsetof(System, edram_rt_keep_mask) + (slot - 20) * 4);
    };
    std::memset(place_of(0), 0, 80);
    std::memset(place_of(20), 0, 48);
    std::memset(system.edram_blend_constant, 0, sizeof(system.edram_blend_constant));
    uint32_t largest = 0;
    for (size_t i = 0; i < d.textures.size() && i < in.textures.size(); ++i) {
      const auto *image = d.textures[i].get();
      if (!image || !image->native_resolve || !image->scene_size ||
          (image->scene_width == image->room_width && image->scene_height == image->room_height))
        continue;
      const uint32_t packed = std::max(1u, HostPixel(image->width, image->room_width, Width)) |
                              std::max(1u, HostPixel(image->height, image->room_height, Height))
                                  << 16;
      std::memcpy(place_of(in.textures[i].binding.fetch_constant & 31), &packed, 4);
      if (image->width >= largest) {
        largest = image->width;
        system.edram_blend_constant[0] = float(image->scene_width) / float(image->room_width);
        system.edram_blend_constant[1] = float(image->scene_height) / float(image->room_height);
      }
    }
  }
  // Gives the draw the textures of some slots.
  void ReplaceTextures(const NativeIronManDraw &in, uint32_t slots, Draw &d) {
    const auto &regs = *in.registers;
    std::copy(std::begin(in.system.texture_swizzled_signs),
              std::end(in.system.texture_swizzled_signs),
              std::begin(repeat_system.texture_swizzled_signs));
    repeat_system.textures_resolution_scaled &= ~slots;
    for (size_t i = 0; i < in.textures.size(); ++i) {
      const auto &t = in.textures[i];
      const uint32_t slot = t.binding.fetch_constant;
      if (!(slots >> slot & 1))
        continue;
      auto image = GetTexture(t);
      if (image && image->native_resolve && !image->guest_resolution && ScaledImage(*image))
        repeat_system.textures_resolution_scaled |= 1u << slot;
      d.swizzles[i] = Swizzle(t, image.get());
      d.textures[i] = std::move(image);
    }
    for (size_t i = 0; i < in.samplers.size(); ++i)
      if (slots >> in.samplers[i].fetch_constant & 1)
        d.samplers[i] = Sampler(in.samplers[i], regs);
    const uint32_t *fetch =
        &regs.values[uint32_t(xenos::Register::SHADER_CONSTANT_FETCH_00_0)];
    for (uint32_t slot = 0; slot < 32; ++slot)
      if (slots >> slot & 1)
        std::copy_n(fetch + slot * 6, 6, repeat_fetch.data() + slot * 6);
    SetSizes(repeat_system, in, d);
    d.constants[0] = constant_store.Add(0, &repeat_system, sizeof(repeat_system));
    d.constants[4] = constant_store.Add(4, repeat_fetch.data(), sizeof(repeat_fetch));
  }
  // The last draw once more, with other constants for its shaders and textures in some
  // slots. Everything else is as it was, see repeated_draw.h. Gives what IronManRepeatDraw
  // does.
  uint32_t Repeat(const NativeIronManDraw &in, uint32_t textures) {
    if (!repeat_possible)
      return 1;
    if (draws.empty() || commands.empty() || commands.back().draw != draws.size() - 1)
      return 2;
    if (StreamsEpoch(in) != repeat_epoch)
      return 3;
    const size_t last = draws.size() - 1;
    draws.Append();  // This can move the others.
    try {
      Draw &d = draws[last + 1];
      d = draws[last];
      d.guest_packet = guest_draws;
      d.constants[1] = constant_store.Add(1, in.vs_constants.data(),
                                          in.vs_constants.size() * 4);
      d.constants[2] = constant_store.Add(2, in.ps_constants.data(),
                                          in.ps_constants.size() * 4);
      if (textures)
        ReplaceTextures(in, textures, d);
      if (d.solid)
        NameBentShape(in, d);
      index_count += d.index_count;
      Command command;
      command.draw = last + 1;
      command.guest_packet = d.guest_packet;
      commands.push_back(std::move(command));
    } catch (...) {
      draws.Drop();
      throw;
    }
    return 0;
  }
  // The pipeline that writes the places of the vertices of a draw, or null while it is made.
  ID3D12PipelineState *StreamOf(const NativeIronManDraw &in) {
    auto [it, added] = stream_pipelines.try_emplace(in.vs_key);
    if (added)
      it->second.pending = pso_workers.Enqueue(Mix(in.vs_key, 0x53747265616d4f75ull),
                                               antialiasing.StreamPipeline(*in.vs), false);
    return Ready(it->second, in.vs_key);
  }
  // The pipeline that draws something with holes in it from the sun. The title's own shader
  // leaves the holes out. Of its colors nothing is kept.
  ID3D12PipelineState *CutoutOf(const NativeIronManDraw &in) {
    const uint64_t key = Mix(in.vs_key, in.ps_key);
    auto [it, added] = cutout_pipelines.try_emplace(key);
    if (added) {
      D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
      if (in.impostor) {
        p = ray_tracing.ImpostorPipeline(*in.vs);
      } else {
        p.pRootSignature = root.Get();
        p.VS = {in.vs->data(), in.vs->size()};
        p.PS = {in.ps->data(), in.ps->size()};
      }
      p.SampleMask = UINT_MAX;
      p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      p.DSVFormat = RayTracing::kCutoutFormat;
      p.SampleDesc.Count = 1;
      p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      p.RasterizerState.DepthClipEnable = FALSE;
      p.DepthStencilState.DepthEnable = TRUE;
      p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
      p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;  // The sun is at 1.
      it->second.pending =
          pso_workers.Enqueue(Mix(key, 0x4375746f7574ull), p, false);
    }
    return Ready(it->second, in.vs_key);
  }
  ID3D12PipelineState *MirrorOf(const NativeIronManDraw &in) {
    const uint64_t key = Mix(in.vs_key, in.ps_key);
    auto [it, added] = mirror_pipelines.try_emplace(key);
    if (added) {
      D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
      p.pRootSignature = root.Get();
      p.VS = {in.vs->data(), in.vs->size()};
      p.PS = {in.ps->data(), in.ps->size()};
      p.SampleMask = UINT_MAX;
      p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      p.NumRenderTargets = 1;
      p.RTVFormats[0] = RayTracing::kMirrorFormat;
      p.DSVFormat = RayTracing::kMirrorDepth;
      p.SampleDesc.Count = 1;
      p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      p.RasterizerState.DepthClipEnable = TRUE;
      p.DepthStencilState.DepthEnable = TRUE;
      p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
      p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
      p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      p.BlendState.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_NOOP;
      it->second.pending = pso_workers.Enqueue(Mix(key, 0x4d6972726f72ull), p, false);
    }
    return Ready(it->second, in.vs_key);
  }
  // With the title's own shaders, as a draw of the scene.
  ID3D12PipelineState *UnlitOf(const NativeIronManDraw &in) {
    const auto raster = in.registers->Get<xenos::reg::PA_SU_SC_MODE_CNTL>();
    const auto cull = raster.cull_back    ? D3D12_CULL_MODE_BACK
                      : raster.cull_front ? D3D12_CULL_MODE_FRONT
                                          : D3D12_CULL_MODE_NONE;
    const bool turned = raster.face == 0;
    const uint64_t key =
        Mix(Mix(in.vs_key, in.ps_key), uint64_t(cull) << 1 | uint64_t(turned));
    auto [it, added] = unlit_pipelines.try_emplace(key);
    if (added) {
      D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
      p.pRootSignature = root.Get();
      p.VS = {in.vs->data(), in.vs->size()};
      p.PS = {in.ps->data(), in.ps->size()};
      p.SampleMask = UINT_MAX;
      p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      p.NumRenderTargets = 1;
      p.RTVFormats[0] = Unlit::kColor;
      p.DSVFormat = Unlit::kDepth;
      p.SampleDesc.Count = 1;
      p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      p.RasterizerState.CullMode = cull;
      p.RasterizerState.FrontCounterClockwise = turned;
      p.RasterizerState.DepthClipEnable = TRUE;
      p.DepthStencilState.DepthEnable = TRUE;
      p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
      p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
      p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      p.BlendState.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_NOOP;
      it->second.pending = pso_workers.Enqueue(Mix(key, 0x556e6c6974ull), p, false);
    }
    // Without it, something new has the light of the title for a frame or two, next to all else
    // with paths. It mostly takes a millisecond, so that is waited for, but not for the hundreds
    // that a new level has at once.
    if (auto &pending = it->second.pending; pending.valid()) {
      if (plain_frame != frame) {
        plain_frame = frame;
        plain_left = 6;
      }
      if (plain_left > 0) {
        const auto start = Clock::now();
        pending.wait_for(std::chrono::duration<double, std::milli>(plain_left));
        plain_left -=
            std::chrono::duration<double, std::milli>(Clock::now() - start).count();
      }
    }
    return Ready(it->second, in.vs_key);
  }
  // The same once more, with each triangle in its own place.
  ID3D12PipelineState *PaintOf(const NativeIronManDraw &in) {
    const uint64_t key = Mix(in.vs_key, in.ps_key);
    auto [it, added] = paint_pipelines.try_emplace(key);
    if (added) {
      D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
      p.pRootSignature = root.Get();
      p.VS = {in.vs->data(), in.vs->size()};
      p.PS = {in.ps->data(), in.ps->size()};
      p.GS = paint.Squares();
      p.SampleMask = UINT_MAX;
      p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      p.NumRenderTargets = 1;
      p.RTVFormats[0] = Paint::kColor;
      p.SampleDesc.Count = 1;
      p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      p.RasterizerState.DepthClipEnable = FALSE;
      Paint::SetBlend(p);
      it->second.pending = pso_workers.Enqueue(Mix(key, 0x5061696e74ull), p, false);
    }
    return Ready(it->second, in.vs_key);
  }
  // Names the mesh of a draw.
  static uint64_t MeshOf(const NativeIronManDraw &in) {
    uint64_t mesh = Mix(Mix(in.vs_key, in.index_key), in.indices.size());
    for (const auto &stream : in.streams)
      mesh = Mix(mesh, (uint64_t(stream.address) << 32) | stream.size);
    return mesh;
  }
  static constexpr uint32_t kPlaceSlot = 93;  // The third stream of the title.
  // How many vertices each plant has in a draw of grass, or 0 when that is not clear.
  static uint32_t PlantOf(const UnlitShader &unlit, std::span<const float> constants,
                          uint32_t vertices) {
    const size_t at = size_t(unlit.repeats_at) * 4;
    if (unlit.repeats_at == UINT32_MAX || at + 4 > constants.size())
      return 0;
    const float each = constants[at];
    const uint32_t count = each >= 3 && each <= 60000 ? uint32_t(each + 0.5f) : 0;
    return count && count % 3 == 0 && vertices % count == 0 ? count : 0;
  }
  // What paint.h needs of a draw that rays can hit.
  void PreparePaint(const NativeIronManDraw &in, Draw &d) {
    if (!paint.On() || !d.unlit || in.impostor || in.point)
      return;
    try {
      d.paint = PaintOf(in);
    } catch (const std::exception &e) {
      std::ofstream(output / "path-tracing.txt", std::ios::app) << e.what() << '\n';
      paint.Stop();
      return;
    }
    // All plants of a kind look the same and share one, whatever patch of ground they are in and
    // however many of them are drawn. The last stream only has where each of them is.
    if (d.grass && PlantOf(*d.unlit, in.vs_constants, uint32_t(in.indices.size()))) {
      d.look = Mix(0x506c616e74ull, in.vs_key);
      for (const auto &stream : in.streams)
        if (stream.fetch != kPlaceSlot)
          d.look = Mix(d.look, (uint64_t(stream.address) << 32) | stream.size);
      return;
    }
    // Where its vertices keep changing, it is still the same mesh.
    d.look = d.grass || (d.bends && !in.shape_key)
                 ? Mix(d.mesh, uint64_t(in.system.vertex_index_offset) << 32 ^
                                   uint64_t(in.system.vertex_index_min) << 16 ^
                                   in.system.vertex_index_max)
                 : d.straight_shape;
  }
  ID3D12PipelineState *ShineOf(const NativeIronManDraw &in) {
    const auto raster = in.registers->Get<xenos::reg::PA_SU_SC_MODE_CNTL>();
    const auto cull = raster.cull_back    ? D3D12_CULL_MODE_BACK
                      : raster.cull_front ? D3D12_CULL_MODE_FRONT
                                          : D3D12_CULL_MODE_NONE;
    const bool turned = raster.face == 0;
    const uint64_t key =
        Mix(in.vs_key, uint64_t(in.shine) << 8 | uint64_t(cull) << 1 | uint64_t(turned));
    auto [it, added] = shine_pipelines.try_emplace(key);
    if (added)
      it->second.pending = pso_workers.Enqueue(
          Mix(key, 0x5368696e65ull), ray_tracing.AimPipeline(*in.vs, in.shine, cull, turned), false);
    return Ready(it->second, in.vs_key);
  }
  ID3D12PipelineState *Ready(StreamPipeline &stream, uint64_t vs) {
    if (stream.pending.valid() && stream.pending.wait_for(std::chrono::seconds(0)) ==
                                      std::future_status::ready) {
      try {
        stream.pipeline = stream.pending.get();
      } catch (const std::exception &e) {
        // The object then moves as the ground does for TAA, which is only less sharp.
        target_log << "{\"kind\":\"stream_failed\",\"vs\":" << vs << "}\n";
      }
      stream.pending = {};
    }
    return stream.pipeline.Get();
  }
  // Names the form that a draw has now. The title uses the memory of a mesh for another one, so
  // its content counts too. Where that keeps changing, the mesh is one that bends.
  void NameShape(const NativeIronManDraw &in, Draw &d) {
    const uint64_t content = d.vertices ? Mix(d.vertices->serial, d.vertex_offset) : 0;
    if (mesh_contents.size() > 16384)
      mesh_contents.clear();
    auto &known = mesh_contents[d.mesh];
    if (known.content != content) {
      known.changes = frame - known.frame < 30 ? known.changes + 1 : 0;
      known.content = content;
      known.frame = frame;
    }
    d.bends = in.shape_key != 0 || known.changes >= 3;
    // Parts of a level share their vertices and indices, and start at another one of these.
    d.straight_shape = Mix(Mix(d.mesh, content),
                           uint64_t(in.system.vertex_index_offset) << 32 ^
                               uint64_t(in.system.vertex_index_min) << 16 ^
                               in.system.vertex_index_max);
    NameBentShape(in, d);
  }
  // Bones change the form, and that of the ground also depends on where the camera is. Only
  // the same constants give the same. A repeated draw needs this again.
  static void NameBentShape(const NativeIronManDraw &in, Draw &d) {
    d.shape = d.bends ? Mix(d.straight_shape,
                            Hash(in.vs_constants.data(), in.vs_constants.size() * 4))
                      : d.straight_shape;
  }
  // Which textures and constants of something shiny tell what it reflects.
  void PrepareShine(const NativeIronManDraw &in, Draw &d) {
    if (in.shine == ShineKind::kNone || !ray_tracing.Shine())
      return;
    d.shine_kind = in.shine;
    d.shine_textures.fill(UINT32_MAX);
    const auto &slots = in.shine_slots;
    for (uint32_t i = 0; i < in.textures.size(); ++i)
      for (size_t k = 0; k < 3; ++k)
        if (in.textures[i].binding.fetch_constant == slots[k] &&
            !in.textures[i].binding.is_signed &&
            in.textures[i].binding.dimension == xenos::FetchOpDimension::k2D)
          d.shine_textures[k] = i;
    d.shine_constants = in.shine_constants;
    if (std::ranges::find(d.shine_textures, UINT32_MAX) == d.shine_textures.end())
      d.shine = ShineOf(in);
  }
  void PrepareUnlit(const NativeIronManDraw &in, Draw &d) {
    if (!unlit.On() || !in.unlit || !in.ps)
      return;
    d.unlit = in.unlit;
    d.white = d.lit_by = 0;
    for (uint32_t i = 0; i < std::min<size_t>(in.textures.size(), 32); ++i)
      if (in.unlit->white >> in.textures[i].binding.fetch_constant & 1)
        d.white |= 1u << i;
    for (uint32_t i = 0; i < std::min<size_t>(in.textures.size(), 32); ++i)
      if (in.unlit->lit_by >> in.textures[i].binding.fetch_constant & 1)
        d.lit_by |= 1u << i;
    d.plain = UnlitOf(in);
  }
  // What a draw needs for the setting of the anti-aliasing.
  void PrepareSmoothing(const NativeIronManDraw &in, Draw &d,
                        rex::gpu::DXBCShaderTranslator::SystemConstants &system,
                        uint32_t native_pitch, uint32_t raster_scale, bool screen_space) {
    d.composite = in.composite;
    d.film = in.film;
    if (SceneIsWide() && d.colors[0]->scene_size && d.colors[0]->format == SceneFormat()) {
      system.flags |= 1u << 31;  // See Prepare-Dxbc.ps1.
      // The shadows that the title makes for the whole screen have another depth buffer.
      if (in.color_targets_written & 1 && d.dump_color_mask & 7 && !d.dump_depth_base)
        wide_drawn = frame;
    }
    d.world = d.solid = false;
    d.mask_depth = UINT32_MAX;
    d.light_maps = 0;
    d.sun_component = in.sun_component;
    if (in.sun_slot != UINT32_MAX && ray_tracing.Sun() && applied_rays & 4)
      for (uint32_t i = 0; i < std::min<size_t>(in.textures.size(), 32); ++i)
        if (in.textures[i].binding.fetch_constant == in.sun_slot)
          d.light_maps |= 1u << i;
    if (in.shadow_mask && ray_tracing.Sun())
      for (uint32_t i = 0; i < in.textures.size(); ++i)
        // Each texture is there for signed values too, and that one is mostly empty.
        if (in.textures[i].binding.fetch_constant == 0 && !in.textures[i].binding.is_signed &&
            in.textures[i].binding.dimension == xenos::FetchOpDimension::k2D)
          d.mask_depth = i;
    d.constant_offsets.fill(UINT32_MAX);
    d.stream = d.cutout = d.shine = d.mirror = d.plain = d.paint = nullptr;
    d.holed = d.grass = false;
    d.unlit = nullptr;
    d.sunny = {};
    d.moves = in.moves;
    d.can_shine = in.shine != ShineKind::kNone;
    d.lit = in.lit;
    d.in_world = in.world;
    d.glows.clear();
    if (lamps.On() && composite_frame != frame && !screen_space)
      d.glows = in.glows;
    d.light_constants = in.light_constants;
    const auto sides = in.registers->Get<xenos::reg::PA_SU_SC_MODE_CNTL>();
    d.ground = in.ground && sides.cull_back != sides.cull_front;
    d.turned = (sides.face == 0) == (sides.cull_back != 0);
    const uint32_t count = d.colors[0]->samples;
    if (count > 1) {
      // For cutouts that the title dithers into samples.
      system.sample_count_log2[0] = count >= 4;
      system.sample_count_log2[1] = 1;
    }
    if (in.composite && native_pitch == Width) {
      composite_frame = frame;
      // From here on this gives the one of full size, for the HUD.
      if (d.colors[0]->scene_size)
        upscaled_target = Color(d.colors[0]->base, d.colors[0]->guest_format, Width,
                                in.registers->Get<xenos::reg::RB_SURFACE_INFO>().msaa_samples);
    }
    const bool moves = antialiasing.Moves(), rays = ray_tracing.On() || lamps.On();
    if ((!moves && !rays) || composite_frame == frame ||
        native_pitch != Width || !d.depth_target || in.rectangle || screen_space)
      return;
    const auto &regs = *in.registers;
    const auto control = regs.Get<xenos::reg::RB_DEPTHCONTROL>();
    const auto &extent = in.viewport.xy_extent;
    const auto &offset = in.viewport.xy_offset;
    if (!control.z_enable || regs.Get<xenos::reg::RB_DEPTH_INFO>().depth_base != 0 ||
        offset[0] * raster_scale > 2 || offset[1] * raster_scale > 2 ||
        extent[0] * raster_scale < Width - 4 || extent[1] * raster_scale < Height - 4)
      return;
    // The scene. Each frame shows it from a part of a pixel beside the last one.
    if (moves) {
      const SceneSize size(d.colors[0]->scene_size);
      system.ndc_offset[0] += 2 * scene_jitter[0] / float(RenderWidth());
      system.ndc_offset[1] -= 2 * scene_jitter[1] / float(RenderHeight());
    }
    // The title draws water after all that is solid, and without its depth.
    if (in.shine == ShineKind::kWater && rays && in.placed && !in.point &&
        !control.z_write_enable && control.zfunc == xenos::CompareFunction::kGreaterEqual &&
        d.colors[0]->base == 720 && d.dump_color_mask & 7)
      PrepareShine(in, d);
    // Grass has its place in the world in another way, and rays do not have it.
    if (rays && !in.placed && control.z_write_enable && d.colors[0]->base == 720 &&
        control.zfunc == xenos::CompareFunction::kGreaterEqual && in.color_targets_written & 1 &&
        d.dump_color_mask & 7 && d.dump_blend_value == 0x00010001) {
      PrepareUnlit(in, d);
      if (paint.On() && d.unlit && !in.point) {
        d.grass = d.holed = true;
        d.mesh = MeshOf(in);
        d.stream = StreamOf(in);
        PreparePaint(in, d);
      }
    }
    if ((!in.world && !rays) || !in.placed || in.point || !control.z_write_enable ||
        control.zfunc != xenos::CompareFunction::kGreaterEqual || d.colors[0]->base != 720 ||
        !(in.color_targets_written & 1) || !(d.dump_color_mask & 7))
      return;
    d.world = moves && in.world;
    d.solid = rays;
    // A fence is a flat surface with holes in its texture, which rays would not see. The same
    // goes for glass.
    // The title mostly has its shaders leave the holes out, and not the test of alpha.
    const bool holes = in.holes || d.dump_color_control_value & 8;
    d.stops_rays = !holes && !in.impostor && d.dump_blend_value == 0x00010001;
    d.outline = UINT32_MAX;
    if (in.impostor)  // impostorTexture1 has its outline.
      for (uint32_t i = 0; i < in.textures.size(); ++i)
        if (in.textures[i].binding.fetch_constant == 1 && !in.textures[i].binding.is_signed &&
            in.textures[i].binding.dimension == xenos::FetchOpDimension::k2D)
          d.outline = i;
    if ((in.impostor ? d.outline != UINT32_MAX : holes) && in.ps && ray_tracing.Sun())
      d.cutout = CutoutOf(in);
    if (d.stops_rays)
      PrepareShine(in, d);
    PrepareUnlit(in, d);
    if (d.stops_rays && in.moves && in.ps && ray_tracing.Shine())
      d.mirror = MirrorOf(in);
    d.matrices = in.world;
    d.mesh = MeshOf(in);
    if (ray_tracing.On())
      NameShape(in, d);
    d.holed = !d.stops_rays && holes && d.dump_blend_value == 0x00010001;
    if (d.stops_rays || d.holed)
      PreparePaint(in, d);
    if (moves || ray_tracing.On())
      d.stream = StreamOf(in);
  }
  // How many of the samples the display adapter can do, with the memory that it has left.
  uint32_t PossibleSamples(uint32_t wanted) {
    const auto supported = [&](DXGI_FORMAT format, uint32_t count) {
      D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{};
      levels.Format = format;
      levels.SampleCount = count;
      return SUCCEEDED(device->CheckFeatureSupport(
                 D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels))) &&
             levels.NumQualityLevels > 0;
    };
    DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
    const bool known = memory_adapter &&
                       SUCCEEDED(memory_adapter->QueryVideoMemoryInfo(
                           0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory));
    for (uint32_t count = wanted; count > 1; count /= 2) {
      // One target for color and one for depth and stencil, and room for the title's own.
      const uint64_t bytes = uint64_t(render_width) * render_height * count * (4 + 8) +
                             (uint64_t(128) << 20);
      if (supported(DXGI_FORMAT_R8G8B8A8_UNORM, count) &&
          supported(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, count) &&
          (!known || memory.CurrentUsage + bytes <= memory.Budget))
        return count;
    }
    return 1;
  }
  void ApplySharpening() {
    try {
      antialiasing.SetSharpness(upscaling ? 0 : applied_sharpening, samples);
      finishing.SetSharpness(upscaling && !SceneIsWide() ? applied_sharpening : 0, 1);
    } catch (const std::exception &e) {
      antialiasing.SetSharpness(0, samples);
      finishing.SetSharpness(0, 1);
      std::ofstream(output / "antialiasing.txt", std::ios::app) << e.what() << '\n';
      std::fprintf(stderr, "NATIVE_ANTIALIASING %s\n", e.what());
    }
    target_log << "{\"kind\":\"sharpening\",\"frame\":" << frame
               << ",\"amount\":" << applied_sharpening
               << ",\"on\":" << (antialiasing.Sharpens() || finishing.Sharpens() ? "true" : "false") << "}\n";
  }
  // With Auto in steps of 8, so that a half, a quarter and an eighth of it are whole.
  std::pair<uint32_t, uint32_t> UpscaledFrom(float scale) const {
    const auto part = [&](uint32_t size, uint32_t title) {
      uint32_t result = std::max(title / 4, uint32_t(std::lround(size / scale)));
      if (applied_rate > 0 && result < size)
        result = (result + 4) / 8 * 8;
      return std::min(result, size);
    };
    return {part(render_width, Width), part(render_height, Height)};
  }
  // The size of the images of a scene, for that of the scene. Only some, so that they are not
  // made again all the time where it gets larger bit by bit.
  float RoomFor(float scale) const {
    if (!(applied_rate > 0))
      return scale;
    for (const float room : {3.0f, 2.0f, 1.5f, 1.25f})
      if (scale >= room - 0.001f)
        return room;
    return 1;
  }
  void ShowScene() {
    video_options.scene_shown.store(uint64_t(scene_width) << 32 | scene_height,
                                    std::memory_order_relaxed);
  }
  // Gives the scene its size and makes what upscaling needs, with nothing in flight.
  void SetUpscaling() {
    scene_width = room_width = render_width;
    scene_height = room_height = render_height;
    upscaling = scene_is_small = false;
    if (antialiasing.Mode() == SmoothingMode::kUpscale) {
      room_scale = RoomFor(applied_upscaling);
      std::tie(scene_width, scene_height) = UpscaledFrom(applied_upscaling);
      std::tie(room_width, room_height) = UpscaledFrom(room_scale);
      upscaler.Make(room_width, room_height, render_width, render_height, applied_rate > 0,
                    SceneIsWide());
      upscaling = true;
    } else {
      upscaler.Drop();
    }
    ShowScene();
    target_log << "{\"kind\":\"upscaling\",\"frame\":" << frame << ",\"on\":" << upscaling
               << ",\"from\":[" << scene_width << ',' << scene_height << "],\"room\":["
               << room_width << ',' << room_height << "],\"to\":[" << render_width << ','
               << render_height << "]}\n";
  }
  // The next frame makes what it draws to. What is there already can still be sampled at any
  // size, for as long as the title does not draw it again: the scene behind a menu.
  void DropTargets() {
    color_targets.clear();
    depth_targets.clear();
    last_main_color.reset();
    upscaled_target.reset();
    job.upscaled.reset();
    native_images.clear();
    cropped_images.clear();
    frame_textures.clear();
    // Those that are put together from parts have to start again.
    std::erase_if(resolved_images, [](const auto &entry) { return entry.second->compact; });
    sparse_atlases.clear();
    repeat_possible = false;
  }
  // Upscaling Quality > Auto, between two frames.
  void ApplyAutoScale() {
    const auto now = Clock::now();
    const double interval = std::chrono::duration<double, std::milli>(now - last_frame_end).count();
    last_frame_end = now;
    std::vector<std::pair<ironman::d3d12::AutoScale::Frame, float>> done;
    {
      std::lock_guard lock(done_lock);
      done.swap(done_frames);
    }
    if (!upscaling || !(applied_rate > 0))
      return;
    // What was measured in a menu or before loading says nothing about the scene that comes, and
    // its images may be larger than that needs.
    const bool new_level = last_texture_misses > 200;
    if (new_level)
      auto_scale.Start();
    else if (composite_frame + 2 < frame)
      auto_scale.Forget();
    for (auto &[measured, scale] : done) {
      measured.interval = interval / double(done.size());
      // Where the graphics card is what takes long, all before it waits. What waits least is
      // what would take longest without that.
      measured.wait = std::min(measured.wait, last_queue_wait);
      auto_scale.Add(measured, scale, applied_rate);
    }
    const float scale = auto_scale.Scale();
    // Smaller images only come right after a loading screen. New areas of a level load many
    // textures too, and there the larger ones were needed again seconds later, with a pause each
    // time.
    if (composite_frame != seen_composite) {
      if (composite_frame > seen_composite + 30)
        scene_back = composite_frame;
      seen_composite = composite_frame;
    }
    // A whole level has over a thousand at once, and a new area about two hundred.
    const bool shrink = new_level && (last_texture_misses > 600 || frame < scene_back + 120) &&
                        RoomFor(scale) > room_scale;
    if (scale == applied_upscaling && !shrink)
      return;
    if (RoomFor(scale) >= room_scale && !shrink) {
      // It has room. The next frame is drawn to another part of the same images.
      applied_upscaling = scale;
      std::tie(scene_width, scene_height) = UpscaledFrom(scale);
      repeat_possible = false;
      ShowScene();
      target_log << "{\"kind\":\"auto_scale\",\"frame\":" << frame << ",\"scale\":" << scale
                 << ",\"gpu_ms\":" << last_gpu << ",\"rate\":" << applied_rate << "}\n";
      return;
    }
    // Larger than before, or the images are larger than a new level needs.
    DrainRecording();
    if (renderer_failed.load(std::memory_order_acquire))
      return;
    Wait(next_fence - 1);
    job.draws.clear();
    job.commands.clear();
    job.main.reset();
    applied_upscaling = scale;
    DropTargets();
    try {
      SetUpscaling();
    } catch (const std::exception &e) {
      antialiasing.SetMode(SmoothingMode::kNone);
      wide_failed |= SceneIsWide();
      SetUpscaling();
      std::ofstream(output / "antialiasing.txt", std::ios::app) << e.what() << '\n';
    }
    target_log << "{\"kind\":\"auto_scale\",\"frame\":" << frame << ",\"scale\":"
               << applied_upscaling << ",\"gpu_ms\":" << last_gpu << ",\"rate\":" << applied_rate
               << ",\"new_images\":1,\"took_ms\":"
               << std::chrono::duration<double, std::milli>(Clock::now() - now).count() << "}\n";
  }
  // Between two frames, on the thread of the draws, as ChangeSize.
  // Whether the picture of the scene goes on above white, with nothing in flight. All images that
  // are as that picture are made again when they are needed.
  void SetWide(bool wide) {
    lamps.Set(false, false, samples);
    path_tracing.Set(false);
    ray_tracing.Set(false, false, false, false, samples);
    finishing.ReleaseImages();
    shared_picture.Reset();
    std::string why;
    try {
      wide_scene.Set(wide);
    } catch (const std::exception &e) {
      why = std::string(", ") + e.what();
      wide = false;
      wide_failed = true;
    }
    scene_format = wide ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    std::ofstream(output / "hdr.txt", std::ios::app)
        << "the scene " << (wide ? "goes on above white" : "ends at white") << why << '\n';
  }
  void ApplyAntialiasing() {
    const uint32_t smoothing = video_options.smoothing.load(std::memory_order_relaxed);
    const uint32_t wanted = video_options.samples.load(std::memory_order_relaxed);
    const float sharpening = video_options.sharpening.load(std::memory_order_relaxed);
    const float rate = video_options.upscaling_rate.load(std::memory_order_relaxed);
    const bool other_rate = (rate > 0) != (applied_rate > 0);
    if (rate != applied_rate)
      auto_scale.Forget();
    if (!other_rate)
      applied_rate = rate;
    const float upscale =
        !(rate > 0)  ? video_options.upscaling.load(std::memory_order_relaxed)
        : other_rate ? auto_scale.Scale()
                     : applied_upscaling;  // See ApplyAutoScale.
    // The title only draws to a picture of its own for the scene with an upscaler, and the HUD to
    // another one.
    const bool wide = video_options.hdr_shown.load(std::memory_order_relaxed) &&
                      smoothing == uint32_t(SmoothingMode::kUpscale) && upscaler.Possible() &&
                      !wide_failed;
    const bool same = wide == SceneIsWide() && !other_rate && smoothing == applied_smoothing && wanted == applied_samples &&
                      upscale == applied_upscaling;
    const uint32_t rays = video_options.rays.load(std::memory_order_relaxed);
    const bool wants_lamps = video_options.lamps.load(std::memory_order_relaxed);
    if (same && sharpening == applied_sharpening && rays == applied_rays &&
        wants_lamps == applied_lamps)
      return;
    DrainRecording();
    if (renderer_failed.load(std::memory_order_acquire))
      return;
    applied_sharpening = sharpening;
    const bool other_rays = rays != applied_rays, other_lamps = wants_lamps != applied_lamps;
    applied_rays = rays;
    applied_lamps = wants_lamps;
    if (same) {
      if (other_rays) {
        Wait(next_fence - 1);
        ray_tracing.SetQuality(rays >> 5 & 3);
        unlit.Set(rays >> 7 & 1);
        path_tracing.Set(rays >> 7 & 1);
        paint.Set((rays >> 7 & 1) && path_tracing.On());
        ray_tracing.Set(rays & 1, rays & 2, rays & 8, rays & 16, samples);
      }
      if (other_lamps) {
        Wait(next_fence - 1);
        lamps.Set(wants_lamps, ray_tracing.Possible(), samples);
      }
      if (!ray_tracing.On() && !lamps.On())
        surfaces.ReleaseImages();
      if (other_rays)
        DropSharedPicture();
      ApplySharpening();
      return;
    }
    Wait(next_fence - 1);
    applied_smoothing = smoothing;
    applied_samples = wanted;
    applied_upscaling = upscale;
    applied_rate = rate;
    // Nothing may keep the old targets while there are new ones.
    job.draws.clear();
    job.commands.clear();
    job.main.reset();
    if (upscaling || smoothing == uint32_t(SmoothingMode::kUpscale)) {
      DropTargets();
    } else {
      color_targets.clear();
      depth_targets.clear();
      last_main_color.reset();
      repeat_possible = false;
    }
    scene_history.Forget();
    samples = 1;
    if (wide != SceneIsWide())
      SetWide(wide);
    try {
      antialiasing.SetMode(SmoothingMode(std::min(smoothing, 4u)));
      samples = PossibleSamples(antialiasing.Mode() == SmoothingMode::kUpscale ? 1 : wanted);
      SetUpscaling();
    } catch (const std::exception &e) {
      antialiasing.SetMode(SmoothingMode::kNone);
      if (SceneIsWide()) {
        wide_failed = true;
        SetWide(false);
      }
      SetUpscaling();
      std::ofstream(output / "antialiasing.txt", std::ios::app) << e.what() << '\n';
      std::fprintf(stderr, "NATIVE_ANTIALIASING %s\n", e.what());
    }
    target_log << "{\"kind\":\"antialiasing\",\"frame\":" << frame
               << ",\"smoothing\":" << smoothing << ",\"wanted\":" << wanted
               << ",\"samples\":" << samples << "}\n";
    ApplySharpening();
    ray_tracing.SetQuality(rays >> 5 & 3);
        unlit.Set(rays >> 7 & 1);
        path_tracing.Set(rays >> 7 & 1);
        paint.Set((rays >> 7 & 1) && path_tracing.On());
        ray_tracing.Set(rays & 1, rays & 2, rays & 8, rays & 16, samples);
    lamps.Set(wants_lamps, ray_tracing.Possible(), samples);
    if (!ray_tracing.On() && !lamps.On())
      surfaces.ReleaseImages();
    DropSharedPicture();
  }
  void Add(const NativeIronManDraw &in) {
    repeat_possible = false;
    // One draw of 16 is measured and counted 16 times.
    const bool timed = guest_draws % 16 == 0;
    const auto start = timed ? Clock::now() : Clock::time_point{};
    // The record is filled in its place. A draw that ends early gives it back.
    Draw &d = draws.Append();
    struct Rollback {
      DrawList *list;
      ~Rollback() {
        if (list)
          list->Drop();
      }
    } rollback{&draws};
    d.alias_clear_target.reset();
    d.alias_clear_rects.clear();
    d.alias_clear_kind = in.alias_clear_kind;
    d.hud03_packed = 0;
    d.alias_clear_surface.reset();
    d.depth_write_surface.reset();
    d.color_write_mask = in.color_targets_written;
    d.point = in.point;
    d.snapshot_capture = false;
    d.bc1_producer = false;
    d.guest_packet = guest_draws;
    d.vs_key = in.vs_key;
    d.ps_key = in.ps_key;
    const auto &regs = *in.registers;
    const uint32_t pitch =
        regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch;
    // Draw-packet dump diagnostic fields (for IRONMAN_DUMP_DRAWS=1).
    const auto vte = regs.Get<xenos::reg::PA_CL_VTE_CNTL>();
    const bool screen_space = vte.vtx_xy_fmt || regs.Get<xenos::reg::PA_CL_CLIP_CNTL>().clip_disable;
    const auto particle_surface = regs.Get<xenos::reg::RB_SURFACE_INFO>();
    d.guest_msaa = particle_surface.msaa_samples;
    const auto particle_blend = regs.Get<xenos::reg::RB_BLENDCONTROL>();
    d.dump_screen_space = screen_space;
    d.dump_msaa_samples = uint32_t(particle_surface.msaa_samples);
    d.dump_blend_value = particle_blend.value;
    d.dump_color_mask = regs.Get<xenos::reg::RB_COLOR_MASK>().value;
    d.dump_color_control_value = regs.Get<xenos::reg::RB_COLORCONTROL>().value;
    d.dump_depth_control_value = regs.Get<xenos::reg::RB_DEPTHCONTROL>().value;
    d.dump_depth_base = regs.Get<xenos::reg::RB_DEPTH_INFO>().depth_base;
    d.dump_depth_only = in.ps_key == 0;
    CacheDumpShaders(in);
    if (!pitch || pitch > 4096)
      throw std::runtime_error("Invalid native surface pitch");
    if (AuditFrame() && pitch == 640 && in.vs_key == 15127336368909671628ull &&
        !in.streams.empty()) {
      const auto &stream = in.streams[0];
      const auto fetch = regs.GetVertexFetch(stream.fetch);
      const uint32_t vertex =
          in.indices.empty() ? 0
                             : in.indices[0] + in.system.vertex_index_offset;
      if (uint64_t(vertex) * 28 + 28 <= stream.size) {
        audit_log << "{\"event\":\"alias_clear_vertex\",\"frame\":" << frame
                  << ",\"packet\":" << guest_draws << ",\"depth\":"
                  << regs.Get<xenos::reg::RB_DEPTHCONTROL>().value
                  << ",\"depth_base\":"
                  << regs.Get<xenos::reg::RB_DEPTH_INFO>().depth_base
                  << ",\"stencil\":"
                  << regs.Get<xenos::reg::RB_STENCILREFMASK>().value
                  << ",\"scale_z\":" << in.system.ndc_scale[2]
                  << ",\"offset_z\":" << in.system.ndc_offset[2]
                  << ",\"vertex\":[";
        for (unsigned i = 0; i < 7; ++i) {
          float v;
          std::memcpy(&v, stream.data + vertex * 28 + i * 4, 4);
          v = xenos::GPUSwap(v, fetch.endian);
          if (i)
            audit_log << ',';
          audit_log << std::setprecision(12) << v;
        }
        audit_log << "]}\n";
      }
    }
    if (in.scissor.offset[0] >= pitch ||
        in.scissor.offset[1] >= TargetHeight(pitch)) {
      ++skipped[2];
      return;
    }
    const uint32_t native_pitch = in.direct_particle ? Width : pitch;
    const uint32_t raster_scale = in.direct_particle ? 2 : 1;
    d.guest_scissor = {uint32_t(in.scissor.offset[0]), uint32_t(in.scissor.offset[1]),
                       uint32_t(std::min(in.scissor.offset[0] + in.scissor.extent[0], pitch)),
                       uint32_t(std::min(in.scissor.offset[1] + in.scissor.extent[1],
                                         TargetHeight(pitch)))};
    d.color_count =
        std::max(1u, uint32_t(std::bit_width(in.color_targets_written)));
    // A pass that only writes depths names a target of its own that stays empty. With MSAA
    // that would take a lot of memory for nothing, so it is given that of the scene.
    const bool only_depth = SamplesOf(native_pitch) > 1 && d.color_count == 1 &&
                            !(in.color_targets_written & d.dump_color_mask & 1) &&
                            !(d.dump_color_mask & 15);
    for (unsigned i = 0; i < d.color_count; ++i) {
      auto info = regs.Get<xenos::reg::RB_COLOR_INFO>(
          xenos::reg::RB_COLOR_INFO::kRTRegisterIndices[i]);
      d.colors[i] =
          Color(only_depth ? 720u : uint32_t(info.color_base),
                only_depth ? 0u : uint32_t(info.color_format), native_pitch,
                particle_surface.msaa_samples);
    }
    if (hud03_probe && in.vs_key == 15127336368909671628ull &&
        in.ps_key == 17705105005705332572ull && d.colors[0] &&
        d.colors[0]->base == 1440 && d.colors[0]->pitch == 400 &&
        d.colors[0]->guest_format == 0 && d.colors[0]->width == 400 &&
        d.colors[0]->height == 400 &&
        particle_surface.msaa_samples == xenos::MSAASamples::k1X) {
      std::ostringstream fields;
      fields << ",\"vs\":" << in.vs_key << ",\"ps\":" << in.ps_key
             << ",\"color_base\":1440,\"color_pitch\":400"
             << ",\"color_format\":" << d.colors[0]->guest_format
             << ",\"color_width\":" << d.colors[0]->width
             << ",\"color_height\":" << d.colors[0]->height
             << ",\"color_msaa\":" << uint32_t(particle_surface.msaa_samples)
             << ",\"color_pitch_tiles\":"
             << (((400u << (particle_surface.msaa_samples >= xenos::MSAASamples::k4X)) +
                  79u) / 80u)
             << ",\"color_tile_rows\":"
             << (((400u << (particle_surface.msaa_samples >= xenos::MSAASamples::k2X)) +
                  15u) / 16u);
      g_hud03_probe_log.RecordEvent(frame, guest_draws, "producer", fields.str());
    }
    const auto depth_info = regs.Get<xenos::reg::RB_DEPTH_INFO>();
    if (auto control = regs.Get<xenos::reg::RB_DEPTHCONTROL>();
        control.z_enable || control.stencil_enable) {
      d.depth_target =
          Depth(TargetKey(depth_info.depth_base,
                          uint32_t(depth_info.depth_format), native_pitch),
                native_pitch, TargetHeight(native_pitch), native_pitch);
      if ((control.z_enable && control.z_write_enable) || control.stencil_enable)
        d.depth_write_surface = edram::Surface{
            depth_info.depth_base, pitch, uint32_t(depth_info.depth_format), 1,
            edram::Samples(d.guest_msaa), edram::Plane::kDepthStencil};
    }
    d.stencil_ref = regs.Get<xenos::reg::RB_STENCILREFMASK>().stencilref;
    d.pipeline = Pipeline(in, d);
    auto pack_alias_clear = [](float depth, uint32_t stencil) {
      if (!std::isfinite(depth))
        return uint32_t(stencil & 255);
      depth = std::clamp(depth, 0.0f, 1.0f);
      uint32_t depth24 =
          uint32_t(std::nearbyint(double(depth) * 16777216.0));
      if (depth24 > 0x7fffff)
        --depth24;
      depth24 = std::min(depth24, 0xffffffu);
      return (depth24 << 8) | (stencil & 255);
    };
    if (alias_clears && in.alias_clear && !no_depth &&
        (in.alias_clear_kind == NativeAliasClearKind::kBase720 ||
         in.alias_clear_kind == NativeAliasClearKind::kUi1440 ||
         in.alias_clear_kind == NativeAliasClearKind::kUi1440Strip)) {
      d.alias_clear_target =
          in.alias_clear_kind == NativeAliasClearKind::kBase720
              ? Color(720, 0, 1280)
          : in.alias_clear_kind == NativeAliasClearKind::kUi1440
              ? Color(1440, 0, pitch * 2)
              : Color(1440, 0, pitch);
      d.alias_clear_rects.push_back(
          {LONG(in.alias_clear_rect[0]), LONG(in.alias_clear_rect[1]),
           LONG(in.alias_clear_rect[2]), LONG(in.alias_clear_rect[3])});
      const uint32_t packed =
          pack_alias_clear(in.alias_clear_depth, in.alias_clear_stencil);
      for (unsigned i = 0; i < 4; ++i)
        d.alias_clear_color[i] = float((packed >> (i * 8)) & 255) / 255.0f;
      if (AuditFrame()) {
        const auto &rect = d.alias_clear_rects.front();
        audit_log << "{\"event\":\"native_alias_clear\",\"frame\":" << frame
                  << ",\"packet\":" << guest_draws
                  << ",\"depth\":" << in.alias_clear_depth
                  << ",\"packed\":" << packed << ",\"rect\":["
                  << rect.left << ',' << rect.top << ',' << rect.right << ','
                  << rect.bottom << "]}\n";
      }
    }
    if (hud_alias_clear && in.alias_clear_kind == NativeAliasClearKind::kHud1440) {
      const uint32_t packed =
          pack_alias_clear(in.alias_clear_depth, in.alias_clear_stencil);
      auto log_hud_alias_clear = [&](const char *event, const char *status,
                                      const char *reason) {
        if (!hud_alias_probe && !AuditFrame())
          return;
        audit_log << "{\"event\":\"" << event << "\",\"status\":\"" << status
                  << "\",\"frame\":" << frame << ",\"packet\":" << guest_draws
                  << ",\"reason\":\"" << reason << "\",\"guest_rect\":["
                  << in.alias_clear_guest_rect[0] << ','
                  << in.alias_clear_guest_rect[1] << ','
                  << in.alias_clear_guest_rect[2] << ','
                  << in.alias_clear_guest_rect[3] << "],\"mapped_rects\":[";
        for (size_t i = 0; i < in.alias_clear_mapped_rects.size(); ++i) {
          if (i)
            audit_log << ',';
          const auto &rect = in.alias_clear_mapped_rects[i];
          audit_log << '[' << rect[0] << ',' << rect[1] << ',' << rect[2]
                    << ',' << rect[3] << ']';
        }
        audit_log << "],\"depth\":" << std::setprecision(12)
                  << in.alias_clear_depth << ",\"stencil\":"
                  << in.alias_clear_stencil << ",\"packed\":" << packed
                  << ",\"rgba\":[";
        for (unsigned i = 0; i < 4; ++i) {
          if (i)
            audit_log << ',';
          audit_log << ((packed >> (i * 8)) & 255);
        }
        audit_log << "]}\n";
      };
      if (!in.alias_clear) {
        const char *reason = "unknown";
        switch (in.alias_clear_reject) {
        case NativeAliasClearReject::kStateMismatch:
          reason = "state_mismatch";
          break;
        case NativeAliasClearReject::kGeometry:
          reason = "geometry";
          break;
        case NativeAliasClearReject::kSampleCoverage:
          reason = "sample_coverage";
          break;
        case NativeAliasClearReject::kPartialTile:
          reason = "partial_tile";
          break;
        case NativeAliasClearReject::kNoCoverage:
          reason = "no_coverage";
          break;
        case NativeAliasClearReject::kDepthClip:
          reason = "depth_clip";
          break;
        default:
          break;
        }
        log_hud_alias_clear("hud_alias_clear_rejected", "rejected", reason);
      } else if (alias_clears && !no_depth) {
        d.alias_clear_target = Color(1440, 0, 160);
        const bool inside_depth =
            d.depth_target && in.alias_clear_guest_rect[0] >= 0 &&
            in.alias_clear_guest_rect[1] >= 0 &&
            in.alias_clear_guest_rect[2] <=
                int32_t(d.depth_target->width) &&
            in.alias_clear_guest_rect[3] <=
                int32_t(d.depth_target->height);
        bool inside = inside_depth && !in.alias_clear_mapped_rects.empty();
        for (const auto &source : in.alias_clear_mapped_rects) {
          const D3D12_RECT rect{LONG(source[0]), LONG(source[1]),
                                LONG(source[2]), LONG(source[3])};
          if (rect.left < 0 || rect.top < 0 ||
              rect.right > LONG(d.alias_clear_target->width) ||
              rect.bottom > LONG(d.alias_clear_target->height) ||
              rect.right <= rect.left || rect.bottom <= rect.top) {
            inside = false;
            break;
          }
          d.alias_clear_rects.push_back(rect);
        }
        if (!inside) {
          d.alias_clear_rects.clear();
          log_hud_alias_clear("hud_alias_clear_rejected", "rejected",
                              inside_depth ? "outside_destination"
                                           : "outside_depth_target");
        } else {
          for (unsigned i = 0; i < 4; ++i)
            d.alias_clear_color[i] =
                float((packed >> (i * 8)) & 255) / 255.0f;
          log_hud_alias_clear("hud_alias_clear", "matched", "none");
        }
      }
    }
    if (in.alias_clear_kind == NativeAliasClearKind::kHud1440Pitch200 ||
        in.alias_clear_kind == NativeAliasClearKind::kUniformDepth) {
      d.hud03_packed =
          pack_alias_clear(in.alias_clear_depth, in.alias_clear_stencil);
      const bool inside = d.depth_target && in.alias_clear_guest_rect[0] >= 0 &&
                    in.alias_clear_guest_rect[1] >= 0 &&
                    in.alias_clear_guest_rect[2] <=
                        int32_t(d.depth_target->width) &&
                    in.alias_clear_guest_rect[3] <=
                        int32_t(d.depth_target->height);
      if (inside) {
        d.alias_clear_surface = edram::Surface{
            depth_info.depth_base, pitch, uint32_t(depth_info.depth_format), 1,
            edram::Samples(d.guest_msaa), edram::Plane::kDepthStencil};
        const auto &coverage = in.alias_clear_guest_rect;
        d.alias_clear_coverage = {uint32_t(coverage[0]), uint32_t(coverage[1]),
                                  uint32_t(coverage[2]), uint32_t(coverage[3])};
      }
    }
    if (pitch < Width)
      ++offscreen_draws;
    else if ((d.colors[0]->format == DXGI_FORMAT_R8G8B8A8_UNORM ||
              d.colors[0]->format == DXGI_FORMAT_R16G16B16A16_FLOAT) &&
             in.color_targets_written)
      last_main_color = d.colors[0];
    uint64_t vkey = 0;
    size_t total = 0;
    std::array<uint32_t, 192> fetch{};
    std::memcpy(
        fetch.data(),
        &regs.values[uint32_t(xenos::Register::SHADER_CONSTANT_FETCH_00_0)],
        sizeof(fetch));
    uint64_t streams_identity = 0x76a146c493574123ull;
    for (const auto &s : in.streams) {
      streams_identity =
          Mix(streams_identity, (uint64_t(s.address) << 32) | s.size);
      auto *f =
          reinterpret_cast<xenos::VertexFetch *>(fetch.data() + s.fetch * 2);
      f->address = uint32_t(total / 4);
      total = Align(total + s.size + 16, 16);
    }
    if (!total)
      total = 64;
    // Only misses copy the streams. Content hashing detects guest allocation
    // reuse and dynamic writes; changing shader constants never invalidates VB.
    if (in.streams.size() == 1) {
      const auto &stream = in.streams[0];
      uint64_t version = 0;
      ScopeGuard lock;
      const uint64_t identity = (uint64_t(stream.address) << 32) | stream.size;
      const uint64_t region_epoch =
          texture_watch.RangeEpoch(stream.address, stream.size);
      const auto found = buffer_versions.find(identity);
      // A dynamic buffer is bound to its end, but the draw reads only the start.
      const uint32_t used =
          stream.used ? std::min(stream.used, stream.size) : stream.size;
      const size_t known = found != buffer_versions.end()
                               ? found->second.resource->shadow.size()
                               : 0;
      bool version_hit = false;
      if (buffer_watch && texture_watch.watch) {
        // No write near a mesh that was compared not long ago.
        if (found != buffer_versions.end() &&
            found->second.region_epoch == region_epoch &&
            found->second.check.Holds(frame, stream.address, stream.used)) {
          version_hit = true;
          d.vertices = found->second.resource;
          d.vertices->last_frame = frame;
          ++buffer_hits;
          ++buffer_version_hits;
        } else
          lock = texture_watch.Lock(stream.address, stream.size, version);
        if (!version_hit && found != buffer_versions.end() &&
            found->second.version == version &&
            found->second.resource->shadow.size() >= stream.used) {
          auto &cached = found->second;
          // A page version can miss a guest write, so also compare what
          // this draw reads (the saving popup froze on stale vertices).
          const bool compared =
              cached.check.Holds(frame, stream.address, stream.used);
          version_hit = compared ||
                        !std::memcmp(cached.resource->shadow.data(), stream.data,
                                     stream.used);
          if (version_hit) {
            if (!compared)
              cached.check.Matched(frame, stream.used);
            cached.region_epoch = region_epoch;
            d.vertices = cached.resource;
            d.vertices->last_frame = frame;
            ++buffer_hits;
            ++buffer_version_hits;
          }
        }
      }
      if (!d.vertices)
        for (auto &range : frame_streams) {
          const uint64_t delta = uint64_t(stream.address) - range.address;
          if (stream.address < range.address ||
              delta + used > range.size)
            continue;
          bool same =
              buffer_watch && texture_watch.watch && version <= range.version &&
              !std::memcmp(range.resource->shadow.data() + delta, stream.data,
                           used);
          if (same)
            ++buffer_version_hits;
          else {
            compare_bytes += used;
            same = std::memcmp(range.resource->shadow.data() + delta,
                               stream.data, used) == 0;
          }
          if (same) {
            d.vertices = range.resource;
            d.vertex_offset = delta;
            ++buffer_hits;
            break;
          }
        }
      if (!d.vertices) {
        // Only that start is copied. The whole buffers were 24 MB in each frame
        // of a large level.
        const uint32_t extent =
            ironman::d3d12::UploadExtent(used, stream.size, known);
        hash_bytes += extent;
        vkey = Mix(0, Mix(Mix(Mix(stream.address, stream.size), extent),
                          Hash(stream.data, std::min<size_t>(extent, 65536))));
        d.vertices = GetBuffer(vkey, stream.data, extent, "single_vertex_stream", true);
        if (d.vertices->shadow.empty())
          d.vertices->shadow = ShadowMemory::Get().Copy(stream.data, extent);
        frame_streams.push_back({stream.address, extent, d.vertices, version});
      }
      if (buffer_watch && texture_watch.watch && !d.vertex_offset && !version_hit)
        buffer_versions[identity] = {{version, d.vertices}};
    } else {
      uint64_t version = 0;
      ScopeGuard memory_lock;
      if (buffer_watch && texture_watch.watch)
        memory_lock = texture_watch.LockStreams(in.streams, version);
      if (buffer_watch && texture_watch.watch)
        if (auto cached = buffer_versions.find(streams_identity);
            cached != buffer_versions.end() &&
            cached->second.version == version) {
          d.vertices = cached->second.resource;
          d.vertices->last_frame = frame;
          ++buffer_hits;
          ++buffer_version_hits;
        }
      if (!d.vertices) {
        for (const auto &s : in.streams) {
          hash_bytes += s.size;
          vkey = Mix(vkey, Mix(Mix(s.address, s.size),
                               Hash(s.data, std::min<size_t>(s.size, 65536))));
        }
        if (auto cached = buffers.find(vkey); cached != buffers.end()) {
          ++buffer_hits;
          d.vertices = cached->second;
          d.vertices->last_frame = frame;
        } else {
          std::vector<uint8_t> packed(total);
          size_t at = 0;
          for (const auto &s : in.streams) {
            std::memcpy(packed.data() + at, s.data, s.size);
            at = Align(at + s.size + 16, 16);
          }
          d.vertices = GetBuffer(vkey, packed.data(), packed.size(), "packed_vertex_stream");
        }
        if (buffer_watch && texture_watch.watch)
          buffer_versions[streams_identity] = {{version, d.vertices}};
      }
    }
    d.indices = GetBuffer(Mix(in.index_key, 0xa7b4893dull), in.indices.data(),
                          in.indices.size() * 4, "index");
    auto system = in.system;
    PrepareSmoothing(in, d, system, native_pitch, raster_scale, screen_space);
    d.constants[1] = constant_store.Add(1, in.vs_constants.data(),
                                        in.vs_constants.size() * 4);
    d.constants[2] = constant_store.Add(2, in.ps_constants.data(),
                                        in.ps_constants.size() * 4);
    d.constants[3] = constant_store.Add(
        3,
        &regs.values[uint32_t(xenos::Register::SHADER_CONSTANT_BOOL_000_031)],
        160);
    d.constants[4] = constant_store.Add(4, fetch.data(), sizeof(fetch));
    static constexpr std::array<uint8_t, 16> no_constants{};
    d.constants[5] = {no_constants.data(), no_constants.size()};
    const auto texture_start = timed ? Clock::now() : Clock::time_point{};
    if (timed)
      buffer_cpu_ms +=
          16 * std::chrono::duration<double, std::milli>(texture_start - start)
                   .count();
    for (const auto &t : in.textures) {
      auto image = GetTexture(t);
      // Rendered images have other texels than the guest. The
      // shaders need to know this for texel offsets and filter weights.
      if (image && image->native_resolve && !image->guest_resolution &&
          ScaledImage(*image)) {
        system.textures_resolution_scaled |= 1u << t.binding.fetch_constant;
      }
      // Producer-to-consumer diagnostics (IRONMAN_PTC_TRACE=1, read-only).
      // Matches on the guest fetch address (t.fetch.base_address << 12), the
      // same value GetTexture() uses to key resolved_images; the derived
      // TextureInfo address is logged separately as info_addr for
      // discrepancy diagnosis. Logs every binding whose fetch address matches
      // one of the three resolved-copy destinations, or the suspect BC1
      // texture when the draw also writes EDRAM tile base 1440 at pitch 160.
      // Ordering: the GetTexture() diagnostics for this binding (seq strictly
      // smaller) are emitted before this ptc_bind event. seq is a monotonic
      // CPU-side event-order counter, not a guest packet counter and not a
      // GPU completion indicator.
      if (ptc_trace) {
        const uint32_t ptc_taddr = t.fetch.base_address << 12;
        const uint32_t ptc_info_addr = t.info.memory.base_address;
        const bool ptc_dest_match = ptc_taddr == 283095040u ||
                                    ptc_taddr == 206036992u ||
                                    ptc_taddr == 206139392u;
        const auto ptc_color_info = regs.Get<xenos::reg::RB_COLOR_INFO>(
            xenos::reg::RB_COLOR_INFO::kRTRegisterIndices[0]);
        const bool ptc_bc1_producer = ptc_taddr == 387915776u &&
                                      ptc_color_info.color_base == 1440 &&
                                      pitch == 160;
        if (ptc_dest_match || ptc_bc1_producer) {
          target_log << "{\"event\":\"ptc_bind\",\"seq\":" << PtcSeq()
                     << ",\"frame\":" << frame << ",\"packet\":" << guest_draws
                     << ",\"addr\":" << ptc_taddr
                     << ",\"info_addr\":" << ptc_info_addr
                     << ",\"w\":" << (t.fetch.size_2d.width + 1)
                     << ",\"h\":" << (t.fetch.size_2d.height + 1)
                     << ",\"fmt\":" << uint32_t(t.fetch.format)
                     << ",\"bf\":"
                     << uint32_t(xenos::GetBaseFormat(t.fetch.format))
                     << ",\"signed\":" << (t.binding.is_signed ? 1 : 0)
                     << ",\"dim\":" << uint32_t(t.binding.dimension)
                     << ",\"vs\":" << uint64_t(in.vs_key)
                     << ",\"ps\":" << uint64_t(in.ps_key)
                     << ",\"edram_base\":" << ptc_color_info.color_base
                     << ",\"pitch\":" << pitch
                     << ",\"ct_base\":"
                     << (d.colors[0] ? d.colors[0]->base : 0)
                     << ",\"got_image\":" << (image ? 1 : 0)
                     << ",\"native_resolve\":"
                     << (image && image->native_resolve ? 1 : 0);
          if (image)
            target_log << ",\"res_w\":" << image->width
                       << ",\"res_h\":" << image->height
                       << ",\"res_fmt\":" << int(image->format)
                       << ",\"res_phys_begin\":" << image->physical_begin
                       << ",\"res_phys_end\":" << image->physical_end;
          target_log << "}\n";
          if (ptc_bc1_producer)
            target_log << "{\"event\":\"ptc_bc1_producer\",\"seq\":"
                       << PtcSeq() << ",\"frame\":" << frame
                       << ",\"packet\":" << guest_draws
                       << ",\"addr\":" << ptc_taddr
                       << ",\"info_addr\":" << ptc_info_addr
                       << ",\"edram_base\":" << ptc_color_info.color_base
                       << ",\"pitch\":" << pitch
                       << ",\"vs\":" << uint64_t(in.vs_key)
                       << ",\"ps\":" << uint64_t(in.ps_key)
                       << ",\"got_image\":" << (image ? 1 : 0) << "}\n";
        }
      }
      // Opt-in producer suppression diagnostic
      // (IRONMAN_NATIVE_SUPPRESS_BC1_PRODUCER=1): mark the black-polygon
      // producer draw - shader keys + the zero-filled 32x32 BC1 at 0x171F2000
      // bound as a valid unsigned resource - writing EDRAM base 1440 at pitch
      // 160. Only the DrawIndexedInstanced submission is skipped at execute
      // time; alias clears, targets, and all other draws are unchanged.
      if (suppress_bc1_producer && !d.bc1_producer &&
          uint64_t(in.vs_key) == 17016073493472753948ull &&
          uint64_t(in.ps_key) == 8274906060710989791ull && pitch == 160 &&
          image && !t.binding.is_signed &&
          uint32_t(t.fetch.base_address) << 12 == 387915776u &&
          image->width == 32 && image->height == 32 &&
          (image->format == DXGI_FORMAT_BC1_UNORM ||
           image->format == DXGI_FORMAT_BC1_UNORM_SRGB) &&
          image->blocks_zero) {
        const auto sbp_color_info = regs.Get<xenos::reg::RB_COLOR_INFO>(
            xenos::reg::RB_COLOR_INFO::kRTRegisterIndices[0]);
        if (sbp_color_info.color_base == 1440) {
          d.bc1_producer = true;
          std::lock_guard<std::mutex> lock(texture_trace_mutex);
          texture_trace
              << "{\"event\":\"bc1_producer_suppressed\",\"frame\":" << frame
              << ",\"packet\":" << guest_draws
              << ",\"vs\":" << uint64_t(in.vs_key)
              << ",\"ps\":" << uint64_t(in.ps_key) << ",\"addr\":"
              << (uint32_t(t.fetch.base_address) << 12)
              << ",\"fmt\":" << int(image->format)
              << ",\"edram_base\":" << sbp_color_info.color_base
              << ",\"pitch\":" << pitch << "}\n";
        }
      }
      // Narrow probe: the defective reticle draw (verified ps_key 8274906060710989791,
      // which is shared with other draws, so also require the bound texture to be
      // 58x58). Logs the resource actually bound to the reticle draw itself.
      if (texture_probe && uint64_t(in.ps_key) == 8274906060710989791ull && image &&
          image->width == 58 && image->height == 58) {
        std::lock_guard<std::mutex> lock(texture_trace_mutex);
        texture_trace << "{\"event\":\"reticle_draw_tex\",\"dxgi\":"
                      << int(image->format) << ",\"w\":" << image->width
                      << ",\"h\":" << image->height << ",\"guest_bf\":"
                      << uint32_t(xenos::GetBaseFormat(t.info.format))
                      << ",\"fmt\":" << uint32_t(t.info.format) << "}\n";
      }
      // Per-draw state probe for the verified reticle draw: logs hud_alpha,
      // blend, scissor, viewport, vertex/index counts, and the first vertex's
      // position+UV so we can confirm UVs reference the intended reticle pixels
      // and whether hud_alpha/alpha-test fires. Read-only; no render change.
      if (texture_probe && uint64_t(in.ps_key) == 8274906060710989791ull && image &&
          image->width == 58 && image->height == 58) {
        std::lock_guard<std::mutex> lock(texture_trace_mutex);
        const auto blend = regs.Get<xenos::reg::RB_BLENDCONTROL>();
        texture_trace
            << "{\"event\":\"reticle_draw_state\",\"frame\":" << frame
            << ",\"packet\":" << guest_draws << ",\"hud_alpha\":"
            << uint32_t(in.hud_alpha) << ",\"blend\":" << blend.value
            << ",\"scissor_off\":[" << in.scissor.offset[0] << ","
            << in.scissor.offset[1] << "],\"scissor_ext\":["
            << in.scissor.extent[0] << "," << in.scissor.extent[1]
            << "],\"viewport_ext\":[" << in.viewport.xy_extent[0] << ","
            << in.viewport.xy_extent[1] << "],\"indices\":" << in.indices.size()
            << ",\"streams\":" << in.streams.size() << ",\"rect\":"
            << uint32_t(in.rectangle) << ",\"point\":" << uint32_t(in.point)
            << ",\"depth_enable\":"
            << uint32_t(regs.Get<xenos::reg::RB_DEPTHCONTROL>().z_enable)
            << ",\"alpha_test_enable\":"
            << uint32_t(regs.Get<xenos::reg::RB_COLORCONTROL>().alpha_test_enable)
            << ",\"colorcontrol\":"
            << regs.Get<xenos::reg::RB_COLORCONTROL>().value
            << ",\"surface_pitch\":"
            << regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch
            << ",\"msaa\":"
            << uint32_t(regs.Get<xenos::reg::RB_SURFACE_INFO>().msaa_samples)
            << ",\"color_mask\":"
            << regs.Get<xenos::reg::RB_COLOR_MASK>().value
            << ",\"ps_writes\":"
            << uint32_t(in.color_targets_written) << "}\n";
        // Dump first vertex (position + UV) from the first stream for UV analysis.
        if (!in.streams.empty() && in.streams[0].data &&
            in.streams[0].size >= 28) {
          float v[7];
          std::memcpy(v, in.streams[0].data, 28);
          texture_trace << "{\"event\":\"reticle_vertex0\",\"frame\":" << frame
                        << ",\"packet\":" << guest_draws << ",\"v0\":[";
          for (int i = 0; i < 7; ++i) {
            if (i)
              texture_trace << ',';
            texture_trace << std::setprecision(9) << v[i];
          }
          texture_trace << "]}\n";
        }
      }
      // Per-draw correlation for the two all-zero 32x32 BC1 candidate textures
      // (guest addresses 0x121D9000 / 0x171F2000, the only 32x32 BC1 textures
      // that are black at texel (20,8) per PIX event 1668). Logs the bound
      // texture's address + DXGI format alongside the draw's shader key, blend,
      // alpha-test state (RB_COLORCONTROL + system-cbuffer flags/ref), hud_alpha,
      // scissor/viewport, the first 256 bytes of vertex stream 0, the vertex
      // fetch descriptor, and (once per vs_key) the vertex shader bytecode so
      // the per-attribute format can be parsed offline to reconstruct the
      // interpolated vertex alpha. Read-only; no render change. Gated to the two
      // candidate addresses so the cap is not exhausted by unrelated 32x32 BC1
      // textures (tan/blue) before the black polygon appears.
      if (texture_probe) {
        const uint32_t taddr = t.info.memory.base_address;
        if (image && image->width == 32 && image->height == 32 &&
            (image->format == DXGI_FORMAT_BC1_UNORM ||
             image->format == DXGI_FORMAT_BC1_UNORM_SRGB) &&
            (taddr == 303927296u || taddr == 387915776u)) {
          static std::atomic<uint32_t> bc1_draw_logs{0};
          if (bc1_draw_logs.fetch_add(1) < 512) {
            std::lock_guard<std::mutex> lock(texture_trace_mutex);
            const auto blend = regs.Get<xenos::reg::RB_BLENDCONTROL>();
            const auto cc = regs.Get<xenos::reg::RB_COLORCONTROL>();
            const auto raster = regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>();
            const auto rb_depth = regs.Get<xenos::reg::RB_DEPTHCONTROL>();
            // Render-target / vertex-index correlation (read-only). The color
            // target is the already-selected d.colors[0] (ColorTarget) built at
            // target-selection time; the raw RB registers are logged alongside so
            // the EDRAM tile base and surface pitch can be cross-checked offline.
            const auto color_info0 = regs.Get<xenos::reg::RB_COLOR_INFO>(
                xenos::reg::RB_COLOR_INFO::kRTRegisterIndices[0]);
            const auto surface_info = regs.Get<xenos::reg::RB_SURFACE_INFO>();
            const auto depth_info = regs.Get<xenos::reg::RB_DEPTH_INFO>();
            const auto *ct = d.colors[0].get();
            texture_trace
                << "{\"event\":\"bc1_draw_state\",\"frame\":" << frame
                << ",\"packet\":" << guest_draws << ",\"addr\":" << taddr
                << ",\"dxgi\":" << int(image->format) << ",\"w\":"
                << image->width << ",\"h\":" << image->height
                << ",\"ps_key\":" << uint64_t(in.ps_key) << ",\"vs_key\":"
                << uint64_t(in.vs_key) << ",\"hud_alpha\":"
                << uint32_t(in.hud_alpha) << ",\"blend\":" << blend.value
                << ",\"alpha_test_enable\":"
                << uint32_t(cc.alpha_test_enable) << ",\"colorcontrol\":"
                << cc.value << ",\"alpha_ref\":"
                << regs.Get<float>(xenos::Register::RB_ALPHA_REF)
                << ",\"sys_flags\":" << in.system.flags
                << ",\"sys_alpha_ref\":" << in.system.alpha_test_reference
                << ",\"scissor_off\":[" << in.scissor.offset[0] << ","
                << in.scissor.offset[1] << "],\"scissor_ext\":["
                << in.scissor.extent[0] << "," << in.scissor.extent[1]
                << "],\"viewport_ext\":[" << in.viewport.xy_extent[0] << ","
                << in.viewport.xy_extent[1] << "],\"indices\":"
                << in.indices.size() << ",\"streams\":" << in.streams.size()
                << ",\"rect\":" << uint32_t(in.rectangle) << ",\"point\":"
                << uint32_t(in.point);
            // Depth/cull state: determines whether the quad is depth-rejected
            // or back-face culled on Xbox 360 but not in the recomp.
            texture_trace
                << ",\"cull_cntl\":" << raster.value
                << ",\"cull_back\":" << uint32_t(raster.cull_back)
                << ",\"cull_front\":" << uint32_t(raster.cull_front)
                << ",\"depth_ctrl\":" << rb_depth.value
                << ",\"depth_enable\":" << uint32_t(rb_depth.z_enable)
                << ",\"zfunc\":" << uint32_t(rb_depth.zfunc)
                << ",\"zwrite\":" << uint32_t(rb_depth.z_write_enable)
                << ",\"color_targets_written\":" << in.color_targets_written
                << ",\"surface_pitch\":" << surface_info.surface_pitch
                << ",\"color_info0\":" << color_info0.value
                << ",\"color_info0_base\":" << color_info0.color_base
                << ",\"color_info0_format\":"
                << uint32_t(color_info0.color_format)
                << ",\"depth_base\":" << depth_info.depth_base
                << ",\"vertex_index_offset\":" << in.system.vertex_index_offset
                << ",\"vertex_index_min\":" << in.system.vertex_index_min
                << ",\"vertex_index_max\":" << in.system.vertex_index_max
                // d.vertex_offset is a BYTE offset into the cached native vertex
                // buffer, NOT the Xbox 360 vertex-index offset (that is
                // in.system.vertex_index_offset above).
                << ",\"vertex_offset_bytes\":" << d.vertex_offset
                << ",\"color_target\":{";
            if (ct) {
              texture_trace << "\"base\":" << ct->base << ",\"pitch\":"
                            << ct->pitch << ",\"dxgi\":" << int(ct->format)
                            << ",\"guest_format\":" << ct->guest_format
                            << ",\"width\":" << ct->width
                            << ",\"height\":" << ct->height;
            } else {
              texture_trace << "\"missing\":true";
            }
            texture_trace << "},\"indices_raw\":[";
            for (size_t i = 0; i < in.indices.size() && i < 6; ++i) {
              if (i)
                texture_trace << ',';
              texture_trace << in.indices[i];
            }
            // Converted indices: the value the vertex fetch actually uses
            // (in.indices[i] + in.system.vertex_index_offset).
            texture_trace << "],\"indices_converted\":[";
            for (size_t i = 0; i < in.indices.size() && i < 6; ++i) {
              if (i)
                texture_trace << ',';
              texture_trace << (in.indices[i] + in.system.vertex_index_offset);
            }
            texture_trace << "]}\n";
            if (!in.streams.empty() && in.streams[0].data &&
                in.streams[0].size > 0) {
              const auto &s0 = in.streams[0];
              const size_t dump = std::min<size_t>(s0.size, 256);
              static const char hex[] = "0123456789abcdef";
              texture_trace << "{\"event\":\"bc1_vertex0\",\"frame\":" << frame
                            << ",\"packet\":" << guest_draws << ",\"addr\":"
                            << taddr << ",\"fetch\":" << s0.fetch
                            << ",\"size\":" << s0.size << ",\"bytes\":\"";
              for (size_t i = 0; i < dump; ++i) {
                const uint8_t b = s0.data[i];
                texture_trace << hex[b >> 4] << hex[b & 15];
              }
              // VertexFetch is 2 dwords (base address + endian/size); dump 8
              // dwords for context. The per-attribute format/stride is NOT here
              // — it lives in the vertex shader fetch instructions (see VS dump).
              const size_t foff = size_t(s0.fetch) * 2;
              texture_trace << "\",\"fetch_dwords\":\"";
              for (size_t i = 0; i < 8 && foff + i < fetch.size(); ++i) {
                const uint32_t w = fetch[foff + i];
                for (int s = 28; s >= 0; s -= 4)
                  texture_trace << hex[(w >> s) & 0xF];
              }
              texture_trace << "\"}\n";
            }
            // One-time vertex-shader bytecode dump per vs_key so the
            // per-attribute vertex format (which attribute is the color, its
            // format/offset) can be parsed offline to decode and interpolate
            // the vertex alpha. The raw vertex bytes are the VS input; the final
            // per-pixel alpha is the VS output interpolated across the triangle.
            if (in.vs && !in.vs->empty()) {
              static std::unordered_set<uint64_t> dumped_vs;
              if (dumped_vs.insert(uint64_t(in.vs_key)).second) {
                const std::string vs_path =
                    (output / ("bc1_vs_" + std::to_string(uint64_t(in.vs_key)) +
                               ".dxbc"))
                        .string();
                std::ofstream vf(vs_path, std::ios::binary);
                if (vf)
                  vf.write(reinterpret_cast<const char *>(in.vs->data()),
                           std::streamsize(in.vs->size()));
                texture_trace << "{\"event\":\"bc1_vs_dump\",\"vs_key\":"
                              << uint64_t(in.vs_key) << ",\"bytes\":"
                              << in.vs->size() << ",\"path\":\"";
                for (char c : vs_path) {
                  if (c == '\\' || c == '"')
                    texture_trace << '\\';
                  texture_trace << c;
                }
                texture_trace << "\"}\n";
              }
            }
          }
        }
      }
      d.textures.push_back(image);
      if (hud03_probe && frame < 3600 && t.fetch.size_2d.width == 351 &&
          t.fetch.size_2d.height == 351) {
        std::ostringstream fields;
        fields << ",\"command\":" << commands.size()
               << ",\"vs\":" << d.vs_key << ",\"ps\":" << d.ps_key
               << ",\"address\":" << (t.fetch.base_address << 12)
               << ",\"resolve_version\":"
               << (image ? image->resolve_generation : 0);
        g_hud03_probe_log.RecordEvent(frame, guest_draws, "resolve_bind",
                                     fields.str());
      }
      d.texture_dimensions.push_back(t.binding.dimension);
      d.swizzles.push_back(Swizzle(t, image.get()));
    }
    for (const auto &s : in.samplers)
      d.samplers.push_back(Sampler(s, regs));
    d.viewport = {float(in.viewport.xy_offset[0]),
                  float(in.viewport.xy_offset[1]),
                  float(in.viewport.xy_extent[0]),
                  float(in.viewport.xy_extent[1]),
                  in.viewport.z_min,
                  in.viewport.z_max};
    d.viewport.TopLeftX *= raster_scale;
    d.viewport.TopLeftY *= raster_scale;
    d.viewport.Width *= raster_scale;
    d.viewport.Height *= raster_scale;
    d.scissor = {
        LONG(std::min(in.scissor.offset[0] * raster_scale, d.colors[0]->width)),
        LONG(
            std::min(in.scissor.offset[1] * raster_scale, d.colors[0]->height)),
        LONG(std::min((in.scissor.offset[0] + in.scissor.extent[0]) *
                          raster_scale,
                      d.colors[0]->width)),
        LONG(std::min((in.scissor.offset[1] + in.scissor.extent[1]) *
                          raster_scale,
                      d.colors[0]->height))};
    d.index_count = uint32_t(in.indices.size());
    index_count += d.index_count;
    std::memcpy(d.blend, &regs.values[uint32_t(xenos::Register::RB_BLEND_RED)],
                16);
    const auto blend_control = regs.Get<xenos::reg::RB_BLENDCONTROL>();
    const auto constant_alpha = [](uint32_t factor) {
      return factor == 14 || factor == 15;
    };
    if (constant_alpha(uint32_t(blend_control.color_srcblend)) ||
        constant_alpha(uint32_t(blend_control.color_destblend)))
      std::fill_n(d.blend, 3, d.blend[3]);
    if (in.ps && (regs.Get<xenos::reg::RB_COLOR_MASK>().value & 15))
      last_color_base = regs.Get<xenos::reg::RB_COLOR_INFO>().color_base;
    if ((metadata || audit) && frame == 1800) {
      target_log << "{\"kind\":\"draw\",\"frame\":" << frame
                 << ",\"vs\":" << in.vs_key << ",\"ps\":" << in.ps_key
                 << ",\"pitch\":" << pitch << ",\"base\":" << d.colors[0]->base
                 << ",\"viewport\":[" << d.viewport.TopLeftX << ','
                 << d.viewport.TopLeftY << ',' << d.viewport.Width << ','
                 << d.viewport.Height << "],\"scissor\":[" << d.scissor.left
                 << ',' << d.scissor.top << ',' << d.scissor.right << ','
                 << d.scissor.bottom << "],\"textures\":[";
      for (size_t i = 0; i < in.textures.size(); ++i) {
        if (i)
          target_log << ',';
        auto &t = in.textures[i];
        target_log << "{\"address\":" << (t.fetch.base_address << 12)
                   << ",\"width\":" << (t.fetch.size_2d.width + 1)
                   << ",\"height\":" << (t.fetch.size_2d.height + 1)
                   << ",\"format\":" << uint32_t(t.fetch.format)
                   << ",\"native\":"
                   << bool(d.textures[i] && d.textures[i]->native_resolve)
                   << '}';
      }
      target_log << "]}\n";
    }
    last_depth_base = regs.Get<xenos::reg::RB_DEPTH_INFO>().depth_base;
    if (AuditFrame())
      audit_log << "{\"event\":\"submit\",\"frame\":" << frame
                << ",\"packet\":" << guest_draws
                << ",\"native_draw\":" << draws.size() - 1
                << ",\"streams\":" << in.streams.size()
                << ",\"indices\":" << d.index_count
                << ",\"vertex_offset\":" << d.vertex_offset
                << ",\"pitch\":" << pitch
                << ",\"color_base\":" << d.colors[0]->base
                << ",\"depth_base\":" << depth_info.depth_base
                << ",\"viewport\":[" << d.viewport.TopLeftX << ','
                << d.viewport.TopLeftY << ',' << d.viewport.Width << ','
                << d.viewport.Height << "],\"scissor\":[" << d.scissor.left
                << ',' << d.scissor.top << ',' << d.scissor.right << ','
                << d.scissor.bottom << "]}\n";
    SetSizes(system, in, d);
    d.constants[0] = constant_store.Add(0, &system, sizeof(system));
    SnapshotDraw(in, d);
    Command command;
    command.draw = draws.size() - 1;
    command.guest_packet = d.guest_packet;
    if (alias_clears && !no_depth &&
        d.alias_clear_kind == NativeAliasClearKind::kUniformDepth &&
        d.alias_clear_surface)
      uniform_depth_candidates.push_back(commands.size());
    if (d.alias_clear_kind == NativeAliasClearKind::kHud1440Pitch200)
      hud03_candidates.push_back(commands.size());
    commands.push_back(std::move(command));
    rollback.list = nullptr;
    // Not while something is written down about each draw, nor without a pipeline yet.
    repeat_possible = d.pipeline && d.alias_clear_kind == NativeAliasClearKind::kNone &&
                      !suppress_bc1_producer && !d.snapshot_capture && !AuditFrame() && !CaptureWindow() &&
                      !hud03_probe && !ptc_trace && !texture_probe && !metadata && !audit &&
                      frame != snapshot_frame;
    if (repeat_possible) {
      repeat_epoch = StreamsEpoch(in);
      repeat_system = system;
      repeat_fetch = fetch;
    }
    if (timed) {
      const auto end = Clock::now();
      cache_ms +=
          16 * std::chrono::duration<double, std::milli>(end - start).count();
      texture_cpu_ms +=
          16 * std::chrono::duration<double, std::milli>(end - texture_start)
                   .count();
    }
  }
  std::shared_ptr<DepthTarget> Depth(uint64_t key, uint32_t width,
                                     uint32_t height, uint32_t pitch) {
    const SceneSize size(OfScene(pitch));
    key ^= uint64_t(scene_size) << 63;
    if (auto it = depth_targets.find(key); it != depth_targets.end())
      return it->second;
    auto result = std::make_shared<DepthTarget>();
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = RoomWide(width);
    desc.Height = RoomHigh(height);
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    result->samples = SamplesOf(pitch);
    desc.SampleDesc.Count = result->samples;
    desc.Format = DXGI_FORMAT_R32G8X24_TYPELESS;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    clear.DepthStencil.Depth = 0;
    Check(MakeTarget(device.Get(), desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                     IID_PPV_ARGS(&result->image)),
          "Guest depth target");
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    hd.NumDescriptors = 2;
    Check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&result->dsv)),
          "Guest depth descriptor");
    D3D12_DEPTH_STENCIL_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    view.ViewDimension = result->samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS
                                             : D3D12_DSV_DIMENSION_TEXTURE2D;
    auto place = result->dsv->GetCPUDescriptorHandleForHeapStart();
    device->CreateDepthStencilView(result->image.Get(), &view, place);
    view.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH | D3D12_DSV_FLAG_READ_ONLY_STENCIL;
    place.ptr += dsv_step;
    device->CreateDepthStencilView(result->image.Get(), &view, place);
    result->width = width;
    result->height = height;
    result->pitch = pitch;
    result->scene_size = scene_size;
    depth_targets[key] = result;
    target_log << "{\"kind\":\"depth\",\"key\":" << key
               << ",\"width\":" << width << ",\"height\":" << height
               << ",\"srv\":\"R32_FLOAT\"}\n";
    return result;
  }
  std::shared_ptr<NativeImageBacking> NativeImage(uint64_t identity,
                                                  uint32_t width,
                                                  uint32_t height,
                                                  DXGI_FORMAT format, bool of_scene,
                                                  bool whole) {
    const SceneSize size(of_scene);
    const uint64_t key =
        Mix(identity, Mix((uint64_t(width) << 32) | height,
                          uint32_t(format) | uint32_t(of_scene) << 16));
    if (auto found = native_images.find(key); found != native_images.end()) {
      found->second->last_frame = frame;
      return found->second;
    }
    // The title makes its shadows at other addresses all the time. An image that nothing has any
    // more, neither here nor on the graphics card, takes the place of a new one. Only where all of
    // it is written, as a new one is black and this one is not.
    if (whole) {
      auto unused = native_images.end();
      for (auto it = native_images.begin(); it != native_images.end(); ++it) {
        const auto &image = *it->second;
        if (it->second.use_count() == 1 && image.last_frame + 8 < frame &&
            image.scene_size == of_scene && image.width == RoomWide(width) &&
            image.height == RoomHigh(height) && image.format == format &&
            (unused == native_images.end() || image.last_frame < unused->second->last_frame))
          unused = it;
      }
      if (unused != native_images.end()) {
        auto image = std::move(unused->second);
        native_images.erase(unused);
        image->key = key;
        image->last_frame = frame;
        native_images.emplace(key, image);
        return image;
      }
    }
    IronManCpuScope allocation_profile(9);
    ++cpu_metrics[8];
    auto image = std::make_shared<NativeImageBacking>();
    image->key = key;
    image->last_frame = frame;
    image->scene_size = of_scene;
    image->width = RoomWide(width);
    image->height = RoomHigh(height);
    image->format = format;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = RoomWide(width);
    desc.Height = RoomHigh(height);
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    Check(MakeTarget(device.Get(), desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                     IID_PPV_ARGS(&image->gpu)),
          "Guest allocation resolve storage");
    image->view_id = ++next_view_id;
    device->GetCopyableFootprints(&desc, 0, 1, 0, nullptr, nullptr, nullptr,
                                  &image->size);
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = 1;
    Check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&image->clear_uav)),
          "Persistent resolve clear descriptor");
    D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
    view.Format = format;
    view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    device->CreateUnorderedAccessView(
        image->gpu.Get(), nullptr, &view,
        image->clear_uav->GetCPUDescriptorHandleForHeapStart());
    native_images.emplace(key, image);
    resources << "{\"kind\":\"native_storage\",\"identity\":" << identity
              << ",\"width\":" << width << ",\"height\":" << height
              << ",\"format\":" << uint32_t(format)
              << ",\"bytes\":" << image->size << "}\n";
    return image;
  }
  // `whole` says that all of it is written before anything reads it.
  void BindNativeImage(CachedResource &image, uint64_t identity, bool whole = false) {
    image.backing.reset();
    image.backing = NativeImage(identity, image.width, image.height, image.format,
                                image.scene_size, whole);
    image.scene_width = scene_width;
    image.scene_height = scene_height;
    image.room_width = room_width;
    image.room_height = room_height;
    image.gpu = image.backing->gpu;
    image.view_id = image.backing->view_id;
    image.clear_uav = image.backing->clear_uav;
    image.size = image.backing->size;
  }
  std::shared_ptr<CachedResource>
  MaterializeSparse(const std::shared_ptr<CachedResource> &source,
                    uint32_t width, uint32_t height) {
    const uint64_t view_key =
        Mix(Mix(source->sparse_key, source->sparse_sequence),
            (uint64_t(width) << 32) | height);
    if (auto cached = cropped_images.find(view_key);
        cached != cropped_images.end())
      return cached->second;
    auto found = sparse_atlases.find(source->sparse_key);
    if (found == sparse_atlases.end())
      throw std::runtime_error(
          "Sparse resolve metadata expired before its consumer");
    auto &atlas = found->second;
    atlas.last_frame = frame;
    auto full = std::make_shared<CachedResource>();
    full->width = width;
    full->height = height;
    full->format = atlas.format;
    full->texture = full->native_resolve = full->ready = true;
    full->last_frame = frame;
    full->guest_format = source->guest_format;
    full->swap_rb = source->swap_rb;
    full->scene_size = source->scene_size;
    full->physical_begin = source->physical_begin;
    full->physical_end = source->physical_end;
    BindNativeImage(*full, atlas.identity);
    resolve_pool.push_back(full);
    std::vector<std::shared_ptr<CachedResource>> tiles;
    for (auto &[key, tile] : atlas.tiles)
      if (tile->tile_x < width && tile->tile_y < height)
        tiles.push_back(tile);
    std::sort(tiles.begin(), tiles.end(), [](auto &a, auto &b) {
      return a->sparse_sequence < b->sparse_sequence;
    });
    bool first = true;
    for (auto &tile : tiles) {
      Command cmd;
      cmd.resolve = full;
      cmd.crop_source = tile;
      cmd.dx = tile->tile_x;
      cmd.dy = tile->tile_y;
      cmd.width = std::min(tile->width, width - cmd.dx);
      cmd.height = std::min(tile->height, height - cmd.dy);
      if (first) {
        cmd.clear_sparse = !atlas.base_snapshot;
        cmd.previous = atlas.base_snapshot;
      }
      first = false;
      commands.push_back(std::move(cmd));
    }
    if (first) {
      Command cmd;
      cmd.resolve = full;
      cmd.crop_source = source;
      cmd.width = cmd.height = 0;
      cmd.clear_sparse = !atlas.base_snapshot;
      cmd.previous = atlas.base_snapshot;
      commands.push_back(std::move(cmd));
    }
    cropped_images.emplace(view_key, full);
    return full;
  }
  std::shared_ptr<CachedResource>
  CropTexture(const std::shared_ptr<CachedResource> &source, uint32_t width,
              uint32_t height) {
    if (source->width == width && source->height == height)
      return source;
    const uint64_t key =
        Mix(uintptr_t(source.get()), uint64_t(width) << 32 | height);
    if (auto it = cropped_images.find(key); it != cropped_images.end())
      return it->second;
    std::shared_ptr<CachedResource> image;
    for (auto &candidate : resolve_pool)
      if (candidate.use_count() == 1 && candidate->width == width &&
          candidate->height == height && candidate->format == source->format) {
        image = candidate;
        break;
      }
    if (!image) {
      image = std::make_shared<CachedResource>();
      image->width = width;
      image->height = height;
      image->format = source->format;
      resolve_pool.push_back(image);
    }
    image->scene_size = source->scene_size;
    const uint64_t source_identity =
        source->backing ? source->backing->key : uintptr_t(source->gpu.Get());
    BindNativeImage(*image, Mix(source_identity, 0xc71e3da64fba9821ull));
    image->compact = false;
    image->texture = image->native_resolve = image->ready = true;
    image->last_frame = frame;
    image->guest_format = source->guest_format;
    image->swap_rb = source->swap_rb;
    image->alias_version = 0;
    image->resolve_generation = 0;
    Command command;
    command.resolve = image;
    command.crop_source = source;
    command.width = width;
    command.height = height;
    commands.push_back(std::move(command));
    cropped_images[key] = image;
    return image;
  }
  static DXGI_FORMAT ResolvedFormat(uint32_t f) {
    switch (f) {
    case 2:
      return DXGI_FORMAT_R8_UNORM;
    case 3:
      return DXGI_FORMAT_R16G16B16A16_FLOAT;  // k_2_10_10_10_FLOAT 7e3 HDR
    case 6:
    case 15:
      return DXGI_FORMAT_R8G8B8A8_UNORM;
    case 7:
      return DXGI_FORMAT_R10G10B10A2_UNORM;
    case 22:
    case 23:
    case 36:
      return DXGI_FORMAT_R32_FLOAT;
    case 24:
      return DXGI_FORMAT_R16_UNORM;
    case 25:
      return DXGI_FORMAT_R16G16_UNORM;
    case 26:
      return DXGI_FORMAT_R16G16B16A16_UNORM;
    case 30:
      return DXGI_FORMAT_R16_FLOAT;
    case 31:
      return DXGI_FORMAT_R16G16_FLOAT;
    case 32:
      return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case 37:
      return DXGI_FORMAT_R32G32_FLOAT;
    case 38:
      return DXGI_FORMAT_R32G32B32A32_FLOAT;
    default:
      return DXGI_FORMAT_UNKNOWN;
    }
  }
  bool Resolve(const NativeIronManResolve &input) {
    const auto &request = input.request;
    const bool bp_resolve = texture_probe && !request.IsCopyingDepth() &&
                           request.color_original_base == 1440 && input.pitch == 160;
    if (bp_resolve) {
      target_log << "{\"kind\":\"resolve_attempt\",\"frame\":" << frame
                 << ",\"color_base\":" << request.color_original_base
                 << ",\"color_format\":" << request.color_edram_info.format
                 << ",\"pitch\":" << input.pitch
                 << ",\"dest_base\":" << input.dest_base
                 << ",\"dest_width\":" << input.dest_width
                 << ",\"dest_height\":" << input.dest_height
                 << ",\"dest_format\":" << uint32_t(request.copy_dest_info.copy_dest_format)
                 << ",\"sx\":" << input.source_x << ",\"sy\":" << input.source_y
                 << ",\"copy_width\":" << (request.coordinate_info.width_div_8 * 8)
                 << ",\"copy_height\":" << (request.height_div_8 * 8)
                  << ",\"copy_requested\":" << (request.copy_dest_extent_length != 0)
                  << ",\"clear_requested\":" << request.IsClearingColor();
      if (ptc_trace)
        target_log << ",\"seq\":" << PtcSeq();
      target_log << "}\n";
    }
    if (AuditFrame())
      audit_log << "{\"event\":\"resolve_begin\",\"frame\":" << frame
                << ",\"color_base\":" << request.color_original_base
                << ",\"depth_base\":" << request.depth_original_base
                << ",\"pitch\":" << input.pitch
                << ",\"depth_copy\":" << request.IsCopyingDepth()
                << ",\"color_clear\":" << request.IsClearingColor()
                << ",\"depth_clear\":" << request.IsClearingDepth()
                << ",\"dest_base\":" << input.dest_base
                << ",\"dest_width\":" << input.dest_width
                << ",\"dest_height\":" << input.dest_height
                << ",\"x\":" << input.source_x << ",\"y\":" << input.source_y
                << ",\"copy_width\":"
                << (request.coordinate_info.width_div_8 * 8)
                << ",\"copy_height\":" << (request.height_div_8 * 8)
                << ",\"extent_start\":" << request.copy_dest_extent_start
                << ",\"extent_length\":" << request.copy_dest_extent_length
                << "}\n";
    if (!input.pitch || input.pitch > 4096 || !input.dest_width ||
        !input.dest_height || input.dest_width > 4096 ||
        input.dest_height > 4096)
      return false;
    Command cmd;
    cmd.sx = input.source_x;
    cmd.sy = input.source_y;
    cmd.dx = input.source_x;
    cmd.dy = input.source_y;
    cmd.width = request.coordinate_info.width_div_8 * 8;
    cmd.height = request.height_div_8 * 8;
    // The post-copy clear writes EDRAM, not guest destination memory. Keep
    // its source rectangle independent of any clipping of the copied image.
    if (request.IsClearingColor() || request.IsClearingDepth())
      cmd.clear_region = {cmd.sx, cmd.sy, cmd.sx + cmd.width, cmd.sy + cmd.height};
    cmd.guest_packet = guest_draws;
    cmd.copy_dest_base = input.dest_base;
    cmd.color_samples = request.color_edram_info.msaa_samples;
    const uint32_t target_height = TargetHeight(input.pitch);
    if (request.IsCopyingDepth() || request.IsClearingDepth())
      cmd.depth_target =
          Depth(TargetKey(request.depth_original_base,
                          request.depth_edram_info.format, input.pitch),
                input.pitch, target_height, input.pitch);
    if (!request.IsCopyingDepth())
      cmd.color_target = Color(request.color_original_base,
                                request.color_edram_info.format, input.pitch,
                                request.color_edram_info.msaa_samples);
    bool created_resolve = false;
    if (request.copy_dest_extent_length) {
      const uint32_t guest_format =
          request.IsCopyingDepth()
              ? uint32_t(xenos::DepthRenderTargetToTextureFormat(
                    xenos::DepthRenderTargetFormat(
                        request.depth_edram_info.format)))
              : uint32_t(xenos::GetBaseFormat(xenos::TextureFormat(
                    request.copy_dest_info.copy_dest_format)));
      auto format = ResolvedFormat(guest_format);
      if (format == DXGI_FORMAT_UNKNOWN ||
          request.copy_dest_info.copy_dest_array)
        return false;
      // The same target has the shadows before, which end at white and need no more bits.
      if (!request.IsCopyingDepth() && format == DXGI_FORMAT_R8G8B8A8_UNORM && SceneIsWide() &&
          cmd.color_target->scene_size && cmd.color_target->format == SceneFormat() &&
          wide_drawn == frame && input.dest_height < 2048)
        format = SceneFormat();
      const uint32_t source_width = request.IsCopyingDepth()
                                        ? cmd.depth_target->width
                                        : cmd.color_target->width;
      const uint32_t source_height = request.IsCopyingDepth()
                                         ? cmd.depth_target->height
                                         : cmd.color_target->height;
      if (cmd.sx >= source_width || cmd.sy >= source_height ||
          cmd.dx >= input.dest_width || cmd.dy >= input.dest_height)
        return false;
      cmd.width = std::min({uint32_t(request.coordinate_info.width_div_8 * 8),
                            source_width - cmd.sx, input.dest_width - cmd.dx});
      cmd.height =
          std::min({uint32_t(request.height_div_8 * 8), source_height - cmd.sy,
                    input.dest_height - cmd.dy});
      if (cmd.width && cmd.height) {
        if ((cmd.dx || cmd.dy || cmd.width != input.dest_width ||
             cmd.height != input.dest_height))
          if (auto old = resolved_images.find(input.dest_base);
              old != resolved_images.end() &&
              old->second->width == input.dest_width &&
              old->second->height == input.dest_height &&
              old->second->format == format)
            cmd.previous = old->second;
        const bool compact_destination = input.dest_height >= 2048 &&
                                         format == DXGI_FORMAT_R8G8B8A8_UNORM &&
                                         !request.IsCopyingDepth();
        const uint32_t packet_width =
            compact_destination ? cmd.width : input.dest_width;
        const uint32_t packet_height =
            compact_destination ? cmd.height : input.dest_height;
        for (auto &r : resolve_pool)
          if (r.use_count() == 1 && r->width == packet_width &&
              r->height == packet_height && r->format == format) {
            cmd.resolve = r;
            break;
          }
         if (!cmd.resolve) {
           cmd.resolve = std::make_shared<CachedResource>();
           created_resolve = true;
          auto &r = *cmd.resolve;
          r.texture = r.native_resolve = r.ready = true;
          r.width = input.dest_width;
          r.height = input.dest_height;
          r.format = format;
          resolve_pool.push_back(cmd.resolve);
        }
        auto &r = *cmd.resolve;
        r.scene_size = request.IsCopyingDepth() ? cmd.depth_target->scene_size
                                                : cmd.color_target->scene_size;
        const SceneSize size(r.scene_size);
        if (cmd.previous && cmd.previous->scene_size != r.scene_size)
          cmd.previous.reset();
        r.compact = false;
        r.sparse_key = 0;
        // Visibility/readback copies update only a 32/64-pixel rectangle in an
        // address space described as a 1024x4096 atlas. Allocate the written
        // region, and reconstruct the full atlas only if a GPU consumer asks.
        if (input.dest_height >= 2048 && format == DXGI_FORMAT_R8G8B8A8_UNORM &&
            !request.IsCopyingDepth()) {
          const uint64_t key =
              Mix(input.dest_base,
                  (uint64_t(input.dest_width) << 32) | input.dest_height);
          auto &atlas = sparse_atlases[key];
          if (!resolved_images.contains(input.dest_base)) {
            atlas.tiles.clear();
            atlas.base_snapshot.reset();
          }
          if (auto old = resolved_images.find(input.dest_base);
              old != resolved_images.end() && !old->second->compact &&
              old->second->width == input.dest_width &&
              old->second->height == input.dest_height &&
              old->second->format == format)
            atlas.base_snapshot = old->second;
          atlas.identity = input.dest_base;
          atlas.width = input.dest_width;
          atlas.height = input.dest_height;
          atlas.format = format;
          atlas.last_frame = frame;
          r.compact = true;
          r.sparse_key = key;
          r.sparse_sequence = ++sparse_sequence;
          r.logical_width = input.dest_width;
          r.logical_height = input.dest_height;
          r.tile_x = cmd.dx;
          r.tile_y = cmd.dy;
          r.width = cmd.width;
          r.height = cmd.height;
          BindNativeImage(
              r, Mix(input.dest_base,
                     Mix(0xc045aa76ull, (uint64_t(cmd.dx) << 32) | cmd.dy)));
          atlas.tiles[(uint64_t(cmd.dx) << 32) | cmd.dy] = cmd.resolve;
          cmd.dx = cmd.dy = 0;
          cmd.previous.reset();
        } else {
          r.width = input.dest_width;
          r.height = input.dest_height;
          BindNativeImage(r, input.dest_base,
                          !cmd.dx && !cmd.dy && cmd.width == input.dest_width &&
                              cmd.height == input.dest_height);
        }
        // The glow blur steps from texel to texel of its 160x90 images. Finer
        // texels would leave gaps between the steps.
        r.guest_resolution = (RenderWidth() > Width || RenderHeight() > Height) && !request.IsCopyingDepth() &&
                             r.width == 160 && r.height == 90;
        r.last_frame = frame;
        r.alias_version = 0;
        r.guest_format = guest_format;
        r.swap_rb =
            !request.IsCopyingDepth() && request.copy_dest_info.copy_dest_swap;
        r.physical_begin = request.copy_dest_extent_start;
        r.physical_end =
            request.copy_dest_extent_start + request.copy_dest_extent_length;
        // A new physical write makes overlapping differently-based cached views
        // stale. Keeping all subrect snapshots forever also pins many duplicate
        // copies of the same guest allocation on a 2 GiB board.
        for (auto it = resolved_images.begin(); it != resolved_images.end();)
          if (it->first != input.dest_base &&
              it->second->physical_begin < r.physical_end &&
              r.physical_begin < it->second->physical_end) {
            it = resolved_images.erase(it);
            ++alias_invalidations;
          } else
            ++it;
        if (cmd.previous) {
          r.physical_begin =
              std::min(r.physical_begin, cmd.previous->physical_begin);
          r.physical_end = std::max(r.physical_end, cmd.previous->physical_end);
        }
        if (request.IsCopyingDepth()) {
          cmd.depth_source = cmd.depth_target;
          ++native_depth_resolves;
          cmd.exposure = 1;
        } else {
          ++native_color_resolves;
          cmd.exposure =
              std::exp2(float(request.copy_dest_info.copy_dest_exp_bias));
          if (cmd.color_target->guest_format == 4 ||
              cmd.color_target->guest_format == 5)
            cmd.exposure *= 32;
          if (!cmd.depth_source && (cmd.exposure != 1 || format != cmd.color_target->format)) {
            static std::set<std::tuple<int,int,int,int,int>> seen;
            auto key = std::make_tuple(
                int(request.copy_dest_info.copy_dest_exp_bias), int(format),
                int(cmd.color_target->format), int(cmd.color_target->guest_format),
                int(cmd.color_target->base));
            if (seen.insert(key).second) {
              std::ofstream convlog(output / "conversions.txt", std::ios::app);
              convlog << "NATIVE_CONVERSION guest_bias="
                      << int(request.copy_dest_info.copy_dest_exp_bias)
                      << " exposure=" << cmd.exposure << " format=" << format
                      << " target_format=" << cmd.color_target->format
                      << " guest_format=" << cmd.color_target->guest_format
                      << " base=" << cmd.color_target->base
                      << " pitch=" << cmd.color_target->pitch << '\n';
            }
          }
        }
        if (!cmd.depth_source &&
            (cmd.exposure != 1 || format != cmd.color_target->format))
          ++native_color_conversions;
        cmd.copy_source_surface = request.IsCopyingDepth()
            ? edram::Surface{request.depth_original_base, input.pitch,
                             request.depth_edram_info.format, 1,
                             edram::Samples(request.depth_edram_info.msaa_samples),
                             edram::Plane::kDepthStencil}
            : ColorSurface(*cmd.color_target,
                           request.color_edram_info.msaa_samples);
        r.resolve_generation = ++resolve_generation;
        resolved_images[input.dest_base] = cmd.resolve;
        // Only publication changes sampled snapshots without a CPU write.
        frame_textures.clear();
      }
    }
    cmd.clear_color = request.IsClearingColor();
    cmd.clear_depth = request.IsClearingDepth();
    if (cmd.clear_color && upscaling && cmd.color_target->pitch == Width &&
        !cmd.color_target->scene_size)
      if (auto twin = color_targets.find(TargetKey(request.color_original_base,
                                                   request.color_edram_info.format, input.pitch) ^
                                         1ull << 63);
          twin != color_targets.end())
        cmd.color_twin = twin->second;
    if (cmd.clear_depth)
      cmd.depth_clear_surface = edram::Surface{
          request.depth_original_base, input.pitch, request.depth_edram_info.format,
          1, edram::Samples(request.depth_edram_info.msaa_samples),
          edram::Plane::kDepthStencil};
    if (cmd.clear_color) {
      const uint64_t clear = uint64_t(request.rb_color_clear) |
                             (uint64_t(request.rb_color_clear_lo) << 32);
      for (unsigned i = 0; i < 4; ++i)
        cmd.color[i] = float((clear >> (i * 8)) & 255) / 255;
      if (cmd.color_target->guest_format == 14) {
        cmd.color[0] = std::bit_cast<float>(request.rb_color_clear);
        cmd.color[1] = cmd.color[2] = 0;
        cmd.color[3] = 1;
      }
      if (cmd.color_target->guest_format == 6 ||
          cmd.color_target->guest_format == 7)
        for (unsigned i = 0; i < 4; ++i)
          cmd.color[i] = xenos::HalfToFloat(uint16_t(clear >> (i * 16)));
    }
    if (cmd.clear_depth) {
      const auto packed = request.rb_depth_clear >> 8;
      cmd.depth = request.depth_edram_info.format ==
                          uint32_t(xenos::DepthRenderTargetFormat::kD24FS8)
                      ? xenos::Float20e4To32(packed)
                      : xenos::UNorm24To32(packed);
      cmd.depth = std::clamp(cmd.depth, 0.0f, 1.0f);
      cmd.depth_clear_stencil = request.rb_depth_clear & 255;
    }
    if (!cmd.resolve && !cmd.clear_color && !cmd.clear_depth)
      return false;
    if (metadata || AuditFrame())
      target_log << "{\"kind\":\"resolve\",\"frame\":" << frame
                 << ",\"depth\":" << request.IsCopyingDepth()
                 << ",\"base\":" << input.dest_base << ",\"format\":"
                 << (cmd.resolve ? cmd.resolve->guest_format : 0)
                 << ",\"width\":" << input.dest_width
                 << ",\"height\":" << input.dest_height << ",\"sx\":" << cmd.sx
                 << ",\"sy\":" << cmd.sy << ",\"copy_width\":" << cmd.width
                 << ",\"copy_height\":" << cmd.height << "}\n";
    if (bp_resolve) {
      target_log << "{\"kind\":\"resolve_queued\",\"frame\":" << frame
                 << ",\"color_base\":" << request.color_original_base
                 << ",\"color_format\":" << request.color_edram_info.format
                 << ",\"pitch\":" << input.pitch
                 << ",\"dest_base\":" << input.dest_base
                 << ",\"dest_width\":" << input.dest_width
                 << ",\"dest_height\":" << input.dest_height
                 << ",\"dest_format\":" << uint32_t(request.copy_dest_info.copy_dest_format)
                 << ",\"sx\":" << cmd.sx << ",\"sy\":" << cmd.sy
                 << ",\"copy_width\":" << cmd.width
                 << ",\"copy_height\":" << cmd.height
                 << ",\"copy_requested\":" << (request.copy_dest_extent_length != 0)
                 << ",\"copy_queued\":" << (cmd.resolve ? "true" : "false")
                 << ",\"clear_requested\":" << request.IsClearingColor()
                 << ",\"resolve_created\":" << (created_resolve ? "true" : "false")
                 << ",\"reused_previous\":" << (cmd.previous ? "true" : "false")
                 << ",\"conversion_path\":"
                 << ((!cmd.depth_source && (cmd.exposure != 1 || (cmd.resolve && cmd.resolve->format != cmd.color_target->format))) ? "true" : "false");
      if (ptc_trace)
        target_log << ",\"seq\":" << PtcSeq();
      target_log << "}\n";
    }
    if (hud03_probe && frame < 3600 && cmd.resolve && cmd.color_target &&
        input.dest_width == 352 && input.dest_height == 352) {
      std::ostringstream fields;
      fields << ",\"command\":" << commands.size()
             << ",\"color_base\":" << request.color_original_base
             << ",\"color_pitch\":" << input.pitch
             << ",\"color_format\":" << request.color_edram_info.format
             << ",\"color_msaa\":"
             << uint32_t(request.color_edram_info.msaa_samples)
             << ",\"dest_base\":" << input.dest_base
             << ",\"dest_width\":" << input.dest_width
             << ",\"dest_height\":" << input.dest_height
             << ",\"source_x\":" << cmd.sx << ",\"source_y\":" << cmd.sy
             << ",\"copy_width\":" << cmd.width
             << ",\"copy_height\":" << cmd.height
             << ",\"extent_start\":" << request.copy_dest_extent_start
             << ",\"extent_length\":" << request.copy_dest_extent_length
             << ",\"clear_color\":" << (cmd.clear_color ? 1 : 0)
             << ",\"clear_depth\":" << (cmd.clear_depth ? 1 : 0)
             << ",\"resolve_created\":" << (created_resolve ? 1 : 0)
             << ",\"reused_previous\":" << (cmd.previous ? 1 : 0)
             << ",\"resolve_version\":" << cmd.resolve->resolve_generation;
      g_hud03_probe_log.RecordEvent(frame, guest_draws, "radar_resolve",
                                    fields.str());
    }
    commands.push_back(std::move(cmd));
    return true;
  }
  void InitializeColor(const std::shared_ptr<ColorTarget> &r) {
    if (r && !r->initialized_frame) {
      undo_colors.push_back(r);
      const float zero[4] = {};
      list->ClearRenderTargetView(r->rtv->GetCPUDescriptorHandleForHeapStart(),
                                  zero, 0, nullptr);
      r->initialized_frame = render_frame;
    }
  }
  void InitializeDepth(const std::shared_ptr<DepthTarget> &r) {
    if (r && r->initialized_frame != render_frame) {
      list->ClearDepthStencilView(
          r->dsv->GetCPUDescriptorHandleForHeapStart(),
          D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0, 0, 0, nullptr);
      r->initialized_frame = render_frame;
    }
  }
  static D3D12_SUBRESOURCE_FOOTPRINT MeterFootprint() {
    return {DXGI_FORMAT_R8G8B8A8_UNORM, HostWide(MeterWidth),
            HostHigh(MeterHeight), 1,
            uint32_t(Align(HostWide(MeterWidth) * 4, 256))};
  }
  void RecordMeter(CachedResource &image, Frame &f) {
    const SceneSize size(image.scene_size);
    const auto footprint = f.meter_footprint = MeterFootprint();
    if (!f.meter || f.meter->GetDesc().Width < uint64_t(footprint.RowPitch) * footprint.Height)
      f.meter = Buffer(device.Get(),
                       uint64_t(footprint.RowPitch) * footprint.Height,
                       D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = f.meter.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = {0, footprint};
    src.pResource = image.gpu.Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX box{0, 0, 0, footprint.Width, footprint.Height, 1};
    // The image is in GENERIC_READ, which includes the copy source state.
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    f.meter_recorded = true;
  }
  // The frame's fence has passed.
  void ReadMeter(Frame &f) {
    if (!f.meter_recorded)
      return;
    f.meter_recorded = false;
    const auto footprint = f.meter_footprint;
    const D3D12_RANGE range{0, size_t(footprint.RowPitch) * footprint.Height};
    const uint8_t *data = nullptr;
    if (FAILED(f.meter->Map(0, &range,
                            reinterpret_cast<void **>(
                                const_cast<uint8_t **>(&data)))))
      return;
    std::array<uint64_t, 4> sum{};
    for (uint32_t y = 0; y < footprint.Height; ++y)
      for (uint32_t x = 0; x < footprint.Width; ++x)
        for (uint32_t c = 0; c < 4; ++c)
          sum[c] += data[size_t(y) * footprint.RowPitch + x * 4 + c];
    const D3D12_RANGE none{0, 0};
    f.meter->Unmap(0, &none);
    const double count = 255.0 * footprint.Width * footprint.Height;
    for (uint32_t c = 0; c < 4; ++c)
      scene_meter.mean[c].store(float(double(sum[c]) / count),
                                std::memory_order_relaxed);
    scene_meter.valid.store(true, std::memory_order_release);
  }
  // Direct3D refuses all of a frame for one command that is out of bounds. What this
  // finds is left out of the frame and noted in rejected-commands.txt.
  void NoteRejected(const std::string &what) {
    if (rejected_notes >= 60)
      return;
    std::ofstream record(output / "rejected-commands.txt", std::ios::app);
    record << "frame=" << render_frame << ' ' << what << '\n';
    ++rejected_notes;
  }
  static bool ValidViewport(const D3D12_VIEWPORT &v) {
    return std::isfinite(v.TopLeftX) && std::isfinite(v.TopLeftY) &&
           v.Width >= 0 && v.Height >= 0 &&
           v.TopLeftX >= float(D3D12_VIEWPORT_BOUNDS_MIN) &&
           v.TopLeftY >= float(D3D12_VIEWPORT_BOUNDS_MIN) &&
           v.TopLeftX + v.Width <= float(D3D12_VIEWPORT_BOUNDS_MAX) &&
           v.TopLeftY + v.Height <= float(D3D12_VIEWPORT_BOUNDS_MAX) &&
           v.MinDepth >= 0 && v.MinDepth <= 1 && v.MaxDepth >= 0 &&
           v.MaxDepth <= 1;
  }
  // Copies `box` of an image, or all of it without one, to x, y of another.
  void CopyImage(ID3D12Resource *to, uint32_t x, uint32_t y,
                 ID3D12Resource *from, const D3D12_BOX *box) {
    const auto a = to->GetDesc(), b = from->GetDesc();
    const bool fits =
        to != from && a.Format == b.Format &&
        a.SampleDesc.Count == b.SampleDesc.Count &&
        (box ? box->left < box->right && box->top < box->bottom &&
                   box->right <= b.Width && box->bottom <= b.Height &&
                   uint64_t(x) + box->right - box->left <= a.Width &&
                   uint64_t(y) + box->bottom - box->top <= a.Height
             : a.Width == b.Width && a.Height == b.Height);
    if (!fits) {
      std::ostringstream what;
      what << "copy same=" << (to == from) << " to=" << a.Width << 'x' << a.Height
           << " format=" << uint32_t(a.Format) << " at=" << x << ',' << y
           << " from=" << b.Width << 'x' << b.Height
           << " format=" << uint32_t(b.Format);
      if (box)
        what << " box=" << box->left << ',' << box->top << ',' << box->right
             << ',' << box->bottom;
      NoteRejected(what.str());
      return;
    }
    if (!box) {
      list->CopyResource(to, from);
      return;
    }
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = to;
    src.pResource = from;
    dst.Type = src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&dst, x, y, 0, &src, box);
  }
  // The passes of worker.csv, by their names in gpu-times.txt.
  static constexpr const char *kPasses[] = {"structures", "sun",    "global-light",
                                            "occlusion",  "paint",  "surfaces",
                                            "lights",     "paths",  "reflections"};
  // A command list that is closed.
  ComPtr<ID3D12GraphicsCommandList> TakeList(ID3D12CommandAllocator *allocator) {
    ComPtr<ID3D12GraphicsCommandList> taken;
    if (!spare_lists.empty()) {
      taken = std::move(spare_lists.back());
      spare_lists.pop_back();
      return taken;
    }
    Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr,
                                    IID_PPV_ARGS(&taken)),
          "List");
    taken->Close();
    return taken;
  }
  // Constants that still have to be written into the memory of the frame.
  struct ConstantCopy {
    uint64_t to;
    const uint8_t *from;
    size_t size;
  };
  static constexpr size_t kNamedConstants = 768;  // Larger ones are hardly ever the same.
  static uint64_t TextureName(const Draw &d, uint32_t changed, uint32_t forced) {
    uint64_t name = 0;
    for (size_t i = 0; i < d.textures.size(); ++i) {
      uint32_t swizzle = d.swizzles[i];
      if (i < 32 && changed >> i & 1)
        for (uint32_t shift = 0; shift < 12; shift += 3)
          swizzle = (swizzle & ~(7u << shift)) | forced << shift;
      name = Mix(name, Mix(Mix(uintptr_t(d.textures[i].get()), swizzle),
                           uint32_t(d.texture_dimensions[i])));
    }
    return name;
  }
  // Reading and hashing all that the draws have takes longer than all that is done with it, so
  // it is done on several threads before. None of this changes until the frame is recorded.
  void NameDraws(DrawList &draws) {
    helpers.Each(draws.size(), 512, [&](size_t from, size_t to, size_t) {
      for (size_t at = from; at < to; ++at) {
        Draw &d = draws[at];
        for (size_t i = 0; i < 6; ++i) {
          const auto &data = d.constants[i];
          if (data.size() > kNamedConstants)
            continue;
          // Equal blocks one after the other are often the same one.
          d.constant_names[i] = at > from && draws[at - 1].constants[i].data() == data.data()
                                    ? draws[at - 1].constant_names[i]
                                    : Mix(Hash(data.data(), data.size()), data.size());
        }
        d.texture_name = TextureName(d, 0, 0);
        d.sampler_name =
            Hash(d.samplers.data(), d.samplers.size() * sizeof(D3D12_SAMPLER_DESC));
        if (d.unlit)
          for (uint32_t white = 0; white < 2; ++white)
            d.plain_names[white] =
                TextureName(d, d.white,
                            white ? uint32_t(D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1)
                                  : uint32_t(D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_0));
      }
    });
  }
  // Draws that follow each other, with nothing else between them, into a list of their own. This
  // runs on several threads at once, and only reads: all that the draws share is found before.
  HRESULT RecordRun(ID3D12GraphicsCommandList *to, ID3D12CommandAllocator *allocator,
                    const Frame &f, DrawList &draws, const std::vector<Command> &commands,
                    size_t from, size_t end, uint32_t wide_of_scene, uint32_t high_of_scene) const {
    scene_width = wide_of_scene;
    scene_height = high_of_scene;
    if (const HRESULT opened = OpenRun(to, allocator, f); FAILED(opened))
      return opened;
    to->SetGraphicsRootSignature(root.Get());
    to->SetGraphicsRootUnorderedAccessView(9, unused_uav->GetGPUVirtualAddress());
    const auto constants = f.constants->GetGPUVirtualAddress();
    std::array<D3D12_GPU_VIRTUAL_ADDRESS, 6> bound_constants{};
    D3D12_GPU_VIRTUAL_ADDRESS bound_vertices = 0, bound_indices = 0;
    uint64_t bound_textures = UINT64_MAX, bound_samplers = UINT64_MAX;
    ID3D12PipelineState *bound_pipeline = nullptr;
    D3D_PRIMITIVE_TOPOLOGY bound_topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
    D3D12_VIEWPORT bound_viewport{};
    D3D12_RECT bound_scissor{-1, -1, -1, -1};
    float bound_blend[4] = {-1, -1, -1, -1};
    uint32_t bound_stencil = UINT32_MAX, bound_count = UINT32_MAX;
    D3D12_CPU_DESCRIPTOR_HANDLE bound_target{}, bound_depth{};
    bool bound_scene_size = false;
    for (size_t at = from; at < end; ++at) {
      const auto &d = draws[commands[at].draw];
      if (!d.texture_table.ptr)
        continue;
      const SceneSize size(d.colors[0] ? d.colors[0]->scene_size
                                       : d.depth_target && d.depth_target->scene_size);
      if (scene_size != bound_scene_size) {
        bound_scene_size = scene_size;
        bound_viewport = {};
        bound_scissor = {-1, -1, -1, -1};
      }
      std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 4> targets{};
      for (unsigned i = 0; i < d.color_count; ++i)
        targets[i] = d.colors[i]->rtv->GetCPUDescriptorHandleForHeapStart();
      D3D12_CPU_DESCRIPTOR_HANDLE depth{};
      if (d.depth_target)
        depth = d.depth_target->dsv->GetCPUDescriptorHandleForHeapStart();
      if (bound_count != d.color_count || bound_target.ptr != targets[0].ptr ||
          bound_depth.ptr != depth.ptr) {
        to->OMSetRenderTargets(d.color_count, targets.data(), FALSE,
                               d.depth_target ? &depth : nullptr);
        bound_count = d.color_count;
        bound_target = targets[0];
        bound_depth = depth;
      }
      if (bound_pipeline != d.pipeline.Get()) {
        bound_pipeline = d.pipeline.Get();
        to->SetPipelineState(bound_pipeline);
      }
      const auto topology =
          d.point ? D3D_PRIMITIVE_TOPOLOGY_POINTLIST : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      if (bound_topology != topology) {
        bound_topology = topology;
        to->IASetPrimitiveTopology(topology);
      }
      if (std::memcmp(&bound_viewport, &d.viewport, sizeof(d.viewport))) {
        const auto scaled = ScaledViewport(d.viewport);
        to->RSSetViewports(1, &scaled);
        bound_viewport = d.viewport;
      }
      if (std::memcmp(&bound_scissor, &d.scissor, sizeof(d.scissor))) {
        const D3D12_RECT scaled = ScaleRect(d.scissor);
        to->RSSetScissorRects(1, &scaled);
        bound_scissor = d.scissor;
      }
      if (std::memcmp(bound_blend, d.blend, sizeof(d.blend))) {
        to->OMSetBlendFactor(d.blend);
        std::memcpy(bound_blend, d.blend, sizeof(d.blend));
      }
      if (bound_stencil != d.stencil_ref) {
        bound_stencil = d.stencil_ref;
        to->OMSetStencilRef(bound_stencil);
      }
      for (unsigned i = 0; i < 6; ++i)
        if (const auto address = constants + d.constant_offsets[i]; bound_constants[i] != address) {
          bound_constants[i] = address;
          to->SetGraphicsRootConstantBufferView(i, address);
        }
      const auto vertices = d.vertices->gpu->GetGPUVirtualAddress() + d.vertices->offset +
                            d.vertex_offset;
      if (bound_vertices != vertices) {
        bound_vertices = vertices;
        to->SetGraphicsRootShaderResourceView(6, vertices);
      }
      if (bound_textures != d.texture_table.ptr) {
        bound_textures = d.texture_table.ptr;
        to->SetGraphicsRootDescriptorTable(7, d.texture_table);
      }
      if (bound_samplers != d.sampler_table.ptr) {
        bound_samplers = d.sampler_table.ptr;
        to->SetGraphicsRootDescriptorTable(8, d.sampler_table);
      }
      const auto indices = d.indices->gpu->GetGPUVirtualAddress() + d.indices->offset;
      if (bound_indices != indices) {
        bound_indices = indices;
        const D3D12_INDEX_BUFFER_VIEW view{indices, d.index_count * 4, DXGI_FORMAT_R32_UINT};
        to->IASetIndexBuffer(&view);
      }
      to->DrawIndexedInstanced(d.index_count, 1, 0, 0, 0);
    }
    return to->Close();
  }
  // A list for RecordRun and those below it, on any thread.
  HRESULT OpenRun(ID3D12GraphicsCommandList *to, ID3D12CommandAllocator *allocator,
                  const Frame &f) const {
    if (const HRESULT reset = allocator->Reset(); FAILED(reset))
      return reset;
    if (const HRESULT reset = to->Reset(allocator, nullptr); FAILED(reset))
      return reset;
    ID3D12DescriptorHeap *heaps[] = {f.views.Get(), f.samplers.Get()};
    to->SetDescriptorHeaps(2, heaps);
    return S_OK;
  }
  // A draw again in a pass of the renderer. Its tables and the room for its own constants are
  // found before, as all draws share those. The rest can be done on any thread.
  struct DrawAgain {
    const Draw *draw;
    D3D12_GPU_DESCRIPTOR_HANDLE textures{}, samplers{};
    uint64_t constants = 0;  // In the memory of the frame.
    // Those of the draw that stay as they are. The draw itself can get others meanwhile.
    std::array<uint32_t, 6> kept{};
    // For unlit.h: what takes the place of some constants.
    std::array<const std::vector<UnlitShader::Value> *, 2> vertex{}, pixel{};
    const std::array<float, 16> *to_sun = nullptr;  // For cutouts.
  };
  using SystemBlock = rex::gpu::DXBCShaderTranslator::SystemConstants;
  // Without what depends on the samples of the picture.
  static SystemBlock PlainSystem(const Draw &d) {
    SystemBlock system;
    std::memcpy(&system, d.constants[0].data(), sizeof(system));
    system.alpha_to_mask = 0;
    system.sample_count_log2[0] = system.sample_count_log2[1] = 0;
    return system;
  }
  static uint64_t RoomAgain(const Draw &d, bool cutout) {
    return (cutout ? RayTracing::kCutoutMaps : 1) * Align(sizeof(SystemBlock), 256) +
           Align(d.constants[1].size(), 256) + (cutout ? 0 : Align(d.constants[2].size(), 256));
  }
  void BindAgain(ID3D12GraphicsCommandList *to, const Draw &d) const {
    to->SetGraphicsRootShaderResourceView(
        6, d.vertices->gpu->GetGPUVirtualAddress() + d.vertices->offset + d.vertex_offset);
    const D3D12_INDEX_BUFFER_VIEW view{d.indices->gpu->GetGPUVirtualAddress() + d.indices->offset,
                                       d.index_count * 4, DXGI_FORMAT_R32_UINT};
    to->IASetIndexBuffer(&view);
  }
  // The colors without light, or what glows.
  void DrawUnlit(ID3D12GraphicsCommandList *to, const Frame &f, std::span<const DrawAgain> draws,
                 bool glow) const {
    const auto address = f.constants->GetGPUVirtualAddress();
    to->SetGraphicsRootSignature(root.Get());
    to->SetGraphicsRootUnorderedAccessView(9, unused_uav->GetGPUVirtualAddress());
    to->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    unlit.Bind(to, glow);
    ID3D12PipelineState *bound = nullptr;
    for (const auto &again : draws) {
      const Draw &d = *again.draw;
      uint64_t at = again.constants;
      const SystemBlock system = PlainSystem(d);
      std::memcpy(f.mapped + at, &system, sizeof(system));
      to->SetGraphicsRootConstantBufferView(0, address + at);
      at += Align(sizeof(system), 256);
      for (unsigned stage = 1; stage < 3; ++stage) {
        // This memory is slow to read, so it is only written.
        const auto &from = d.constants[stage];
        std::memcpy(f.mapped + at, from.data(), from.size());
        for (const auto *values : stage == 1 ? again.vertex : again.pixel)
          if (values)
            for (const auto &value : *values)
              if (size_t(value.place + 1) * 16 <= from.size())
                std::memcpy(f.mapped + at + size_t(value.place) * 16, value.value.data(), 16);
        to->SetGraphicsRootConstantBufferView(stage, address + at);
        at += Align(from.size(), 256);
      }
      for (unsigned i = 3; i < 6; ++i)
        to->SetGraphicsRootConstantBufferView(i, address + again.kept[i]);
      BindAgain(to, d);
      to->SetGraphicsRootDescriptorTable(7, again.textures);
      to->SetGraphicsRootDescriptorTable(8, again.samplers);
      const D3D12_VIEWPORT view = ScaledViewport(d.viewport);
      const D3D12_RECT part = ScaleRect(d.scissor);
      to->RSSetViewports(1, &view);
      to->RSSetScissorRects(1, &part);
      if (bound != d.plain)
        to->SetPipelineState(bound = d.plain);
      to->DrawIndexedInstanced(d.index_count, 1, 0, 0, 0);
    }
  }
  // Fences, grass and so on, as the sun sees them, into all maps. `from` is where those begin.
  void DrawCutouts(ID3D12GraphicsCommandList *to, const Frame &f, std::span<const DrawAgain> draws,
                   std::span<const float> from) const {
    const auto address = f.constants->GetGPUVirtualAddress();
    to->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ray_tracing.BindCutouts(to);
    constexpr LONG kSize = LONG(RayTracing::kCutoutSize);
    ID3D12RootSignature *bound_signature = nullptr;
    for (const auto &again : draws) {
      const Draw &d = *again.draw;
      auto *signature = d.outline != UINT32_MAX ? ray_tracing.AimRoot() : root.Get();
      if (bound_signature != signature) {
        bound_signature = signature;
        to->SetGraphicsRootSignature(signature);
        to->SetGraphicsRootUnorderedAccessView(9, unused_uav->GetGPUVirtualAddress());
      }
      uint64_t at = again.constants;
      std::memcpy(f.mapped + at, d.constants[1].data(), d.constants[1].size());
      std::memcpy(f.mapped + at, again.to_sun->data(), sizeof(*again.to_sun));
      to->SetGraphicsRootConstantBufferView(1, address + at);
      at += Align(d.constants[1].size(), 256);
      for (unsigned i = 2; i < 6; ++i)
        to->SetGraphicsRootConstantBufferView(i, address + again.kept[i]);
      BindAgain(to, d);
      if (d.outline != UINT32_MAX) {
        const D3D12_GPU_DESCRIPTOR_HANDLE outline{again.textures.ptr +
                                                  UINT64(d.outline) * view_step};
        for (const UINT parameter : {7u, 8u, 10u})
          to->SetGraphicsRootDescriptorTable(parameter, outline);
      } else {
        to->SetGraphicsRootDescriptorTable(7, again.textures);
        to->SetGraphicsRootDescriptorTable(8, again.samplers);
      }
      to->SetPipelineState(d.cutout);
      SystemBlock system = PlainSystem(d);
      for (LONG map = 0; map < LONG(RayTracing::kCutoutMaps); ++map) {
        // The matrix is for the last map. The others are a part of that.
        constexpr size_t kLast = RayTracing::kCutoutMaps - 1;
        const double wide = RayTracing::kCutoutWide[map];
        system.ndc_scale[0] = system.ndc_scale[1] = float(RayTracing::kCutoutWide[kLast] / wide);
        for (size_t axis = 0; axis < 2; ++axis)
          system.ndc_offset[axis] =
              float((double(from[kLast * 2 + axis]) - from[size_t(map) * 2 + axis]) / wide);
        const double deep = RayTracing::kCutoutDeep[kLast] / RayTracing::kCutoutDeep[map];
        system.ndc_scale[2] = float(deep);
        system.ndc_offset[2] = float(0.5 - 0.5 * deep);
        std::memcpy(f.mapped + at, &system, sizeof(system));
        to->SetGraphicsRootConstantBufferView(0, address + at);
        at += Align(sizeof(system), 256);
        const D3D12_VIEWPORT viewport{float(map * kSize), 0, float(kSize), float(kSize), 0, 1};
        const D3D12_RECT part{map * kSize, 0, (map + 1) * kSize, kSize};
        to->RSSetViewports(1, &viewport);
        to->RSSetScissorRects(1, &part);
        to->DrawIndexedInstanced(d.index_count, 1, 0, 0, 0);
      }
    }
  }
  static D3D12_VIEWPORT ScaledViewport(D3D12_VIEWPORT view) {
    const float wide = float(RenderWidth()) / Width, high = float(RenderHeight()) / Height;
    view.TopLeftX *= wide;
    view.TopLeftY *= high;
    view.Width *= wide;
    view.Height *= high;
    return view;
  }
  // Direct3D refused the frame, so nothing in it happened. Takes back what was noted as
  // done, starts a new list and lets the game go on with the next frame.
  void LoseFrame(Frame &f, HRESULT error) {
    Check(device->GetDeviceRemovedReason(), "Close list, device removed");
    if (++lost_in_row > 240)
      Check(error, "Close list");
    if (++lost_frames <= 5) {
      std::ofstream record(output / "rejected-commands.txt", std::ios::app);
      record << "frame=" << render_frame << " LOST hresult=" << uint32_t(error)
             << " draws=" << job.draws.size() << '\n';
      for (const auto &c : job.commands) {
        if (c.draw != SIZE_MAX)
          continue;
        record << "  resolve at=" << c.guest_packet << " s=" << c.sx << ',' << c.sy
               << " d=" << c.dx << ',' << c.dy << " size=" << c.width << 'x'
               << c.height << " crop=" << bool(c.crop_source)
               << " previous=" << bool(c.previous) << " exposure=" << c.exposure
               << " clear=" << c.clear_color << c.clear_depth << c.clear_sparse;
        if (c.resolve)
          record << " image=" << c.resolve->width << 'x' << c.resolve->height
                 << " format=" << uint32_t(c.resolve->format);
        if (c.color_target)
          record << " color=" << c.color_target->width << 'x'
                 << c.color_target->height;
        if (c.clear_depth)
          record << " depth=" << c.depth;
        record << '\n';
      }
      std::set<std::array<float, 10>> seen;
      for (size_t i = 0; i < job.draws.size(); ++i) {
        const auto &d = job.draws[i];
        const auto &v = d.viewport;
        const std::array<float, 10> key{
            v.TopLeftX, v.TopLeftY, v.Width, v.Height, v.MinDepth, v.MaxDepth,
            float(d.scissor.left), float(d.scissor.top), float(d.scissor.right),
            float(d.scissor.bottom)};
        if (!d.pipeline || !d.index_count)
          record << "  draw=" << i << " pipeline=" << bool(d.pipeline)
                 << " indices=" << d.index_count << '\n';
        if (!seen.insert(key).second)
          continue;
        record << "  draw=" << i << " viewport,scissor=";
        for (float value : key)
          record << value << ' ';
        record << '\n';
      }
    }
    for (size_t i = undo.size(); i-- > 0;) {
      auto &u = undo[i];
      u.resource->State() = u.state;
      if (u.upload) {
        u.resource->upload = std::move(u.upload);
        u.resource->ready = false;
      }
    }
    for (auto &target : undo_colors)
      target->initialized_frame = 0;
    antialiasing.LoseFrame();
    finishing.LoseFrame();
    upscaler.LoseFrame();
    ray_tracing.LoseFrame(render_frame);
    paint.LoseFrame();
    gpu_times.LoseFrame();
    lamps.Forget();
    scene_history.Forget();
    f.untile_source.Reset();
    f.untile_scratch.Reset();
    f.untile_source_size = f.untile_size = 0;
    f.untile_source_readable = false;
    f.meter_recorded = false;
    Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                         IID_PPV_ARGS(&f.allocator)),
          "Allocator");
    list.Reset();
    Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                    f.allocator.Get(), nullptr,
                                    IID_PPV_ARGS(&list)),
          "List");
    list->Close();
    undo.clear();
    undo_colors.clear();
  }
  // The picture in a target with one sample for each pixel, as a render target.
  ID3D12Resource *SingleSample(ColorTarget &target) {
    if (target.samples == 1)
      return target.image.Get();
    if (!target.single) {
      auto desc = target.image->GetDesc();
      desc.SampleDesc.Count = 1;
      desc.Alignment = 0;
      D3D12_CLEAR_VALUE clear{};
      clear.Format = desc.Format;
      auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
      Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                            D3D12_RESOURCE_STATE_RENDER_TARGET, &clear,
                                            IID_PPV_ARGS(&target.single)),
            "MSAA picture");
    }
    Barrier(list.Get(), target.image.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
    Barrier(list.Get(), target.single.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_RESOLVE_DEST);
    list->ResolveSubresource(target.single.Get(), 0, target.image.Get(), 0, target.format);
    Barrier(list.Get(), target.single.Get(), D3D12_RESOURCE_STATE_RESOLVE_DEST,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(list.Get(), target.image.Get(), D3D12_RESOURCE_STATE_RESOLVE_SOURCE,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
    return target.single.Get();
  }
  void KeepScene(Frame &f, ID3D12Resource *picture) {
    const auto from = picture->GetDesc();
    if (hdr_scene) {
      const auto old = hdr_scene->GetDesc();
      if (old.Width != from.Width || old.Height != from.Height || old.Format != from.Format)
        f.uploads.push_back(std::move(hdr_scene));
    }
    constexpr auto kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (!hdr_scene) {
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = from.Width;
      desc.Height = from.Height;
      desc.DepthOrArraySize = desc.MipLevels = 1;
      desc.Format = from.Format;
      desc.SampleDesc.Count = 1;
      const auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
      Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kRead, nullptr,
                                            IID_PPV_ARGS(&hdr_scene)),
            "HDR scene");
    }
    Barrier(list.Get(), picture, D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
    Barrier(list.Get(), hdr_scene.Get(), kRead, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(hdr_scene.Get(), picture);
    Barrier(list.Get(), hdr_scene.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
    Barrier(list.Get(), picture, D3D12_RESOURCE_STATE_COPY_SOURCE,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
  }
  ironman::d3d12::ScreenMapping MappingOf(const Draw &d) const {
    rex::gpu::DXBCShaderTranslator::SystemConstants system;
    std::memcpy(&system, d.constants[0].data(), sizeof(system));
    const double wide = double(RenderWidth()) / Width, high = double(RenderHeight()) / Height;
    const auto &v = d.viewport;
    return {{system.ndc_scale[0], system.ndc_scale[1], system.ndc_scale[2]},
            {system.ndc_offset[0], system.ndc_offset[1], system.ndc_offset[2]},
            v.TopLeftX * wide, v.TopLeftY * high, v.Width * wide, v.Height * high,
            v.MinDepth, v.MaxDepth};
  }
  // Whether two matrices are the same but for the errors of their numbers.
  static bool Alike(const ironman::d3d12::Matrix &a, const ironman::d3d12::Matrix &b) {
    for (size_t column = 0; column < 4; ++column) {
      double largest = 0, off = 0;
      for (size_t k = column; k < 16; k += 4) {
        largest = std::max({largest, std::abs(a[k]), std::abs(b[k])});
        off = std::max(off, std::abs(a[k] - b[k]));
      }
      if (!(off <= largest * 0.02))
        return false;
    }
    return true;
  }
  // Finds where the title makes its shadow mask, and from that where the sun is. In shadowMapMatrix
  // depth goes away from it.
  void PlanSun(ScenePlan &plan, const DrawList &draws, const std::vector<Command> &commands,
               const ironman::d3d12::Matrix &from_clip) {
    const Draw *mask = nullptr;
    size_t last = 0;
    for (size_t i = 0; i < plan.end; ++i)
      if (commands[i].draw != SIZE_MAX && draws[commands[i].draw].mask_depth != UINT32_MAX) {
        mask = &draws[commands[i].draw];
        last = i;
      }
    if (!mask) {
      plan.view.sun_state = "no shadow mask is drawn";
      return;
    }
    std::ostringstream state;
    const auto &target = mask->colors[0];
    state << "mask";
    if (target)
      state << " base " << target->base << " pitch " << target->pitch << " samples "
            << target->samples << " format " << int(target->format);
    state << ", constants " << mask->constants[2].size() << ", texture " << mask->mask_depth
          << " of " << mask->textures.size();
    if (mask->mask_depth < mask->textures.size() && mask->textures[mask->mask_depth]) {
      const auto &t = *mask->textures[mask->mask_depth];
      state << " wide " << t.width << " format " << int(t.format) << " native "
            << t.native_resolve << t.guest_resolution;
    }
    plan.view.sun_state = state.str();
    if (!mask->colors[0] || mask->colors[0]->pitch != Width ||
        mask->colors[0]->samples != samples ||
        mask->colors[0]->format != SceneFormat() ||
        mask->mask_depth >= mask->textures.size() || mask->constants[2].size() < 9 * 16)
      return;
    auto *depth = mask->textures[mask->mask_depth].get();
    if (!depth || !depth->gpu || !depth->native_resolve || depth->guest_resolution || depth->width != Width ||
        depth->format != DXGI_FORMAT_R32_FLOAT)
      return;
    // The shader has places in a space of its own. Its axes are found from those of the screen,
    // which are the first two rows of both matrices.
    using Vector = std::array<double, 3>;
    const auto dot = [](const Vector &a, const Vector &b) {
      return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const auto unit = [&](Vector v) {
      const double size = std::sqrt(dot(v, v));
      for (double &value : v)
        value /= size;
      return v;
    };
    const auto cross = [](const Vector &a, const Vector &b) {
      return Vector{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                    a[0] * b[1] - a[1] * b[0]};
    };
    const auto *c = reinterpret_cast<const float *>(mask->constants[2].data());
    std::array<Vector, 3> own, world;
    for (size_t axis = 0; axis < 2; ++axis) {
      own[axis] = unit({c[axis * 4], c[axis * 4 + 1], c[axis * 4 + 2]});
      world[axis] =
          unit({from_clip[axis * 4], from_clip[axis * 4 + 1], from_clip[axis * 4 + 2]});
    }
    own[2] = cross(own[0], own[1]);
    world[2] = cross(world[0], world[1]);
    const Vector away{c[5 * 4 + 2], c[6 * 4 + 2], c[7 * 4 + 2]};
    Vector sun{};
    for (size_t axis = 0; axis < 3; ++axis)
      for (size_t k = 0; k < 3; ++k)
        sun[k] -= dot(away, own[axis]) * world[axis][k];
    sun = unit(sun);
    // The same from frame to frame but for the errors of these numbers, so that the edges of
    // shadows keep still.
    if (dot(sun, {held_sun[0], held_sun[1], held_sun[2]}) > 1 - 1e-6)
      sun = {held_sun[0], held_sun[1], held_sun[2]};
    else if (std::isfinite(sun[0] + sun[1] + sun[2]))
      held_sun = {float(sun[0]), float(sun[1]), float(sun[2])};
    if (!std::isfinite(sun[0] + sun[1] + sun[2]))
      return;
    plan.view.sun_state += ", not copied";
    for (size_t i = last + 1; i < plan.end; ++i)
      if (commands[i].resolve && !commands[i].crop_source && !commands[i].depth_source &&
          commands[i].color_target == mask->colors[0]) {
        plan.sun_at = i;
        plan.sun_depth = depth;
        plan.sun_mask = mask->colors[0].get();
        plan.view.sun = {float(sun[0]), float(sun[1]), float(sun[2])};
        plan.view.sun_state = "found";
        for (size_t k = 0; k < 3; ++k)
          video_options.sun[k].store(plan.view.sun[k], std::memory_order_relaxed);
        video_options.sun_known.store(true, std::memory_order_release);
        return;
      }
  }
  // Finds what glows in the scene, and where in the world that is.
  template <class PlaceOf>
  void PlanLamps(ScenePlan &plan, const DrawList &draws, const std::vector<Command> &commands,
                 const PlaceOf &place_of, const std::array<double, 3> &eye) {
    std::vector<Lamps::Glow> glows;
    std::vector<ironman::d3d12::Missiles::Shape> shapes;
    for (size_t i = 0; i < plan.end; ++i) {
      if (commands[i].draw == SIZE_MAX || draws[commands[i].draw].glows.empty())
        continue;
      const auto &d = draws[commands[i].draw];
      if (d.constants[1].size() < (d.in_world ? 128 : 64))
        continue;
      const auto place = place_of(d);
      if (!place)
        continue;
      const auto put = [&](const std::array<float, 3> &from) {
        std::array<double, 3> to{};
        for (size_t k = 0; k < 3; ++k)
          to[k] = from[0] * (*place)[k] + from[1] * (*place)[4 + k] + from[2] * (*place)[8 + k] +
                  (*place)[12 + k];
        return to;
      };
      // An effect can be drawn at another size than its vertices have.
      const double larger = std::cbrt(std::abs(
          (*place)[0] * ((*place)[5] * (*place)[10] - (*place)[6] * (*place)[9]) -
          (*place)[1] * ((*place)[4] * (*place)[10] - (*place)[6] * (*place)[8]) +
          (*place)[2] * ((*place)[4] * (*place)[9] - (*place)[5] * (*place)[8])));
      for (const auto &glow : d.glows) {
        if (glow.kind == GlowKind::kMissile) {
          const ironman::d3d12::Missiles::Shape shape{glow.name, put(glow.from), put(glow.to)};
          const double away = std::hypot(shape.from[0] - eye[0], shape.from[1] - eye[1],
                                         shape.from[2] - eye[2]);
          const double length =
              std::hypot(shape.from[0] - shape.to[0], shape.from[1] - shape.to[1],
                         shape.from[2] - shape.to[2]);
          if (std::isfinite(away + length) && away < 400 && length > 0.15 && length < 8 &&
              shapes.size() < 1024)
            shapes.push_back(shape);
          continue;
        }
        Lamps::Glow found;
        found.from = put(glow.from);
        found.to = put(glow.to);
        found.color = glow.color;
        found.kind = glow.kind;
        found.power = float(glow.power * larger * larger);
        const double away = std::hypot(found.from[0] - eye[0], found.from[1] - eye[1],
                                       found.from[2] - eye[2]);
        if (std::isfinite(away) && away < 250 && std::isfinite(found.power) &&
            (glow.kind != GlowKind::kPiece || found.power > 5e-4f) && glows.size() < 512)
          glows.push_back(found);
      }
    }
    const auto now = Clock::now();
    lamps.Follow(glows, shapes, eye, std::chrono::duration<double>(now - lamps_time).count());
    lamps_time = now;
    plan.eye = eye;
  }
  // Finds what rays can hit, and where all of it is from the camera.
  void PlanRays(ScenePlan &plan, const DrawList &draws, const std::vector<Command> &commands) {
    using namespace ironman::d3d12;
    const auto constants_of = [](const Draw &d) {
      return reinterpret_cast<const float *>(d.constants[1].data());
    };
    std::vector<size_t> found, holed, water, grass;
    std::vector<std::pair<double, const Draw *>> nearest;
    for (size_t i = 0; i < plan.end; ++i) {
      if (commands[i].draw == SIZE_MAX)
        continue;
      const auto &d = draws[commands[i].draw];
      plan.view.shine_seen[5] += d.can_shine;
      if (d.shine && !d.solid && d.index_count >= 3 && d.constants[1].size() >= 64) {
        water.push_back(commands[i].draw);
        plan.shine_at = i + 1;
      }
      if (d.plain && d.unlit && d.index_count >= 3) {
        plan.plain.push_back(commands[i].draw);
        plan.rays_at = i + 1;
      }
      if (d.grass && d.stream && d.paint && d.index_count >= 3)
        grass.push_back(commands[i].draw);
      if (!d.solid || d.index_count < 3 || d.constants[1].size() < 64)
        continue;
      plan.rays_at = i + 1;
      ++plan.solid;
      if (d.stops_rays)
        found.push_back(commands[i].draw);
      else if (d.cutout)
        holed.push_back(commands[i].draw);
      else
        ++plan.view.left_out;
      if (!d.matrices || d.constants[1].size() < 128)
        continue;
      // Best from something near the camera, where the numbers are the most exact.
      const float *c = constants_of(d);
      const double far_away =
          double(std::abs(c[12])) + std::abs(c[13]) + std::abs(c[15]);
      nearest.emplace_back(far_away, &d);
    }
    // Not all draws have the camera of the scene. It is the one that most of them share.
    const size_t asked = std::min<size_t>(nearest.size(), 24);
    std::ranges::partial_sort(nearest, nearest.begin() + ptrdiff_t(asked), {},
                              &std::pair<double, const Draw *>::first);
    std::vector<std::optional<Matrix>> cameras(asked);
    for (size_t i = 0; i < asked; ++i) {
      const float *c = constants_of(*nearest[i].second);
      if (const auto from_world = Invert(LoadMatrix(c + 16)))
        cameras[i] = Multiply(*from_world, LoadMatrix(c));
    }
    size_t most = 0;
    for (size_t i = 0; i < asked; ++i) {
      if (!cameras[i])
        continue;
      size_t same = 0;
      for (const auto &other : cameras)
        same += other && Alike(*cameras[i], *other);
      if (same > most) {
        most = same;
        plan.reference = nearest[i].second;
      }
    }
    plan.view.lost = !plan.reference;
    if (!plan.reference || plan.reference->colors[0]->samples != samples ||
        plan.reference->colors[0]->format != SceneFormat())
      return;
    const float *constants = constants_of(*plan.reference);
    const auto from_world = Invert(LoadMatrix(constants + 16));
    if (!from_world)
      return;
    const Matrix to_clip = Multiply(*from_world, LoadMatrix(constants));
    const auto from_clip = Invert(to_clip);
    if (!from_clip || std::abs((*from_clip)[11]) < 1e-12)
      return;
    // The camera is what comes to 0, 0, z, 0.
    const double eye[3] = {(*from_clip)[8] / (*from_clip)[11], (*from_clip)[9] / (*from_clip)[11],
                           (*from_clip)[10] / (*from_clip)[11]};
    // Depth is a * w + b for all of the scene. That is known best from something near the
    // camera, where the numbers are small. Seen from the camera itself, the rest is 0.
    const float *c = constants;
    const double a = (double(c[2]) * c[3] + double(c[6]) * c[7] + double(c[10]) * c[11]) /
                     (double(c[3]) * c[3] + double(c[7]) * c[7] + double(c[11]) * c[11]);
    const double b = c[14] - a * c[15];
    Matrix from_camera = to_clip;
    for (size_t row = 0; row < 3; ++row)
      from_camera[row * 4 + 2] = a * from_camera[row * 4 + 3];
    from_camera[12] = from_camera[13] = from_camera[15] = 0;
    from_camera[14] = b;
    plan.view.camera = {float(eye[0]), float(eye[1]), float(eye[2]), float(b)};
    const Matrix to_pixel = Multiply(from_camera, ToScreen(MappingOf(*plan.reference), 0, 0));
    const auto to_place = Invert(to_pixel);
    // Any factor gives the same place. This one keeps the numbers in the range of a float.
    const auto store = [](const Matrix &from, std::array<float, 16> &to) {
      double largest = 0;
      for (const double value : from)
        largest = std::max(largest, std::abs(value));
      if (!(largest > 0) || !std::isfinite(largest))
        return false;
      for (size_t k = 0; k < 16; ++k)
        to[k] = float(from[k] / largest);
      return true;
    };
    if (!to_place || !store(*to_place, plan.view.to_place) ||
        !store(to_pixel, plan.view.to_pixel))
      return;
    // From x, y and w alone, see kModelPlacesCS. The last row has where 0, 0, 0 comes to.
    const auto without_depth = [](const Matrix &m) {
      return Matrix{m[0], m[1], m[3], 0, m[4], m[5], m[7], 0, m[8], m[9], m[11], 0,
                    m[12], m[13], m[15], 1};
    };
    const auto from_flat = Invert(without_depth(to_clip));
    if (!from_flat)
      return;
    if (ray_tracing.Sun() || ray_tracing.Light())
      PlanSun(plan, draws, commands, *from_clip);
    if (!ray_tracing.Sun())
      plan.sun_at = SIZE_MAX;  // Only where it is was asked for.
    // From a model to the world, or nothing where it has another camera or none.
    const auto place_of = [&](const Draw &d) -> std::optional<Matrix> {
      const float *c = constants_of(d);
      const Matrix on_screen = LoadMatrix(c);
      Matrix place = d.matrices && d.constants[1].size() >= 128
                         ? LoadMatrix(c + 16)
                         : Multiply(without_depth(on_screen), *from_flat);
      if (d.matrices && !Alike(Multiply(place, to_clip), on_screen)) {
        std::atomic_ref(plan.view.others).fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
      }
      const double whole = place[15];
      if (!(std::abs(whole) > 1e-12))
        return std::nullopt;
      for (double &value : place)
        value /= whole;
      return place;
    };
    if (plan.sun_at != SIZE_MAX && !holed.empty()) {
      // To the side and up as seen from the sun, as in ray_tracing.hlsl.
      const std::array<double, 3> sun{plan.view.sun[0], plan.view.sun[1], plan.view.sun[2]};
      std::array<double, 3> side = std::abs(sun[2]) < 0.9
                                       ? std::array<double, 3>{sun[1], -sun[0], 0}
                                       : std::array<double, 3>{0, sun[2], -sun[1]};
      const double size = std::hypot(side[0], side[1], side[2]);
      for (double &value : side)
        value /= size;
      const std::array<double, 3> up{sun[1] * side[2] - sun[2] * side[1],
                                     sun[2] * side[0] - sun[0] * side[2],
                                     sun[0] * side[1] - sun[1] * side[0]};
      // Each map moves with the camera by whole pixels of its own.
      std::array<double, 3> ahead{};
      const double middle[4] = {RenderWidth() * 0.5, RenderHeight() * 0.5, 0.5, 1};
      for (size_t k = 0; k < 3; ++k) {
        double whole = 0;
        for (size_t row = 0; row < 4; ++row) {
          ahead[k] += middle[row] * (*to_place)[row * 4 + k];
          whole += middle[row] * (*to_place)[row * 4 + 3];
        }
        ahead[k] /= whole;
      }
      const double away = std::max(std::hypot(ahead[0], ahead[1], ahead[2]), 1e-9);
      constexpr size_t kLast = RayTracing::kCutoutMaps - 1;
      for (size_t map = 0; map <= kLast; ++map)
        for (size_t axis = 0; axis < 2; ++axis) {
          const auto &along = axis ? up : side;
          const double at = eye[0] * along[0] + eye[1] * along[1] + eye[2] * along[2];
          const double pixel = 2 * RayTracing::kCutoutWide[map] / RayTracing::kCutoutSize;
          const double shift =
              map == kLast ? (ahead[0] * along[0] + ahead[1] * along[1] + ahead[2] * along[2]) /
                                 away * RayTracing::kCutoutAhead
                           : 0;
          plan.view.cutouts_from[map * 2 + axis] =
              float(std::floor((at + shift) / pixel) * pixel - at);
        }
      constexpr size_t kMostCutouts = 1500;
      for (const size_t index : holed) {
        if (plan.cutouts.size() == kMostCutouts)
          break;
        const auto place = place_of(draws[index]);
        if (!place)
          continue;
        ScenePlan::Cutout cutout{index, {}};
        bool finite = true;
        for (size_t row = 0; row < 4; ++row) {
          double seen[3]{};
          for (size_t k = 0; k < 3; ++k) {
            const double value = (*place)[row * 4 + k] - (row == 3 ? eye[k] : 0);
            seen[0] += value * side[k];
            seen[1] += value * up[k];
            seen[2] += value * sun[k];
          }
          if (row == 3) {
            seen[0] -= plan.view.cutouts_from[kLast * 2];
            seen[1] -= plan.view.cutouts_from[kLast * 2 + 1];
          }
          auto *to = &cutout.to_sun[row * 4];
          to[0] = float(seen[0] / RayTracing::kCutoutWide[kLast]);
          to[1] = float(seen[1] / RayTracing::kCutoutWide[kLast]);
          to[2] = float(seen[2] / RayTracing::kCutoutDeep[kLast] + (row == 3 ? 0.5 : 0));
          to[3] = row == 3 ? 1.0f : 0.0f;
          finite &= std::isfinite(to[0] + to[1] + to[2]);
        }
        if (finite)
          plan.cutouts.push_back(cutout);
      }
      plan.view.cutouts = !plan.cutouts.empty();
    }
    if (ray_tracing.Shine() || ray_tracing.Light() || lamps.On()) {
      // All of this is the same for all of the picture, but for the strength of the sun, which
      // things out of it can have as 0.
      float strongest = -1;
      size_t asked = 0;
      for (const size_t index : found) {
        const auto &d = draws[index];
        if (!d.lit || asked == 512)
          continue;
        ++asked;
        float values[5][4];
        bool good = true;
        for (size_t i = 0; i < 5 && good; ++i) {
          const size_t at = size_t(d.light_constants[i]) * 16;
          good = at + 16 <= d.constants[2].size();
          if (good)
            std::memcpy(values[i], d.constants[2].data() + at, 16);
          good = good && std::isfinite(values[i][0]) &&
                 (i == 4 || std::isfinite(values[i][1] + values[i][2]));
        }
        if (!good || !(values[0][0] > 0 && values[0][1] > 0 && values[0][2] > 0) ||
            values[4][0] <= strongest)
          continue;
        strongest = values[4][0];
        light_known = true;
        for (size_t k = 0; k < 3; ++k) {
          held_exposure[k] = values[0][k];
          held_light[0][k] = std::max(values[1][k], 0.0f);
          held_light[1][k] = std::max(values[2][k], 0.0f);
          held_light[2][k] = std::max(values[3][k] * values[4][0] * 3.860138f, 0.0f);
        }
      }
      plan.view.ground = held_light[0];
      plan.view.sky = held_light[1];
      plan.view.sunlight = held_light[2];
      plan.view.lit = light_known;
      // For all of the picture this is the same.
      plan.exposure = {};
      if (plan.shine_at == SIZE_MAX || plan.shine_at < plan.rays_at)
        plan.shine_at = plan.rays_at;
      for (size_t k = 0; k < 3; ++k)
        video_options.eye[k].store(float(eye[k]), std::memory_order_relaxed);
      video_options.eye_known.store(true, std::memory_order_release);
      float water_height = 0;
      const bool any_water = ray_tracing.Water(water_height);
      video_options.water.store(water_height, std::memory_order_relaxed);
      video_options.water_known.store(any_water, std::memory_order_release);
      auto shining = found;
      shining.insert(shining.end(), water.begin(), water.end());
      for (const size_t index : shining) {
        const auto &d = draws[index];
        if (!d.can_shine)
          continue;
        ++plan.view.shine_seen[0];
        plan.view.shine_seen[1] += !d.shine;
        if (!d.shine)
          continue;
        const auto place = place_of(d);
        plan.view.shine_seen[2] += !place;
        if (!place)
          continue;
        const auto constant = [&](size_t which, float (&to)[4]) {
          to[0] = to[1] = to[2] = to[3] = 0;
          const size_t at = size_t(d.shine_constants[which]) * 16;
          if (d.shine_constants[which] == UINT32_MAX || at + 16 > d.constants[2].size())
            return false;
          std::memcpy(to, d.constants[2].data() + at, 16);
          // The title leaves anything in what it does not use.
          for (float &value : to)
            if (!std::isfinite(value))
              value = 0;
          return true;
        };
        ScenePlan::Shiny shiny{index, {}};
        float exposure[4], stealth[4]{};
        if (!constant(0, shiny.object.eye) || !constant(1, exposure) ||
            !constant(2, shiny.object.ground) || !constant(3, shiny.object.sky)) {
          ++plan.view.shine_seen[3];
          continue;
        }
        auto &object = shiny.object;
        const std::array<float, 4> even{1, 1, 1, 0}, plain{1, 1, 1, 1};
        std::ranges::copy(even, object.fresnel);
        std::ranges::copy(plain, object.look);
        if (d.shine_kind == ShineKind::kSuit) {
          constant(4, stealth);
          plan.view.shine_seen[4] += stealth[0] > 0.5f;
        } else if (d.shine_kind == ShineKind::kMetal) {
          float found[4];
          if (constant(4, found))
            object.look[0] = found[0];
          if (constant(5, found))
            std::copy_n(found, 3, object.fresnel);
          if (constant(6, found))
            object.fresnel[3] = found[0];
          if (constant(7, found))
            std::copy_n(found, 3, object.look + 1);
        } else {
          float found[4];
          constant(4, found);
          std::copy_n(found, 3, object.fresnel);
          object.look[0] = found[3];
          for (size_t i = 0; i < 6; ++i)
            constant(5 + i, object.waves[i]);
        }
        ++plan.view.shine_kinds[size_t(d.shine_kind) - 1];
        shiny.object.eye[3] = 1 - std::clamp(stealth[0], 0.0f, 1.0f);
        for (size_t row = 0; row < 3; ++row)
          for (size_t k = 0; k < 3; ++k)
            shiny.object.to_world[row][k] = float((*place)[row * 4 + k]);
        if (exposure[0] > 0 && exposure[1] > 0 && exposure[2] > 0)
          held_exposure = {exposure[0], exposure[1], exposure[2]};
        plan.shiny.push_back(shiny);
      }
      plan.exposure = held_exposure;
    }
    if (float height = 0; ray_tracing.Shine() && ray_tracing.Water(height)) {
      // Where the middle of the picture looks, as for the cutouts.
      std::array<double, 3> ahead{};
      double whole = 0;
      const double middle[4] = {RenderWidth() * 0.5, RenderHeight() * 0.5, 0.5, 1};
      for (size_t row = 0; row < 4; ++row) {
        for (size_t k = 0; k < 3; ++k)
          ahead[k] += middle[row] * (*to_place)[row * 4 + k];
        whole += middle[row] * (*to_place)[row * 4 + 3];
      }
      for (double &value : ahead)
        value /= whole;
      const double down =
          -ahead[1] / std::max(std::hypot(ahead[0], ahead[1], ahead[2]), 1e-9);
      const double part = std::clamp((down - 0.25) / 0.45, 0.0, 1.0);
      const double less = 1 + (0.12 - 1) * part * part * (3 - 2 * part);
      plan.mirror = {false, float(less), height};
      const double water = height - eye[1];
      for (const size_t index : found) {
        const auto &d = draws[index];
        if (!d.mirror || d.color_count < 1)
          continue;
        const auto place = place_of(d);
        if (!place)
          continue;
        // To the world from the camera, then below the water, then to the screen.
        Matrix image = *place;
        for (size_t row = 0; row < 4; ++row) {
          const double y = image[row * 4 + 1];
          if (row == 3) {
            image[12] -= eye[0];
            image[13] = water - less * (y - eye[1] - water);
            image[14] -= eye[2];
          } else {
            image[row * 4 + 1] = -less * y;
          }
        }
        const Matrix to_screen = Multiply(image, from_camera);
        ScenePlan::Mirrored mirrored{index, {}, {}};
        bool finite = true;
        for (size_t k = 0; k < 16; ++k) {
          mirrored.to_screen[k] = float(to_screen[k]);
          finite &= std::isfinite(mirrored.to_screen[k]);
        }
        if (!finite)
          continue;
        // Its highlights are those for a camera there.
        if (const auto back = Invert(*place);
            back && d.can_shine && d.shine_kind != ShineKind::kNone) {
          const double at[4] = {eye[0], height + (height - eye[1]) / less, eye[2], 1};
          std::array<float, 3> from{};
          for (size_t k = 0; k < 3; ++k) {
            double value = 0;
            for (size_t row = 0; row < 4; ++row)
              value += at[row] * (*back)[row * 4 + k];
            from[k] = float(value);
          }
          if (std::isfinite(from[0] + from[1] + from[2]))
            mirrored.eye = from;
        }
        plan.mirrored.push_back(mirrored);
      }
      plan.mirror.drawn = !plan.mirrored.empty();
    }
    if (lamps.On())
      PlanLamps(plan, draws, commands, place_of, {eye[0], eye[1], eye[2]});
    if (!ray_tracing.On())
      return;
    plan.models.reserve(found.size() + holed.size() + grass.size());
    // From x, y, 1 and w on the screen back to the vertices.
    const auto from_screen = [&](const Draw &d, const Matrix &on_screen, RayTracing::Model &model) {
      rex::gpu::DXBCShaderTranslator::SystemConstants system;
      std::memcpy(&system, d.constants[0].data(), sizeof(system));
      const Matrix ndc{system.ndc_scale[0], 0, 0, 0, 0, system.ndc_scale[1], 0, 0, 0, 0,
                       system.ndc_scale[2], 0, system.ndc_offset[0], system.ndc_offset[1],
                       system.ndc_offset[2], 1};
      const Matrix seen = Multiply(on_screen, ndc);
      const auto to_model = Invert(without_depth(seen));
      if (!to_model)
        return false;
      // The shader has x, y, 1, w.
      constexpr size_t kRows[4] = {0, 1, 3, 2};
      for (size_t row = 0; row < 4; ++row)
        for (size_t column = 0; column < 4; ++column)
          model.to_model[row * 4 + column] = float((*to_model)[kRows[row] * 4 + column]);
      if (d.ground) {
        // Rays take the space of the model as one where x goes to the right, y up and z away.
        // Where the screen mirrors that, it is the other way around.
        const double mirrored = seen[0] * (seen[5] * seen[11] - seen[7] * seen[9]) -
                                seen[1] * (seen[4] * seen[11] - seen[7] * seen[8]) +
                                seen[3] * (seen[4] * seen[9] - seen[5] * seen[8]);
        model.turned = d.turned != (mirrored < 0);
      }
      model.vs = d.vs_key;
      model.vertices = d.index_count - d.index_count % 3;
      model.stream = d.stream;
      return true;
    };
    const auto add = [&](size_t index, std::vector<RayTracing::Model> &models) {
      const auto &d = draws[index];
      const auto placed = place_of(d);
      if (!placed)
        return;
      const Matrix &place = *placed;
      RayTracing::Model model;
      if (!from_screen(d, LoadMatrix(constants_of(d)), model))
        return;
      for (size_t row = 0; row < 3; ++row) {
        for (size_t column = 0; column < 4; ++column)
          model.place[row * 4 + column] = float(place[column * 4 + row]);
        model.place[row * 4 + 3] = float(place[12 + row] - eye[row]);
      }
      if (!std::ranges::all_of(model.place, [](float v) { return std::isfinite(v); }))
        return;
      model.draw = index;
      model.shape = d.shape;
      model.bends = d.bends;
      model.moves = d.moves;
      model.ground = d.ground;
      model.holed = d.holed;
      models.push_back(model);
    };
    if (paint.On())
      for (const size_t index : holed)
        if (draws[index].paint && draws[index].holed)
          found.push_back(index);
    // Each takes some matrices, and there are thousands. They stay in their order.
    constexpr size_t kPart = 256;
    std::vector<std::vector<RayTracing::Model>> parts((found.size() + kPart - 1) / kPart);
    helpers.Each(found.size(), kPart, [&](size_t from, size_t to, size_t piece) {
      parts[piece].reserve(to - from);
      for (size_t i = from; i < to; ++i)
        add(found[i], parts[piece]);
    });
    for (const auto &part : parts)
      plan.models.insert(plan.models.end(), part.begin(), part.end());
    if (!paint.On())
      return;
    // It moves with the wind, so it is new in each frame. Seen from the camera it is in its place.
    // There can be more than rays should have. Then it is that which is far away that they do not
    // find, and not what happens to be drawn last, or shadows come and go with each turn of the
    // camera. How far away it is comes from src/grass_lod.cpp, after the number of vertices.
    const auto params_of = [&](const Draw &d) {
      std::array<float, 4> params{};
      if (const size_t at = size_t(d.unlit->repeats_at) * 16;
          d.unlit->repeats_at != UINT32_MAX && at + 16 <= d.constants[1].size())
        std::memcpy(params.data(), d.constants[1].data() + at, sizeof(params));
      return params;
    };
    std::vector<std::pair<float, size_t>> by_distance;
    by_distance.reserve(grass.size());
    uint64_t vertices = 0, wanted = 0;
    for (const size_t index : grass) {
      const float away = params_of(draws[index])[3];
      by_distance.emplace_back(away >= 0 ? away : 0.0f, index);
      wanted += draws[index].index_count;
    }
    std::ranges::stable_sort(by_distance, {}, &std::pair<float, size_t>::first);
    for (const auto &[away, index] : by_distance) {
      const auto &d = draws[index];
      RayTracing::Model model;
      if (vertices >= kMostGrass)
        break;
      if (!from_screen(d, from_camera, model))
        continue;
      const auto params = params_of(d);
      const uint32_t each = PlantOf({.repeats_at = 0}, params, d.index_count);
      // As many of its plants as there is room for.
      if (const uint64_t room = kMostGrass - vertices; model.vertices > room)
        model.vertices = each ? uint32_t(room / each) * each : 0;
      if (!model.vertices)
        break;
      vertices += model.vertices;
      model.place = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
      model.draw = index;
      model.shape = Mix(Mix(0x4772617373ull, index), d.mesh);
      model.bends = model.holed = model.grass = true;
      model.repeats = each / 3;
      plan.models.push_back(model);
    }
    if (wanted && ++grass_notes % 600 == 60)  // For the log.
      std::ofstream(output / "path-tracing.txt", std::ios::app)
          << "grass draws " << grass.size() << " vertices " << wanted << " for rays " << vertices
          << " farthest " << by_distance.back().first << '\n';
  }
  static constexpr uint64_t kMostGrass = 240000;  // Vertices in a frame.
  uint32_t grass_notes = 0;
  // Finds the end of the scene in a frame, and for TAA what moved in it.
  ScenePlan PlanScene(const DrawList &draws, const std::vector<Command> &commands) {
    ScenePlan plan;
    const bool rays = ray_tracing.On() || lamps.On();
    if (antialiasing.Mode() == SmoothingMode::kNone && !antialiasing.Sharpens() && !rays && !hdr_on)
      return plan;
    for (size_t i = commands.size(); i-- > 0 && plan.composite == SIZE_MAX;)
      if (commands[i].draw != SIZE_MAX) {
        const auto &d = draws[commands[i].draw];
        if (d.composite && d.colors[0] && d.colors[0]->pitch == Width &&
            d.colors[0]->samples == samples && d.colors[0]->scene_size == job.scene_size &&
            (d.colors[0]->format == DXGI_FORMAT_R8G8B8A8_UNORM ||
             d.colors[0]->format == SceneFormat()))
          plan.composite = i;
      }
    const bool moves = antialiasing.Moves();
    if (!moves && !rays)
      return plan;
    // The first frame of a scene has its full size, and nothing here is made for that.
    if (plan.composite == SIZE_MAX || (upscaling && !job.scene_size)) {
      scene_history.Forget();
      return plan;
    }
    // The composite reads a copy of the scene. What is drawn after that copy is not in it.
    const auto &composite = draws[commands[plan.composite].draw];
    plan.end = plan.composite;
    for (size_t i = plan.composite; i-- > 0;) {
      const auto &c = commands[i];
      if (c.resolve && c.color_target && !c.crop_source && c.color_target->pitch == Width &&
          std::ranges::find(composite.textures, c.resolve) != composite.textures.end()) {
        plan.end = i;
        break;
      }
    }
    const Draw *reference = nullptr;
    const float *reference_before = nullptr;
    // What moved. This and the rays have nothing in common but that they only read the draws.
    const auto find_moves = [&, end = plan.end] {
    scene_history.BeginFrame();
    double least = HUGE_VAL;
    uint64_t vertices = 0;
    for (size_t i = 0; i < end; ++i) {
      if (commands[i].draw == SIZE_MAX)
        continue;
      const auto &d = draws[commands[i].draw];
      if (!d.world)
        continue;
      const auto *constants = reinterpret_cast<const float *>(d.constants[1].data());
      const auto match = scene_history.Add(d.mesh, constants, d.constants[1].size() / 4);
      plan.depth = d.depth_target;
      if (!match.before)
        continue;
      // The camera is found from something that stood still, best near the camera, where the
      // numbers are the most exact. Something that moved does too if nothing stood still.
      const double far_away = double(std::abs(constants[12])) + std::abs(constants[13]) +
                              std::abs(constants[15]) + (match.moved ? 1e12 : 0);
      if (far_away < least) {
        least = far_away;
        reference = &d;
        reference_before = match.before;
      }
      const uint32_t count = d.index_count - d.index_count % 3;
      if (!match.moved || !d.stream || !count ||
          vertices + count > Antialiasing::kMostVertices)
        continue;
      vertices += count;
      Antialiasing::Object object;
      object.draw = commands[i].draw;
      object.pipeline = d.stream;
      object.vertices = count;
      object.before = match.before;
      object.before_bytes = d.constants[1].size();
      plan.constant_bytes += Align(object.before_bytes, 256);
      plan.objects.push_back(object);
    }
    };
    if (!moves) {
      PlanRays(plan, draws, commands);
      return plan;
    }
    if (rays)
      helpers.Both([&] { PlanRays(plan, draws, commands); }, find_moves);
    else
      find_moves();
    if (reference) {
      const auto mapping = MappingOf(*reference);
      plan.motion = ironman::d3d12::CameraMotion(
          reinterpret_cast<const float *>(reference->constants[1].data()), reference_before,
          mapping, job.jitter[0], job.jitter[1]);
      plan.lens = ironman::d3d12::LensOf(
          reinterpret_cast<const float *>(reference->constants[1].data()), mapping);
    }
    if (!plan.motion)
      plan.objects.clear();
    return plan;
  }
  void ExecuteResolve(Command &cmd, Frame &f, uint32_t &view_index) {
    const SceneSize size(cmd.resolve        ? cmd.resolve->scene_size
                         : cmd.color_target ? cmd.color_target->scene_size
                                            : cmd.depth_target && cmd.depth_target->scene_size);
    if ((cmd.resolve && (!cmd.resolve->gpu || !cmd.resolve->clear_uav)) ||
        (cmd.crop_source && !cmd.crop_source->gpu) ||
        (cmd.previous && !cmd.previous->gpu)) {
      NoteRejected("resolve without an image");
      return;
    }
    if (cmd.resolve)
      undo.push_back({cmd.resolve, cmd.resolve->State(), nullptr});
    if (cmd.crop_source) {
      auto &image = *cmd.resolve;
      f.keep.push_back(cmd.resolve);
      f.keep.push_back(cmd.crop_source);
      Barrier(list.Get(), cmd.crop_source->gpu.Get(),
              D3D12_RESOURCE_STATE_GENERIC_READ,
              D3D12_RESOURCE_STATE_COPY_SOURCE);
      if (image.State() != D3D12_RESOURCE_STATE_COPY_DEST)
        Barrier(list.Get(), image.gpu.Get(), image.State(),
                D3D12_RESOURCE_STATE_COPY_DEST);
      if (cmd.previous && cmd.previous->gpu.Get() != image.gpu.Get()) {
        f.keep.push_back(cmd.previous);
        Barrier(list.Get(), cmd.previous->gpu.Get(),
                D3D12_RESOURCE_STATE_GENERIC_READ,
                D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (image.width == cmd.previous->width &&
            image.height == cmd.previous->height)
          CopyImage(image.gpu.Get(), 0, 0, cmd.previous->gpu.Get(), nullptr);
        else {
          D3D12_BOX region{0,
                           0,
                           0,
                           HostWide(std::min(image.width, cmd.previous->width)),
                           HostHigh(std::min(image.height, cmd.previous->height)),
                           1};
          CopyImage(image.gpu.Get(), 0, 0, cmd.previous->gpu.Get(), &region);
        }
        Barrier(list.Get(), cmd.previous->gpu.Get(),
                D3D12_RESOURCE_STATE_COPY_SOURCE,
                D3D12_RESOURCE_STATE_GENERIC_READ);
      }
      if (cmd.clear_sparse) {
        auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += view_index * view_step;
        auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
        gpu.ptr += view_index * view_step;
        ++view_index;
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.Format = image.format;
        uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device->CreateUnorderedAccessView(image.gpu.Get(), nullptr, &uav, cpu);
        Barrier(list.Get(), image.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        const float zero[4]{};
        list->ClearUnorderedAccessViewFloat(
            gpu, image.clear_uav->GetCPUDescriptorHandleForHeapStart(),
            image.gpu.Get(), zero, 0, nullptr);
        Barrier(list.Get(), image.gpu.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COPY_DEST);
      }
      D3D12_BOX box{0, 0, 0, CopyWide(0, cmd.dx, cmd.width),
                    CopyHigh(0, cmd.dy, cmd.height), 1};
      if (cmd.width && cmd.height)
        CopyImage(image.gpu.Get(), HostX(cmd.dx), HostY(cmd.dy),
                  cmd.crop_source->gpu.Get(), &box);
      Barrier(list.Get(), cmd.crop_source->gpu.Get(),
              D3D12_RESOURCE_STATE_COPY_SOURCE,
              D3D12_RESOURCE_STATE_GENERIC_READ);
      Barrier(list.Get(), image.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
              D3D12_RESOURCE_STATE_GENERIC_READ);
      image.State() = D3D12_RESOURCE_STATE_GENERIC_READ;
      return;
    }
    InitializeColor(cmd.color_target);
    InitializeDepth(cmd.depth_target);
    if (cmd.resolve) {
      auto &image = *cmd.resolve;
      f.keep.push_back(cmd.resolve);
      if (cmd.previous)
        f.keep.push_back(cmd.previous);
      ID3D12Resource *source = cmd.depth_source ? cmd.depth_source->image.Get()
                                                : SingleSample(*cmd.color_target);
      const bool sampled_depth = cmd.depth_source && cmd.depth_source->samples > 1;
      const auto source_format = cmd.depth_source
                                     ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS
                                     : cmd.color_target->format;
      const auto source_state = cmd.depth_source
                                    ? D3D12_RESOURCE_STATE_DEPTH_WRITE
                                    : D3D12_RESOURCE_STATE_RENDER_TARGET;
      // Repeat the first pixels that a pass over the whole target did cover.
      const bool whole = !cmd.depth_source && !cmd.sx &&
                         !cmd.sy && !cmd.dx && !cmd.dy;
      const uint32_t gap_x = whole ? EmptyEdge(RenderWidth(), Width) : 0,
                     gap_y = whole ? EmptyEdge(RenderHeight(), Height) : 0;
      const bool compute = cmd.depth_source || source_format != image.format ||
                           cmd.exposure != 1 || image.guest_resolution || gap_x ||
                           gap_y;
      const uint32_t extent_x = CopyWide(cmd.sx, cmd.dx, cmd.width),
                     extent_y = CopyHigh(cmd.sy, cmd.dy, cmd.height);
      const bool partial = cmd.dx || cmd.dy || cmd.width != image.width ||
                           cmd.height != image.height;
      if (view_index + 2 >= FrameDescriptorCount)
        throw std::runtime_error("Resolve descriptor capacity");
      auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
      cpu.ptr += view_index * view_step;
      auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
      gpu.ptr += view_index * view_step;
      D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
      srv.Format = source_format;
      srv.ViewDimension = sampled_depth ? D3D12_SRV_DIMENSION_TEXTURE2DMS
                                        : D3D12_SRV_DIMENSION_TEXTURE2D;
      if (!sampled_depth)
        srv.Texture2D.MipLevels = 1;
      srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      device->CreateShaderResourceView(source, &srv, cpu);
      auto ucpu = cpu;
      ucpu.ptr += view_step;
      auto ugpu = gpu;
      ugpu.ptr += view_step;
      D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
      uav.Format = image.format;
      uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
      device->CreateUnorderedAccessView(image.gpu.Get(), nullptr, &uav, ucpu);
      view_index += 2;
      if (image.State() != D3D12_RESOURCE_STATE_COPY_DEST)
        Barrier(list.Get(), image.gpu.Get(), image.State(),
                D3D12_RESOURCE_STATE_COPY_DEST);
      if (partial && cmd.previous &&
          cmd.previous->gpu.Get() != image.gpu.Get()) {
        Barrier(list.Get(), cmd.previous->gpu.Get(),
                D3D12_RESOURCE_STATE_GENERIC_READ,
                D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (image.width == cmd.previous->width &&
            image.height == cmd.previous->height)
          CopyImage(image.gpu.Get(), 0, 0, cmd.previous->gpu.Get(), nullptr);
        else {
          D3D12_BOX region{0,
                           0,
                           0,
                           HostWide(std::min(image.width, cmd.previous->width)),
                           HostHigh(std::min(image.height, cmd.previous->height)),
                           1};
          CopyImage(image.gpu.Get(), 0, 0, cmd.previous->gpu.Get(), &region);
        }
        Barrier(list.Get(), cmd.previous->gpu.Get(),
                D3D12_RESOURCE_STATE_COPY_SOURCE,
                D3D12_RESOURCE_STATE_GENERIC_READ);
      }
      if (partial && !cmd.previous) {
        Barrier(list.Get(), image.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        const float zero[4] = {};
        list->ClearUnorderedAccessViewFloat(
            ugpu, image.clear_uav->GetCPUDescriptorHandleForHeapStart(),
            image.gpu.Get(), zero, 0, nullptr);
        Barrier(list.Get(), image.gpu.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COPY_DEST);
      }
      if (compute) {
        Barrier(list.Get(), source, source_state,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Barrier(list.Get(), image.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->SetPipelineState(sampled_depth      ? resolve_depth_samples_pipeline.Get()
                               : cmd.depth_source ? resolve_depth_pipeline.Get()
                                                : resolve_color_pipeline.Get());
        list->SetComputeRootSignature(resolve_root.Get());
        uint32_t constants[] = {extent_x,
                                extent_y,
                                HostX(cmd.sx),
                                HostY(cmd.sy),
                                HostX(cmd.dx),
                                HostY(cmd.dy),
                                std::bit_cast<uint32_t>(cmd.exposure),
                                gap_x | gap_y << 8 |
                                    (image.guest_resolution ? 1u << 16 : 0u),
                                std::bit_cast<uint32_t>(float(RenderWidth()) / Width),
                                std::bit_cast<uint32_t>(float(RenderHeight()) / Height)};
        list->SetComputeRoot32BitConstants(0, UINT(std::size(constants)), constants, 0);
        list->SetComputeRootDescriptorTable(1, gpu);
        list->SetComputeRootDescriptorTable(2, ugpu);
        list->Dispatch((extent_x + 7) / 8, (extent_y + 7) / 8, 1);
        Barrier(list.Get(), image.gpu.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_GENERIC_READ);
        Barrier(list.Get(), source,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, source_state);
      } else {
        Barrier(list.Get(), source, source_state,
                D3D12_RESOURCE_STATE_COPY_SOURCE);
        const uint32_t left = HostX(cmd.sx), top = HostY(cmd.sy);
        D3D12_BOX box{left, top, 0, left + extent_x, top + extent_y, 1};
        if (cmd.width && cmd.height)
          CopyImage(image.gpu.Get(), HostX(cmd.dx), HostY(cmd.dy), source, &box);
        Barrier(list.Get(), image.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_GENERIC_READ);
        Barrier(list.Get(), source, D3D12_RESOURCE_STATE_COPY_SOURCE,
                source_state);
      }
      image.State() = D3D12_RESOURCE_STATE_GENERIC_READ;
      if (!cmd.depth_source && image.width == MeterPitch &&
          image.height == MeterHeight &&
          image.format == DXGI_FORMAT_R8G8B8A8_UNORM)
        RecordMeter(image, f);
      // The guest clears shadow depth between casters partly through a 4x
      // alias view, which lands in a different host target. Start the next
      // caster from a cleared (reversed-Z far) surface.
      if (cmd.depth_source && IsShadowPitch(cmd.depth_source->pitch))
        cmd.depth_source->initialized_frame = 0;
    }
    if (const auto clipped = cmd.clear_color
                                 ? edram::ClipRect(cmd.clear_region,
                                                   cmd.color_target->width,
                                                   cmd.color_target->height)
                                 : std::nullopt) {
      const D3D12_RECT rect =
          ScaleRect({LONG(clipped->left), LONG(clipped->top),
                     LONG(clipped->right), LONG(clipped->bottom)});
      list->ClearRenderTargetView(
          cmd.color_target->rtv->GetCPUDescriptorHandleForHeapStart(),
          cmd.color, 1, &rect);
      if (cmd.color_twin) {
        InitializeColor(cmd.color_twin);
        const SceneSize size(true);
        const D3D12_RECT same =
            ScaleRect({LONG(clipped->left), LONG(clipped->top),
                       LONG(clipped->right), LONG(clipped->bottom)});
        list->ClearRenderTargetView(
            cmd.color_twin->rtv->GetCPUDescriptorHandleForHeapStart(),
            cmd.color, 1, &same);
      }
    }
    if (const auto clipped = cmd.clear_depth
                                 ? edram::ClipRect(cmd.clear_region,
                                                   cmd.depth_target->width,
                                                   cmd.depth_target->height)
                                 : std::nullopt) {
      const D3D12_RECT rect =
          ScaleRect({LONG(clipped->left), LONG(clipped->top),
                     LONG(clipped->right), LONG(clipped->bottom)});
      list->ClearDepthStencilView(
          cmd.depth_target->dsv->GetCPUDescriptorHandleForHeapStart(),
          D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, cmd.depth,
          uint8_t(cmd.depth_clear_stencil), 1, &rect);
      cmd.depth_target->initialized_frame = render_frame;
    }
  }
  void Upload(const std::shared_ptr<CachedResource> &r, Frame &f) {
    if (!r)
      return;
    // Once is enough, and most are in many draws.
    if (r->kept_by != keep_serial) {
      r->kept_by = keep_serial;
      f.keep.push_back(r);
    }
    if (r->ready)
      return;
    if (!r->upload || !r->gpu) {
      NoteRejected("upload without memory");
      return;
    }
    undo.push_back({r, r->State(), r->upload});
    if (r->texture) {
      if (r->State() != D3D12_RESOURCE_STATE_COPY_DEST)
        Barrier(list.Get(), r->gpu.Get(), r->State(),
                D3D12_RESOURCE_STATE_COPY_DEST);
      ID3D12Resource *texture_source = r->upload.Get();
      if (r->gpu_untile) {
        const auto raw_bytes = uint64_t(r->untile_constants[14]) + 16;
        if (!f.untile_source || f.untile_source_size < raw_bytes) {
          if (f.untile_source)
            f.uploads.push_back(f.untile_source);
          f.untile_source_size = Align(raw_bytes, 65536);
          f.untile_source =
              Buffer(device.Get(), f.untile_source_size,
                     D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
          f.untile_source_readable = false;
        }
        if (f.untile_source_readable)
          Barrier(list.Get(), f.untile_source.Get(),
                  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                  D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyBufferRegion(f.untile_source.Get(), 0, r->upload.Get(), 0,
                               raw_bytes);
        Barrier(list.Get(), f.untile_source.Get(),
                D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        f.untile_source_readable = true;
        if (!f.untile_scratch || f.untile_size < r->size) {
          if (f.untile_scratch)
            f.uploads.push_back(f.untile_scratch);
          f.untile_size = Align(r->size, 65536);
          auto desc = BufferDesc(f.untile_size);
          desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
          auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
          Check(device->CreateCommittedResource(
                    &heap, D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                    IID_PPV_ARGS(&f.untile_scratch)),
                "Texture untile scratch");
        } else {
          Barrier(list.Get(), f.untile_scratch.Get(),
                  D3D12_RESOURCE_STATE_COPY_SOURCE,
                  D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        list->SetPipelineState(untile_pipeline.Get());
        list->SetComputeRootSignature(untile_root.Get());
        list->SetComputeRootShaderResourceView(
            1, f.untile_source->GetGPUVirtualAddress());
        list->SetComputeRootUnorderedAccessView(
            2, f.untile_scratch->GetGPUVirtualAddress());
        for (uint32_t layer = 0; layer < r->layers; ++layer) {
          auto params = r->untile_constants;
          params[8] = layer * r->untile_layer_stride;
          params[9] = uint32_t(r->footprints[layer].Offset);
          params[10] = r->footprints[layer].Footprint.RowPitch;
          list->SetComputeRoot32BitConstants(0, 16, params.data(), 0);
          const uint32_t columns =
              params[3] == 0 ? (params[0] + 3) / 4 : params[0];
          list->Dispatch((columns + 7) / 8, (params[1] + 7) / 8, 1);
        }
        Barrier(list.Get(), f.untile_scratch.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COPY_SOURCE);
        texture_source = f.untile_scratch.Get();
        if (verify_untile && !r->decode_reference.empty()) {
          Frame::Validation validation;
          validation.texture = r;
          validation.readback =
              Buffer(device.Get(), r->size, D3D12_HEAP_TYPE_READBACK,
                     D3D12_RESOURCE_STATE_COPY_DEST);
          list->CopyBufferRegion(validation.readback.Get(), 0,
                                 f.untile_scratch.Get(), 0, r->size);
          f.validations.push_back(std::move(validation));
        }
      }
      D3D12_TEXTURE_COPY_LOCATION src{};
      src.pResource = texture_source;
      src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      D3D12_TEXTURE_COPY_LOCATION dst{};
      dst.pResource = r->gpu.Get();
      dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      for (uint32_t layer = 0; layer < r->layers; ++layer) {
        src.PlacedFootprint = r->footprints[layer];
        dst.SubresourceIndex = layer;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
      }
    } else
      list->CopyBufferRegion(r->gpu.Get(), r->offset, r->upload.Get(),
                             r->offset, r->size);
    if (r->texture)
      Barrier(list.Get(), r->gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
              D3D12_RESOURCE_STATE_GENERIC_READ);
    r->State() = D3D12_RESOURCE_STATE_GENERIC_READ;
    f.uploads.push_back(r->upload);
    r->upload.Reset();
    r->ready = true;
  }
  void ValidateUntiles(Frame &f) {
    for (auto &validation : f.validations) {
      auto &r = *validation.texture;
      uint8_t *data = nullptr;
      D3D12_RANGE range{0, size_t(r.size)};
      Check(
          validation.readback->Map(0, &range, reinterpret_cast<void **>(&data)),
          "Untile validation map");
      uint64_t mismatches = 0;
      for (uint32_t layer = 0; layer < r.layers; ++layer)
        for (uint32_t y = 0; y < r.validation_rows; ++y) {
          const auto *actual =
              data + r.footprints[layer].Offset +
              size_t(y) * r.footprints[layer].Footprint.RowPitch;
          const auto *expected =
              r.decode_reference.data() +
              (size_t(layer) * r.validation_rows + y) * r.validation_row_bytes;
          if (std::memcmp(actual, expected, r.validation_row_bytes))
            ++mismatches;
        }
      validation.readback->Unmap(0, nullptr);
      untile_validation << "{\"width\":" << r.width
                        << ",\"height\":" << r.height
                        << ",\"layers\":" << r.layers
                        << ",\"format\":" << r.untile_constants[11]
                        << ",\"bytes\":" << r.decode_reference.size()
                        << ",\"mismatched_rows\":" << mismatches << "}\n";
      r.decode_reference.clear();
      r.decode_reference.shrink_to_fit();
      if (mismatches)
        throw std::runtime_error(
            "GPU texture untile differs from CPU reference");
    }
    f.validations.clear();
  }
  void DrainRecording() {
    if (async_submit && submit_worker.joinable()) {
      auto state = submit_state.load(std::memory_order_acquire);
      while (state == 1) {
        submit_state.wait(state, std::memory_order_acquire);
        state = submit_state.load(std::memory_order_acquire);
      }
      if (submit_error)
        std::rethrow_exception(submit_error);
    }
  }
  void PlanUniformDepthAliases(DrawList &draws,
                               const std::vector<Command> &commands,
                               const std::vector<size_t> &candidates) {
    constexpr size_t kWorkWindow = 128;
    for (size_t i : candidates) {
      if (i + 1 >= commands.size() || commands[i + 1].draw == SIZE_MAX)
        continue;
      auto &clear = draws[commands[i].draw];
      const auto &first = draws[commands[i + 1].draw];
      const auto &target = first.colors[0];
      if (!target || first.color_write_mask != 1 ||
          first.guest_msaa != xenos::MSAASamples::k1X ||
          target->guest_format != uint32_t(xenos::ColorRenderTargetFormat::k_8_8_8_8) ||
          (target->format != DXGI_FORMAT_R8G8B8A8_UNORM && target->format != SceneFormat()))
        continue;
      const auto color = ColorSurface(*target, first.guest_msaa);
      const auto mapped = edram::ProjectUniformClear(*clear.alias_clear_surface,
                                    clear.alias_clear_coverage, color, target->height);
      if (!mapped)
        continue;
      size_t copy_index = i + 1;
      for (; copy_index < std::min(commands.size(), i + kWorkWindow); ++copy_index) {
        if (commands[copy_index].draw == SIZE_MAX)
          break;
        const auto &producer = draws[commands[copy_index].draw];
        if (producer.alias_clear_kind != NativeAliasClearKind::kNone ||
            producer.depth_write_surface || producer.color_write_mask != 1 ||
            producer.colors[0] != target || producer.guest_msaa != first.guest_msaa)
          break;
      }
      if (copy_index >= std::min(commands.size(), i + kWorkWindow))
        continue;
      const auto &copy = commands[copy_index];
      if (copy.draw != SIZE_MAX || copy.color_target != target || !copy.resolve ||
          copy.clear_color || copy.clear_depth || !copy.copy_source_surface ||
          *copy.copy_source_surface != color || copy.exposure != 1 ||
          copy.resolve->format != target->format ||
          mapped->left < copy.sx || mapped->top < copy.sy ||
          mapped->right > copy.sx + copy.width || mapped->bottom > copy.sy + copy.height)
        continue;
      bool consumed = false;
      for (size_t j = copy_index + 1;
           j < std::min(commands.size(), copy_index + kWorkWindow); ++j) {
        const auto &next = commands[j];
        if (next.resolve && next.resolve->backing == copy.resolve->backing)
          break;
        if (next.draw == SIZE_MAX)
          continue;
        for (const auto &binding : draws[next.draw].textures) {
          if (binding &&
              edram::Consumes({copy.resolve.get(), copy.resolve->resolve_generation},
                              copy_index, {binding.get(), binding->resolve_generation}, j)) {
            consumed = true;
            break;
          }
        }
        if (consumed)
          break;
      }
      if (!consumed)
        continue;
      clear.alias_clear_target = target;
      clear.alias_clear_rects.push_back({LONG(mapped->left), LONG(mapped->top),
                                        LONG(mapped->right), LONG(mapped->bottom)});
      for (unsigned channel = 0; channel < 4; ++channel)
        clear.alias_clear_color[channel] = float((clear.hud03_packed >> (channel * 8)) & 255) / 255.f;
    }
  }
  ConstantMemory MakeConstants(uint64_t size) {
    ConstantMemory memory;
    memory.size = size;
    memory.buffer = Buffer(device.Get(), size, D3D12_HEAP_TYPE_UPLOAD,
                           D3D12_RESOURCE_STATE_GENERIC_READ);
    D3D12_RANGE none{0, 0};
    Check(memory.buffer->Map(0, &none, reinterpret_cast<void **>(&memory.mapped)),
          "Constant map");
    return memory;
  }
  // Whether some that is made ahead is larger than this.
  bool HasConstants(uint64_t size) {
    std::lock_guard lock(constant_lock);
    return std::ranges::any_of(constant_spare,
                               [&](const auto &memory) { return memory.size > size; });
  }
  // The largest that is made ahead, if it is enough.
  ConstantMemory TakeConstants(uint64_t size) {
    std::lock_guard lock(constant_lock);
    const auto best = std::ranges::max_element(constant_spare, {}, &ConstantMemory::size);
    if (best == constant_spare.end() || best->size < size)
      return {};
    auto memory = std::move(*best);
    constant_spare.erase(best);
    // Smaller ones come too late.
    std::erase_if(constant_spare, [&](const auto &other) { return other.size < memory.size; });
    return memory;
  }
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 2
#endif
  ironman::d3d12::EvenSubmit even_submit;
  HANDLE submit_timer = nullptr;
  // See even_submit.h. Gives how long it waited, in milliseconds.
  double WaitToSubmit(Clock::time_point start, double waited) {
    using Milliseconds = std::chrono::duration<double, std::milli>;
    const auto now = Clock::now();
    const double hold = even_submit.Hold(Milliseconds(start.time_since_epoch()).count(),
                                         Milliseconds(now.time_since_epoch()).count(), waited);
    if (!(hold > 0.05))
      return 0;
    const auto until = now + std::chrono::duration_cast<Clock::duration>(Milliseconds(hold));
    if (!submit_timer) {
      submit_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                            TIMER_ALL_ACCESS);
      if (!submit_timer)
        submit_timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }
    // The timer can be half a millisecond late.
    if (hold > 1 && submit_timer) {
      LARGE_INTEGER due;
      due.QuadPart = -LONGLONG((hold - 0.7) * 10000);
      if (SetWaitableTimer(submit_timer, &due, 0, nullptr, nullptr, FALSE))
        WaitForSingleObject(submit_timer, DWORD(hold) + 1);
    }
    while (Clock::now() < until)
      YieldProcessor();
    return Milliseconds(Clock::now() - now).count();
  }
  void RecordFrame() {
    const auto worker_start = Clock::now();
    const double worker_cpu = ThreadCpuMs();
    const uint64_t frame = job.number;
    render_frame = frame;
    scene_width = job.scene_width;
      scene_height = job.scene_height;
    auto &draws = job.draws;
    auto &commands = job.commands;
    uint32_t executed_alias_clears = 0;
    PlanUniformDepthAliases(draws, commands, job.uniform_depth_candidates);
    ResizeOutput();
    const unsigned slot = swap->GetCurrentBackBufferIndex();
    auto &f = frames[slot];
    auto wait_start = Clock::now();
    Wait(f.fence);
    double wait_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - wait_start)
            .count();
    const auto recycle_start = Clock::now();
    ReadMeter(f);
    gpu_times.Begin(slot, lamps.On() ? lamps.Lights() : 0);
    ValidateUntiles(f);
    f.keep.clear();
    ++keep_serial;
    reclaimer.RetireBuffers(f.uploads);
    const double recycle_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - recycle_start)
            .count();
    if (f.number) {
      last_gpu =
          double(ticks[slot * 2 + 1] - ticks[slot * 2]) * 1000 / frequency;
      last_gpu_frame = f.number;
      if (f.scene_scale > 0) {
        std::lock_guard lock(done_lock);
        if (done_frames.size() < 16)
          done_frames.push_back({{last_gpu, 0, wait_ms}, f.scene_scale});
      }
    }
    f.scene_scale = job.scene_size ? job.scene_scale : 0;
    uint64_t cbsize = 768 + sizeof(job.gamma);
    std::atomic<uint64_t> all_constants{0};
    helpers.Each(draws.size(), 1024, [&](size_t from, size_t to, size_t) {
      uint64_t size = 0;
      for (size_t at = from; at < to; ++at)
        for (const auto &c : draws[at].constants)
          size += Align(c.size(), 256);
      all_constants.fetch_add(size, std::memory_order_relaxed);
    });
    cbsize += all_constants;
    // Until its commands are recorded, all here is about the scene.
    const SceneSize recorded_size(job.scene_size);
    const auto scene_start = Clock::now();
    ScenePlan scene = PlanScene(draws, commands);
    const auto tracing_start = Clock::now();
    cbsize += scene.constant_bytes + 512;
    if (ray_tracing.On())
      ray_tracing.Count(scene.view);
    const bool with_surfaces =
        ((ray_tracing.On() && !scene.models.empty()) || (lamps.Any() && scene.reference)) &&
        surfaces.Prepare(RenderWidth(), RenderHeight(), ray_tracing.Possible(), f);
    ray_tracing.Take(with_surfaces ? surfaces.Result() : nullptr);
    if (with_surfaces && paint.On() && ray_tracing.On())
      scene.painted = paint.Plan(
          scene.models, frame,
          [&](const RayTracing::Model &model) -> uint64_t {
            const auto &d = draws[model.draw];
            if (!d.paint || !d.unlit)
              return 0;
            // With other textures it looks different. Pictures that the title makes change all
            // the time, and have only light.
            uint64_t name = Mix(d.look, uintptr_t(d.paint));
            for (size_t i = 0; i < d.textures.size(); ++i)
              if (const auto *image = d.textures[i].get();
                  image && !image->native_resolve && !(i < 32 && (d.white | d.lit_by) >> i & 1))
                name = Mix(name, image->view_id);
            return name | 1;
          },
          [&](const RayTracing::Model &model) { return draws[model.draw].look; },
          [&](const RayTracing::Model &model) { return draws[model.draw].unlit->glows; });
    const bool trace = with_surfaces && ray_tracing.On() && !scene.models.empty() &&
                       ray_tracing.Prepare(scene.models, slot, frame, f, RenderWidth(),
                                           RenderHeight(), scene.rays);
    const double tracing_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - tracing_start).count();
    const bool trace_sun = trace && scene.sun_at < commands.size();
    // The title can go without its shadow maps while this goes on, see shadow_maps.cpp.
    if (trace_sun)
      video_options.sun_traced.fetch_add(1, std::memory_order_relaxed);
    else if (!ray_tracing.Sun() ||
             std::ranges::any_of(draws, [](const Draw &d) { return d.mask_depth != UINT32_MAX; }))
      video_options.sun_traced.store(0, std::memory_order_relaxed);
    const bool light_lamps = with_surfaces && lamps.Any() && scene.reference && scene.view.lit &&
                             scene.exposure[0] > 0 && scene.rays_at < commands.size();
    if (light_lamps || (trace && ray_tracing.Shine()))
      cbsize += Align(sizeof(Lamps::Constants), 256);
    // Where the light of the level has the sun in one of its textures, it is lit from
    // now on. The shadows are all in the mask, which takes that light times.
    if (trace_sun)
      for (auto &d : draws)
        for (uint32_t left = d.light_maps; left; left &= left - 1) {
          auto &swizzle = d.swizzles[size_t(std::countr_zero(left))];
          const uint32_t shift = 3 * d.sun_component;
          swizzle = (swizzle & ~(7u << shift)) |
                    uint32_t(D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1) << shift;
        }
    // These can be needed before the title draws them, and then again for that.
    for (const auto &build : scene.rays.builds)
      for (const auto &c : draws[build.model->draw].constants)
        cbsize += Align(c.size(), 256);
    // Those of the shaders with the sun as the camera, and for each of the maps.
    if (trace_sun)
      for (const auto &cutout : scene.cutouts) {
        const auto &d = draws[cutout.draw];
        cbsize += RayTracing::kCutoutMaps * Align(d.constants[0].size(), 256) + Align(d.constants[1].size(), 256);
        for (const auto &c : d.constants)
          cbsize += Align(c.size(), 256);
      }
    const bool any_unlit = unlit.On() && scene.reference && !scene.plain.empty() &&
                           scene.rays_at < commands.size() &&
                           unlit.Prepare(f);
    const bool trace_paths = any_unlit && trace && path_tracing.On() &&
                             ray_tracing.Memory() && scene.view.lit && scene.exposure[0] > 0 &&
                             path_tracing.Prepare(RenderWidth(), RenderHeight(), samples,
                                                  ray_tracing.Quality(), f);
    if (!trace_paths) {
      path_tracing.Skip();
      for (const auto &job : scene.painted)
        paint.Drop(job);
      scene.painted.clear();
    }
    if (any_unlit)
      for (const size_t index : scene.plain) {
        const auto &d = draws[index];
        for (size_t i = 0; i < d.constants.size(); ++i)
          cbsize += (i < 3 ? d.unlit->glows ? 3 : 2 : 1) * Align(d.constants[i].size(), 256);
      }
    for (const auto &job : scene.painted) {
      const auto &constants = draws[job.draw].constants;
      const uint64_t system = Align(Align(constants[0].size(), 16) + sizeof(Paint::Tile), 256);
      cbsize += 2 * (job.samples * system + Align(constants[1].size(), 256) +
                     Align(constants[2].size(), 256));
      for (const auto &c : constants)
        cbsize += Align(c.size(), 256);
    }
    // The title's own draws have only the light of the sun then, and the paths the rest.
    const auto dark_start = Clock::now();
    for (auto &store : dark_constants)
      store.Reset();
    if (trace_paths) {
      cbsize += Align(sizeof(PathTracing::Constants), 256);
      const size_t part = std::max<size_t>(
          128, (scene.plain.size() + dark_constants.size() - 1) / dark_constants.size());
      helpers.Each(scene.plain.size(), part, [&](size_t from_plain, size_t to_plain, size_t piece) {
      std::vector<uint8_t> block;
      for (size_t at = from_plain; at < to_plain; ++at) {
        auto &d = draws[scene.plain[at]];
        d.sunny = d.constants[2];
        for (const size_t stage : {1, 2}) {
          const auto &values = stage == 1 ? d.unlit->dark_vertex : d.unlit->dark_pixel;
          if (values.empty())
            continue;
          const auto &from = d.constants[stage];
          block.assign(from.data(), from.data() + from.size());
          for (const auto &value : values)
            if (size_t(value.place + 1) * 16 <= block.size())
              std::memcpy(block.data() + size_t(value.place) * 16, value.value.data(), 16);
          d.constants[stage] = dark_constants[piece].Add(stage, block.data(), block.size());
        }
      }
      });
    }
    const double dark_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - dark_start).count();
    if (trace && ray_tracing.Shine())
      for (const auto &mirrored : scene.mirrored) {
        const auto &d = draws[mirrored.draw];
        for (size_t i = 0; i < d.constants.size(); ++i)
          cbsize += (i < 3 ? 2 : 1) * Align(d.constants[i].size(), 256);
      }
    if (trace && ray_tracing.Shine())
      for (const auto &shiny : scene.shiny) {
        cbsize += Align(sizeof(shiny.object), 256);
        for (const auto &c : draws[shiny.draw].constants)
          cbsize += Align(c.size(), 256);
      }
    const auto constant_capacity_start = Clock::now();
    if (cbsize > f.constant_size || HasConstants(f.constant_size)) {
      if (f.mapped)
        f.constants->Unmap(0, nullptr);
      f.mapped = nullptr;
      if (f.constants) {
        // Only this. What is in f.uploads by now, other frames can still use.
        std::vector<ComPtr<ID3D12Resource>> old;
        old.push_back(std::move(f.constants));
        reclaimer.RetireBuffers(old);
      }
      // Avoid recreating a committed heap for every small draw-count increase.
      // Capacity only grows; the slot fence protects its previous allocation.
      ConstantMemory memory = TakeConstants(cbsize);
      if (!memory.buffer)
        memory = MakeConstants(std::max(constant_goal, Align(cbsize + cbsize / 4, 65536)));
      f.constant_size = memory.size;
      f.constants = std::move(memory.buffer);
      f.mapped = memory.mapped;
    }
    // More will be needed soon, so it is made before that.
    if (cbsize + cbsize / 8 > constant_goal) {
      constant_goal = Align(cbsize + cbsize / 2, 65536);
      for (size_t i = 0; i < std::size(frames); ++i)
        helpers.Ahead([this, size = constant_goal] {
          try {
            auto memory = MakeConstants(size);
            std::lock_guard lock(constant_lock);
            constant_spare.push_back(std::move(memory));
          } catch (const std::exception &) {
            // It is tried again when there has to be more.
          }
        });
    }
    const double constant_capacity_ms =
        std::chrono::duration<double, std::milli>(Clock::now() -
                                                  constant_capacity_start)
            .count();
    const bool audit_frame = job.audit && !draws.empty();
    struct Hud03Operation {
      size_t candidate_command = SIZE_MAX;
      size_t producer_command = SIZE_MAX;
      size_t resolve_command = SIZE_MAX;
      uint64_t resolve_version = 0;
      std::shared_ptr<ColorTarget> target;
      std::shared_ptr<CachedResource> resolve_resource;
      std::vector<size_t> consumer_commands;
      std::string order;
      std::string rejection;
    };
    struct Hud03Plan {
      std::vector<Hud03Operation> operations;
      size_t intermediate_command = SIZE_MAX;
      size_t final_command = SIZE_MAX;
      std::string rejection;
    } hud03_plan;
    if (hud03_probe || hud03_alias_clear || hud03_radar_readback) {
      constexpr uint64_t kProducerVs = 15127336368909671628ull;
      constexpr uint64_t kProducerPs = 17705105005705332572ull;
      constexpr uint64_t kIntermediateVs = 16791397917053478853ull;
      constexpr uint64_t kIntermediatePs = 8008442658996486750ull;
      constexpr uint64_t kFinalVs = 17016073493472753948ull;
      constexpr uint64_t kFinalPs = 8274906060710989791ull;
      const auto &candidates = job.hud03_candidates;
      if (candidates.empty())
        hud03_plan.rejection = "candidate_missing";
      if (!candidates.empty()) {
        const auto is_producer = [&](const Draw &draw) {
          return draw.vs_key == kProducerVs && draw.ps_key == kProducerPs &&
                 (draw.color_write_mask & 1) &&
                 draw.guest_msaa == xenos::MSAASamples::k1X && draw.colors[0] &&
                 draw.colors[0]->pitch == 400 &&
                 draw.colors[0]->guest_format == 0 &&
                 draw.colors[0]->width == 400 &&
                 draw.colors[0]->height == 400;
        };
        for (size_t candidate_command : candidates) {
          Hud03Operation operation;
          operation.candidate_command = candidate_command;
          for (size_t i = candidate_command; i-- > 0;) {
            const auto &command = commands[i];
            if (command.draw != SIZE_MAX) {
              const auto &draw = draws[command.draw];
              if (is_producer(draw)) {
                operation.producer_command = i;
                break;
              }
              if (draw.alias_clear_kind ==
                  NativeAliasClearKind::kHud1440Pitch200) {
                operation.rejection = "producer_not_before_candidate";
                break;
              }
            }
          }
          if (operation.producer_command == SIZE_MAX &&
              operation.rejection.empty())
            operation.rejection = "producer_not_before_candidate";
          if (operation.rejection.empty()) {
            const auto &producer_draw =
                draws[commands[operation.producer_command].draw];
            operation.target = producer_draw.colors[0];
            edram::UniqueCommand copy;
            for (size_t i = operation.producer_command + 1;
                 i < commands.size(); ++i) {
              const auto &command = commands[i];
              if (i > candidate_command && command.draw != SIZE_MAX) {
                const auto &draw = draws[command.draw];
                if (is_producer(draw) ||
                    draw.alias_clear_kind == NativeAliasClearKind::kHud1440Pitch200)
                  break;
              }
              if (command.color_target != operation.target ||
                  !(command.copy_source_surface || command.clear_color))
                continue;
              if (i < candidate_command || !command.copy_source_surface) {
                operation.rejection = "intervening_source_operation";
                break;
              }
              copy.Consider(i);
            }
            if (operation.rejection.empty() && !copy)
              operation.rejection = copy.ambiguous ? "ambiguous_alias_resolve"
                                                    : "radar_resolve_not_after_candidate";
            if (operation.rejection.empty())
              operation.resolve_command = copy.index;
          }
          auto &candidate = draws[commands[candidate_command].draw];
          std::optional<edram::Rect> mapped;
          if (operation.rejection.empty()) {
            const auto &resolve = commands[operation.resolve_command];
            operation.resolve_resource = resolve.resolve;
            operation.resolve_version = resolve.resolve->resolve_generation;
            const auto &producer = draws[commands[operation.producer_command].draw];
            const auto color = ColorSurface(*operation.target, producer.guest_msaa);
            const edram::ColorView source{color, operation.target.get()};
            const edram::Rect copy{resolve.sx, resolve.sy,
                                  resolve.sx + resolve.width,
                                  resolve.sy + resolve.height};
            if (operation.target->format != DXGI_FORMAT_R8G8B8A8_UNORM)
              operation.rejection = "target_format_mismatch";
            else if (operation.target->width != 400 ||
                     operation.target->height != 400)
              operation.rejection = "target_dimensions_mismatch";
            else if (operation.target->image->GetDesc().SampleDesc.Count != 1)
              operation.rejection = "target_sample_count_mismatch";
            else if (*resolve.copy_source_surface != color ||
                     resolve.sx != 0 || resolve.sy != 0 || resolve.dx != 0 ||
                     resolve.dy != 0 || resolve.width != 352 ||
                     resolve.height != 352 || resolve.exposure != 1)
              operation.rejection = "radar_resolve_layout_mismatch";
            else if (!operation.resolve_resource ||
                     operation.resolve_version == 0 ||
                     operation.resolve_resource->physical_begin != resolve.copy_dest_base ||
                     operation.resolve_resource->physical_end <
                         uint64_t(resolve.copy_dest_base) + 352u * 352u * 4u ||
                     operation.resolve_resource->width != 352 ||
                     operation.resolve_resource->height != 352 ||
                     operation.resolve_resource->format !=
                         DXGI_FORMAT_R8G8B8A8_UNORM)
              operation.rejection = "radar_resolve_resource_invalid";
            else if (candidate.alias_clear_surface) {
              const auto depth = *candidate.alias_clear_surface;
              const auto written = edram::Cover(depth, candidate.alias_clear_coverage);
              const auto read = edram::Cover(color, copy);
              if (written && read && written->Overlaps(*read)) {
                mapped = edram::ProjectUniformClear(depth, candidate.alias_clear_coverage,
                                                    color, operation.target->height);
                if (mapped && (mapped->left < copy.left || mapped->top < copy.top ||
                               mapped->right > copy.right || mapped->bottom > copy.bottom))
                  mapped.reset();
              }
              if (mapped) {
                // Only this alias transition is implemented. Another layout
                // writing these tiles in the same window would require an
                // ownership transfer that this RTV path cannot reproduce.
                const auto touches = [&](edram::Surface surface, edram::Rect rect) {
                  rect.right = std::min(rect.right, surface.pitch);
                  if (rect.left >= rect.right || rect.top >= rect.bottom)
                    return false;
                  if (const auto tiles = edram::Cover(surface, rect))
                    return tiles->Overlaps(*read);
                  return surface.base < read->Row(read->rows - 1).end;
                };
                for (size_t i = operation.producer_command + 1;
                     i < operation.resolve_command; ++i) {
                  if (i == candidate_command)
                    continue;
                  const auto &command = commands[i];
                  bool conflict = false;
                  if (command.draw != SIZE_MAX) {
                    const auto &draw = draws[command.draw];
                    conflict = draw.depth_write_surface &&
                               touches(*draw.depth_write_surface, draw.guest_scissor);
                    for (unsigned slot = 0; !conflict && slot < draw.color_count; ++slot)
                      conflict = edram::ConflictingColorWrite(
                          source, *read,
                          {ColorSurface(*draw.colors[slot], draw.guest_msaa),
                           draw.colors[slot].get()},
                          draw.guest_scissor, (draw.color_write_mask & (1u << slot)) != 0);
                  } else {
                    if (command.depth_clear_surface)
                      if (const auto rect = edram::ClipRect(command.clear_region,
                                                            command.depth_target->width,
                                                            command.depth_target->height))
                        conflict = touches(*command.depth_clear_surface, *rect);
                    if (!conflict && command.clear_color)
                      if (const auto rect = edram::ClipRect(command.clear_region,
                                                            command.color_target->width,
                                                            command.color_target->height))
                        conflict = touches(ColorSurface(*command.color_target,
                                                        command.color_samples),
                                           *rect);
                  }
                  if (conflict) {
                    operation.rejection = "intervening_edram_write";
                    break;
                  }
                }
              }
            }
            if (operation.rejection.empty() && !mapped)
              operation.rejection = "alias_tiles_not_representable";
          }
          if (hud03_probe) {
            std::vector<std::pair<size_t, std::string>> ordered;
            if (operation.producer_command != SIZE_MAX)
              ordered.emplace_back(operation.producer_command, "producer");
            ordered.emplace_back(candidate_command, "candidate");
            if (operation.resolve_command != SIZE_MAX) {
              const std::string role = operation.rejection == "radar_resolve_layout_mismatch"
                                           ? "resolve_layout_mismatch"
                                           : "resolve";
              ordered.emplace_back(operation.resolve_command, role);
            }
            std::sort(ordered.begin(), ordered.end());
            std::ostringstream order;
            for (size_t i = 0; i < ordered.size(); ++i) {
              if (i)
                order << ",";
              order << ordered[i].second << ":" << ordered[i].first;
            }
            operation.order = order.str();
          }
          if (operation.rejection.empty()) {
            candidate.alias_clear_rects.push_back(
                {LONG(mapped->left), LONG(mapped->top),
                 LONG(mapped->right), LONG(mapped->bottom)});
            for (unsigned i = 0; i < 4; ++i)
              candidate.alias_clear_color[i] =
                  float((candidate.hud03_packed >> (i * 8)) & 255) / 255.0f;
          }
          hud03_plan.operations.push_back(std::move(operation));
        }
        struct Hud03Consumer {
          size_t command = SIZE_MAX;
          bool intermediate = false;
          bool final = false;
          const CachedResource *resource = nullptr;
          uint64_t version = 0;
        };
        std::vector<Hud03Consumer> consumers;
        for (size_t i = 0; i < commands.size(); ++i) {
          const auto &command = commands[i];
          if (command.draw == SIZE_MAX)
            continue;
          const auto &draw = draws[command.draw];
          const bool intermediate = draw.vs_key == kIntermediateVs &&
                                    draw.ps_key == kIntermediatePs;
          const bool final = draw.vs_key == kFinalVs && draw.ps_key == kFinalPs;
          if (!intermediate && !final)
            continue;
          const CachedResource *binding = nullptr;
          edram::UniqueCommand matched;
          for (const auto &texture : draw.textures) {
            if (!texture || !texture->resolve_generation)
              continue;
            for (const auto &operation : hud03_plan.operations) {
              if (operation.resolve_resource.get() != texture.get() ||
                  operation.resolve_version != texture->resolve_generation)
                continue;
              matched.Consider(operation.resolve_command);
              binding = texture.get();
            }
          }
          if (matched.ambiguous) {
            hud03_plan.rejection = "ambiguous_consumer_binding";
            break;
          }
          if (matched)
            consumers.push_back({i, intermediate, final, binding,
                                 binding->resolve_generation});
        }
        std::vector<size_t> intermediate_consumers;
        std::vector<size_t> final_consumers;
        for (const auto &consumer : consumers) {
          if (consumer.intermediate)
            intermediate_consumers.push_back(consumer.command);
          if (consumer.final)
            final_consumers.push_back(consumer.command);
        }
        std::string consumer_rejection = hud03_plan.rejection;
        if (consumer_rejection.empty() && intermediate_consumers.empty())
          consumer_rejection = "intermediate_consumer_missing";
        if (consumer_rejection.empty() && final_consumers.empty())
          consumer_rejection = "final_consumer_missing";
        if (consumer_rejection.empty()) {
          hud03_plan.intermediate_command =
              *std::max_element(intermediate_consumers.begin(),
                                intermediate_consumers.end());
          hud03_plan.final_command =
              *std::min_element(final_consumers.begin(), final_consumers.end());
          if (*std::min_element(final_consumers.begin(),
                                 final_consumers.end()) <=
              *std::max_element(intermediate_consumers.begin(),
                                intermediate_consumers.end()))
            consumer_rejection = "final_consumer_not_after_intermediate";
        }
        if (consumer_rejection.empty()) {
          for (const auto &consumer : consumers) {
            Hud03Operation *match = nullptr;
            for (auto &operation : hud03_plan.operations) {
              if (!operation.rejection.empty())
                continue;
              if (!edram::Consumes({operation.resolve_resource.get(),
                                    operation.resolve_version},
                                   operation.resolve_command,
                                   {consumer.resource, consumer.version},
                                   consumer.command))
                continue;
              // Distinct publications at the same guest address may share
              // one backing. The draw must precede any intervening rewrite.
              for (size_t i = operation.resolve_command + 1;
                   i < consumer.command; ++i) {
                if (commands[i].resolve &&
                    commands[i].resolve->backing == consumer.resource->backing) {
                  consumer_rejection = "resolve_backing_overwritten";
                  break;
                }
              }
              if (match) {
                consumer_rejection = "ambiguous_resolve_publication";
                break;
              }
              match = &operation;
            }
            if (!consumer_rejection.empty())
              break;
            if (!match) {
              consumer_rejection = consumer.intermediate
                                       ? "intermediate_resolve_version_mismatch"
                                       : "final_resolve_version_mismatch";
              break;
            }
            match->consumer_commands.push_back(consumer.command);
          }
        }
        if (consumer_rejection.empty()) {
          for (auto &operation : hud03_plan.operations)
            if (operation.rejection.empty() &&
                operation.consumer_commands.empty())
              operation.rejection = "radar_consumer_missing";
        }
        if (consumer_rejection.empty()) {
          const Hud03Operation *last_operation = nullptr;
          for (const auto &candidate_operation : hud03_plan.operations) {
            if (!candidate_operation.rejection.empty())
              continue;
            if (!last_operation ||
                candidate_operation.resolve_command >
                    last_operation->resolve_command)
              last_operation = &candidate_operation;
          }
          if (!last_operation) {
            consumer_rejection = "radar_operation_missing";
          } else {
            bool final_consumer = false;
            for (const auto &consumer : consumers)
              if (consumer.final &&
                  std::find(last_operation->consumer_commands.begin(),
                            last_operation->consumer_commands.end(),
                            consumer.command) !=
                      last_operation->consumer_commands.end())
                final_consumer = true;
            if (!final_consumer)
              consumer_rejection = "final_consumer_resolve_version_mismatch";
          }
        }
        if (hud03_probe && consumer_rejection.empty()) {
          for (const auto &consumer : consumers) {
            const auto &draw = draws[commands[consumer.command].draw];
            g_hud03_probe_log.RecordEvent(
                frame, draw.guest_packet, "shader_consumer",
                ",\"vs\":" + std::to_string(draw.vs_key) +
                    ",\"ps\":" + std::to_string(draw.ps_key) +
                    ",\"stage\":\"" +
                    (consumer.intermediate ? "intermediate" : "final") + "\"" +
                    ",\"target\":" +
                    std::to_string(consumer.resource->physical_begin) +
                    ",\"resolve_version\":" + std::to_string(consumer.version));
          }
        }
        for (auto &operation : hud03_plan.operations) {
          if (operation.rejection.empty())
            operation.rejection = consumer_rejection;
          std::ostringstream order;
          order << operation.order;
          if (!operation.order.empty())
            order << ",";
          if (hud03_plan.intermediate_command != SIZE_MAX)
            order << "intermediate:" << hud03_plan.intermediate_command << ",";
          else
            order << "intermediate:missing,";
          if (hud03_plan.final_command != SIZE_MAX)
            order << "final:" << hud03_plan.final_command;
          else
            order << "final:missing";
          operation.order = order.str();
        }
      }
      if (hud03_probe) {
        for (const auto &operation : hud03_plan.operations) {
          const auto &candidate =
              draws[commands[operation.candidate_command].draw];
          std::ostringstream fields;
          fields << ",\"order\":\"" << operation.order << "\"";
          if (!operation.rejection.empty())
            fields << ",\"reason\":\"" << operation.rejection << "\"";
          fields << ",\"producer_command\":"
                 << (operation.producer_command == SIZE_MAX
                         ? int64_t(-1)
                         : int64_t(operation.producer_command))
                 << ",\"resolve_command\":"
                 << (operation.resolve_command == SIZE_MAX
                         ? int64_t(-1)
                         : int64_t(operation.resolve_command))
                 << ",\"resolve_version\":" << operation.resolve_version;
          if (operation.target) {
            fields << ",\"target_base\":" << operation.target->base
                   << ",\"target_msaa\":"
                   << uint32_t(draws[commands[operation.producer_command].draw].guest_msaa)
                   << ",\"target_width\":" << operation.target->width
                   << ",\"target_height\":" << operation.target->height;
          }
          g_hud03_probe_log.RecordEvent(
              frame, candidate.guest_packet, "command_order", fields.str());
        }
        if (hud03_plan.operations.empty()) {
          g_hud03_probe_log.RecordEvent(
              frame, guest_draws, "command_order",
              ",\"order\":\"candidate:missing\",\"reason\":\"" +
                  hud03_plan.rejection + "\"");
        }
      }
    }
    struct ImageReadback {
      ComPtr<ID3D12Resource> data;
      D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
      uint64_t bytes = 0;
      uint32_t width = 0, height = 0;
      DXGI_FORMAT format{};
      std::string name;
    };
    std::vector<ImageReadback> image_readbacks;
    std::vector<ImageReadback> focused_readbacks;
    std::unordered_map<uint64_t, std::string> snapshot_inputs;
    uint64_t snapshot_gpu_bytes = 0, snapshot_resolve_serial = 0;
    ironman_trace::Stream snapshot_images;
    ironman_trace::Stream hud03_images;
    const auto snapshot_folder =
        output / ("manual-frame-" + std::to_string(frame));
    if (job.snapshot || job.capture_bindings) {
      const auto binding_path = job.snapshot
          ? snapshot_folder / "om-bindings.jsonl"
          : output / ("frame_" + std::to_string(frame) + "-bindings.jsonl");
      std::ofstream bindings(binding_path);
      if (job.capture_bindings) {
        bindings << "{\"kind\":\"presentation\",\"source\":\""
                 << (job.front ? "resolve" : job.main ? "main" : "none")
                 << "\",\"generation\":" << (job.front ? job.front->resolve_generation : 0)
                 << ",\"gamma_red\":[" << job.gamma[0][0] << ',' << job.gamma[64][0]
                 << ',' << job.gamma[128][0] << ',' << job.gamma[192][0]
                 << ',' << job.gamma[255][0] << "]}\n";
      }
      constexpr size_t kMaxSnapshotCommands = 4096;
      for (size_t i = 0; i < std::min(commands.size(), kMaxSnapshotCommands); ++i) {
        const auto &cmd = commands[i];
        if (cmd.draw == SIZE_MAX) {
          if (cmd.resolve || cmd.clear_color || cmd.clear_depth)
            bindings << "{\"command\":" << i << ",\"kind\":\"copy_clear\""
                     << ",\"base\":" << (cmd.color_target ? cmd.color_target->base : 0)
                     << ",\"dest\":" << cmd.copy_dest_base
                     << ",\"generation\":" << (cmd.resolve ? cmd.resolve->resolve_generation : 0)
                     << ",\"rect\":[" << cmd.sx << ',' << cmd.sy << ',' << cmd.width
                     << ',' << cmd.height << "],\"clear_color\":" << cmd.clear_color
                     << ",\"clear_depth\":" << cmd.clear_depth << "}\n";
          continue;
        }
        const auto &d = draws[cmd.draw];
        bindings << "{\"command\":" << i << ",\"kind\":\"draw\",\"packet\":" << d.guest_packet
                 << ",\"vs\":" << d.vs_key << ",\"ps\":" << d.ps_key
                 << ",\"blend0\":" << d.dump_blend_value << ",\"rgba_mask\":" << d.dump_color_mask
                 << ",\"written\":" << d.color_write_mask << ",\"color_control\":" << d.dump_color_control_value
                 << ",\"base0\":" << d.colors[0]->base << ",\"pitch0\":" << d.colors[0]->pitch
                 << ",\"format0\":" << d.colors[0]->guest_format
                 << ",\"samples\":" << uint32_t(d.guest_msaa)
                 << ",\"depth_base\":" << d.dump_depth_base
                 << ",\"depth_control\":" << d.dump_depth_control_value
                 << ",\"stencil_ref\":" << d.stencil_ref
                 << ",\"scissor\":[" << d.scissor.left << ',' << d.scissor.top << ','
                 << d.scissor.right << ',' << d.scissor.bottom << "],\"textures\":[";
        for (size_t j = 0; j < std::min(d.textures.size(), size_t{16}); ++j) {
          if (j) bindings << ',';
          const auto &t = d.textures[j];
          if (!t) { bindings << "null"; continue; }
          bindings << "{\"address\":" << t->physical_begin << ",\"format\":" << t->guest_format
                   << ",\"generation\":" << t->resolve_generation << ",\"width\":" << t->width
                   << ",\"height\":" << t->height << ",\"swizzle\":" << d.swizzles[j];
          if (job.capture_bindings)
            bindings << ",\"native_resolve\":" << t->native_resolve
                     << ",\"dxgi_format\":" << uint32_t(t->format);
          bindings << '}';
        }
        bindings << "]}\n";
      }
    }
    if (job.snapshot) {
      snapshot_images.open(snapshot_folder / "gpu-inputs.csv");
      snapshot_images
          << "packet,texture,name,format,width,height,offset,row_pitch,bytes\n";
      hud03_images.open(snapshot_folder / "hud03-readbacks.csv");
      hud03_images
          << "packet,checkpoint,name,format,width,height,offset,row_pitch,bytes,point,status,reason\n";
    }
    const std::string hud03_run_label =
        hud03_alias_clear ? "experimental" : "baseline";
    constexpr size_t kHud03ReadbackLimit = 8;
    constexpr uint64_t kHud03ReadbackBytesLimit = 32ull << 20;
    uint64_t hud03_readback_bytes = 0;
    std::unordered_set<std::string> hud03_readback_names;
    auto capture_hud03 = [&](ID3D12Resource *resource,
                             D3D12_RESOURCE_STATES state,
                             D3D12_RESOURCE_STATES actual_state,
                             const std::string &name, uint32_t packet,
                             const char *checkpoint, const char *point) {
      if (!hud03_radar_readback || !job.snapshot)
        return;
      auto report = [&](const char *status, const char *reason) {
        hud03_images << packet << ',' << checkpoint << ',' << name
                     << ",,,,,," << point << ',' << status << ',' << reason
                     << '\n';
      };
      if (!resource) {
        report("FAILED", "resource_null");
        return;
      }
      if (!hud03_readback_names.insert(name).second) {
        report("SKIPPED", "duplicate_name");
        return;
      }
      auto desc = resource->GetDesc();
      if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
          desc.Width == 0 || desc.Height == 0 || desc.MipLevels != 1 ||
          desc.SampleDesc.Count != 1) {
        report("FAILED", "resource_description_invalid");
        return;
      }
      if (actual_state != state) {
        report("FAILED", "resource_state_mismatch");
        return;
      }
      if (focused_readbacks.size() >= kHud03ReadbackLimit) {
        report("SKIPPED", "readback_count_budget");
        return;
      }
      ImageReadback capture;
      capture.width = uint32_t(desc.Width);
      capture.height = uint32_t(desc.Height);
      capture.format = desc.Format;
      capture.name = name;
      device->GetCopyableFootprints(&desc, 0, 1, 0, &capture.footprint, nullptr,
                                    nullptr, &capture.bytes);
      capture.format = capture.footprint.Footprint.Format;
      if (hud03_readback_bytes + capture.bytes > kHud03ReadbackBytesLimit) {
        report("SKIPPED", "readback_byte_budget");
        return;
      }
      capture.data =
          Buffer(device.Get(), capture.bytes, D3D12_HEAP_TYPE_READBACK,
                 D3D12_RESOURCE_STATE_COPY_DEST);
      Barrier(list.Get(), resource, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
      src.pResource = resource;
      src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dst.pResource = capture.data.Get();
      dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint = capture.footprint;
      list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
      Barrier(list.Get(), resource, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
      hud03_readback_bytes += capture.bytes;
      hud03_images << packet << ',' << checkpoint << ',' << capture.name << ','
                   << uint32_t(capture.format) << ',' << capture.width << ','
                   << capture.height << ',' << capture.footprint.Offset << ','
                   << capture.footprint.Footprint.RowPitch << ',' << capture.bytes
                   << ',' << point << ",CAPTURED,\n";
      focused_readbacks.push_back(std::move(capture));
    };
    // Private one-frame UI probe: track the first shared text surface's
    // copy pair and the depth writers immediately preceding its producers.
    const bool ui_capture = job.snapshot && hud03_radar_readback &&
        GetEnvironmentVariableA("IRONMAN_NATIVE_UI_READBACK", nullptr, 0) != 0;
    std::array<size_t, 2> ui_copies{SIZE_MAX, SIZE_MAX};
    std::array<size_t, 2> ui_depth{SIZE_MAX, SIZE_MAX};
    ColorTarget *ui_target = nullptr;
    if (ui_capture) {
      size_t found = 0;
      for (size_t i = 0; i < commands.size() && found < ui_copies.size(); ++i) {
        const auto &copy = commands[i];
        if (!copy.resolve || !copy.color_target ||
            copy.width != ui_readback_width || copy.height != ui_readback_height ||
            (ui_target && copy.color_target.get() != ui_target))
          continue;
        ui_target = copy.color_target.get();
        ui_copies[found] = i;
        for (size_t previous = i; previous-- > 0;) {
          const auto &packet = commands[previous];
          if (packet.draw == SIZE_MAX)
            break;
          const auto &draw = draws[packet.draw];
          if (!draw.color_write_mask && draw.depth_write_surface &&
              draw.depth_write_surface->base == ui_target->base) {
            ui_depth[found] = previous;
            break;
          }
        }
        ++found;
      }
    }
    const auto capture_ui_target = [&](size_t index, const char *phase) {
      if (!ui_target || !ui_target->initialized_frame)
        return;
      capture_hud03(ui_target->image.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                    ui_target->state, "ui_" + std::string(phase) + "_" + std::to_string(index),
                    commands[index].guest_packet, "ui", phase);
    };
    ComPtr<ID3D12QueryHeap> draw_queries, sample_queries;
    ComPtr<ID3D12Resource> draw_statistics;
    const uint64_t stat_bytes =
        draws.size() * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
    if (audit_frame) {
      D3D12_QUERY_HEAP_DESC q{};
      q.Count = UINT(draws.size());
      q.Type = D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS;
      Check(device->CreateQueryHeap(&q, IID_PPV_ARGS(&draw_queries)),
            "Draw statistics heap");
      q.Type = D3D12_QUERY_HEAP_TYPE_OCCLUSION;
      Check(device->CreateQueryHeap(&q, IID_PPV_ARGS(&sample_queries)),
            "Draw sample heap");
      draw_statistics =
          Buffer(device.Get(), stat_bytes + draws.size() * 8,
                 D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    auto start = Clock::now();
    const double plan_ms = std::chrono::duration<double, std::milli>(start - worker_start).count() -
                           wait_ms;
    // The lists of this frame, in their order. With RecordRun there are more than one.
    std::vector<ComPtr<ID3D12GraphicsCommandList>> lists;
    std::atomic<HRESULT> refused{S_OK};
    size_t runs = 0, run_draws = 0;
    double pass_ms = 0, motion_ms = 0;
    std::array<double, std::size(kPasses)> passes{};
    // What the other threads have of this frame is over before it ends, however it does.
    struct Helped {
      ironman::d3d12::Helpers &helpers;
      uint64_t frame;
      ~Helped() { helpers.Wait(frame); }
    } helped{helpers, frame};
    // The picture before the HUD, and which one: 1 for that of KeepScene and 2 for WideScene.
    uint32_t scene_kept = 0;
    ID3D12Resource *scene_picture = nullptr;
    const auto names_start = Clock::now();
    NameDraws(draws);
    const double names_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - names_start).count();
    const auto pso_wait_start = Clock::now();
    size_t left_out = 0;
    for (auto &d : draws) {
      d.left_out = false;
      if (d.pipeline || !d.pending_pipeline.valid())
        continue;
      if (d.can_miss && !audit_frame && !job.snapshot && !job.capture &&
          d.alias_clear_rects.empty() &&
          d.pending_pipeline.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        d.left_out = true;
        ++left_out;
        continue;
      }
      d.pipeline = d.pending_pipeline.get();
    }
    const double pso_wait_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - pso_wait_start)
            .count();
    Check(f.allocator->Reset(), "Reset allocator");
    Check(list->Reset(f.allocator.Get(), nullptr), "Reset list");
    undo.clear();
    undo_colors.clear();
    list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2);
    const auto upload_record_start = Clock::now();
    double resolve_record_ms = 0, constant_copy_ms = 0,
           descriptor_record_ms = 0;
    bool buffer_upload = false;
    for (auto &d : draws)
      if (!d.vertices->ready || !d.indices->ready) {
        buffer_upload = true;
        break;
      }
    if (buffer_upload)
      Barrier(list.Get(), buffer_arena.Get(), D3D12_RESOURCE_STATE_GENERIC_READ,
              D3D12_RESOURCE_STATE_COPY_DEST);
    for (auto &d : draws) {
      Upload(d.vertices, f);
      Upload(d.indices, f);
      for (auto &t : d.textures)
        Upload(t, f);
    }
    if (buffer_upload)
      Barrier(list.Get(), buffer_arena.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
              D3D12_RESOURCE_STATE_GENERIC_READ);
    const double upload_record_ms = std::chrono::duration<double, std::milli>(
                                        Clock::now() - upload_record_start)
                                        .count();
    Barrier(list.Get(), f.color.Get(), D3D12_RESOURCE_STATE_PRESENT,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
    auto target = rtv->GetCPUDescriptorHandleForHeapStart();
    target.ptr += slot * rtv_step;
    auto depth = dsv->GetCPUDescriptorHandleForHeapStart();
    depth.ptr += slot * dsv_step;
    // The output can be any size, so it is never bound with this depth buffer.
    list->OMSetRenderTargets(1, &target, FALSE, nullptr);
    float clear[] = {0, 0, 0, 1};
    list->ClearRenderTargetView(target, clear, 0, nullptr);
    list->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0,
                                nullptr);
    // What each list has to start with.
    const auto fresh_list = [&] {
      list->SetGraphicsRootSignature(root.Get());
      ID3D12DescriptorHeap *heaps[] = {f.views.Get(), f.samplers.Get()};
      list->SetDescriptorHeaps(2, heaps);
      list->SetGraphicsRootUnorderedAccessView(
          9, unused_uav->GetGPUVirtualAddress());
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    };
    fresh_list();
    uint64_t cb = 0;
    uint32_t view_index = 0, sampler_index = 0;
    auto &sampler_tables = worker_sampler_tables;
    auto &texture_tables = worker_texture_tables;
    sampler_tables.Begin();
    texture_tables.Begin();
    auto &constant_blocks = worker_constant_blocks;
    constant_blocks.Begin();
    std::array<D3D12_GPU_VIRTUAL_ADDRESS, 6> bound_constants{};
    std::array<const uint8_t *, 6> recent_constants{};
    std::array<uint32_t, 6> recent_offsets{};
    // A quarter of the space stays free for tables that are new in this frame.
    auto &lasting = view_tables[slot];
    if (lasting.end > DescriptorCount - (DescriptorCount - FrameDescriptorCount) / 4 ||
        lasting.cache.Full()) {
      lasting.cache.Begin();
      lasting.moving.clear();
      lasting.end = FrameDescriptorCount;
    }
    D3D12_GPU_VIRTUAL_ADDRESS bound_vertices = 0;
    uint64_t bound_textures = UINT64_MAX, bound_samplers = UINT64_MAX;
    ID3D12PipelineState *bound_pipeline = nullptr;
    D3D_PRIMITIVE_TOPOLOGY bound_topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
    std::vector<D3D12_RECT> scaled_rects;
    D3D12_VIEWPORT bound_viewport{};
    D3D12_RECT bound_scissor{};
    float bound_blend[4] = {-1, -1, -1, -1};
    uint32_t bound_stencil = UINT32_MAX;
    D3D12_GPU_VIRTUAL_ADDRESS bound_indices = 0;
    D3D12_CPU_DESCRIPTOR_HANDLE bound_rtv0{};
    D3D12_CPU_DESCRIPTOR_HANDLE bound_dsv{};
    uint32_t bound_rt_count = 0;
    uint64_t constant_reuses = 0, root_binding_skips = 0;
    const auto write_view = [&](uint32_t place, ID3D12Resource *image, const ViewIdentity &view) {
      D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
      sv.Format = DXGI_FORMAT(view.format);
      sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
      sv.Texture2DArray.ArraySize = view.layers;
      sv.Texture2DArray.MipLevels = 1;
      const auto dimension = xenos::FetchOpDimension(view.dimension);
      if (dimension == xenos::FetchOpDimension::k3DOrStacked) {
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sv.Texture3D.MostDetailedMip = 0;
        sv.Texture3D.MipLevels = 1;
      }
      if (dimension == xenos::FetchOpDimension::kCube) {
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
        sv.TextureCube.MostDetailedMip = 0;
        sv.TextureCube.MipLevels = 1;
      }
      const auto component = [&](unsigned i) { return std::min((view.swizzle >> (i * 3)) & 7, 5u); };
      sv.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
          component(0), component(1), component(2), component(3));
      auto to = f.views->GetCPUDescriptorHandleForHeapStart();
      to.ptr += SIZE_T(place) * view_step;
      device->CreateShaderResourceView(image, &sv, to);
    };
    // Where the textures and samplers of a draw are among the descriptors of this frame.
    const auto named_textures = [&](const Draw &d, uint64_t texture_key) {
      uint32_t texture_base = texture_tables.Find(texture_key);
      bool write_views = false;
      if (texture_base == UINT32_MAX) {
        // Not in this frame yet. Look for the same views in earlier frames.
        const uint32_t count = uint32_t(std::max(size_t(1), d.textures.size()));
        view_identity.clear();
        bool lasts = true;
        for (size_t i = 0; i < d.textures.size(); ++i) {
          const auto *t = d.textures[i].get();
          lasts &= !t || t->view_id;
          uint64_t name = t ? t->view_id : 0;
          if (name && t->backing && t->backing->scene_size) {
            // The same name for all sizes of the scene.
            const uint64_t moving_name = t->backing->key | uint64_t(1) << 63;
            auto &moving = lasting.moving[moving_name];
            if (moving.now != name && moving.frame != frame) {
              moving.now = name;
              for (const auto &[place, view] : moving.places)
                write_view(place, t->gpu.Get(), view);
            }
            // Where this frame reads the one of another size too, that has the tables.
            if (moving.now == name) {
              moving.frame = frame;
              name = moving_name;
            }
          }
          view_identity.push_back({name, d.swizzles[i],
                                   uint32_t(d.texture_dimensions[i]),
                                   t ? uint32_t(t->format) : 0,
                                   t ? t->layers : 0});
        }
        const uint64_t identity =
            Mix(Hash(view_identity.data(),
                     view_identity.size() * sizeof(ViewIdentity)),
                view_identity.size());
        if (lasts)
          texture_base = lasting.cache.Find(identity);
        if (texture_base == UINT32_MAX) {
          write_views = true;
          if (lasts && lasting.end + count + 192 <= DescriptorCount) {
            texture_base = lasting.end;
            lasting.end += count;
            lasting.cache.Insert(identity, texture_base);
            for (size_t i = 0; i < view_identity.size(); ++i)
              if (view_identity[i].view >> 63)
                lasting.moving[view_identity[i].view].places.emplace_back(
                    texture_base + uint32_t(i), view_identity[i]);
          } else {
            texture_base = view_index;
            view_index += count;
          }
        }
        texture_tables.Insert(texture_key, texture_base);
      }
      auto vg = f.views->GetGPUDescriptorHandleForHeapStart();
      vg.ptr += texture_base * view_step;
      if (write_views)
        for (size_t j = 0; j < std::max(size_t(1), d.textures.size()); ++j) {
          const auto *t = j < d.textures.size() ? d.textures[j].get() : nullptr;
          ViewIdentity view;
          view.swizzle = j < d.swizzles.size() ? d.swizzles[j] : 0x688;
          view.dimension = uint32_t(j < d.texture_dimensions.size()
                                        ? d.texture_dimensions[j]
                                        : xenos::FetchOpDimension::k2D);
          view.format = uint32_t(t ? t->format : DXGI_FORMAT_R8G8B8A8_UNORM);
          view.layers = t ? t->layers : 1;
          write_view(texture_base + uint32_t(j), t ? t->gpu.Get() : nullptr, view);
        }
      return vg;
    };
    const auto textures_of = [&](const Draw &d) { return named_textures(d, d.texture_name); };
    const auto samplers_of = [&](const Draw &d) {
      auto sh = f.samplers->GetCPUDescriptorHandleForHeapStart();
      auto sg = f.samplers->GetGPUDescriptorHandleForHeapStart();
      const auto sampler_key = d.sampler_name;
      const uint32_t previous = sampler_tables.Find(sampler_key);
      uint32_t sampler_base = previous != UINT32_MAX ? previous : sampler_index;
      if (sampler_base + std::max(size_t(1), d.samplers.size()) + 32 >
          SamplerCount)
        throw std::runtime_error("Unique sampler table capacity exceeded");
      sh.ptr += sampler_base * sampler_step;
      sg.ptr += sampler_base * sampler_step;
      if (previous == UINT32_MAX) {
        if (d.samplers.empty()) {
          D3D12_SAMPLER_DESC sd{};
          sd.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
          sd.AddressU = sd.AddressV = sd.AddressW =
              D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
          sd.MaxAnisotropy = 1;
          sd.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
          device->CreateSampler(&sd, sh);
        } else
          for (auto &sd : d.samplers) {
            device->CreateSampler(&sd, sh);
            sh.ptr += sampler_step;
          }
        sampler_index += uint32_t(std::max(size_t(1), d.samplers.size()));
        sampler_tables.Insert(sampler_key, sampler_base);
      }
      return sg;
    };
    // After passes of the renderer itself, a draw has to set everything again.
    bool bound_scene_size = job.scene_size;
    const auto restore_bindings = [&] {
      list->SetGraphicsRootSignature(root.Get());
      list->SetGraphicsRootUnorderedAccessView(9, unused_uav->GetGPUVirtualAddress());
      bound_constants.fill(0);
      bound_vertices = bound_indices = 0;
      bound_textures = bound_samplers = UINT64_MAX;
      bound_pipeline = nullptr;
      bound_topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
      bound_rtv0 = {};
      bound_dsv = {};
      bound_rt_count = 0;
      bound_viewport = {};
      bound_scissor = {-1, -1, -1, -1};
    };
    const auto start_list = [&] {
      list = TakeList(f.allocator.Get());
      Check(list->Reset(f.allocator.Get(), nullptr), "Reset list");
      fresh_list();
      restore_bindings();
      std::fill_n(bound_blend, 4, -1.0f);
      bound_stencil = UINT32_MAX;
    };
    const auto end_list = [&] {
      if (const HRESULT closed = list->Close(); FAILED(closed))
        refused = closed;
      lists.push_back(list);
    };
    // Another thread records a list of its own, which comes after all that are there so far.
    const auto add_run = [&](auto record) {
      if (f.run_allocators.size() == runs) {
        f.run_allocators.emplace_back();
        Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                             IID_PPV_ARGS(&f.run_allocators.back())),
              "Allocator");
      }
      auto *const allocator = f.run_allocators[runs++].Get();
      lists.push_back(TakeList(allocator));
      helpers.Later(frame, [to = lists.back().Get(), allocator, &refused,
                            record = std::move(record)] {
        if (const HRESULT done = record(to, allocator); FAILED(done))
          refused = done;
      });
    };
    // Draws of a pass on other threads, in parts of so many, or here where they are few. The
    // targets of the pass are ready, and are not bound after this.
    const auto draw_again = [&](std::vector<DrawAgain> again, size_t part, auto record) {
      if (!helpers.Threads() || again.size() < part) {
        record(list.Get(), std::span<const DrawAgain>(again));
        return;
      }
      const auto shared = std::make_shared<const std::vector<DrawAgain>>(std::move(again));
      end_list();
      for (size_t from = 0; from < shared->size();) {
        const size_t left = shared->size() - from, count = left < part + part / 2 ? left : part;
        add_run([this, &f, shared, from, count, record, wide = scene_width, high = scene_height,
                 of_scene = scene_size](ID3D12GraphicsCommandList *to,
                                        ID3D12CommandAllocator *allocator) {
          scene_width = wide;
          scene_height = high;
          const SceneSize size(of_scene);
          if (const HRESULT opened = OpenRun(to, allocator, f); FAILED(opened))
            return opened;
          record(to, std::span(*shared).subspan(from, count));
          return to->Close();
        });
        from += count;
      }
      start_list();
    };
    // A draw that was left out, as while its pipeline is made, has no constants yet. The buffer
    // has room for those of all draws.
    const auto write_missing_constants = [&](Draw &d) {
      if (d.constant_offsets[0] != UINT32_MAX)
        return false;
      for (unsigned i = 0; i < 6; ++i) {
        d.constant_offsets[i] = uint32_t(cb);
        std::memcpy(f.mapped + cb, d.constants[i].data(), d.constants[i].size());
        cb += Align(d.constants[i].size(), 256);
      }
      return true;
    };
    const auto record_motion = [&] {
      const auto address = f.constants->GetGPUVirtualAddress();
      const uint64_t zeros = cb;
      std::memset(f.mapped + cb, 0, 256);
      cb += 256;
      for (auto &object : scene.objects) {
        std::memcpy(f.mapped + cb, object.before, object.before_bytes);
        object.before_address = address + cb;
        cb += Align(object.before_bytes, 256);
      }
      auto view = scene.depth->dsv->GetCPUDescriptorHandleForHeapStart();
      view.ptr += dsv_step;
      antialiasing.RecordMotion(
          list.Get(), f, view_index, scene.depth->image.Get(), view, *scene.motion,
          job.jitter.data(), scene.objects, address + zeros, f.constants.Get(),
          [&](const Antialiasing::Object &object, bool before) {
            const auto &d = draws[object.draw];
            write_missing_constants(draws[object.draw]);
            for (unsigned i = 0; i < 6; ++i)
              list->SetGraphicsRootConstantBufferView(
                  i, before && i == 1 ? object.before_address
                                      : address + d.constant_offsets[i]);
            list->SetGraphicsRootShaderResourceView(
                6, d.vertices->gpu->GetGPUVirtualAddress() + d.vertices->offset +
                       d.vertex_offset);
            list->SetGraphicsRootUnorderedAccessView(9, unused_uav->GetGPUVirtualAddress());
            const D3D12_INDEX_BUFFER_VIEW ib{
                d.indices->gpu->GetGPUVirtualAddress() + d.indices->offset,
                d.index_count * 4, DXGI_FORMAT_R32_UINT};
            list->IASetIndexBuffer(&ib);
          });
      restore_bindings();
    };
    const auto build_rays = [&] {
      if (scene.rays.built)
        return;
      const auto address = f.constants->GetGPUVirtualAddress();
      const uint64_t zeros = cb;
      std::memset(f.mapped + cb, 0, 256);
      cb += 256;
      ray_tracing.BuildScene(
          list.Get(), scene.rays, antialiasing.StreamRoot(), f.constants.Get(), zeros,
          [&](const RayTracing::Model &model) {
            const auto &d = draws[model.draw];
            if (write_missing_constants(draws[model.draw]))
              ray_tracing.CountLate();
            for (unsigned i = 0; i < 6; ++i)
              list->SetGraphicsRootConstantBufferView(i, address + d.constant_offsets[i]);
            list->SetGraphicsRootShaderResourceView(
                6, d.vertices->gpu->GetGPUVirtualAddress() + d.vertices->offset +
                       d.vertex_offset);
            list->SetGraphicsRootUnorderedAccessView(9, unused_uav->GetGPUVirtualAddress());
            const D3D12_INDEX_BUFFER_VIEW ib{
                d.indices->gpu->GetGPUVirtualAddress() + d.indices->offset,
                d.index_count * 4, DXGI_FORMAT_R32_UINT};
            list->IASetIndexBuffer(&ib);
          });
      restore_bindings();
    };
    // Fences, grass and so on, as the sun sees them.
    const auto record_cutouts = [&] {
      ray_tracing.CountCutouts(scene.cutouts.size());
      ray_tracing.StartCutouts(list.Get());
      std::vector<DrawAgain> again;
      again.reserve(scene.cutouts.size());
      for (const auto &cutout : scene.cutouts) {
        auto &d = draws[cutout.draw];
        // As for all draws, see below.
        if (view_index + std::max(size_t(1), d.textures.size()) + 192 > FrameDescriptorCount)
          break;
        write_missing_constants(d);
        DrawAgain to{&d};
        to.textures = textures_of(d);
        if (d.outline == UINT32_MAX)
          to.samplers = samplers_of(d);
        to.to_sun = &cutout.to_sun;
        to.kept = d.constant_offsets;
        to.constants = cb;
        cb += RoomAgain(d, true);
        again.push_back(to);
      }
      draw_again(std::move(again), 128,
                 [this, &f, &from = scene.view.cutouts_from](ID3D12GraphicsCommandList *to,
                                                             std::span<const DrawAgain> part) {
                   DrawCutouts(to, f, part, from);
                 });
      ray_tracing.EndCutouts(list.Get());
      restore_bindings();
    };
    // The image of paint.h as a table of its own, for the passes that take it along.
    const auto paint_table = [&] {
      if (view_index + 1 > FrameDescriptorCount)
        throw std::runtime_error("Descriptor capacity for the colors that rays hit");
      auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
      auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
      cpu.ptr += SIZE_T(view_index) * view_step;
      gpu.ptr += UINT64(view_index++) * view_step;
      D3D12_SHADER_RESOURCE_VIEW_DESC view{};
      view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      view.Format = Paint::kColor;
      view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      view.Texture2D.MipLevels = 1;
      device->CreateShaderResourceView(paint.Image(), &view, cpu);
      return gpu;
    };
    const auto record_sun = [&] {
      ray_tracing.StartTime(list.Get(), scene.rays, 0);
      if (scene.view.cutouts)
        record_cutouts();
      build_rays();
      auto *const depth = ray_tracing.RecordDepth(list.Get(), f, view_index, scene.rays,
                                                  scene.view, scene.sun_depth->gpu.Get());
      surfaces.Record(list.Get(), f, view_index, scene.view.to_place, scene.rays.scene, depth,
                      DXGI_FORMAT_R32_FLOAT, 1, false);
      RayTracing::Painted painted;
      if (trace_paths)
        painted.colors = paint_table();
      ray_tracing.RecordSun(list.Get(), f, view_index, scene.rays, scene.view, depth,
                            scene.sun_mask->rtv->GetCPUDescriptorHandleForHeapStart(),
                            trace_paths ? &painted : nullptr);
      ray_tracing.EndTime(list.Get(), scene.rays, 0);
      restore_bindings();
    };
    // What moves, as water has it.
    const auto record_mirror = [&] {
      using System = rex::gpu::DXBCShaderTranslator::SystemConstants;
      const auto address = f.constants->GetGPUVirtualAddress();
      const auto write = [&](const void *data, size_t size) {
        const uint64_t at = cb;
        std::memcpy(f.mapped + cb, data, size);
        cb += Align(size, 256);
        return address + at;
      };
      ray_tracing.StartMirror(list.Get());
      list->SetGraphicsRootSignature(root.Get());
      list->SetGraphicsRootUnorderedAccessView(9, unused_uav->GetGPUVirtualAddress());
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      std::vector<uint8_t> block;
      for (const auto &mirrored : scene.mirrored) {
        auto &d = draws[mirrored.draw];
        D3D12_VIEWPORT view = d.viewport;
        const float wide = float(RenderWidth()) / Width * 0.5f,
                    high = float(RenderHeight()) / Height * 0.5f;
        view.TopLeftX *= wide;
        view.TopLeftY *= high;
        view.Width *= wide;
        view.Height *= high;
        if (!ValidViewport(view) ||
            view_index + std::max(size_t(1), d.textures.size()) + 192 > FrameDescriptorCount)
          continue;
        write_missing_constants(d);
        for (unsigned i = 3; i < 6; ++i)
          list->SetGraphicsRootConstantBufferView(i, address + d.constant_offsets[i]);
        System system;
        std::memcpy(&system, d.constants[0].data(), sizeof(system));
        system.alpha_to_mask = 0;
        system.sample_count_log2[0] = system.sample_count_log2[1] = 0;
        list->SetGraphicsRootConstantBufferView(0, write(&system, sizeof(system)));
        block.assign(d.constants[1].data(), d.constants[1].data() + d.constants[1].size());
        std::memcpy(block.data(), mirrored.to_screen.data(), sizeof(mirrored.to_screen));
        list->SetGraphicsRootConstantBufferView(1, write(block.data(), block.size()));
        const size_t eye_at = size_t(d.shine_constants[0]) * 16;
        const auto &pixel = d.sunny.size() ? d.sunny : d.constants[2];
        if (d.sunny.size() || (mirrored.eye && d.shine_constants[0] != UINT32_MAX)) {
          block.assign(pixel.data(), pixel.data() + pixel.size());
          if (mirrored.eye && d.shine_constants[0] != UINT32_MAX && eye_at + 12 <= block.size())
            std::memcpy(block.data() + eye_at, mirrored.eye->data(), 12);
          list->SetGraphicsRootConstantBufferView(2, write(block.data(), block.size()));
        } else {
          list->SetGraphicsRootConstantBufferView(2, address + d.constant_offsets[2]);
        }
        list->SetGraphicsRootShaderResourceView(
            6, d.vertices->gpu->GetGPUVirtualAddress() + d.vertices->offset + d.vertex_offset);
        list->SetGraphicsRootDescriptorTable(7, textures_of(d));
        list->SetGraphicsRootDescriptorTable(8, samplers_of(d));
        const D3D12_INDEX_BUFFER_VIEW ib{
            d.indices->gpu->GetGPUVirtualAddress() + d.indices->offset, d.index_count * 4,
            DXGI_FORMAT_R32_UINT};
        list->IASetIndexBuffer(&ib);
        const D3D12_RECT part{0, 0, LONG(RenderWidth() + 1) / 2, LONG(RenderHeight() + 1) / 2};
        list->RSSetViewports(1, &view);
        list->RSSetScissorRects(1, &part);
        list->SetPipelineState(d.mirror);
        list->DrawIndexedInstanced(d.index_count, 1, 0, 0, 0);
      }
      ray_tracing.EndMirror(list.Get());
    };
    using UnlitValues = std::vector<UnlitShader::Value>;
    // Its tables with some textures white or black, see unlit.h.
    const auto plain_tables = [&](Draw &d, uint32_t forced) {
      const uint64_t name =
          d.plain_names[forced == uint32_t(D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1)];
      if (const uint32_t there = texture_tables.Find(name); there != UINT32_MAX) {
        auto at = f.views->GetGPUDescriptorHandleForHeapStart();
        at.ptr += UINT64(there) * view_step;
        return at;
      }
      const auto swizzles = d.swizzles;
      for (uint32_t left = d.white; left; left &= left - 1)
        if (const size_t i = size_t(std::countr_zero(left)); i < d.swizzles.size())
          for (uint32_t shift = 0; shift < 12; shift += 3)
            d.swizzles[i] = (d.swizzles[i] & ~(7u << shift)) | forced << shift;
      const auto textures = named_textures(d, name);
      d.swizzles = swizzles;
      return textures;
    };
    // Into the image of paint.h, as often as the job says.
    const auto paint_draw = [&](Draw &d, std::initializer_list<const UnlitValues *> vertex,
                                std::initializer_list<const UnlitValues *> pixel, uint32_t forced,
                                const Paint::Job &job, bool glow) {
      const auto address = f.constants->GetGPUVirtualAddress();
      const auto write = [&](const void *data, size_t size) {
        const uint64_t at = cb;
        std::memcpy(f.mapped + cb, data, size);
        cb += Align(size, 256);
        return address + at;
      };
      if (view_index + std::max(size_t(1), d.textures.size()) + 192 > FrameDescriptorCount)
        return false;
      write_missing_constants(d);
      for (unsigned i = 3; i < 6; ++i)
        list->SetGraphicsRootConstantBufferView(i, address + d.constant_offsets[i]);
      const SystemBlock system = PlainSystem(d);
      std::vector<uint8_t> block;
      for (unsigned stage = 1; stage < 3; ++stage) {
        const auto &from = d.constants[stage];
        block.assign(from.data(), from.data() + from.size());
        for (const auto *values : stage == 1 ? vertex : pixel)
          for (const auto &value : *values)
            if (size_t(value.place + 1) * 16 <= block.size())
              std::memcpy(block.data() + size_t(value.place) * 16, value.value.data(), 16);
        list->SetGraphicsRootConstantBufferView(stage, write(block.data(), block.size()));
      }
      BindAgain(list.Get(), d);
      list->SetGraphicsRootDescriptorTable(7, plain_tables(d, forced));
      list->SetGraphicsRootDescriptorTable(8, samplers_of(d));
      list->SetPipelineState(d.paint);
      for (uint32_t sample = 0; sample < job.samples; ++sample) {
        const Paint::Tile tile = paint.SetTile(list.Get(), job, sample, glow);
        std::array<uint8_t, Align16(sizeof(SystemBlock)) + sizeof(tile)> both{};
        std::memcpy(both.data(), &system, sizeof(system));
        std::memcpy(both.data() + Align16(sizeof(SystemBlock)), &tile, sizeof(tile));
        list->SetGraphicsRootConstantBufferView(0, write(both.data(), both.size()));
        list->DrawIndexedInstanced(std::min(d.index_count, job.vertices), 1, 0, 0, 0);
      }
      return true;
    };
    // The colors of what rays can hit, for the models that need them in this frame.
    const auto record_paint = [&] {
      if (scene.painted.empty())
        return;
      list->SetGraphicsRootSignature(root.Get());
      list->SetGraphicsRootUnorderedAccessView(9, unused_uav->GetGPUVirtualAddress());
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      paint.Begin(list.Get());
      for (const auto &job : scene.painted) {
        auto &d = draws[job.draw];
        const auto &its = *d.unlit;
        if (!paint_draw(d, {&its.vertex, &its.no_fog}, {&its.pixel},
                        D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1, job, false)) {
          paint.Drop(job);
          continue;
        }
        if (paint.Glows(job))
          paint_draw(d, {&its.no_fog}, {&its.glow_pixel},
                     D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_0, job, true);
      }
      paint.End(list.Get());
      scene.painted.clear();
      const float one[4] = {1, 1, 1, 1};
      list->OMSetBlendFactor(one);
      std::fill_n(bound_blend, 4, -1.0f);
      restore_bindings();
    };
    // The colors without light, and what glows.
    const auto record_unlit = [&] {
      // What one of the two passes draws. That leaves out what has no place on the screen.
      const auto plan = [&](bool glow) {
        std::vector<DrawAgain> again;
        again.reserve(scene.plain.size());
        for (const size_t index : scene.plain) {
          auto &d = draws[index];
          const auto &its = *d.unlit;
          if ((glow && !its.glows) || !ValidViewport(ScaledViewport(d.viewport)) ||
              view_index + std::max(size_t(1), d.textures.size()) + 192 > FrameDescriptorCount)
            continue;
          write_missing_constants(d);
          DrawAgain to{&d};
          if (glow)
            to.pixel = {&its.glow_pixel, &its.black_fog};
          else
            to.vertex = {&its.vertex}, to.pixel = {&its.pixel, &its.black_fog};
          to.textures = plain_tables(d, glow ? D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_0
                                             : D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
          to.samplers = samplers_of(d);
          to.kept = d.constant_offsets;
          to.constants = cb;
          cb += RoomAgain(d, false);
          again.push_back(to);
        }
        return again;
      };
      const auto draw = [&](std::vector<DrawAgain> again, bool glow) {
        draw_again(std::move(again), 256,
                   [this, &f, glow](ID3D12GraphicsCommandList *to,
                                    std::span<const DrawAgain> part) {
                     DrawUnlit(to, f, part, glow);
                   });
      };
      unlit.Begin(list.Get());
      auto colors = plan(false);
      unlit.Count(scene.solid, scene.plain.size(), colors.size());
      draw(std::move(colors), false);
      unlit.BeginGlow(list.Get());
      draw(plan(true), true);
      unlit.EndGlow(list.Get());
      unlit.End(list.Get());
      restore_bindings();
    };
    // From the finished scene, for all that comes after it.
    bool surfaces_done = false;
    const auto find_surfaces = [&] {
      if (surfaces_done)
        return;
      surfaces_done = true;
      const auto &target = *scene.reference->depth_target;
      surfaces.Record(list.Get(), f, view_index, scene.view.to_place,
                      trace ? scene.rays.scene : 0, target.image.Get(),
                      DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, target.samples, true);
    };
    bool light_done = false, depth_kept = false;
    const auto record_light = [&] {
      const auto &reference = *scene.reference;
      ray_tracing.StartTime(list.Get(), scene.rays, 3);
      build_rays();
      find_surfaces();
      ray_tracing.RecordShine(
          list.Get(), f, view_index, scene.rays, scene.view, scene.exposure, render_frame, true,
          false, {}, reference.depth_target->image.Get(), reference.depth_target->samples,
          SingleSample(*reference.colors[0]),
          reference.colors[0]->rtv->GetCPUDescriptorHandleForHeapStart(), 0, nullptr);
      light_done = true;
      ray_tracing.RecordLight(list.Get(), f, view_index, scene.rays, scene.view, scene.exposure,
                              trace_sun, reference.depth_target->image.Get(),
                              reference.depth_target->samples,
                              SingleSample(*reference.colors[0]),
                              reference.colors[0]->rtv->GetCPUDescriptorHandleForHeapStart());
      ray_tracing.EndTime(list.Get(), scene.rays, 3);
      restore_bindings();
    };
    // The lights of lamps.h, for all passes of the frame that need them. There can be none.
    D3D12_GPU_VIRTUAL_ADDRESS lights_at = 0;
    const auto put_lights = [&] {
      if (lights_at)
        return lights_at;
      Lamps::Constants constants{};
      std::ranges::copy(scene.view.to_place, constants.to_place);
      constants.full_size[0] = RenderWidth();
      constants.full_size[1] = RenderHeight();
      constants.half_size[0] = (RenderWidth() + 1) / 2;
      constants.half_size[1] = (RenderHeight() + 1) / 2;
      std::ranges::copy(scene.exposure, constants.exposure);
      std::ranges::copy(scene.view.ground, constants.ground);
      std::ranges::copy(scene.view.sky, constants.sky);
      std::ranges::copy(scene.view.sunlight, constants.sunlight);
      for (size_t k = 0; k < 3; ++k)
        constants.eye[k] = scene.view.camera[k];
      constants.exposure[3] = scene.view.sun[0];
      constants.ground[3] = scene.view.sun[1];
      constants.sky[3] = scene.view.sun[2];
      constants.known = ray_tracing.Memory() != nullptr;
      constants.epoch = ray_tracing.Epoch();
      constants.shadow_rays = std::array{1u, 2u, 4u, 6u}[ray_tracing.Quality()];
      constants.bounce_rays = std::array{2u, 4u, 8u, 12u}[ray_tracing.Quality()];
      if (trace_paths) {  // Also how many turns a path has.
        constants.shadow_rays = std::array{3u, 5u, 8u, 12u}[ray_tracing.Quality()];
        constants.bounce_rays = std::array{4u, 8u, 12u, 16u}[ray_tracing.Quality()] |
                                std::array{1u, 2u, 3u, 3u}[ray_tracing.Quality()] << 8;
      }
      if (light_lamps)
        lamps.Fill(constants, scene.eye, trace_paths);
      std::memcpy(f.mapped + cb, &constants, sizeof(constants));
      lights_at = f.constants->GetGPUVirtualAddress() + cb;
      cb += Align(sizeof(constants), 256);
      return lights_at;
    };
    const auto record_shine = [&] {
      const auto &reference = *scene.reference;
      const auto address = f.constants->GetGPUVirtualAddress();
      ray_tracing.StartTime(list.Get(), scene.rays, 2);
      build_rays();
      ray_tracing.CountShiny(scene.shiny.size());
      if (scene.mirror.drawn)
        record_mirror();
      ray_tracing.StartAim(list.Get());
      list->SetGraphicsRootUnorderedAccessView(9, unused_uav->GetGPUVirtualAddress());
      bool any = false;
      for (const auto &shiny : scene.shiny) {
        auto &d = draws[shiny.draw];
        // With paths the title leaves out its own reflections, which these take the place of. It
        // can not do that yet without this pipeline, and both would be too bright together.
        if (trace_paths && !(d.plain && d.unlit) && d.shine_kind != ShineKind::kWater)
          continue;
        D3D12_VIEWPORT view = d.viewport;
        const float wide = float(RenderWidth()) / Width, high = float(RenderHeight()) / Height;
        view.TopLeftX *= wide;
        view.TopLeftY *= high;
        view.Width *= wide;
        view.Height *= high;
        if (!ValidViewport(view) ||
            view_index + std::max(size_t(1), d.textures.size()) + 192 > FrameDescriptorCount)
          continue;
        write_missing_constants(d);
        for (unsigned i = 0; i < 6; ++i)
          if (i != 2)
            list->SetGraphicsRootConstantBufferView(i, address + d.constant_offsets[i]);
        std::memcpy(f.mapped + cb, &shiny.object, sizeof(shiny.object));
        list->SetGraphicsRootConstantBufferView(2, address + cb);
        cb += Align(sizeof(shiny.object), 256);
        list->SetGraphicsRootShaderResourceView(
            6, d.vertices->gpu->GetGPUVirtualAddress() + d.vertices->offset + d.vertex_offset);
        const auto textures = textures_of(d);
        constexpr UINT kParameters[3] = {7, 8, 10};
        for (size_t i = 0; i < 3; ++i)
          list->SetGraphicsRootDescriptorTable(
              kParameters[i], {textures.ptr + UINT64(d.shine_textures[i]) * view_step});
        const D3D12_INDEX_BUFFER_VIEW ib{
            d.indices->gpu->GetGPUVirtualAddress() + d.indices->offset, d.index_count * 4,
            DXGI_FORMAT_R32_UINT};
        list->IASetIndexBuffer(&ib);
        const D3D12_RECT part = ScaleRect(d.scissor);
        list->RSSetViewports(1, &view);
        list->RSSetScissorRects(1, &part);
        list->SetPipelineState(d.shine);
        list->DrawIndexedInstanced(d.index_count, 1, 0, 0, 0);
        any = true;
      }
      ray_tracing.EndAim(list.Get());
      // Until something shiny was in view, the exposure is not known.
      RayTracing::Painted painted;
      if (trace_paths && any)
        painted = {paint_table(), path_tracing.Stored()};
      if (scene.exposure[0] > 0)
        ray_tracing.RecordShine(
            list.Get(), f, view_index, scene.rays, scene.view, scene.exposure, render_frame,
            !light_done, any, scene.mirror,
            reference.depth_target->image.Get(), reference.depth_target->samples,
            SingleSample(*reference.colors[0]),
            reference.colors[0]->rtv->GetCPUDescriptorHandleForHeapStart(),
            any ? put_lights() : 0, trace_paths ? &painted : nullptr);
      ray_tracing.EndTime(list.Get(), scene.rays, 2);
      restore_bindings();
    };
    const auto record_lamps = [&] {
      const auto &reference = *scene.reference;
      if (trace)
        build_rays();
      find_surfaces();
      Lamps::Painted painted;
      if (trace_paths)
        painted = {ray_tracing.Looks(scene.rays), ray_tracing.Normals(), paint_table()};
      lamps.Record(list.Get(), f, view_index, put_lights(), trace ? scene.rays.scene : 0,
                   trace ? ray_tracing.Memory() : nullptr,
                   reference.depth_target->image.Get(), reference.depth_target->samples,
                   surfaces.Result(), SingleSample(*reference.colors[0]),
                   reference.colors[0]->rtv->GetCPUDescriptorHandleForHeapStart(),
                   trace_paths ? &painted : nullptr);
      restore_bindings();
    };
    const auto record_paths = [&] {
      const auto &reference = *scene.reference;
      build_rays();
      find_surfaces();
      record_unlit();
      ray_tracing.StartTime(list.Get(), scene.rays, 3);
      PathTracing::Constants constants{};
      std::ranges::copy(scene.view.to_place, constants.to_place);
      std::ranges::copy(scene.view.to_pixel, constants.to_pixel);
      for (size_t k = 0; k < 3; ++k)
        constants.eye[k] = scene.view.camera[k];
      constants.epoch = ray_tracing.Epoch();
      std::ranges::copy(scene.exposure, constants.exposure);
      std::ranges::copy(scene.view.ground, constants.ground);
      std::ranges::copy(scene.view.sky, constants.sky);
      std::ranges::copy(scene.view.sun, constants.sun);
      std::ranges::copy(scene.view.sunlight, constants.sunlight);
      constants.lamps_known = light_lamps;
      path_tracing.Fill(constants, ray_tracing.Quality(), render_frame);
      std::memcpy(f.mapped + cb, &constants, sizeof(constants));
      const auto at = f.constants->GetGPUVirtualAddress() + cb;
      cb += Align(sizeof(constants), 256);
      PathTracing::Images images;
      images.depth = reference.depth_target->image.Get();
      images.depth_samples = reference.depth_target->samples;
      images.color = unlit.Color();
      images.color_depth = unlit.Depth();
      images.glow = unlit.Glow();
      images.surfaces = surfaces.Result();
      images.lamps = light_lamps ? lamps.Result() : nullptr;
      images.memory = ray_tracing.Memory();
      images.paint = paint.Image();
      images.looks = ray_tracing.Looks(scene.rays);
      images.normals = ray_tracing.Normals();
      images.single = SingleSample(*reference.colors[0]);
      images.picture = reference.colors[0]->rtv->GetCPUDescriptorHandleForHeapStart();
      path_tracing.Record(list.Get(), f, view_index, at, scene.rays.scene, images);
      ray_tracing.EndTime(list.Get(), scene.rays, 3);
      restore_bindings();
    };
    const auto record_occlusion = [&] {
      const auto &reference = *scene.reference;
      ray_tracing.StartTime(list.Get(), scene.rays, 1);
      build_rays();
      find_surfaces();
      ray_tracing.RecordOcclusion(list.Get(), f, view_index, scene.rays, scene.view,
                                  reference.depth_target->image.Get(),
                                  reference.depth_target->samples,
                                  reference.colors[0]->rtv->GetCPUDescriptorHandleForHeapStart());
      ray_tracing.EndTime(list.Get(), scene.rays, 1);
      restore_bindings();
    };
    // The constants of a draw in the memory of the frame. Equal ones are there once.
    // With `later` they are not written here, but noted there.
    const auto place_constants = [&](size_t index, Draw &d, std::vector<ConstantCopy> *later) {
      for (unsigned i = 0; i < 6; ++i) {
        const auto &data = d.constants[i];
        const bool cache_small_block = data.size() <= kNamedConstants;
        uint64_t key = 0;
        // Equal blocks one after the other have the same address.
        uint32_t offset = recent_constants[i] == data.data()
                              ? recent_offsets[i]
                              : UINT32_MAX;
        auto match = [&](uint32_t reference) {
          if (reference == UINT32_MAX)
            return;
          const auto &source_draw = draws[reference / 6];
          const auto &source = source_draw.constants[reference % 6];
          // Upload heaps may be write-combined. Compare retained CPU packet
          // bytes, never read the mapped upload allocation on a cache hit.
          if (source.size() == data.size() &&
              (source.data() == data.data() ||
               !std::memcmp(source.data(), data.data(), data.size())))
            offset = source_draw.constant_offsets[reference % 6];
        };
        if (offset == UINT32_MAX && cache_small_block) {
          key = d.constant_names[i];
          match(constant_blocks.Find(key));
        }
        // Hash collisions can only lose reuse, never bind different bytes.
        if (offset == UINT32_MAX) {
          if (cb > UINT32_MAX || index > (UINT32_MAX - i) / 6)
            throw std::runtime_error("Constant offset overflow");
          offset = uint32_t(cb);
          if (later)
            later->push_back({cb, data.data(), data.size()});
          else
            std::memcpy(f.mapped + cb, data.data(), data.size());
          cb += Align(data.size(), 256);
          if (cache_small_block)
            constant_blocks.Insert(key, uint32_t(index * 6 + i));
        } else
          ++constant_reuses;
        d.constant_offsets[i] = offset;
        recent_constants[i] = data.data();
        recent_offsets[i] = offset;
      }
    };
    // Whether a command is a draw and nothing else, so that it can be in a run.
    const bool can_run = helpers.Threads() && !audit_frame && !job.snapshot &&
                         !hud03_radar_readback && !suppress_reticle && !skip_range_enabled &&
                         !suppress_bc1_producer;
    const auto plain = [&](size_t at) {
      const auto &command = commands[at];
      if (command.draw == SIZE_MAX)
        return false;
      for (const size_t other : {scene.sun_at, scene.rays_at, scene.shine_at, scene.end,
                                 scene.composite, ui_copies[0], ui_copies[1], ui_depth[0],
                                 ui_depth[1]})
        if (at == other)
          return false;
      for (const auto &operation : hud03_plan.operations)
        if (operation.candidate_command == at)
          return false;
      const auto &d = draws[command.draw];
      if (d.left_out)
        return true;
      if (!d.pipeline || (d.alias_clear_target && !d.alias_clear_rects.empty()) ||
          (d.depth_target && d.depth_target->initialized_frame != render_frame))
        return false;
      for (unsigned i = 0; i < d.color_count; ++i)
        if (!d.colors[i]->initialized_frame)
          return false;
      return true;
    };
    constexpr size_t kLeastRun = 384, kRun = 512;
    size_t looked = 0;  // No run begins before this command.
    for (size_t command_index = 0; command_index < commands.size();
         ++command_index) {
      if (can_run && command_index >= looked) {
        size_t end = command_index;
        while (end < commands.size() && plain(end))
          ++end;
        looked = std::max(end, command_index + 1);
        if (end - command_index >= kLeastRun) {
          end_list();
          for (size_t from = command_index; from < end;) {
            // The last one takes what would be too little for one more.
            const size_t to = end - from < kRun + kRun / 2 ? end : from + kRun;
            std::vector<ConstantCopy> copies;
            copies.reserve((to - from) * 2);
            for (size_t at = from; at < to; ++at) {
              auto &d = draws[commands[at].draw];
              d.texture_table = {};
              if (d.left_out)
                continue;
              if (view_index + std::max(size_t(1), d.textures.size()) + 192 > FrameDescriptorCount)
                throw std::runtime_error("Frame descriptor capacity exceeded (not a draw cap)");
              const SceneSize size(d.colors[0] ? d.colors[0]->scene_size
                                               : d.depth_target && d.depth_target->scene_size);
              if (!ValidViewport(ScaledViewport(d.viewport))) {
                NoteRejected("viewport packet=" + std::to_string(d.guest_packet));
                continue;
              }
              const bool timed = at % 16 == 0;
              const auto constant_start = timed ? Clock::now() : Clock::time_point{};
              place_constants(commands[at].draw, d, &copies);
              const auto descriptor_start = timed ? Clock::now() : Clock::time_point{};
              d.sampler_table = samplers_of(d);
              d.texture_table = textures_of(d);
              if (timed) {
                constant_copy_ms += 16 * std::chrono::duration<double, std::milli>(
                                             descriptor_start - constant_start)
                                             .count();
                descriptor_record_ms += 16 * std::chrono::duration<double, std::milli>(
                                                 Clock::now() - descriptor_start)
                                                 .count();
              }
            }
            add_run([this, &f, &draws, &commands, from, to, wide = scene_width,
                     high = scene_height,
                     copies = std::move(copies)](ID3D12GraphicsCommandList *to_list,
                                                 ID3D12CommandAllocator *allocator) {
              for (const auto &copy : copies)
                std::memcpy(f.mapped + copy.to, copy.from, copy.size);
              return RecordRun(to_list, allocator, f, draws, commands, from, to, wide, high);
            });
            run_draws += to - from;
            from = to;
          }
          start_list();
          command_index = end - 1;
          continue;
        }
      }
      auto &command = commands[command_index];
      scene_size = job.scene_size;
      const auto time_part = [&](const char *name, auto &part) {
        const auto part_start = Clock::now();
        gpu_times.Time(list, name, part);
        const double took =
            std::chrono::duration<double, std::milli>(Clock::now() - part_start).count();
        pass_ms += took;
        for (size_t i = 0; i < std::size(kPasses); ++i)
          if (!std::strcmp(name, kPasses[i]))
            passes[i] += took;
      };
      if (trace && !scene.rays.built &&
          ((trace_sun && command_index == scene.sun_at) || command_index == scene.rays_at))
        time_part("structures", build_rays);
      if (trace_sun && command_index == scene.sun_at)
        time_part("sun", record_sun);
      if (light_lamps && command_index == scene.rays_at)
        lamps.KeepPicture(list.Get(), f, SingleSample(*scene.reference->colors[0]), RenderWidth(),
                          RenderHeight(), trace && (ray_tracing.Light() || ray_tracing.Occlusion()));
      if (trace && !trace_paths && command_index == scene.rays_at && ray_tracing.Light() && scene.view.lit &&
          scene.exposure[0] > 0)
        time_part("global-light", record_light);
      if (trace && command_index == scene.rays_at && ray_tracing.Occlusion())
        time_part("occlusion", record_occlusion);
      if (trace_paths && command_index == scene.rays_at)
        time_part("paint", record_paint);
      if ((light_lamps || trace_paths) && command_index == scene.rays_at)
        time_part("surfaces", find_surfaces);
      if (light_lamps && command_index == scene.rays_at)
        time_part("lights", record_lamps);
      if (trace_paths && command_index == scene.rays_at)
        time_part("paths", record_paths);
      if (trace && command_index == scene.shine_at &&
          (ray_tracing.Shine() || (ray_tracing.Light() && !light_done)))
        time_part("reflections", record_shine);
      if (command_index == scene.end && scene.motion && scene.depth) {
        const auto motion_start = Clock::now();
        record_motion();
        motion_ms = std::chrono::duration<double, std::milli>(Clock::now() - motion_start).count();
        if (upscaling)
          depth_kept = upscaler.KeepDepth(list.Get(), scene.depth->image.Get());
      }
      if (command.draw == SIZE_MAX) {
        const auto resolve_start = Clock::now();
        const bool ui_copy = command_index == ui_copies[0] || command_index == ui_copies[1];
        if (ui_copy)
          capture_ui_target(command_index, "before_copy");
        ExecuteResolve(command, f, view_index);
        if (ui_copy)
          capture_hud03(command.resolve->gpu.Get(), D3D12_RESOURCE_STATE_GENERIC_READ,
                        command.resolve->State(), "ui_resolved_" + std::to_string(command_index),
                        command.guest_packet, "ui", "resolved");
        ++snapshot_resolve_serial;
        bound_constants.fill(0);
        bound_vertices = 0;
        bound_textures = bound_samplers = UINT64_MAX;
        bound_pipeline = nullptr;
        resolve_record_ms += std::chrono::duration<double, std::milli>(
                                 Clock::now() - resolve_start)
                                 .count();
        bound_topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
        bound_stencil = UINT32_MAX;
        bound_indices = 0;
        bound_rtv0 = {};
        bound_dsv = {};
        bound_rt_count = 0;
        std::fill_n(bound_blend, 4, -1.0f);
        continue;
      }
      auto &d = draws[command.draw];
      if (d.left_out)
        continue;
      scene_size = d.colors[0] ? d.colors[0]->scene_size : d.depth_target && d.depth_target->scene_size;
      if (scene_size != bound_scene_size) {
        bound_scene_size = scene_size;
        bound_viewport = {};
        bound_scissor = {-1, -1, -1, -1};
      }
      const bool ui_depth_draw = command_index == ui_depth[0] || command_index == ui_depth[1];
      if (ui_depth_draw)
        capture_ui_target(command_index, "before_depth_draw");
      if (hud03_radar_readback && job.snapshot) {
        const bool intermediate_consumer =
            d.vs_key == 16791397917053478853ull &&
            d.ps_key == 8008442658996486750ull;
        const bool final_consumer =
            d.vs_key == 17016073493472753948ull &&
            d.ps_key == 8274906060710989791ull;
        const bool producer = d.vs_key == 15127336368909671628ull &&
                              d.ps_key == 17705105005705332572ull &&
                              d.colors[0] &&
                              d.colors[0]->pitch == 400 &&
                              d.colors[0]->guest_format == 0 &&
                              d.colors[0]->width == 400 &&
                              d.colors[0]->height == 400 &&
                              d.guest_msaa ==
                                  xenos::MSAASamples::k1X;
        if (producer && d.colors[0]->initialized_frame != 0 &&
            d.colors[0]->state == D3D12_RESOURCE_STATE_RENDER_TARGET) {
          capture_hud03(d.colors[0]->image.Get(),
                        D3D12_RESOURCE_STATE_RENDER_TARGET,
                        d.colors[0]->state,
                        "radar_target_before_producer_" + hud03_run_label +
                            "_" + std::to_string(frame) + "_" +
                            std::to_string(d.guest_packet),
                        d.guest_packet,
                        "before_producer", "before_producer");
        }
        if (intermediate_consumer || final_consumer) {
          const char *point = intermediate_consumer
                                  ? "before_intermediate_consumer"
                                  : "before_final_consumer";
          const std::string name =
              (intermediate_consumer
                   ? "radar_resolved_target_before_intermediate_consumer"
                   : "radar_resolved_target_before_final_consumer") +
              std::string("_") + hud03_run_label + "_" +
              std::to_string(frame) + "_" + std::to_string(d.guest_packet);
          for (const auto &texture : d.textures) {
            if (!texture || !texture->gpu || !texture->backing ||
                !std::any_of(hud03_plan.operations.begin(),
                             hud03_plan.operations.end(), [&](const auto &op) {
                               return edram::Consumes(
                                   {op.resolve_resource.get(), op.resolve_version},
                                   op.resolve_command,
                                   {texture.get(), texture->resolve_generation},
                                   command_index);
                             }))
              continue;
            capture_hud03(
                texture->gpu.Get(), D3D12_RESOURCE_STATE_GENERIC_READ,
                texture->backing->state, name, d.guest_packet, point, point);
            break;
          }
        }
      }
      // GPU-input readback for visual snapshots. With IRONMAN_F10_TARGET_INPUTS
      // unset this captures every snapshot-captured draw as before. When set,
      // only the black-polygon consumer draw is captured, and only its
      // native-resolved 160x160 RGBA8 texture inputs, so unrelated draws never
      // consume the readback count/byte budget before the wanted textures.
      if (job.snapshot &&
          (f10_target_inputs
               ? (d.vs_key == 10741307512514386394ull &&
                  d.ps_key == 15764042926804656159ull)
               : d.snapshot_capture)) {
        for (size_t i = 0; i < d.textures.size(); ++i) {
          const auto &t = d.textures[i];
          if (!t)
            continue;
          if (f10_target_inputs && !(t->native_resolve && t->width == 160 &&
                                     t->height == 160 &&
                                     t->format == DXGI_FORMAT_R8G8B8A8_UNORM)) {
            snapshot_images << d.guest_packet << ',' << i
                            << ",SKIPPED_NON_TARGET_INPUT,,,,,,\n";
            continue;
          }
          const uint64_t key =
              Mix(uintptr_t(t->gpu.Get()), snapshot_resolve_serial);
          auto found = snapshot_inputs.find(key);
          if (found != snapshot_inputs.end()) {
            snapshot_images << d.guest_packet << ',' << i << ','
                            << found->second << ",,,,,,\n";
            continue;
          }
          auto desc = t->gpu->GetDesc();
          ImageReadback capture;
          capture.width = uint32_t(desc.Width);
          capture.height = desc.Height;
          capture.format = desc.Format;
          capture.name = "input_" + std::to_string(frame) + "_" +
                         std::to_string(d.guest_packet) + "_" +
                         std::to_string(i);
          device->GetCopyableFootprints(&desc, 0, 1, 0, &capture.footprint,
                                        nullptr, nullptr, &capture.bytes);
          capture.format = capture.footprint.Footprint.Format;
          if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
              image_readbacks.size() >= 32 ||
              snapshot_gpu_bytes + capture.bytes > (64ull << 20)) {
            snapshot_images << d.guest_packet << ',' << i
                            << ",BUDGET_OR_DIMENSION_LIMIT,,,,,,\n";
            continue;
          }
          snapshot_gpu_bytes += capture.bytes;
          capture.data =
              Buffer(device.Get(), capture.bytes, D3D12_HEAP_TYPE_READBACK,
                     D3D12_RESOURCE_STATE_COPY_DEST);
          Barrier(list.Get(), t->gpu.Get(), D3D12_RESOURCE_STATE_GENERIC_READ,
                  D3D12_RESOURCE_STATE_COPY_SOURCE);
          D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
          src.pResource = t->gpu.Get();
          src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
          dst.pResource = capture.data.Get();
          dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
          dst.PlacedFootprint = capture.footprint;
          list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
          Barrier(list.Get(), t->gpu.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                  D3D12_RESOURCE_STATE_GENERIC_READ);
          snapshot_images << d.guest_packet << ',' << i << ',' << capture.name
                          << ',' << uint32_t(capture.format) << ','
                          << capture.width << ',' << capture.height << ','
                          << capture.footprint.Offset << ','
                          << capture.footprint.Footprint.RowPitch << ','
                          << capture.bytes << '\n';
          snapshot_inputs.emplace(key, capture.name);
          image_readbacks.push_back(std::move(capture));
        }
      }
      std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 4> targets{};
      for (unsigned i = 0; i < d.color_count; ++i) {
        InitializeColor(d.colors[i]);
        targets[i] = d.colors[i]->rtv->GetCPUDescriptorHandleForHeapStart();
      }
      InitializeDepth(d.depth_target);
      D3D12_CPU_DESCRIPTOR_HANDLE draw_depth{};
      if (d.depth_target)
        draw_depth = d.depth_target->dsv->GetCPUDescriptorHandleForHeapStart();
        if (bound_rt_count != d.color_count ||
          bound_rtv0.ptr != targets[0].ptr ||
          bound_dsv.ptr != draw_depth.ptr) {
        list->OMSetRenderTargets(d.color_count, targets.data(), FALSE,
                                 d.depth_target ? &draw_depth : nullptr);
        bound_rt_count = d.color_count;
        bound_rtv0 = targets[0];
        bound_dsv = draw_depth;
      }
      if (view_index + std::max(size_t(1), d.textures.size()) + 192 >
          FrameDescriptorCount)
        throw std::runtime_error(
            "Frame descriptor capacity exceeded (not a draw cap)");
      if (bound_pipeline != d.pipeline.Get()) {
        list->SetPipelineState(d.pipeline.Get());
        bound_pipeline = d.pipeline.Get();
      }
      const auto topology = d.point ? D3D_PRIMITIVE_TOPOLOGY_POINTLIST
                                    : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      if (bound_topology != topology) {
        list->IASetPrimitiveTopology(topology);
        bound_topology = topology;
      }
      if (std::memcmp(&bound_viewport, &d.viewport, sizeof(d.viewport)) != 0) {
        D3D12_VIEWPORT scaled = d.viewport;
        const float wide = float(RenderWidth()) / Width, high = float(RenderHeight()) / Height;
        scaled.TopLeftX *= wide;
        scaled.TopLeftY *= high;
        scaled.Width *= wide;
        scaled.Height *= high;
        if (!ValidViewport(scaled)) {
          std::ostringstream what;
          what << "viewport packet=" << d.guest_packet << " at=" << scaled.TopLeftX
               << ',' << scaled.TopLeftY << " size=" << scaled.Width << 'x'
               << scaled.Height << " depth=" << scaled.MinDepth << ','
               << scaled.MaxDepth;
          NoteRejected(what.str());
          continue;
        }
        list->RSSetViewports(1, &scaled);
        bound_viewport = d.viewport;
      }
      if (std::memcmp(&bound_scissor, &d.scissor, sizeof(d.scissor)) != 0) {
        const D3D12_RECT scaled = ScaleRect(d.scissor);
        list->RSSetScissorRects(1, &scaled);
        bound_scissor = d.scissor;
      }
      if (std::memcmp(bound_blend, d.blend, sizeof(d.blend)) != 0) {
        list->OMSetBlendFactor(d.blend);
        std::memcpy(bound_blend, d.blend, sizeof(d.blend));
      }
      if (bound_stencil != d.stencil_ref) {
        list->OMSetStencilRef(d.stencil_ref);
        bound_stencil = d.stencil_ref;
      }
      // One draw of 16 is measured and counted 16 times. The clock itself would
      // take a good part of the time otherwise.
      const bool timed = command.draw % 16 == 0;
      const auto constant_start = timed ? Clock::now() : Clock::time_point{};
      place_constants(command.draw, d, nullptr);
      for (unsigned i = 0; i < 6; ++i) {
        const auto address = f.constants->GetGPUVirtualAddress() + d.constant_offsets[i];
        if (bound_constants[i] != address) {
          list->SetGraphicsRootConstantBufferView(i, address);
          bound_constants[i] = address;
        } else
          ++root_binding_skips;
      }
      const auto vertex_address = d.vertices->gpu->GetGPUVirtualAddress() +
                                  d.vertices->offset + d.vertex_offset;
      if (bound_vertices != vertex_address) {
        list->SetGraphicsRootShaderResourceView(6, vertex_address);
        bound_vertices = vertex_address;
      } else
        ++root_binding_skips;
      const auto descriptor_start = timed ? Clock::now() : Clock::time_point{};
      if (timed)
        constant_copy_ms += 16 * std::chrono::duration<double, std::milli>(
                                     descriptor_start - constant_start)
                                     .count();
      const auto vg = textures_of(d);
      if (bound_textures != vg.ptr) {
        list->SetGraphicsRootDescriptorTable(7, vg);
        bound_textures = vg.ptr;
      } else
        ++root_binding_skips;
      const auto sg = samplers_of(d);
      if (bound_samplers != sg.ptr) {
        list->SetGraphicsRootDescriptorTable(8, sg);
        bound_samplers = sg.ptr;
      } else
        ++root_binding_skips;
      if (timed)
        descriptor_record_ms += 16 * std::chrono::duration<double, std::milli>(
                                         Clock::now() - descriptor_start)
                                         .count();
      const auto index_address = d.indices->gpu->GetGPUVirtualAddress() + d.indices->offset;
      if (bound_indices != index_address) {
        D3D12_INDEX_BUFFER_VIEW ib{index_address, d.index_count * 4,
                                    DXGI_FORMAT_R32_UINT};
        list->IASetIndexBuffer(&ib);
        bound_indices = index_address;
      }
      if (audit_frame) {
        list->BeginQuery(draw_queries.Get(),
                         D3D12_QUERY_TYPE_PIPELINE_STATISTICS,
                         UINT(command.draw));
        list->BeginQuery(sample_queries.Get(), D3D12_QUERY_TYPE_OCCLUSION,
                         UINT(command.draw));
      }
      // Opt-in reticle suppression diagnostic (IRONMAN_NATIVE_SUPPRESS_RETICLE=1):
      // skip only draws using the verified reticle ps_key with a bound 58x58
      // texture. All other draws, passes, radar, shadows, and post-processing
      // are unchanged. Logs suppressed count per frame.
      bool skip_reticle = false;
      if (suppress_reticle &&
          d.ps_key == 8274906060710989791ull) {
        for (const auto &tex : d.textures) {
          if (tex && tex->width == 58 && tex->height == 58) {
            skip_reticle = true;
            break;
          }
        }
      }
      // Opt-in draw-range isolation: skip draws in [skip_packet_start,
      // skip_packet_end] across consecutive frames starting at skip_frame_start.
      // Requires explicit IRONMAN_NATIVE_SKIP_RANGE=1 to enable. Logs each
      // skipped packet ID, frame, ps_key, and texture count.
      bool skip_range = false;
      if (skip_range_enabled && frame >= skip_frame_start &&
          d.guest_packet >= skip_packet_start &&
          d.guest_packet <= skip_packet_end) {
        skip_range = true;
        {
          std::lock_guard<std::mutex> lock(texture_trace_mutex);
          texture_trace << "{\"event\":\"skip_packet\",\"frame\":" << frame
                        << ",\"packet\":" << d.guest_packet << ",\"ps_key\":"
                        << d.ps_key << ",\"textures\":" << d.textures.size()
                        << ",\"scissor_off\":[" << d.scissor.left << ","
                        << d.scissor.top << "],\"scissor_ext\":["
                        << (d.scissor.right - d.scissor.left) << ","
                        << (d.scissor.bottom - d.scissor.top) << "]}\n";
        }
      }
      const bool skip_bc1_producer = suppress_bc1_producer && d.bc1_producer;
      if (skip_bc1_producer) {
        std::lock_guard<std::mutex> lock(texture_trace_mutex);
        texture_trace << "{\"event\":\"bc1_producer_skipped\",\"frame\":"
                      << frame << ",\"packet\":" << d.guest_packet
                      << ",\"vs\":" << d.vs_key << ",\"ps\":" << d.ps_key
                      << "}\n";
      }
      if (skip_reticle) {
        suppress_reticle_count.fetch_add(1, std::memory_order_relaxed);
      } else if (!skip_range && !skip_bc1_producer) {
        list->DrawIndexedInstanced(d.index_count, 1, 0, 0, 0);
      }
      const Hud03Operation *hud03_operation = nullptr;
      for (const auto &operation : hud03_plan.operations)
        if (operation.candidate_command == command_index) {
          hud03_operation = &operation;
          break;
        }
      if (hud03_operation) {
        std::string rejection = hud03_operation->rejection;
        if (rejection.empty() && !hud03_alias_clear)
          rejection = "correction_disabled";
        if (rejection.empty() && !alias_clears)
          rejection = "alias_clears_disabled";
        if (rejection.empty() && no_depth)
          rejection = "no_depth_enabled";
        if (rejection.empty() && (skip_reticle || skip_range))
          rejection = "candidate_draw_skipped";
        if (rejection.empty() && (!hud03_operation->target ||
                                 d.alias_clear_rects.empty()))
          rejection = "clear_target_unavailable";
        if (!rejection.empty()) {
          if (replay_armed.load(std::memory_order_relaxed) && !hud03_operation->rejection.empty())
            replay_rejects.fetch_add(1, std::memory_order_relaxed);
          if (hud03_probe) {
            g_hud03_probe_log.RecordEvent(
                frame, d.guest_packet, "execution_rejected",
                ",\"reason\":\"" + rejection + "\",\"order\":\"" +
                    hud03_operation->order + "\",\"resolve_version\":" +
                    std::to_string(hud03_operation->resolve_version));
          }
        } else {
          if (hud03_probe) {
            g_hud03_probe_log.RecordEvent(
                frame, d.guest_packet, "prepared",
                ",\"order\":\"" + hud03_operation->order +
                    "\",\"resolve_version\":" +
                    std::to_string(hud03_operation->resolve_version));
          }
          InitializeColor(hud03_operation->target);
          const SceneSize size(hud03_operation->target->scene_size);
          scaled_rects.clear();
          for (const auto &rect : d.alias_clear_rects)
            scaled_rects.push_back(ScaleRect(rect));
          list->ClearRenderTargetView(
              hud03_operation->target->rtv->GetCPUDescriptorHandleForHeapStart(),
              d.alias_clear_color, UINT(scaled_rects.size()),
              scaled_rects.data());
          ++executed_alias_clears;
          if (hud03_probe) {
            g_hud03_probe_log.RecordEvent(
                frame, d.guest_packet, "executed",
                ",\"order\":\"" + hud03_operation->order +
                    "\",\"resolve_version\":" +
                    std::to_string(hud03_operation->resolve_version));
          }
        }
        if (hud03_radar_readback && job.snapshot && hud03_operation->target) {
          capture_hud03(
              hud03_operation->target->image.Get(),
              D3D12_RESOURCE_STATE_RENDER_TARGET,
              hud03_operation->target->state,
              "radar_target_candidate_clear_position_" + hud03_run_label +
                  "_" + std::to_string(frame) + "_c" +
                  std::to_string(command_index) + "_p" +
                  std::to_string(d.guest_packet),
              d.guest_packet, "candidate_clear_position",
              "candidate_clear_position");
        }
      } else if (d.alias_clear_target && !d.alias_clear_rects.empty() &&
                 !skip_reticle && !skip_range) {
        InitializeColor(d.alias_clear_target);
        const SceneSize size(d.alias_clear_target->scene_size);
        scaled_rects.clear();
        for (const auto &rect : d.alias_clear_rects)
          scaled_rects.push_back(ScaleRect(rect));
        list->ClearRenderTargetView(
            d.alias_clear_target->rtv->GetCPUDescriptorHandleForHeapStart(),
            d.alias_clear_color, UINT(scaled_rects.size()),
            scaled_rects.data());
        ++executed_alias_clears;
      }
      if (command_index == scene.composite && upscaling) {
        // Without the picture of full size, the HUD would have nothing below it.
        auto *large = &d.colors[0];
        const bool wide_now = SceneIsWide() && job.scene_size && job.upscaled;
        if (job.scene_size && job.upscaled) {
          large = &job.upscaled;
          InitializeColor(job.upscaled);
          const auto now = Clock::now();
          const float milliseconds = std::clamp(
              std::chrono::duration<float, std::milli>(now - last_upscaled).count(), 1.0f, 100.0f);
          last_upscaled = now;
          const bool known = depth_kept && antialiasing.Velocity();
          upscaler.Record(list.Get(), f, view_index, d.colors[0]->image.Get(),
                          job.upscaled->image.Get(), known ? antialiasing.Velocity() : nullptr,
                          job.jitter.data(), scene.lens, milliseconds, scene_width,
                          scene_height);
        }
        if (finishing.Sharpens()) {
          const SceneSize size((*large)->scene_size);
          finishing.RecordSharpening(list.Get(), f, view_index, (*large)->image.Get(),
                                     (*large)->rtv->GetCPUDescriptorHandleForHeapStart());
        }
        if (wide_now) {
          const SceneSize size(false);
          InitializeColor(*large);
          scene_picture = wide_scene.Record(
              list.Get(), f, view_index, upscaler.Result(),
              (*large)->rtv->GetCPUDescriptorHandleForHeapStart(), applied_sharpening);
          scene_kept = 2;
        }
        restore_bindings();
      } else if (command_index == scene.composite) {
        const auto target = d.colors[0]->rtv->GetCPUDescriptorHandleForHeapStart();
        if (!scene.motion)
          antialiasing.ForgetPicture();
        if (antialiasing.Mode() != SmoothingMode::kNone)
          antialiasing.Record(list.Get(), f, view_index, d.colors[0]->image.Get(), target,
                              frame, job.jitter.data());
        if (antialiasing.Sharpens())
          antialiasing.RecordSharpening(list.Get(), f, view_index, SingleSample(*d.colors[0]),
                                        target);
        restore_bindings();
      }
      if (hdr_scene && SceneIsWide())
        f.uploads.push_back(std::move(hdr_scene));
      if (hdr_on && command_index == scene.composite && !SceneIsWide()) {
        // All that comes after this is the HUD.
        KeepScene(f, SingleSample(job.scene_size && job.upscaled ? *job.upscaled : *d.colors[0]));
        scene_picture = hdr_scene.Get();
        scene_kept = 1;
      }
      // The title can go on with the scene below a film. Nothing of that is in the picture.
      if (d.film)
        scene_kept = 0;
      if (ui_depth_draw)
        capture_ui_target(command_index, "after_depth_draw");
      if (audit_frame) {
        list->EndQuery(draw_queries.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS,
                       UINT(command.draw));
        list->EndQuery(sample_queries.Get(), D3D12_QUERY_TYPE_OCCLUSION,
                       UINT(command.draw));
      }
    }
    scene_size = false;
    image_readbacks.insert(image_readbacks.end(), focused_readbacks.begin(),
                           focused_readbacks.end());
    ID3D12Resource *presented = nullptr;
    D3D12_RESOURCE_STATES presented_state = D3D12_RESOURCE_STATE_GENERIC_READ;
    if (job.front) {
      f.keep.push_back(job.front);
      presented = job.front->gpu.Get();
    } else if (job.main) {
      InitializeColor(job.main);
      presented = SingleSample(*job.main);
      presented_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
    }
    if (presented) {
      Barrier(list.Get(), presented, presented_state,
              D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
      cpu.ptr += view_index * view_step;
      auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
      gpu.ptr += view_index * view_step;
      ++view_index;
      D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
      sv.Format = presented->GetDesc().Format;
      sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      sv.Texture2D.MipLevels = 1;
      sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      device->CreateShaderResourceView(presented, &sv, cpu);
      if (hdr_on) {
        cpu.ptr += view_step;
        ++view_index;
        if (scene_kept)
          sv.Format = scene_picture->GetDesc().Format;
        device->CreateShaderResourceView(scene_kept ? scene_picture : presented, &sv, cpu);
      }
      static const std::array<float, 4> tone_params = []() {
        auto read_f = [](const char *name, float fallback) {
          char buf[32]{};
          return GetEnvironmentVariableA(name, buf, sizeof(buf)) && buf[0]
                      ? std::strtof(buf, nullptr)
                      : fallback;
        };
        return std::array<float, 4>{
            read_f("IRONMAN_TONE_LIFT", 0.85f),
            read_f("IRONMAN_TONE_ROLL", 0.45f),
            read_f("IRONMAN_TONE_EXPOSURE", 0.90f),
            1.0f};
      }();
      std::array<float, 4> tone_settings = tone_params;
      char gamma_mode[16]{};
      GetEnvironmentVariableA("IRONMAN_NATIVE_GAMMA_MODE", gamma_mode,
                              sizeof(gamma_mode));
      const bool force_gamma = _stricmp(gamma_mode, "on") == 0;
      const bool bypass_gamma = _stricmp(gamma_mode, "off") == 0;
      const bool tone_only = _stricmp(gamma_mode, "tone") == 0;
      if (bypass_gamma)
        tone_settings[3] = -1.0f;
      else if (tone_only)
        tone_settings[3] = 0.0f;
      else
        tone_settings[3] =
            (force_gamma || presented->GetDesc().Format ==
                                DXGI_FORMAT_R8G8B8A8_UNORM)
                ? 1.0f
                : 0.0f;
      static std::set<std::pair<int, int>> presentation_modes_logged;
      const int presentation_format = int(presented->GetDesc().Format);
      const int gamma_branch = int(tone_settings[3]);
      if (presentation_modes_logged.emplace(presentation_format, gamma_branch).second) {
        std::ofstream presentation_log(output / "presentation.txt", std::ios::app);
        const char *mode = bypass_gamma ? "off" : tone_only ? "tone"
                                     : force_gamma ? "on" : "auto";
        presentation_log << "mode=" << mode
                         << " gamma_branch=" << gamma_branch
                         << " source_format=" << presentation_format
                         << " lut_r=" << job.gamma[0][0] << ','
                         << job.gamma[64][0] << ',' << job.gamma[128][0] << ','
                         << job.gamma[192][0] << ',' << job.gamma[255][0] << '\n';
      }
      std::memcpy(f.mapped + cb, tone_settings.data(), sizeof(tone_settings));
      std::memcpy(f.mapped + cb + sizeof(tone_settings), job.gamma.data(),
                  sizeof(job.gamma));
      const auto presented_desc = presented->GetDesc();
      // The finished picture can still be one from before the size was changed. A target can
      // be wider than the picture.
      const bool whole = job.front != nullptr;
      const float source_width = float(
          whole ? presented_desc.Width
                : std::min<uint64_t>(presented_desc.Width, render_width));
      const float source_height = float(
          whole ? presented_desc.Height : std::min(presented_desc.Height, render_height));
      // Whole pixels, so an exact multiple stays exact.
      uint32_t shown_width = output_width, shown_height = output_height;
      if (video_options.keep_aspect.load(std::memory_order_relaxed))
        std::tie(shown_width, shown_height) =
            FitShape(output_width, output_height, picture_aspect);
      shown_width = std::max(1u, shown_width);
      shown_height = std::max(1u, shown_height);
      const uint32_t shown_x = (output_width - shown_width) / 2;
      const uint32_t shown_y = (output_height - shown_height) / 2;
      if (scene_kept) {
        const auto kept = scene_picture->GetDesc();
        if (float(kept.Width) < source_width || float(kept.Height) < source_height)
          scene_kept = 0;
      }
      const float brightness = std::clamp(
          video_options.brightness.load(std::memory_order_relaxed), 0.5f, 2.0f);
      const float output_settings[] = {
          float(shown_x),  float(shown_y), float(shown_width),
          float(shown_height), source_width,   source_height,
          1.0f / brightness,   0,
          video_options.hdr_paper.load(std::memory_order_relaxed), HdrPeak(),
          video_options.hdr_hud.load(std::memory_order_relaxed),
          video_options.hdr_shadows.load(std::memory_order_relaxed),
          std::bit_cast<float>(scene_kept)};
      std::memcpy(f.mapped + cb + sizeof(tone_settings) + sizeof(job.gamma),
                  output_settings, sizeof(output_settings));
      auto target = f.color ? rtv->GetCPUDescriptorHandleForHeapStart()
                  : D3D12_CPU_DESCRIPTOR_HANDLE{};
      target.ptr += slot * rtv_step;
      list->OMSetRenderTargets(1, &target, FALSE, nullptr);
      D3D12_VIEWPORT vp{0, 0, float(output_width), float(output_height), 0, 1};
      D3D12_RECT rect{LONG(shown_x), LONG(shown_y), LONG(shown_x + shown_width),
                      LONG(shown_y + shown_height)};
      list->RSSetViewports(1, &vp);
      list->RSSetScissorRects(1, &rect);
      list->SetPipelineState(hdr_on ? hdr_pipeline.Get() : presentation_pipeline.Get());
      list->SetGraphicsRootSignature(hdr_on ? hdr_root.Get() : root.Get());
      list->SetGraphicsRootConstantBufferView(
          hdr_on ? 0 : 2, f.constants->GetGPUVirtualAddress() + cb);
      list->SetGraphicsRootDescriptorTable(hdr_on ? 1 : 7, gpu);
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      const bool shows_wide = hdr_on && scene_kept == 2;
      if (shows_wide)
        wide_scene.Show(list.Get(), scene_picture, true);
      list->DrawInstanced(3, 1, 0, 0);
      if (shows_wide)
        wide_scene.Show(list.Get(), scene_picture, false);
      Barrier(list.Get(), presented, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
              presented_state);
    }
    {
      auto menu_target = rtv->GetCPUDescriptorHandleForHeapStart();
      menu_target.ptr += slot * rtv_step;
      list->OMSetRenderTargets(1, &menu_target, FALSE, nullptr);
      overlay_renderer.Record(device.Get(), list.Get(), slot, output_width,
                              output_height, DXGI_FORMAT_R8G8B8A8_UNORM,
                              hdr_on ? video_options.hdr_hud.load(std::memory_order_relaxed) : 0.0f);
    }
    if (audit_frame) {
      list->ResolveQueryData(draw_queries.Get(),
                             D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0,
                             UINT(draws.size()), draw_statistics.Get(), 0);
      list->ResolveQueryData(sample_queries.Get(), D3D12_QUERY_TYPE_OCCLUSION,
                             0, UINT(draws.size()), draw_statistics.Get(),
                             stat_bytes);
    }
    list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2 + 1);
    list->ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2,
                           2, times.Get(), slot * 16);
    ComPtr<ID3D12Resource> pixels;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    uint64_t capture_bytes = 0;
    const bool screenshot = job.capture;
    if (screenshot && presented &&
        (presented->GetDesc().Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
         (job.capture_bindings &&
          presented->GetDesc().Format == DXGI_FORMAT_R8G8B8A8_UNORM))) {
      ImageReadback capture;
      auto desc = presented->GetDesc();
      capture.width = uint32_t(desc.Width);
      capture.height = desc.Height;
      capture.format = desc.Format;
      capture.name = (capture.format == DXGI_FORMAT_R16G16B16A16_FLOAT
                          ? "pre_tone_linear_" : "pre_present_unorm_") +
                     std::to_string(frame);
      device->GetCopyableFootprints(&desc, 0, 1, 0, &capture.footprint, nullptr,
                                    nullptr, &capture.bytes);
      capture.data =
          Buffer(device.Get(), capture.bytes, D3D12_HEAP_TYPE_READBACK,
                 D3D12_RESOURCE_STATE_COPY_DEST);
      Barrier(list.Get(), presented, presented_state,
              D3D12_RESOURCE_STATE_COPY_SOURCE);
      D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
      src.pResource = presented;
      src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dst.pResource = capture.data.Get();
      dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint = capture.footprint;
      list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
      Barrier(list.Get(), presented, D3D12_RESOURCE_STATE_COPY_SOURCE,
              presented_state);
      image_readbacks.push_back(std::move(capture));
    }
    if (audit_frame && !job.snapshot) {
      unsigned index = 0;
      for (auto &command : commands) {
        ++index;
        if (!command.resolve)
          continue;
        auto &image = *command.resolve;
        if (image.width > 1920 || image.height > 1080 ||
            (image.format != DXGI_FORMAT_R8G8B8A8_UNORM &&
             image.format != DXGI_FORMAT_R8_UNORM &&
             image.format != DXGI_FORMAT_R32_FLOAT))
          continue;
        ImageReadback capture;
        const SceneSize size(image.scene_size);
        capture.width = HostWide(image.width);
        capture.height = HostHigh(image.height);
        capture.format = image.format;
        capture.name = "resolve_" + std::to_string(frame) + "_" +
                       std::to_string(index) + "_" +
                       std::to_string(image.physical_begin);
        auto desc = image.gpu->GetDesc();
        device->GetCopyableFootprints(&desc, 0, 1, 0, &capture.footprint,
                                      nullptr, nullptr, &capture.bytes);
        capture.data =
            Buffer(device.Get(), capture.bytes, D3D12_HEAP_TYPE_READBACK,
                   D3D12_RESOURCE_STATE_COPY_DEST);
        Barrier(list.Get(), image.gpu.Get(), D3D12_RESOURCE_STATE_GENERIC_READ,
                D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
        src.pResource = image.gpu.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = capture.data.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = capture.footprint;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        Barrier(list.Get(), image.gpu.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                D3D12_RESOURCE_STATE_GENERIC_READ);
        image_readbacks.push_back(std::move(capture));
      }
    }
    if (screenshot) {
      auto desc = f.color->GetDesc();
      device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr,
                                    nullptr, &capture_bytes);
      pixels = Buffer(device.Get(), capture_bytes, D3D12_HEAP_TYPE_READBACK,
                      D3D12_RESOURCE_STATE_COPY_DEST);
      Barrier(list.Get(), f.color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
              D3D12_RESOURCE_STATE_COPY_SOURCE);
      D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
      src.pResource = f.color.Get();
      src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dst.pResource = pixels.Get();
      dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint = footprint;
      list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }
    Barrier(list.Get(), f.color.Get(),
            screenshot ? D3D12_RESOURCE_STATE_COPY_SOURCE
                       : D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_PRESENT);
    end_list();
    const auto helpers_start = Clock::now();
    helpers.Wait(frame);  // The runs, and the copies of its new meshes and textures.
    const double helpers_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - helpers_start).count();
    if (const HRESULT closed = refused; FAILED(closed)) {
      lists.clear();
      f.run_allocators.clear();
      LoseFrame(f, closed);
      return;
    }
    lost_in_row = 0;
    // These would keep the images from being used again.
    undo.clear();
    undo_colors.clear();
    std::vector<ID3D12CommandList *> submission;
    for (const auto &each : lists)
      submission.push_back(each.Get());
    const double hold_ms = WaitToSubmit(worker_start, wait_ms);
    queue->ExecuteCommandLists(UINT(submission.size()), submission.data());
    // Lists can be used again at once, other than what they were recorded with.
    lists.pop_back();  // That is `list`.
    for (auto &each : lists)
      spare_lists.push_back(std::move(each));
    Check(queue->Signal(fence.Get(), next_fence), "Signal");
    f.fence = next_fence++;
    f.number = frame;
    double submit_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    auto present_start = Clock::now();
    Check(swap->Present(
              video_options.vsync.load(std::memory_order_relaxed) ? 1 : 0, 0),
          "Present");
    double present_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - present_start)
            .count();
    if (screenshot) {
      Wait(f.fence);
      if (audit_frame) {
        uint8_t *bytes = nullptr;
        D3D12_RANGE range{0, size_t(stat_bytes + draws.size() * 8)};
        Check(
            draw_statistics->Map(0, &range, reinterpret_cast<void **>(&bytes)),
            "Draw statistics map");
        auto *values =
            reinterpret_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS *>(
                bytes);
        auto *samples = reinterpret_cast<const uint64_t *>(bytes + stat_bytes);
        std::ofstream stats(
            output / ("draw-visibility-" + std::to_string(frame) + ".csv"));
        stats << "frame,native_draw,guest_packet,vs,ps,ia_vertices,ia_"
                 "primitives,vs_invocations,gs_invocations,gs_primitives,clip_"
                 "invocations,clip_primitives,ps_invocations,visible_samples\n";
        for (size_t i = 0; i < draws.size(); ++i) {
          auto &d = draws[i];
          auto &s = values[i];
          stats << frame << ',' << i << ',' << d.guest_packet << ',' << d.vs_key
                << ',' << d.ps_key << ',' << s.IAVertices << ','
                << s.IAPrimitives << ',' << s.VSInvocations << ','
                << s.GSInvocations << ',' << s.GSPrimitives << ','
                << s.CInvocations << ',' << s.CPrimitives << ','
                << s.PSInvocations << ',' << samples[i] << '\n';
        }
        draw_statistics->Unmap(0, nullptr);
      }
      for (auto &capture : image_readbacks) {
        uint8_t *data = nullptr;
        D3D12_RANGE range{0, size_t(capture.bytes)};
        Check(capture.data->Map(0, &range, reinterpret_cast<void **>(&data)),
              "Resolve diagnostic map");
        if (job.snapshot) {
          std::ofstream raw(snapshot_folder / (capture.name + ".gpu"),
                            std::ios::binary);
          raw.write(reinterpret_cast<const char *>(data),
                    std::streamsize(capture.bytes));
        }
        if (capture.format != DXGI_FORMAT_R8G8B8A8_UNORM &&
            capture.format != DXGI_FORMAT_R8_UNORM &&
            capture.format != DXGI_FORMAT_R32_FLOAT &&
            capture.format != DXGI_FORMAT_R16G16B16A16_FLOAT) {
          capture.data->Unmap(0, nullptr);
          continue;
        }
        std::ofstream ppm(output / (capture.name + ".ppm"), std::ios::binary);
        ppm << "P6\n" << capture.width << ' ' << capture.height << "\n255\n";
        std::vector<uint8_t> row(capture.width * 3);
        double minimum = INFINITY, maximum = -INFINITY;
        uint64_t nonzero = 0, over_one = 0;
        for (uint32_t y = 0; y < capture.height; ++y) {
          auto *source = data + capture.footprint.Offset +
                         size_t(y) * capture.footprint.Footprint.RowPitch;
          for (uint32_t x = 0; x < capture.width; ++x) {
            if (capture.format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
              uint16_t half[4];
              std::memcpy(half, source + x * 8, 8);
              for (unsigned c = 0; c < 3; ++c) {
                float value = xenos::HalfToFloat(half[c]);
                if (!std::isfinite(value))
                  value = 0;
                minimum = std::min(minimum, double(value));
                maximum = std::max(maximum, double(value));
                nonzero += value != 0;
                over_one += value > 1;
                row[x * 3 + c] = uint8_t(std::clamp(value, 0.0f, 1.0f) * 255);
              }
              continue;
            }
            if (capture.format == DXGI_FORMAT_R8G8B8A8_UNORM) {
              std::memcpy(row.data() + x * 3, source + x * 4, 3);
              continue;
            }
            float value = 0;
            if (capture.format == DXGI_FORMAT_R32_FLOAT)
              std::memcpy(&value, source + x * 4, 4);
            else
              value = source[x] / 255.0f;
            if (std::isfinite(value)) {
              minimum = std::min(minimum, double(value));
              maximum = std::max(maximum, double(value));
              nonzero += value != 0;
            } else
              value = 0;
            std::fill_n(row.data() + x * 3, 3,
                        uint8_t(std::clamp(value, 0.0f, 1.0f) * 255));
          }
          ppm.write(reinterpret_cast<const char *>(row.data()), row.size());
        }
        capture.data->Unmap(0, nullptr);
        if (capture.format != DXGI_FORMAT_R8G8B8A8_UNORM)
          audit_log << "{\"event\":\"image_range\",\"name\":\"" << capture.name
                    << "\",\"min\":" << (std::isfinite(minimum) ? minimum : 0)
                    << ",\"max\":" << (std::isfinite(maximum) ? maximum : 0)
                    << ",\"nonzero\":" << nonzero
                    << ",\"over_one\":" << over_one << "}\n";
      }
      uint8_t *data = nullptr;
      D3D12_RANGE range{0, size_t(capture_bytes)};
      Check(pixels->Map(0, &range, reinterpret_cast<void **>(&data)),
            "Readback map");
      std::ofstream ppm(output / ("frame_" + std::to_string(frame) + ".ppm"),
                        std::ios::binary);
      const uint32_t capture_width = footprint.Footprint.Width;
      const uint32_t capture_height = footprint.Footprint.Height;
      ppm << "P6\n" << capture_width << " " << capture_height << "\n255\n";
      std::vector<uint8_t> row(size_t(capture_width) * 3);
      for (unsigned y = 0; y < capture_height; ++y) {
        for (unsigned x = 0; x < capture_width; ++x)
          std::memcpy(row.data() + x * 3,
                      data + footprint.Offset +
                          size_t(y) * footprint.Footprint.RowPitch + x * 4,
                      3);
        ppm.write(reinterpret_cast<const char *>(row.data()), row.size());
      }
      pixels->Unmap(0, nullptr);
    }
    manual_telemetry.GpuSample(last_gpu, last_gpu_frame);
    csv << job.csv_prefix << ',' << submit_ms << ',' << wait_ms << ','
        << present_ms << ',' << last_gpu << ',' << last_gpu_frame
        << job.csv_suffix << ',' << executed_alias_clears;
    for (const auto metric : job.geometry_stats)
      csv << ',' << metric;
    csv << '\n';
    worker_profile << frame << ','
                   << std::chrono::duration<double, std::milli>(Clock::now() -
                                                                worker_start)
                          .count()
                   << ',' << ThreadCpuMs() - worker_cpu << ',' << submit_ms
                   << ',' << present_ms << ',' << wait_ms << ','
                   << upload_record_ms << ',' << resolve_record_ms << ','
                   << constant_copy_ms << ',' << descriptor_record_ms << ','
                   << recycle_ms << ',' << constant_capacity_ms << ','
                   << f.constant_size << ',' << pso_wait_ms << ',' << cb << ','
                   << constant_reuses << ',' << root_binding_skips << ',' << plan_ms << ','
                   << pass_ms << ',' << helpers_ms << ',' << runs << ',' << run_draws << ','
                   << left_out << ',' << motion_ms;
    for (const double took : passes)
      worker_profile << ',' << took;
    worker_profile << ',' << std::chrono::duration<double, std::milli>(tracing_start - scene_start).count()
                   << ',' << tracing_ms << ',' << dark_ms << ',' << names_ms << ',' << hold_ms << '\n';
    if (frame % 60 == 0) {
      DebugMessages();
      csv.flush();
      worker_profile.flush();
    }
  }
  // Cache the bytecode of the shaders the radar/shadow/reticle diagnostic
  // needs: the radar-disc VS, every depth-only (ps_key == 0) shadow pass VS,
  // and the VS/PS of small HUD draws. Deduplicated by shader key; cleared after
  // each dump write so a fresh F10 capture reflects the current frame.
  void CacheDumpShaders(const NativeIronManDraw &in) {
    const bool target = in.vs_key == 16637834692472018121ull || in.ps_key == 0 ||
                        in.indices.size() <= 64;
    if (!target)
      return;
    if (in.vs && !dump_shader_vs.contains(in.vs_key))
      dump_shader_vs[in.vs_key] = *in.vs;
    if (in.ps && !dump_shader_ps.contains(in.ps_key))
      dump_shader_ps[in.ps_key] = *in.ps;
  }
  static void WriteShaderDisasm(std::ofstream &out, const char *stage,
                                uint64_t key,
                                const std::vector<uint8_t> &bytes) {
    out << "\n// ===== " << stage << " key=" << key << " bytes=" << bytes.size()
        << " =====\n";
    ComPtr<ID3DBlob> dis;
    if (SUCCEEDED(D3DDisassemble(bytes.data(), bytes.size(), 0, nullptr, &dis)))
      out.write(static_cast<const char *>(dis->GetBufferPointer()),
                static_cast<std::streamsize>(dis->GetBufferSize()));
    else
      out << "// (D3DDisassemble failed)\n";
  }
  // Best-effort CPU-side color/alpha preview of a bound texture. Small textures
  // (<256KB) take the CPU untile path, so staging_mapped holds linear pixels;
  // this never touches the GPU and cannot hang the capture. Green is always
  // byte 1 and alpha byte 3 for 8-bit-per-channel formats, so the green arc is
  // unmistakable regardless of RGBA/BGRA/ARGB byte order.
  static std::string TexturePreview(const CachedResource &r) {
    if (!r.staging_mapped || r.width == 0 || r.height == 0)
      return "preview=unavailable";
    const uint32_t w = r.width, h = r.height;
    if (r.gpu_untile)
      return "preview=gpu_untiled(fmt=" + std::to_string(r.guest_format) + ")";
    if (w > 256 || h > 256)
      return "preview=too_large(" + std::to_string(w) + "x" +
             std::to_string(h) + ")";
    const uint32_t gf = r.guest_format;
    const bool alpha_only = gf == 58;
    const bool wide = gf == 0 || gf == 1 || gf == 3 || gf == 15;
    if (!alpha_only && !wide)
      return "preview=unsupported_fmt(gf=" + std::to_string(gf) + ")";
    const uint32_t bytes_pp = alpha_only ? 1 : 4;
    const size_t row_pitch = r.footprints.empty()
                                 ? 0
                                 : size_t(r.footprints[0].Footprint.RowPitch);
    const uint8_t *base = r.staging_mapped;
    const size_t avail = size_t(r.staging_size);
    if (row_pitch < size_t(w) * bytes_pp)
      return "preview=badpitch(pitch=" + std::to_string(row_pitch) + ")";
    auto sample = [&](uint32_t x, uint32_t y, uint8_t &R, uint8_t &G,
                      uint8_t &B, uint8_t &A) -> bool {
      const size_t off = size_t(y) * row_pitch + size_t(x) * bytes_pp;
      if (off + bytes_pp > avail)
        return false;
      if (alpha_only) {
        R = G = B = 0;
        A = base[off];
      } else {
        B = base[off + 0];
        G = base[off + 1];
        R = base[off + 2];
        A = base[off + 3];
      }
      return true;
    };
    uint64_t total = 0, transp = 0, black = 0, green = 0, sumB = 0, sumG = 0,
             sumR = 0;
    std::string grid;
    grid.reserve(64);
    for (uint32_t cy = 0; cy < 8; ++cy) {
      for (uint32_t cx = 0; cx < 8; ++cx) {
        const uint32_t x0 = (cx * w) / 8, x1 = ((cx + 1) * w) / 8;
        const uint32_t y0 = (cy * h) / 8, y1 = ((cy + 1) * h) / 8;
        const uint32_t mid_x = x1 > x0 ? (x0 + x1) / 2 : x0;
        const uint32_t mid_y = y1 > y0 ? (y0 + y1) / 2 : y0;
        uint64_t cR = 0, cG = 0, cB = 0, cA = 0, cN = 0;
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            const int sx = int(mid_x) + dx, sy = int(mid_y) + dy;
            if (sx < 0 || sy < 0 || uint32_t(sx) >= w || uint32_t(sy) >= h)
              continue;
            uint8_t R, G, B, A;
            if (!sample(uint32_t(sx), uint32_t(sy), R, G, B, A))
              continue;
            cR += R;
            cG += G;
            cB += B;
            cA += A;
            ++cN;
            ++total;
            sumB += B;
            sumG += G;
            sumR += R;
            if (A < 32)
              ++transp;
            else if (R < 20 && G < 20 && B < 20)
              ++black;
            if (G > R + 30 && G > B + 30)
              ++green;
          }
        char ch = '#';
        if (cN) {
          const uint8_t R = uint8_t(cR / cN), G = uint8_t(cG / cN),
                         B = uint8_t(cB / cN), A = uint8_t(cA / cN);
          if (A < 32)
            ch = ' ';
          else if (R < 20 && G < 20 && B < 20)
            ch = '.';
          else if (G > R + 30 && G > B + 30)
            ch = 'G';
          else if (G > R + 15 && G > B + 15)
            ch = 'g';
          else if (R > G + 30 && R > B + 30)
            ch = 'R';
          else if (B > R + 30 && B > G + 30)
            ch = 'B';
          else if (R > 200 && G > 200 && B > 200)
            ch = 'W';
        }
        grid.push_back(ch);
      }
    }
    std::ostringstream os;
    os << "preview=" << w << "x" << h << " gf=" << gf << " transp="
       << (total ? unsigned(transp * 100 / total) : 0u) << "% black="
       << (total ? unsigned(black * 100 / total) : 0u) << "% green="
       << (total ? unsigned(green * 100 / total) : 0u) << "% avg_bgr=("
       << (total ? unsigned(sumB / total) : 0u) << ","
       << (total ? unsigned(sumG / total) : 0u) << ","
       << (total ? unsigned(sumR / total) : 0u) << ") grid=";
    for (size_t i = 0; i < grid.size(); ++i) {
      if (i && i % 8 == 0)
        os << '/';
      os << grid[i];
    }
    return os.str();
  }
  void DumpDraws(bool with_preview) {
    std::filesystem::create_directories(output / "logs");
    {
      std::ofstream dump(output / "logs" / "frame_draw_dump.txt");
      dump << "frame=" << frame << " draws=" << job.draws.size() << "\n";
      for (size_t i = 0; i < job.draws.size(); ++i) {
        auto &d = job.draws[i];
        dump << "draw_index=" << d.guest_packet
             << " rect=[" << d.scissor.left << "," << d.scissor.top << ","
             << d.scissor.right << "," << d.scissor.bottom << "]"
             << " screen_space=" << (d.dump_screen_space ? 1 : 0)
             << " count=" << d.index_count
             << " color_base=" << (d.colors[0] ? d.colors[0]->base : 0)
             << " surface_pitch=" << (d.colors[0] ? d.colors[0]->pitch : 0)
             << " msaa_samples=" << d.dump_msaa_samples
             << " blend.value=" << d.dump_blend_value
             << " color_control.value=" << d.dump_color_control_value
             << " depth_control.value=" << d.dump_depth_control_value
             << " depth_only=" << (d.dump_depth_only ? 1 : 0)
             << " depth_base=" << d.dump_depth_base << " vs_key=" << d.vs_key
             << " ps_key=" << d.ps_key
             << " viewport=[" << d.viewport.TopLeftX << ","
             << d.viewport.TopLeftY << "," << d.viewport.Width << ","
             << d.viewport.Height << "]"
             << " textures=";
        for (size_t t = 0; t < d.textures.size(); ++t) {
          if (t)
            dump << " ";
          auto &tex = d.textures[t];
          dump << (tex ? std::to_string(tex->width) + "x" +
                                std::to_string(tex->height) + ":" +
                                std::to_string(tex->guest_format)
                       : "null");
        }
        dump << "\n";
      }
    }
    if (with_preview) {
      // Separate, best-effort file so a preview hiccup never endangers the
      // critical draw dump above. Deduped per texture; CPU-only.
      std::ofstream pv(output / "logs" / "texture_previews.txt");
      pv << "frame=" << frame << " draws=" << job.draws.size() << "\n";
      std::unordered_set<const CachedResource *> seen;
      for (size_t i = 0; i < job.draws.size(); ++i) {
        auto &d = job.draws[i];
        for (size_t t = 0; t < d.textures.size(); ++t) {
          const auto &tex = d.textures[t];
          if (!tex || !seen.insert(tex.get()).second)
            continue;
          pv << "draw_index=" << d.guest_packet << " slot=" << t
             << " tex=" << tex.get() << " " << TexturePreview(*tex) << "\n";
        }
      }
    }
    {
      std::ofstream sh(output / "logs" / "shader_dump_radar_shadow.txt");
      sh << "frame=" << frame << " vs_shaders=" << dump_shader_vs.size()
         << " ps_shaders=" << dump_shader_ps.size() << "\n";
      for (auto &[key, bytes] : dump_shader_vs)
        WriteShaderDisasm(sh, "VS", key, bytes);
      for (auto &[key, bytes] : dump_shader_ps)
        WriteShaderDisasm(sh, "PS", key, bytes);
    }
    dump_shader_vs.clear();
    dump_shader_ps.clear();
    std::fprintf(stderr,
                 "NATIVE_DRAW_DUMP wrote %llu draws + radar/shadow shader dump "
                 "to logs/\n",
                 (unsigned long long)job.draws.size());
  }
  void SizePools() {
    resolve_pool_budget =
        std::max(title_pool_budget / 2,
                 title_pool_budget * render_width / Width * render_height / Height);
  }
  // Renders with another size from here on. Between two frames, on the thread of the draws.
  void ChangeSize(uint32_t width, uint32_t height) {
    if (width == render_width && height == render_height)
      return;
    // The last frame is still recorded with the old size, and drawn with the old targets.
    DrainRecording();
    if (renderer_failed.load(std::memory_order_acquire))
      return;
    Wait(next_fence - 1);
    render_width = width;
    render_height = height;
    SizePools();
    DropTargets();
    try {
      SetUpscaling();
    } catch (const std::exception &e) {
      antialiasing.SetMode(SmoothingMode::kNone);
      wide_failed |= SceneIsWide();
      SetUpscaling();
      std::ofstream(output / "antialiasing.txt", std::ios::app) << e.what() << '\n';
    }
    for (auto &f : frames) {
      f.meter.Reset();
      f.meter_recorded = false;
    }
    // The memory may be enough for another number of samples now.
    if (applied_samples > 1)
      applied_samples = 0;
    target_log << "{\"kind\":\"size\",\"frame\":" << frame << ",\"width\":" << width
               << ",\"height\":" << height << "}\n";
  }
  void Present(uint32_t frontbuffer, const uint32_t *gamma) {
    if (!initialized || renderer_failed.load(std::memory_order_acquire))
      return;
    const bool replay_active = replay_armed.load(std::memory_order_relaxed);
    const bool replay_requested = replay_active && replay_capture.exchange(false);
    DWORD foreground_pid = 0;
    if (snapshot_enabled)
      GetWindowThreadProcessId(GetForegroundWindow(), &foreground_pid);
    const bool snapshot_down = snapshot_enabled &&
                               foreground_pid == GetCurrentProcessId() &&
                               (GetAsyncKeyState(VK_F10) & 0x8000);
    const bool scheduled_snapshot =
        snapshot_enabled && hud03_radar_readback &&
        (replay_requested || (capture_once && frame == capture_once));
    if ((snapshot_down && !snapshot_key_down) || scheduled_snapshot) {
      snapshot_log.close();
      snapshot_frame = scheduled_snapshot ? frame : frame + 1;
      snapshot_bytes = 0;
      snapshot_truncated = false;
      snapshot_chunks.clear();
      const auto folder =
          output / ("manual-frame-" + std::to_string(snapshot_frame));
      std::filesystem::create_directories(folder);
      snapshot_log.open(folder / "packets.jsonl");
      std::fprintf(stderr, "NATIVE_VISUAL_SNAPSHOT armed frame=%llu\n",
                   snapshot_frame);
    }
    snapshot_key_down = snapshot_down;
    const auto present_entry = Clock::now();
    const double cpu_entry = ThreadCpuMs();
    double interval = previous_present == Clock::time_point{}
                          ? 0
                          : std::chrono::duration<double, std::milli>(
                                present_entry - previous_present)
                                .count();
    manual_telemetry.Poll(frame, interval);
    timeline << frame << ',' << interval << ','
             << (previous_cpu ? cpu_entry - previous_cpu : 0) << ',' << idle_ms
             << ',' << previous_native_ms << ',' << previous_gc_ms << ','
             << prepare_ms << ','
             << (interval - idle_ms - previous_native_ms - previous_gc_ms -
                 prepare_ms);
    for (auto &value : guest_micros)
      timeline << ',' << value.exchange(0) * 0.001;
    for (auto &value : guest_calls)
      timeline << ',' << value.exchange(0);
    for (auto &value : guest_cpu_micros)
      timeline << ',' << value.exchange(0) * 0.001;
    timeline << ',' << test_seconds.load(std::memory_order_relaxed) << ','
             << test_phase.load(std::memory_order_relaxed) << ','
             << test_tick.load(std::memory_order_relaxed) << '\n';
    cpu_profile << frame;
    for (auto &metric : cpu_metrics) {
      cpu_profile << ',' << metric;
      metric = 0;
    }
    cpu_profile << '\n';
    previous_present = present_entry;
    previous_cpu = cpu_entry;
    idle_ms = 0;
    auto drain_start = Clock::now();
    DrainRecording();
    const double queue_wait =
        std::chrono::duration<double, std::milli>(Clock::now() - drain_start)
            .count();
    last_queue_wait = queue_wait;
    // One-shot draw + shader dump. F10 arms a ~3s (180-frame) countdown so the
    // player can hold aim-lock and guarantee the green target-lock reticle is
    // on screen when the frame is captured. IRONMAN_DUMP_DRAWS=1 still auto-
    // captures once at frame 1200 (no texture previews, lightweight).
    {
      static bool auto_fired = false;
      static bool f10_was_down = false;
      static int countdown = -1; // -1 idle, >0 counting down, 0 fire next
      auto msg = [](const std::string &s) {
        std::fprintf(stdout, "%s", s.c_str());
        std::fflush(stdout);
        std::fprintf(stderr, "%s", s.c_str());
        std::fflush(stderr);
      };
      char dump_opt[8]{};
      GetEnvironmentVariableA("IRONMAN_DUMP_DRAWS", dump_opt, sizeof(dump_opt));
      DWORD dump_fg_pid = 0;
      GetWindowThreadProcessId(GetForegroundWindow(), &dump_fg_pid);
      const bool f10_down = dump_fg_pid == GetCurrentProcessId() &&
                            (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
      const bool f10_pressed = f10_down && !f10_was_down;
      f10_was_down = f10_down;
      if (f10_pressed && countdown < 0) {
        countdown = 180;
        msg("RETICLE CAPTURE: F10 armed - capturing in ~3s (" +
            std::to_string(countdown) +
            " frames). HOLD AIM-LOCK ON A TEN-RINGS SOLDIER NOW!\n");
      }
      if (countdown > 0) {
        if (countdown % 30 == 0 || countdown <= 3)
          msg("RETICLE CAPTURE: " + std::to_string(countdown) +
              " frames until capture...\n");
        --countdown;
      } else if (countdown == 0) {
        msg("RETICLE CAPTURE: CAPTURING NOW (frame " +
            std::to_string(frame) + ")\n");
        countdown = -1;
        DumpDraws(true);
      }
      const bool auto_dump =
          !auto_fired && dump_opt[0] == '1' && frame == 1200;
      if (auto_dump) {
        auto_fired = true;
        DumpDraws(false);
      }
    }
    job.draws.clear();
    job.commands.clear();
    job.draws.swap(draws);
    std::swap(job.constants, constant_store);
    constant_store.Reset();
    job.commands.swap(commands);
    job.uniform_depth_candidates.clear();
    job.uniform_depth_candidates.swap(uniform_depth_candidates);
    job.hud03_candidates.clear();
    job.hud03_candidates.swap(hud03_candidates);
    job.number = frame;
    job.jitter = scene_jitter;
    job.scene_scale = applied_rate > 0 ? applied_upscaling : 0;
    job.scene_size = scene_is_small;
    job.scene_width = scene_width;
    job.scene_height = scene_height;
    job.upscaled = std::move(upscaled_target);
    upscaled_target.reset();
    for (unsigned i = 0; i < 256; ++i) {
      const uint32_t entry =
          gamma ? gamma[i] : ((i * 4) << 20) | ((i * 4) << 10) | (i * 4);
      job.gamma[i] = {float((entry >> 20) & 1023) / 1023.0f,
                      float((entry >> 10) & 1023) / 1023.0f,
                      float(entry & 1023) / 1023.0f, 1};
    }
    job.snapshot = frame == snapshot_frame;
    frames_ended.fetch_add(1, std::memory_order_relaxed);
    if (replay_active)
      replay_frame.store(frame, std::memory_order_relaxed);
    job.capture_bindings = CaptureWindow();
    job.capture = Capture() || job.snapshot || job.capture_bindings || replay_requested;
    job.audit = AuditFrame() || job.snapshot;
    if (job.snapshot) {
      snapshot_log << "{\"event\":\"end\",\"source_bytes\":" << snapshot_bytes
                   << ",\"truncated\":" << snapshot_truncated << "}\n";
      snapshot_log.close();
    }
    job.front.reset();
    job.main = last_main_color;
    if (auto it = resolved_images.find(frontbuffer);
        it != resolved_images.end() &&
        (it->second->format == DXGI_FORMAT_R8G8B8A8_UNORM ||
         it->second->format == DXGI_FORMAT_R16G16B16A16_FLOAT) &&
        it->second->width == Width && it->second->height == Height)
      job.front = it->second;
    uint64_t resolve_bytes = 0, texture_bytes = 0;
    for (auto &[key, r] : native_images)
      resolve_bytes += Align(r->size, 65536);
    for (auto &[shape, r] : texture_pool)
      texture_bytes += Align(r->size, 65536);
    std::ostringstream prefix, suffix;
    prefix << frame << ',' << guest_draws << ',' << indexed_draws << ','
           << job.draws.size() << ',' << index_count << ','
           << frame_buffers.size() << ',' << texture_views.size() << ','
           << buffer_hits << ',' << buffer_misses << ',' << texture_hits << ','
           << texture_misses << ',' << unsupported_textures << ',' << skipped[1]
           << ',' << skipped[3] << ',' << skipped[4] << ',' << skipped[5] << ','
           << skipped[6] << ",0," << prepare_ms << ',' << translation_ms << ','
           << cache_ms << ',' << pso_ms << ',' << upload_bytes;
    suffix << ',' << buffer_cpu_ms << ',' << texture_cpu_ms << ',' << hash_bytes
           << ',' << compare_bytes << ',' << native_color_resolves << ','
           << buffer_version_hits << ',' << texture_decode_ms << ','
           << texture_allocate_ms << ',' << offscreen_draws << ','
           << native_depth_resolves << ',' << native_color_conversions << ','
           << double(resolve_bytes) / (1024 * 1024) << ','
           << double(texture_bytes) / (1024 * 1024) << ','
           << resolved_images.size() << ',' << alias_invalidations << ','
           << skipped[2];

    job.csv_prefix = prefix.str();
    job.csv_suffix = suffix.str();
    if (geometry_waits || geometry_skips) {
      resources << "{\"kind\":\"geometry_full\",\"frame\":" << frame
                << ",\"waits\":" << geometry_waits
                << ",\"skipped_draws\":" << geometry_skips << "}\n";
      geometry_waits = geometry_skips = 0;
    }
    job.geometry_stats = {geometry_arena.LiveBytes(), geometry_arena.Cursor(),
                          geometry_arena.AllocatedTotal(), geometry_arena.ReusedTotal(),
                          geometry_arena.RetiredTotal()};
    if (async_submit) {
      submit_state.store(1, std::memory_order_release);
      submit_state.notify_one();
    } else {
      RecordFrame();
    }
    queue_profile << frame << ',' << queue_wait << ',' << async_submit << '\n';
    if (suppress_reticle && suppress_reticle_count.load(std::memory_order_relaxed) > 0) {
      const uint64_t n = suppress_reticle_count.exchange(0, std::memory_order_relaxed);
      std::lock_guard<std::mutex> lock(texture_trace_mutex);
      texture_trace << "{\"event\":\"reticle_suppress\",\"frame\":" << frame
                    << ",\"suppressed\":" << n << "}\n";
    }
    if (frame % 60 == 0) {
      resources.flush();
      shader_log.flush();
    }
    cropped_images.clear();
    last_color_base = last_depth_base = UINT32_MAX;
    native_color_resolves = 0;
    frame_streams.clear();
    frame_textures.clear();
    frame_buffers.clear();
    texture_views.clear();
    previous_native_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - present_entry)
            .count();
    const auto gc_start = Clock::now();
    const auto gc_phase = frame % 16;
    if (gc_phase < 8) {
      // Retain static entries, retire unused dynamic generations under a
      // budget. In-flight Frame.keep references protect resources after map
      // eviction.
      auto retire = [&](auto &cache, uint64_t budget) {
        uint64_t total = 0;
        for (auto &[key, r] : cache)
          total += r->size;
        for (auto it = cache.begin(); it != cache.end();)
          if (frame > it->second->last_frame + 180 ||
              (total > budget && frame > it->second->last_frame + 3)) {
            total -= it->second->size;
            it = cache.erase(it);
          } else
            ++it;
      };
      if (gc_phase == 0) {
        for (auto it = buffer_versions.begin(); it != buffer_versions.end();)
          if (it->second.resource->last_frame + 4 < frame)
            it = buffer_versions.erase(it);
          else
            ++it;
        for (auto it = buffers.begin(); it != buffers.end();)
          if (ironman::CanRetireGeometry(frame, it->second->last_frame, 4,
                                        it->second.use_count())) {
            geometry_arena.Retire(it->second->offset, it->second->size);
            auto expired = it++;
            reclaimer.RetireNode(buffers.extract(expired));
          } else
            ++it;
        geometry_arena.Reclaim();
      }
      if (gc_phase == 1) {
        retire(textures, 256ull * 1024 * 1024);
        for (auto it = texture_versions.begin(); it != texture_versions.end();)
          if (frame > it->second.resource->last_frame + 180)
            it = texture_versions.erase(it);
          else
            ++it;
        std::unordered_set<CachedResource *> active_textures;
        for (auto &[key, entry] : texture_versions)
          active_textures.insert(entry.resource.get());
        for (auto it = textures.begin(); it != textures.end();)
          if (it->second->last_frame + 4 < frame &&
              !active_textures.contains(it->second.get()))
            it = textures.erase(it);
          else
            ++it;
      }
      if (gc_phase == 2) {
        uint64_t pool_bytes = 0;
        for (auto &[shape, r] : texture_pool)
          pool_bytes += r->size;
        for (auto it = texture_pool.begin(); it != texture_pool.end();)
          if (pool_bytes > 256ull * 1024 * 1024 && it->texture.use_count() == 1) {
            pool_bytes -= it->texture->size;
            reclaimer.Retire(std::move(it->texture));
            it = texture_pool.erase(it);
          } else
            ++it;
      }
      if (gc_phase == 3) {
        for (auto it = resolved_images.begin(); it != resolved_images.end();)
          if (it->second->last_frame + 8 < frame)
            it = resolved_images.erase(it);
          else
            ++it;
      }
      if (gc_phase == 4) {
        uint64_t snapshot_bytes = 0;
        for (auto &r : resolve_pool)
          snapshot_bytes += Align(r->size, 65536);
        for (auto it = resolve_pool.begin(); it != resolve_pool.end();)
          if (it->use_count() == 1 && (*it)->last_frame + 8 < frame &&
              (snapshot_bytes > resolve_pool_budget ||
               (*it)->last_frame + 180 < frame)) {
            snapshot_bytes -= Align((*it)->size, 65536);
            reclaimer.Retire(std::move(*it));
            it = resolve_pool.erase(it);
          } else
            ++it;
      }
      if (gc_phase == 5) {
        for (auto it = sparse_atlases.begin(); it != sparse_atlases.end();)
          if (it->second.last_frame + 8 < frame)
            it = sparse_atlases.erase(it);
          else
            ++it;
      }
      if (gc_phase == 6) {
        // Logical packets can be pooled without pinning their former GPU image.
        // In-flight frames own their packets until fence retirement.
        for (auto &r : resolve_pool)
          if (r.use_count() == 1 && r->last_frame + 4 < frame) {
            r->backing.reset();
            r->gpu.Reset();
            r->clear_uav.Reset();
            r->size = 0;
          }
      }
      if (gc_phase == 7) {
        uint64_t native_bytes = 0;
        for (auto &[key, image] : native_images)
          native_bytes += Align(image->size, 65536);
        for (auto it = native_images.begin(); it != native_images.end();)
          if (it->second.use_count() == 1 &&
              (native_bytes > resolve_pool_budget ||
               it->second->last_frame + 180 < frame)) {
            native_bytes -= Align(it->second->size, 65536);
            auto retired = std::make_shared<CachedResource>();
            retired->backing = std::move(it->second);
            it = native_images.erase(it);
            reclaimer.Retire(std::move(retired));
          } else
            ++it;
      }
    }
    last_texture_misses = texture_misses;
    ++frame;
    guest_draws = indexed_draws = buffer_hits = buffer_misses = texture_hits =
        texture_misses = unsupported_textures = 0;
    index_count = upload_bytes = 0;
    skipped.fill(0);
    prepare_ms = translation_ms = cache_ms = pso_ms = 0;
    buffer_cpu_ms = texture_cpu_ms = 0;
    hash_bytes = compare_bytes = 0;
    buffer_version_hits = 0;
    texture_decode_ms = texture_allocate_ms = 0;
    offscreen_draws = native_depth_resolves = native_color_conversions =
        alias_invalidations = 0;
    previous_gc_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - gc_start)
            .count();
    if (frame % 60 == 0)
      timeline.flush();
    if (size_requested.exchange(false, std::memory_order_acquire)) {
      const uint64_t size = requested_size.load(std::memory_order_relaxed);
      const auto [width, height] = PictureSize(uint32_t(size >> 32), uint32_t(size));
      ChangeSize(width, height);
    }
    ApplyAntialiasing();
    ApplyAutoScale();
    // Without a scene for a while, a level is loaded or comes next. All of its textures come
    // in the first frame, so there is memory for them by then.
    if (composite_frame == frame || composite_frame + 1 == frame)
      ++scene_frames;
    else
      scene_frames = 0;
    if (scene_frames == 0 || scene_frames > 300) {
      const size_t blocks = scene_frames ? 1 : 6;
      texture_heaps.Stock(device.Get(), blocks, helpers);
      texture_upload_heaps.Stock(device.Get(), blocks, helpers);
    }
    // A frame without a scene is not smoothed, and must not be shifted either.
    scene_jitter = {};
    // The same goes for its size: the menus of the title have all of it.
    scene_is_small = upscaling && composite_frame + 1 == frame;
    if (scene_is_small)
      scene_jitter = ironman::d3d12::JitterOf(
          frame, std::max(1u, uint32_t(8 * std::pow(double(render_width) / scene_width, 2))));
    else if (antialiasing.Mode() == SmoothingMode::kTaa && composite_frame + 1 == frame)
      scene_jitter = ironman::d3d12::JitterOf(frame);
  }
  void Shutdown() {
    // Drain the owned frame before releasing watches, resources or the device.
    try {
      DrainRecording();
    } catch (const std::exception &e) {
      Fail("worker", e.what(), job.number, 0);
    }
    if (submit_worker.joinable()) {
      submit_state.store(3, std::memory_order_release);
      submit_state.notify_one();
      submit_worker.join();
    }
    helpers.Finish();
    constant_spare.clear();
    pso_workers.Finish();
    pso_workers.Report(output);
    texture_watch.registration.Reset();
    texture_watch.watch = nullptr;
    if (!initialized)
      return;
    Wait(next_fence - 1);
    overlay_renderer.Release();
    DebugMessages();
    initialized = false;
    std::ofstream coverage(output / "primitive-coverage.json");
    coverage << "{";
    bool comma = false;
    for (auto [primitive, count] : primitive_counts) {
      if (comma)
        coverage << ',';
      comma = true;
      coverage << '\"' << primitive << "\":" << count;
    }
    coverage << "}";
    queue_profile.close();
    worker_profile.close();
    job.draws.clear();
    job.commands.clear();
    job.uniform_depth_candidates.clear();
    job.hud03_candidates.clear();
    job.front.reset();
    job.main.reset();
    manual_telemetry.Close();
    snapshot_log.close();
    cpu_profile.close();
    csv.close();
    resources.close();
    hook_log.close();
    shader_log.close();
    texture_trace.close();
    target_log.close();
    audit_log.close();
    camera_constants.close();
    timeline.close();
    for (auto &f : frames) {
      if (f.mapped)
        f.constants->Unmap(0, nullptr);
      f.mapped = nullptr;
      ValidateUntiles(f);
      f.keep.clear();
      f.uploads.clear();
      f.constants.Reset();
      f.untile_scratch.Reset();
      f.untile_source.Reset();
      f.untile_source_size = 0;
      f.untile_source_readable = false;
      f.untile_size = 0;
      f.color.Reset();
      f.depth.Reset();
      f.views.Reset();
      f.samplers.Reset();
      f.allocator.Reset();
      f.run_allocators.clear();
    }
    if (ticks)
      times->Unmap(0, nullptr);
    ticks = nullptr;
    buffers.clear();
    buffer_versions.clear();
    frame_streams.clear();
    textures.clear();
    texture_pool.clear();
    texture_versions.clear();
    commands.clear();
    uniform_depth_candidates.clear();
    hud03_candidates.clear();
    resolved_images.clear();
    resolve_pool.clear();
    native_images.clear();
    sparse_atlases.clear();
    cropped_images.clear();
    depth_targets.clear();
    color_targets.clear();
    last_main_color.reset();
    draws.clear();
    frame_textures.clear();
    pipelines.clear();
    pending_pipelines.clear();
    if (buffer_mapped)
      buffer_staging->Unmap(0, nullptr);
    buffer_mapped = nullptr;
    buffer_arena.Reset();
    buffer_staging.Reset();
    rectangle_gs.Reset();
    resolve_root.Reset();
    resolve_depth_pipeline.Reset();
    resolve_depth_samples_pipeline.Reset();
    stream_pipelines.clear();
    cutout_pipelines.clear();
    shine_pipelines.clear();
    mirror_pipelines.clear();
    unlit_pipelines.clear();
    scene_history.Forget();
    antialiasing.Release();
    finishing.Release();
    upscaler.Release();
    upscaled_target.reset();
    job.upscaled.reset();
    ray_tracing.Release();
    lamps.Release();
    wide_scene.Release();
    surfaces.Release();
    unlit.Release();
    path_tracing.Release();
    gpu_times.Release();
    paint.Release();
    memory_adapter.Reset();
    resolve_color_pipeline.Reset();
    presentation_pipeline.Reset();
    hdr_pipeline.Reset();
    hdr_root.Reset();
    hdr_scene.Reset();
    hdr_factory.Reset();
    untile_pipeline.Reset();
    untile_root.Reset();
    untile_validation.close();
    for (auto &shader : point_gs)
      shader.Reset();
    unused_uav.Reset();
    times.Reset();
    queries.Reset();
    list.Reset();
    spare_lists.clear();
    root.Reset();
    rtv.Reset();
    dsv.Reset();
    swap.Reset();
    queue.Reset();
    fence.Reset();
    reclaimer.Finish();
    texture_heaps.Finish(output);
    texture_upload_heaps.Finish(output, "texture-upload-heaps.json");
    pipeline_cache.Finish();
    ironman_trace::writer.Finish();
    ironman_trace::writer.Report(output);
    device.Reset();
    memory_trace.Stop();
    if (event)
      CloseHandle(event);
    if (submit_timer)
      CloseHandle(submit_timer);
    submit_timer = nullptr;
    event = nullptr;
  }
} renderer;
extern "C" void IronManReplayArm() { replay_armed.store(true); }
extern "C" uint64_t IronManFramesEnded() {
  return frames_ended.load(std::memory_order_relaxed);
}
extern "C" uint64_t IronManReplayFrame() { return replay_frame.load(); }
extern "C" uint64_t IronManReplayRejects() { return replay_rejects.load(); }
extern "C" bool IronManReplayFatal() { return renderer_failed.load(); }
extern "C" void IronManReplayCapture() { replay_capture.store(true); }

extern "C" IRONMAN_BACKEND_API void IronManTestInput(double seconds, uint32_t phase,
                                       uint64_t tick) {
  test_seconds.store(seconds, std::memory_order_relaxed);
  test_phase.store(phase, std::memory_order_relaxed);
  test_tick.store(tick, std::memory_order_relaxed);
}
const uint32_t hooks[] = {0x822EE610, 0x82247E80, 0x8224A3E8, 0x82241E38,
                          0x8223F8A0, 0x82327620, 0x823278D8, 0x82327460,
                          0x82327540, 0x822545A8, 0x82321210, 0x8231B270,
                          0x8231B8A8, 0x8231B788, 0x82327AA8, 0x8231E850,
                          0x82322E88, 0x82327B98, 0x82320318, 0x82326948};
std::array<std::atomic<uint64_t>, 20> hook_counts{};
std::mutex hook_mutex;
} // namespace
static void SetPictureAspect(double aspect) {
  if (!(aspect > 0)) {
    const auto [display_width, display_height] = DisplaySize();
    aspect = double(display_width) / display_height;
  }
  // What the title's picture can still be made into.
  aspect = std::clamp(aspect, 1.0, 4.0);
  picture_aspect = SameShape(aspect, double(Width) / Height) ? double(Width) / Height : aspect;
}
extern "C" void IronManSelectRenderSize(void *hwnd, uint32_t width, uint32_t height,
                                        double aspect) {
  game_window = static_cast<HWND>(hwnd);
  requested_size = uint64_t(width) << 32 | height;
  SetPictureAspect(aspect);
  std::tie(render_width, render_height) = PictureSize(width, height);
  scene_width = render_width;
  scene_height = render_height;
}
extern "C" void IronManChangeRenderSize(uint32_t width, uint32_t height) {
  requested_size.store(uint64_t(width) << 32 | height, std::memory_order_relaxed);
  size_requested.store(true, std::memory_order_release);
}
extern "C" void IronManChangeShape(double aspect) {
  SetPictureAspect(aspect);
  size_requested.store(true, std::memory_order_release);
}
extern "C" void IronManRenderSize(uint32_t *width, uint32_t *height) {
  *width = render_width;
  *height = render_height;
}
extern "C" double IronManPictureAspect() { return picture_aspect; }
extern "C" uint32_t IronManDisplayRate() {
  MONITORINFOEXW info;
  DEVMODEW mode{};
  mode.dmSize = sizeof(mode);
  if (!EnumDisplaySettingsW(DisplayOf(game_window, info) ? info.szDevice : nullptr,
                            ENUM_CURRENT_SETTINGS, &mode) ||
      mode.dmDisplayFrequency < 2)  // 0 and 1 stand for that of the hardware.
    return 0;
  // 59.94 and its multiples come as 59, 119, 143 and so on.
  for (const uint32_t usual : {30u, 60u, 75u, 90u, 100u, 120u, 144u, 165u, 180u, 240u, 360u, 480u})
    if (mode.dmDisplayFrequency + 1 == usual)
      return usual;
  return mode.dmDisplayFrequency;
}
extern "C" uint32_t IronManDisplayModes(IronManDisplayMode *modes, uint32_t capacity) {
  MONITORINFOEXW info;
  const wchar_t *device = DisplayOf(game_window, info) ? info.szDevice : nullptr;
  std::set<std::pair<uint32_t, uint32_t>> sizes;
  DEVMODEW mode{};
  mode.dmSize = sizeof(mode);
  for (DWORD i = 0; EnumDisplaySettingsW(device, i, &mode); ++i)
    if (mode.dmPelsWidth >= 640 && mode.dmPelsHeight >= 480 &&
        mode.dmPelsWidth >= mode.dmPelsHeight)
      sizes.insert({mode.dmPelsWidth, mode.dmPelsHeight});
  uint32_t count = 0;
  for (const auto &[width, height] : sizes)
    if (count < capacity)
      modes[count++] = {width, height};
  return count;
}
extern "C" bool IronManSceneMeter(float mean[4]) {
  if (!scene_meter.valid.load(std::memory_order_acquire))
    return false;
  for (size_t c = 0; c < 4; ++c)
    mean[c] = scene_meter.mean[c].load(std::memory_order_relaxed);
  return true;
}
extern "C" bool IronManRaySun(float *direction) {
  if (!(video_options.rays.load(std::memory_order_relaxed) & 2) ||
      !video_options.rays_possible.load(std::memory_order_relaxed) ||
      !video_options.sun_known.load(std::memory_order_acquire))
    return false;
  for (size_t i = 0; i < 3; ++i)
    direction[i] = video_options.sun[i].load(std::memory_order_relaxed);
  return true;
}
extern "C" uint32_t IronManSunTraced() {
  if (!(video_options.rays.load(std::memory_order_relaxed) & 2) ||
      !video_options.rays_possible.load(std::memory_order_relaxed))
    return 0;
  return video_options.sun_traced.load(std::memory_order_relaxed);
}
extern "C" bool IronManRayEye(float *place) {
  if (!(video_options.rays.load(std::memory_order_relaxed) & 24) ||
      !video_options.rays_possible.load(std::memory_order_relaxed) ||
      !video_options.eye_known.load(std::memory_order_acquire))
    return false;
  for (size_t i = 0; i < 3; ++i)
    place[i] = video_options.eye[i].load(std::memory_order_relaxed);
  return true;
}
extern "C" bool IronManRayWater(float *height) {
  if (!(video_options.rays.load(std::memory_order_relaxed) & 8) ||
      !video_options.rays_possible.load(std::memory_order_relaxed) ||
      !video_options.water_known.load(std::memory_order_acquire))
    return false;
  *height = video_options.water.load(std::memory_order_relaxed);
  return true;
}
extern "C" bool IronManCanUpscale() {
  return video_options.upscaling_possible.load(std::memory_order_relaxed);
}
extern "C" void IronManGetHdrStatus(IronManHdrStatus *status) {
  const auto display = ironman::d3d12::ReadDisplayHdr(game_window);
  *status = {display.possible, display.on, display.most};
}
extern "C" bool IronManCanTraceRays() {
  return video_options.rays_possible.load(std::memory_order_relaxed);
}
extern "C" void IronManSetVideoOptions(const IronManVideoOptions *options) {
  video_options.vsync.store(options->vsync, std::memory_order_relaxed);
  video_options.keep_aspect.store(options->keep_aspect,
                                  std::memory_order_relaxed);
  video_options.anisotropy.store(std::clamp(options->anisotropy, 1u, 16u),
                                 std::memory_order_relaxed);
  video_options.brightness.store(options->brightness,
                                 std::memory_order_relaxed);
  video_options.smoothing.store(options->smoothing, std::memory_order_relaxed);
  video_options.samples.store(options->samples, std::memory_order_relaxed);
  video_options.upscaling.store(options->upscaling, std::memory_order_relaxed);
  video_options.upscaling_rate.store(options->upscaling_rate, std::memory_order_relaxed);
  video_options.sharpening.store(options->sharpening, std::memory_order_relaxed);
  video_options.lamps.store(options->lamps, std::memory_order_relaxed);
  video_options.hdr_paper.store(options->hdr_paper, std::memory_order_relaxed);
  video_options.hdr_peak.store(options->hdr_peak, std::memory_order_relaxed);
  video_options.hdr_hud.store(options->hdr_hud, std::memory_order_relaxed);
  video_options.hdr_shadows.store(options->hdr_shadows, std::memory_order_relaxed);
  video_options.hdr.store(options->hdr, std::memory_order_relaxed);
  video_options.rays.store(uint32_t(options->rays) | uint32_t(options->ray_shadows) << 1 |
                               uint32_t(options->ray_level_shadows) << 2 |
                               uint32_t(options->ray_reflections) << 3 |
                               uint32_t(options->ray_light) << 4 |
                               std::min(options->ray_quality, 3u) << 5 |
                               uint32_t(options->paths) << 7,
                           std::memory_order_relaxed);
}
extern "C" void IronManGetVideoStatus(IronManVideoStatus *status) {
  *status = {render_width, render_height,
          video_options.output_width.load(std::memory_order_relaxed),
          video_options.output_height.load(std::memory_order_relaxed)};
  const uint64_t scene = video_options.scene_shown.load(std::memory_order_relaxed);
  status->scene_width = scene ? uint32_t(scene >> 32) : render_width;
  status->scene_height = scene ? uint32_t(scene) : render_height;
}
extern "C" void IronManSubmitOverlay(const IronManOverlayFrame *frame) {
  try {
    overlay_renderer.Submit(frame);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "NATIVE_OVERLAY submit: %s\n", e.what());
  }
}
extern "C" bool IronManInitialize(void *hwnd) {
  try {
    renderer.Init(static_cast<HWND>(hwnd));
    return true;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "NATIVE_FATAL init: %s\n", e.what());
    return false;
  }
}
extern "C" uint32_t IronManMissingPipelines(IronManPipeline *pipelines, uint32_t capacity) {
  const auto records = renderer.pipeline_cache.Missing();
  for (size_t i = 0; pipelines && i < records.size() && i < capacity; ++i) {
    pipelines[i].name = records[i].name;
    pipelines[i].vs_key = records[i].vs_key;
    pipelines[i].ps_key = records[i].ps_key;
    pipelines[i].geometry = records[i].geometry;
    std::memcpy(pipelines[i].setup, &records[i].desc, sizeof(records[i].desc));
  }
  return uint32_t(records.size());
}
extern "C" bool IronManPlanPipeline(IronManPipeline *pipeline, const IronManPipelineState *state) {
  renderer.PlanPipeline(*pipeline, *state);
  return !renderer.pipeline_cache.Has(pipeline->name);
}
extern "C" bool IronManMakePipeline(const IronManPipeline *pipeline, const uint8_t *vertex,
                                    size_t vertex_size, const uint8_t *pixel, size_t pixel_size) {
  try {
    return renderer.MakePipeline(*pipeline, {vertex, vertex_size}, {pixel, pixel_size});
  } catch (const std::exception &) {
    return false;
  }
}
extern "C" bool IronManPrepared(uint64_t key) {
  return renderer.pipeline_cache.Marked(Mix(key, renderer.SamplesToCome()));
}
extern "C" void IronManSetPrepared(uint64_t key) {
  renderer.pipeline_cache.Mark(Mix(key, renderer.SamplesToCome()));
}
extern "C" void IronManShowProgress(uint32_t done, uint32_t total) {
  if (total)
    renderer.progress_window.Show(renderer.output_window, done, total);
  else
    renderer.progress_window.Close();
  // Windows says that a window does not respond where its thread never looks for messages. They
  // stay where they are for later.
  MSG message;
  PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
}
extern "C" void IronManPipelinesMade() { renderer.pipeline_cache.Flush(); }
extern "C" void IronManKeepShader(uint64_t key, const uint8_t *data, size_t size) {
  try {
    renderer.pipeline_cache.KeepShader(key, data, size);
  } catch (const std::exception &) {
    // It is then not made ahead the next time.
  }
}
extern "C" size_t IronManKeptShader(uint64_t key, uint8_t *data, size_t capacity) {
  const auto bytes = renderer.pipeline_cache.KeptShader(key);
  if (data && bytes.size() <= capacity)
    std::memcpy(data, bytes.data(), bytes.size());
  return bytes.size();
}
extern "C" void IronManShutdown() {
  try {
    renderer.Shutdown();
  } catch (const std::exception &e) {
    std::fprintf(stderr, "NATIVE_FATAL shutdown: %s\n", e.what());
  }
}
extern "C" void IronManPresent(uint32_t address, uint32_t, uint32_t,
                              const uint32_t *gamma) {
  try {
    renderer.Present(address, gamma);
  } catch (const std::exception &e) {
    renderer.Fail("present", e.what(), renderer.frame, renderer.guest_draws);
  }
}
extern "C" bool IronManHudAliasProbeEnabled() {
  return g_hud_alias_probe_log.file.is_open();
}
extern "C" void IronManHudAliasProbeRecord(const NativeHudAliasProbe *probe) {
  if (!probe)
    return;
  g_hud_alias_probe_log.Record(renderer.frame, renderer.guest_draws, *probe);
}
extern "C" void
IronManHudAliasCoverageRecord(const NativeHudAliasCoverage *coverage) {
  if (!coverage)
    return;
  g_hud_alias_probe_log.RecordCoverage(renderer.frame, renderer.guest_draws,
                                       *coverage);
}
extern "C" bool IronManHud03ProbeEnabled() {
  return g_hud03_probe_log.file.is_open();
}
extern "C" bool IronManHud03AliasClearEnabled() {
  return renderer.hud03_alias_clear;
}
extern "C" bool IronManHud03RadarReadbackEnabled() {
  return renderer.hud03_radar_readback;
}
extern "C" void IronManHud03ClearProbeRecord(
    const NativeHud03ClearProbe *probe) {
  if (!probe)
    return;
  g_hud03_probe_log.RecordClear(renderer.frame, renderer.guest_draws, *probe);
}
extern "C" void IronManDraw(const NativeIronManDraw *draw) {
  if (renderer_failed.load(std::memory_order_acquire))
    return;
  try {
    renderer.Add(*draw);
  } catch (const GeometryArenaExhausted &e) {
    // One object missing for a frame, not the end of the game.
    if (renderer.geometry_test)
      renderer.Fail("draw", e.what(), renderer.frame, renderer.guest_draws);
    else if (++renderer.skipped[1]; !renderer.geometry_skips++)
      std::fprintf(stderr, "NATIVE_GEOMETRY_FULL frame=%llu: %s\n",
                   static_cast<unsigned long long>(renderer.frame), e.what());
  } catch (const std::exception &e) {
    std::fprintf(stderr, "NATIVE_FATAL draw: %s\n", e.what());
    ++renderer.skipped[1];
  }
}
extern "C" uint32_t IronManRepeatDraw(const NativeIronManDraw *draw,
                                      const IronManDrawInfo *info, uint32_t textures) {
  if (renderer_failed.load(std::memory_order_acquire) || !renderer.repeat_possible)
    return 1;
  uint32_t result = 1;
  try {
    ++renderer.guest_draws;
    result = renderer.Repeat(*draw, textures);
    if (!result) {
      renderer.indexed_draws += info->indexed;
      ++renderer.primitive_counts[info->primitive];
      return 0;
    }
  } catch (const std::exception &e) {
    std::fprintf(stderr, "NATIVE_FATAL repeated draw: %s\n", e.what());
  }
  // The whole draw counts itself.
  --renderer.guest_draws;
  renderer.repeat_possible = false;
  return result;
}
extern "C" bool IronManResolve(const NativeIronManResolve *request) {
  if (renderer_failed.load(std::memory_order_acquire))
    return false;
  try {
    return renderer.Resolve(*request);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "NATIVE_FATAL resolve: %s\n", e.what());
    return false;
  }
}
extern "C" void IronManPreparationTime(double ms, double translation) {
  renderer.prepare_ms += ms;
  renderer.translation_ms += translation;
}
extern "C" void IronManCpuWait(bool entering) {
  if (entering)
    renderer.idle_start = Clock::now();
  else if (renderer.idle_start != Clock::time_point{}) {
    renderer.idle_ms += std::chrono::duration<double, std::milli>(
                            Clock::now() - renderer.idle_start)
                            .count();
    renderer.idle_start = {};
  }
}
extern "C" void IronManGuestTiming(uint32_t address, double ms) {
  unsigned i = address == 0x822EDB20   ? 0
               : address == 0x822EE610 ? 1
               : address == 0x82326948 ? 2
               : address == 0x82551218 ? 4
                                       : 3;
  guest_micros[i].fetch_add(uint64_t(ms * 1000), std::memory_order_relaxed);
  guest_calls[i].fetch_add(1, std::memory_order_relaxed);
}
extern "C" bool IronManManualTelemetryActive() {
  return manual_telemetry.Active();
}
extern "C" void IronManManualCall(uint32_t site, uint32_t target,
                                 uint32_t object, uint32_t depth, double ms) {
  manual_telemetry.Call(site, target, object, depth, ms);
}
extern "C" void IronManManualPhysicsGuard(uint32_t pc, float requested,
                                         float safe) {
  manual_telemetry.PhysicsGuard(pc, requested, safe);
}
IronManGuestScope::IronManGuestScope(uint32_t pc)
    : address(pc), start(uint64_t(Clock::now().time_since_epoch().count())),
      cpu_start(ThreadCpuMs()) {}
IronManGuestScope::~IronManGuestScope() {
  const unsigned i = address == 0x822EDB20   ? 0
                     : address == 0x822EE610 ? 1
                     : address == 0x82326948 ? 2
                     : address == 0x82551218 ? 4
                                             : 3;
  guest_cpu_micros[i].fetch_add(
      uint64_t(std::max(0.0, ThreadCpuMs() - cpu_start) * 1000),
      std::memory_order_relaxed);
  IronManGuestTiming(
      address,
      std::chrono::duration<double, std::milli>(
          Clock::duration(Clock::now().time_since_epoch().count() - start))
          .count());
}
extern "C" void IronManAttachWriteWatch(IPhysicalWriteWatch *watch) {
  texture_watch.watch = watch;
  texture_watch.registration = watch->AddWriteListener(texture_watch);
}
extern "C" void IronManSkip(uint32_t reason) {
  if (reason < 8)
    ++renderer.skipped[reason];
  if (renderer.AuditFrame())
    renderer.audit_log << "{\"event\":\"skip\",\"frame\":" << renderer.frame
                       << ",\"packet\":" << renderer.guest_draws
                       << ",\"reason\":" << reason << "}\n";
}
extern "C" void IronManObserveDraw(const IronManDrawInfo *info, const uint32_t *r,
                                  const uint8_t *, uint32_t) {
  ++renderer.guest_draws;
  renderer.indexed_draws += info->indexed;
  ++renderer.primitive_counts[info->primitive];
  if (renderer.AuditFrame() || renderer.CaptureWindow()) {
    auto value = [&](xenos::Register index) { return r[uint32_t(index)]; };
    renderer.audit_log
        << "{\"event\":\"begin\",\"frame\":" << renderer.frame
        << ",\"packet\":" << renderer.guest_draws
        << ",\"primitive\":" << info->primitive
        << ",\"indices\":" << info->indices << ",\"indexed\":" << info->indexed
        << ",\"vs\":" << info->vs_hash << ",\"ps\":" << info->ps_hash
        << ",\"vertex_bindings\":" << info->vertex_bindings
        << ",\"memexport\":" << info->memexport
        << ",\"raster\":" << value(xenos::Register::PA_SU_SC_MODE_CNTL)
        << ",\"depth\":" << value(xenos::Register::RB_DEPTHCONTROL)
        << ",\"depth_info\":" << value(xenos::Register::RB_DEPTH_INFO)
        << ",\"color_info\":" << value(xenos::Register::RB_COLOR_INFO)
        << ",\"surface\":" << value(xenos::Register::RB_SURFACE_INFO)
        << ",\"color_mask\":" << value(xenos::Register::RB_COLOR_MASK)
        << ",\"blend\":" << value(xenos::Register::RB_BLENDCONTROL0)
        << ",\"alpha_control\":" << value(xenos::Register::RB_COLORCONTROL)
        << ",\"vte\":" << value(xenos::Register::PA_CL_VTE_CNTL)
        << ",\"clip\":" << value(xenos::Register::PA_CL_CLIP_CNTL)
        << ",\"window_offset\":" << value(xenos::Register::PA_SC_WINDOW_OFFSET)
        << ",\"viewport_raw\":[";
    for (unsigned i = 0; i < 6; ++i) {
      if (i)
        renderer.audit_log << ',';
      renderer.audit_log
          << r[uint32_t(xenos::Register::PA_CL_VPORT_XSCALE) + i];
    }
    renderer.audit_log << "]}\n";
  }
}
extern "C" void IronManResource(uint32_t kind, uint32_t slot, uint32_t address,
                               const uint32_t *desc, uint32_t words,
                               const uint8_t *, uint32_t bytes) {
  auto key = Mix(Mix(kind, address), Hash(desc, words * 4));
  if (kind == 1)
    renderer.frame_buffers.insert(key);
  if (kind == 2)
    renderer.texture_views.insert(key);
  if (renderer.AuditFrame() && kind == 1) {
    renderer.audit_log << "{\"event\":\"vertex_binding\",\"frame\":"
                       << renderer.frame
                       << ",\"packet\":" << renderer.guest_draws
                       << ",\"slot\":" << slot << ",\"address\":" << address
                       << ",\"descriptor\":[";
    for (unsigned i = 0; i < words; ++i) {
      if (i)
        renderer.audit_log << ',';
      renderer.audit_log << desc[i];
    }
    renderer.audit_log << "]}\n";
  }
  if (renderer.observed.insert(key).second) {
    renderer.resources << "{\"kind\":" << kind << ",\"slot\":" << slot
                       << ",\"address\":" << address << ",\"descriptor\":[";
    for (unsigned i = 0; i < words; ++i) {
      if (i)
        renderer.resources << ',';
      renderer.resources << desc[i];
    }
    renderer.resources << "],\"snapshot_bytes_available\":" << bytes << "}\n";
  }
}
extern "C" void IronManHook(uint32_t address, const uint32_t *args, uint32_t lr,
                            const uint8_t *payload, uint32_t payload_bytes) {
  if (renderer.camera_probe && payload && payload_bytes &&
      (address == 0x82327460 || address == 0x82327540)) {
    std::lock_guard lock(hook_mutex);
    renderer.camera_constants << renderer.frame << ',' << address << ','
                               << payload_bytes << ',';
    const uint32_t count = std::min<uint32_t>(payload_bytes / 4, 32);
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t bits;
      std::memcpy(&bits, payload + i * 4, sizeof(bits));
      renderer.camera_constants << (i ? ";" : "") << std::byteswap(bits);
    }
    renderer.camera_constants << '\n';
  }
  for (unsigned i = 0; i < 20; ++i)
    if (hooks[i] == address) {
      if (hook_counts[i].fetch_add(1) < 2) {
        std::lock_guard lock(hook_mutex);
        if (renderer.initialized) {
          renderer.hook_log << "{\"pc\":" << address << ",\"lr\":" << lr
                            << ",\"r3\":" << args[0] << "}\n";
        }
      }
      break;
    }
}

extern "C" void IronManCpuMetric(uint32_t stage, double ms) {
  if (stage < renderer.cpu_metrics.size())
    renderer.cpu_metrics[stage] += ms;
}
extern "C" bool IronManMetadataEnabled() {
  return renderer.metadata || renderer.AuditFrame();
}
