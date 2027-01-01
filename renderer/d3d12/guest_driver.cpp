#include <rex/hash.h>
#include <rex/logging/log_category.h>
#include <rex/memory.h>
#include <rex/platform/process.h>
#include <rex/xenos/format.h>
#include <rex/xenos/register.h>

#include <algorithm>
#include <atomic>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <thread>

#include <imgui.h>
#include <rex/settings_registry.h>

#include "bridge.h"
#include "gpu/xenos/command_processor.h"
#include "gpu/xenos/diagnostic_timing.h"
#include "gpu/xenos/host/fixed_point.h"
#include "ironman_graphics_driver.h"
#include "xenos/physical_memory.h"
#include "xenos/shader/shader.h"
#include "glow.h"
#include "gpu_draw.h"
#include "index_range.h"
#include "repeated_draw.h"
#include "shader_library.h"
#include "shader_constants.h"
#include "uniform_depth_shader.h"

namespace rex::gpu::null {
namespace {
// One of Settings > Ray Tracing.
std::atomic<bool> rays_on{false};
std::atomic<bool> unlit_on{false};  // Settings > Ray Tracing > Path Tracing.
std::atomic<bool> glows_on{false};  // Settings > Graphics > Enhanced Lighting.
// Of the constants that bend an object: terrainMorph in c63, instanceParams in c91,
// terrainScale in c95 and the bones from c110. 0 if its shader has none of them.
template <class Bitmap> uint64_t ShapeKey(const Bitmap &used, const xenos::RegisterFile &registers) {
  const uint64_t wanted[4] = {1ull << 63, 1ull << 27 | 1ull << 31 | ~0ull << 46, ~0ull,
                              ~0ull >> 2};
  const auto base = uint32_t(xenos::Register::SHADER_CONSTANT_000_X);
  uint64_t key = 0;
  for (uint32_t word = 0; word < 4; ++word)
    for (uint64_t left = used[word] & wanted[word]; left;) {
      const uint32_t first = uint32_t(std::countr_zero(left));
      const uint32_t count = uint32_t(std::countr_one(left >> first));
      key = (key ^ HashXXH3(std::span<const uint8_t>(
                       reinterpret_cast<const uint8_t *>(
                           &registers.values[base + (word * 64 + first) * 4]),
                       size_t(count) * 16))) *
                0x9e3779b97f4a7c15ull +
            1;
      left = first + count >= 64 ? 0 : left >> (first + count) << (first + count);
    }
  return key;
}
struct CaptureShader final : DXBCShader {
  using DXBCShader::DXBCShader;
  const auto &Bindings() const { return vertex_bindings_; }
  bool IsDepthPositionPassthrough() {
    if (!depth_position_passthrough)
      depth_position_passthrough = ironman::edram::IsPositionPassthrough(GetUcodeDisassembly());
    return *depth_position_passthrough;
  }
  std::optional<bool> depth_position_passthrough;
};
// A name for a shader of the title in the form that a draw needs.
uint64_t ShaderKey(uint64_t hash, uint64_t modification) {
  return hash ^ (modification * 0x9e3779b97f4a7c15ull);
}
// The translator of all shaders, so that those made ahead are the same.
struct GuestTranslator : DXBCShaderTranslator {
  explicit GuestTranslator(const XenosSettings &settings)
      : DXBCShaderTranslator(
            settings, kOptions, GraphicsProvider::GPUVendorID::kNvidia, false, false, true, true,
            // Keeps the title's pixel coordinates in guest pixels at any size. With a factor over
            // 1 the shaders have code for that, and Prepare-Runtime lets it read the real ones.
            2, 2) {}
  static inline const DXBCOptions kOptions{};
};

// A shader as the folder `known` has it, see pipeline_cache.h: this and the microcode.
struct KeptShader {
  uint64_t modification = 0, hash = 0;
  uint32_t vertex = 0, words = 0;
};
void KeepShader(const Shader &shader, uint64_t modification) {
  const auto &code = shader.GetUcodeData();
  const KeptShader kept{modification, shader.GetUcodeDataHash(),
                        shader.GetType() == xenos::ShaderType::kVertex, uint32_t(code.size())};
  std::vector<uint8_t> bytes(sizeof(kept) + code.size() * 4);
  std::memcpy(bytes.data(), &kept, sizeof(kept));
  std::memcpy(bytes.data() + sizeof(kept), code.data(), code.size() * 4);
  IronManKeepShader(ShaderKey(kept.hash, modification), bytes.data(), bytes.size());
}
// One that is to be translated.
struct PlannedShader {
  std::vector<u32> code;  // As this computer has its numbers.
  uint64_t hash = 0, modification = 0;
  bool vertex = false;
  uint64_t Key() const { return ShaderKey(hash, modification); }
};
bool ReadKept(uint64_t key, PlannedShader &to) {
  std::vector<uint8_t> bytes(IronManKeptShader(key, nullptr, 0));
  KeptShader kept;
  if (bytes.size() <= sizeof(kept) ||
      IronManKeptShader(key, bytes.data(), bytes.size()) != bytes.size())
    return false;
  std::memcpy(&kept, bytes.data(), sizeof(kept));
  if (bytes.size() != sizeof(kept) + size_t(kept.words) * 4)
    return false;
  to.code.resize(kept.words);
  std::memcpy(to.code.data(), bytes.data() + sizeof(kept), size_t(kept.words) * 4);
  to.hash = kept.hash;
  to.modification = kept.modification;
  to.vertex = kept.vertex != 0;
  return to.Key() == key;
}
std::vector<uint8_t> ReadStart(const std::filesystem::path &path, size_t most) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  std::vector<uint8_t> bytes;
  if (!file || file.tellg() <= 0)
    return bytes;
  bytes.resize(std::min(most, size_t(file.tellg())));
  file.seekg(0);
  if (!file.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size())))
    bytes.clear();
  return bytes;
}
// Makes the pipelines of all levels before the first frame. Otherwise each costs a pause of up to
// a fifth of a second where something is first drawn with it. What the title drew with in earlier
// runs is known. The rest comes from its packages, with a guess at how it will draw. All of it
// stays on disk, so this has nothing to do from the second start on.
void PrepareShaders(const XenosSettings &settings) {
  const auto option = rex::platform::GetEnvironmentValue("IRONMAN_PREPARE_SHADERS");
  if (option && *option == "0")
    return;
  using Clock = std::chrono::steady_clock;
  const auto start = Clock::now();
  struct Job {
    IronManPipeline pipeline;
    std::shared_ptr<const PlannedShader> vertex, pixel;
  };
  std::vector<Job> jobs;
  std::unordered_set<uint64_t> planned;
  std::vector<IronManPipeline> missing(IronManMissingPipelines(nullptr, 0));
  missing.resize(std::min(missing.size(),
                          size_t(IronManMissingPipelines(missing.data(), uint32_t(missing.size())))));
  size_t unknown = 0;
  for (const auto &pipeline : missing) {
    auto vertex = std::make_shared<PlannedShader>(), pixel = std::make_shared<PlannedShader>();
    if (!ReadKept(pipeline.vs_key, *vertex) || !vertex->vertex ||
        (pipeline.ps_key && (!ReadKept(pipeline.ps_key, *pixel) || pixel->vertex))) {
      ++unknown;
      continue;
    }
    if (!pipeline.ps_key)
      pixel.reset();
    planned.insert(pipeline.name);
    jobs.push_back({pipeline, std::move(vertex), std::move(pixel)});
  }
  const size_t remembered = jobs.size();
  const auto game = rex::platform::GetEnvironmentValue("IRONMAN_GAME_FILES");
  uint64_t files = 0;
  bool complete = false;
  if (game && !game->empty()) {
    const std::filesystem::path folder(
        std::u8string(reinterpret_cast<const char8_t *>(game->data()), game->size()));
    std::error_code error;
    const auto library = folder / "Shaders.pkg";
    const auto size = std::filesystem::file_size(library, error);
    if (!error) {
      files = (uint64_t(size) * 31 +
               uint64_t(std::filesystem::last_write_time(library, error).time_since_epoch().count())) *
                  31 + 1;  // The last is the version of StatesOf.
      if (!IronManPrepared(files)) {
        const auto shaders = ironman::d3d12::ReadShaderLibrary(ReadStart(library, 64 << 20));
        std::unordered_set<std::string> names;
        for (std::filesystem::directory_iterator entry(folder, error), end;
             !error && entry != end; entry.increment(error))
          if (entry->path().extension() == ".pkg" && entry->path().filename() != "Shaders.pkg") {
            const auto bytes = ReadStart(entry->path(), ironman::d3d12::kPackageNames);
            ironman::d3d12::FindShaderNames(
                {reinterpret_cast<const char *>(bytes.data()), bytes.size()}, names);
          }
        complete = !shaders.empty();
        const GuestTranslator translator(settings);
        for (const auto &shader : shaders) {
          if (shader.vertex.empty() || shader.pixel.empty() ||
              (!names.contains(shader.name) && !ironman::d3d12::AlwaysUsed(shader.name)))
            continue;
          const auto plan = [&](const std::vector<uint8_t> &code, bool vertex, uint32_t registers) {
            auto to = std::make_shared<PlannedShader>();
            to->hash = HashXXH3(std::span<const uint8_t>(code));
            to->vertex = vertex;
            CaptureShader analyzed(vertex ? xenos::ShaderType::kVertex : xenos::ShaderType::kPixel,
                                   to->hash, reinterpret_cast<const u32 *>(code.data()),
                                   code.size() / 4);
            string::StringBuffer text;
            analyzed.AnalyzeUcode(text, "", false);
            to->code = analyzed.GetUcodeData();
            const u32 used = analyzed.GetDynamicAddressableRegisterCount(registers);
            to->modification = vertex ? translator.GetDefaultVertexShaderModification(used)
                                      : translator.GetDefaultPixelShaderModification(used);
            return to;
          };
          const auto vertex = plan(shader.vertex, true, shader.vertex_registers);
          const auto pixel = plan(shader.pixel, false, shader.pixel_registers);
          if (shader.pixel_place != UINT32_MAX) {
            DXBCShaderTranslator::Modification modification(pixel->modification);
            modification.pixel.param_gen_enable = shader.pixel_place < 16;
            modification.pixel.param_gen_interpolator =
                shader.pixel_place < 16 ? shader.pixel_place : 0;
            pixel->modification = modification.value;
          }
          for (const auto &state : ironman::d3d12::StatesOf(shader.name)) {
            auto own = pixel;
            if (state.full_size) {
              own = std::make_shared<PlannedShader>(*pixel);
              own->modification |= uint64_t(1) << 63;
            }
            Job job{{}, vertex, own};
            job.pipeline.vs_key = vertex->Key();
            job.pipeline.ps_key = own->Key();
            IronManPipelineState setup;
            setup.blend = uint32_t(state.blend);
            setup.mask = state.mask;
            setup.cull_back = state.cull_back;
            setup.counter_clockwise = state.counter_clockwise;
            setup.depth_test = state.depth_test;
            setup.depth_write = state.depth_write;
            setup.depth_target = state.depth_target;
            setup.not_twice = state.not_twice;
            if (IronManPlanPipeline(&job.pipeline, &setup) &&
                planned.insert(job.pipeline.name).second)
              jobs.push_back(std::move(job));
          }
        }
      }
    }
  }
  if (jobs.empty()) {
    if (complete)
      IronManSetPrepared(files);
    return;
  }
  std::atomic<uint32_t> next{0}, done{0}, failed{0};
  const auto work = [&] {
    try {
      GuestTranslator translator(settings);
      string::StringBuffer text;
      for (uint32_t i; (i = next.fetch_add(1)) < jobs.size(); ++done) {
        const Job &job = jobs[i];
        try {
          const auto translate = [&](const PlannedShader &from) {
            CaptureShader shader(
                from.vertex ? xenos::ShaderType::kVertex : xenos::ShaderType::kPixel, from.hash,
                from.code.data(), from.code.size(), std::endian::native);
            shader.AnalyzeUcode(text, "", false);
            auto *translation = shader.GetOrCreateTranslation(from.modification);
            translator.TranslateAnalyzedShader(*translation);
            translation->MarkTranslated();
            return translation->IsValid() ? translation->GetTranslatedBinary()
                                          : std::vector<uint8_t>{};
          };
          const auto vertex = translate(*job.vertex);
          const auto pixel = job.pixel ? translate(*job.pixel) : std::vector<uint8_t>{};
          if (vertex.empty() || (job.pixel && pixel.empty()) ||
              !IronManMakePipeline(&job.pipeline, vertex.data(), vertex.size(),
                                   pixel.empty() ? nullptr : pixel.data(), pixel.size()))
            ++failed;
        } catch (const std::exception &) {
          ++failed;
        }
      }
    } catch (const std::exception &) {
      // The others do its part.
    }
  };
  {
    std::vector<std::jthread> threads;
    const size_t count = std::clamp<size_t>(std::thread::hardware_concurrency(), 2, 17) - 1;
    for (size_t i = 0; i < std::min(count, jobs.size()); ++i)
      threads.emplace_back(work);
    std::atomic<bool> over{false};
    std::jthread waiting([&] {
      for (auto &thread : threads)
        thread.join();
      over = true;
    });
    while (!over) {
      // A few are done before one could read it.
      if (jobs.size() > 8)
        IronManShowProgress(done, uint32_t(jobs.size()));
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }
  IronManPipelinesMade();
  if (complete)
    IronManSetPrepared(files);
  IronManShowProgress(0, 0);
  REXGPU_INFO("IRONMAN_SHADERS made={} failed={} of_earlier_runs={} without_shader={} seconds={:.2f}",
              jobs.size() - failed, failed.load(), remembered, unknown,
              std::chrono::duration<double>(Clock::now() - start).count());
}
class CaptureProcessor final : public CommandProcessor {
public:
  CaptureProcessor(XenosGraphicsDriverBase *g, const TitleInfo &t,
                   IPhysicalMemory &m, IPhysicalWriteWatch &w,
                   IGuestInterrupts &i)
      : CommandProcessor(g, t, m, w, i) {}
  // Shader and fetch constants are most of what the title writes, and nothing
  // acts on them. They are taken as a block, not one register at a time.
  void WriteRegistersFromMem(u32 start_index, u32 *base,
                             u32 num_registers) override {
    constexpr u32 kFirst = 0x4000, kEnd = 0x48C0;
    if (start_index < kFirst || start_index > kEnd ||
        num_registers > kEnd - start_index) {
      CommandProcessor::WriteRegistersFromMem(start_index, base, num_registers);
      return;
    }
    for (u32 i = std::max(start_index, 0x4800u); i < start_index + num_registers; ++i)
      if (register_file_->values[i] != memory::load<be_u32>(base + (i - start_index)))
        last_draw_.Changes(i);
    memory::copy_and_swap_32_unaligned(&register_file_->values[start_index],
                                       base, num_registers);
  }
  void WriteRegister(u32 index, u32 value) override {
    if (index < xenos::RegisterFile::kRegisterCount &&
        register_file_->values[index] != value)
      last_draw_.Changes(index);
    CommandProcessor::WriteRegister(index, value);
  }
  void IssueSwap(u32 address, u32 w, u32 h) override {
    diagnostic::Report();
    if ((++swap_count_ % 300) == 0) {
      const auto *gamma = GetGammaRamp256EntryTable();
      REXGPU_INFO(
          "IRONMAN_GAMMA ramp_r=0:{},64:{},128:{},192:{},255:{}",
          uint32_t(gamma[0].color_10_red), uint32_t(gamma[64].color_10_red),
          uint32_t(gamma[128].color_10_red), uint32_t(gamma[192].color_10_red),
          uint32_t(gamma[255].color_10_red));
    }
    const auto fetch = register_file_->GetTextureFetch(0);
    IronManPresent(
        fetch.type == xenos::FetchConstantType::kTexture
            ? uint32_t(fetch.base_address << 12)
            : address & 0x1fffffff,
        w, h, reinterpret_cast<const uint32_t *>(GetGammaRamp256EntryTable()));
  }

protected:
  // Upstream v0.13.0 calls these for the command ring stall and for every
  // unmatched WAIT_REG_MEM poll, and reports what is being polled.
  //
  // A memory wait polls guest RAM. The upstream contract lets a backend that
  // defers command buffer submission commit and converge the polled dword at
  // this point, because otherwise a value the GPU has not written yet stays
  // invisible. The capture path needs no such action: the native renderer
  // publishes the polled guest dword through the normal resource and
  // write-watch path, and the SDK's poll loop re-reads guest memory on every
  // back-off, so the value converges as soon as the renderer writes it. There
  // is no deferred command buffer inside this frontend to flush, and flushing
  // one would change the frame the capture records.
  //
  // The host-side bracket is unchanged: it measures the time the command
  // processor spends blocked in a GPU wait. The details are forwarded so the
  // base contract stays honoured.
  void PrepareForWait(bool is_memory, u32 address, u32 attempt) override {
    IronManCpuWait(true);
    CommandProcessor::PrepareForWait(is_memory, address, attempt);
  }
  void ReturnFromWait(bool is_memory, u32 address, u32 attempt) override {
    CommandProcessor::ReturnFromWait(is_memory, address, attempt);
    IronManCpuWait(false);
  }
  bool SetupContext() override {
    IronManAttachWriteWatch(&write_watch_);
    REXGPU_INFO("IRONMAN_NATIVE_RENDERER PM4/fence frontend only; Xenos ROV, EDRAM GPU "
                "storage and ROV shader "
                "pipelines "
                "DISABLED");
    return true;
  }
  void ShutdownContext() override {
    IronManShutdown();
    shaders_.clear();
  }
  Shader *LoadShader(xenos::ShaderType type, u32, const u32 *code,
                     u32 count) override {
    // Stable microcode identity; hash the original guest-endian bytes like the
    // SDK.
    const u64 hash = HashXXH3(std::span<const u8>(
        reinterpret_cast<const u8 *>(code), size_t(count) * 4));
    auto [it, inserted] = shaders_.try_emplace(hash);
    if (inserted)
      it->second = std::make_unique<CaptureShader>(type, hash, code, count);
    return it->second.get();
  }
  bool IssueCopy() override {
    NativeIronManResolve resolve{};
    auto &request = resolve.request;
    const auto &regs = *register_file_;
    const auto fetch = regs.GetVertexFetch(0);
    const auto *positions = GetPhysicalForRead<float>(
        physical_memory_, uint32_t(fetch.address << 2), 24);
    if (positions) {
      float x = INFINITY, y = INFINITY;
      for (unsigned i = 0; i < 3; ++i) {
        x = std::min(x, xenos::GPUSwap(positions[i * 2], fetch.endian));
        y = std::min(y, xenos::GPUSwap(positions[i * 2 + 1], fetch.endian));
      }
      const float half = regs.Get<xenos::reg::PA_SU_VTX_CNTL>().pix_center ==
                                 xenos::PixelCenter::kD3DZero
                             ? 0.5f
                             : 0;
      int32_t sx = (FloatToD3D11Fixed16p8(x + half) + 127) >> 8,
              sy = (FloatToD3D11Fixed16p8(y + half) + 127) >> 8;
      if (regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>().vtx_window_offset_enable) {
        const auto offset = regs.Get<xenos::reg::PA_SC_WINDOW_OFFSET>();
        sx += offset.window_x_offset;
        sy += offset.window_y_offset;
      }
      draw_state::Scissor scissor;
      draw_state::GetScissor(regs, scissor, false);
      resolve.source_x =
          uint32_t(std::max(sx, int32_t(scissor.offset[0]))) & ~7u;
      resolve.source_y =
          uint32_t(std::max(sy, int32_t(scissor.offset[1]))) & ~7u;
    }
    resolve.pitch = regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch;
    resolve.dest_base =
        regs.values[uint32_t(xenos::Register::RB_COPY_DEST_BASE)] & 0x1fffffff;
    const auto dest = regs.Get<xenos::reg::RB_COPY_DEST_PITCH>();
    resolve.dest_width = dest.copy_dest_pitch;
    resolve.dest_height = dest.copy_dest_height;
    if (!draw_state::GetResolveInfo(settings_, *register_file_,
                                    physical_memory_, 1, 1, false, false,
                                    request) ||
        !IronManResolve(&resolve))
      IronManSkip(5);
    return true;
  }
  bool IssueDraw(xenos::PrimitiveType primitive, u32 count, IndexBuffer *ib,
                 bool major) override {
    IronManCpuScope profile(0, IronManCpuScope::Sampled{});
    const auto &regs = *register_file_;
    // Diagnostic: log all draw calls when IRONMAN_GUEST_MATERIAL_SCALE is set.
    static const float guest_material_scale_dbg = [] {
      const auto value =
          rex::platform::GetEnvironmentValue("IRONMAN_GUEST_MATERIAL_SCALE")
              .value_or("");
      if (value.empty())
        return 1.0f;
      const float scale = std::strtof(value.c_str(), nullptr);
      return std::isfinite(scale) ? std::clamp(scale, 0.1f, 2.0f) : 1.0f;
    }();
    if (guest_material_scale_dbg != 1.0f) {
      auto *vs = static_cast<CaptureShader *>(active_vertex_shader_);
      auto *ps = static_cast<CaptureShader *>(active_pixel_shader_);
      const auto main_color_info = regs.Get<xenos::reg::RB_COLOR_INFO>();
      const auto main_surface_info = regs.Get<xenos::reg::RB_SURFACE_INFO>();
      REXGPU_INFO("IRONMAN_DRAW_CALL vs_hash={} ps_hash={} color_base={} color_format={} pitch={} edram_mode={}",
                  vs ? vs->GetUcodeDataHash() : 0,
                  ps ? ps->GetUcodeDataHash() : 0,
                  main_color_info.color_base,
                  uint32_t(main_color_info.color_format),
                  main_surface_info.surface_pitch,
                  uint32_t(regs.Get<xenos::reg::RB_MODECONTROL>().edram_mode));
    }
    if (regs.Get<xenos::reg::RB_MODECONTROL>().edram_mode ==
        xenos::EDRAMMode::kCopy) {
      profile.Exact(6);
      const auto copy_start =
          std::to_underlying(xenos::Register::RB_COPY_CONTROL);
      IronManResource(6, 0, 0, &regs.values[copy_start], 16, nullptr, 0);
      return IssueCopy();
    }
    auto *vs = static_cast<CaptureShader *>(active_vertex_shader_);
    auto *ps = static_cast<CaptureShader *>(active_pixel_shader_);
    const ironman::d3d12::DrawRequest request{
        vs, ps, uint32_t(primitive), count, major, ib != nullptr,
        ib ? ib->guest_base : 0, ib ? uint32_t(ib->format) : 0,
        ib ? uint32_t(ib->endianness) : 0, ib ? uint64_t(ib->length) : 0};
    uint32_t textures = 0;
    if (last_draw_.Same(request, regs.values, textures)) {
      auto &draw = scratch_draw_;
      ironman::d3d12::PackShaderConstants(
          regs, &last_vs_->GetConstantRegisterMap(), xenos::ShaderType::kVertex,
          draw.vs_constants);
      SetGrassFade(*last_vs_, regs, draw.vs_constants);
      ironman::d3d12::PackShaderConstants(
          regs, last_ps_ ? &last_ps_->GetConstantRegisterMap() : nullptr,
          xenos::ShaderType::kPixel, draw.ps_constants);
      if (textures)
        for (auto &texture : draw.textures) {
          const uint32_t slot = texture.binding.fetch_constant;
          if (!(textures >> slot & 1)) continue;
          texture = PrepareTexture(DXBCShader::TextureBinding(texture.binding));
          const uint32_t shift = (slot % 4) * 8;
          auto &signs = draw.system.texture_swizzled_signs[slot / 4];
          signs = (signs & ~(0xFFu << shift)) | uint32_t(texture.swizzled_signs) << shift;
        }
      if (!IronManRepeatDraw(&draw, &last_info_, textures)) {
        if (textures) last_draw_.TakeTextures(textures, regs.values);
        return true;
      }
    }
    last_draw_.Forget();
    if (vs)
      vs->AnalyzeUcode(disassembly_, "");
    if (ps)
      ps->AnalyzeUcode(disassembly_, "");
    IronManDrawInfo info{};
    info.primitive = u32(primitive);
    info.indices = count;
    info.indexed = ib != nullptr;
    info.vs_hash = vs ? vs->GetUcodeDataHash() : 0;
    info.ps_hash = ps ? ps->GetUcodeDataHash() : 0;
    info.vertex_bindings = vs ? u32(vs->Bindings().size()) : 0;
    info.textures = (vs ? u32(vs->GetTextureBindings().size()) : 0) +
                    (ps ? u32(ps->GetTextureBindings().size()) : 0);
    info.memexport = (vs && vs->GetMemExportEMWritten()) ||
                     (ps && ps->GetMemExportEMWritten());
    // The metadata recorder consumes descriptors, not snapshot payloads.
    // Execution validates/reads the complete buffers below.
    IronManObserveDraw(&info, regs.values, nullptr, 0);
    static const std::filesystem::path guest_shader_dump_dir = [] {
      if (rex::platform::GetEnvironmentValue("IRONMAN_GUEST_SHADER_DUMP")
              .value_or("") != "1")
        return std::filesystem::path{};
      const auto output =
          rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_OUTPUT")
              .value_or("");
      if (output.empty())
        return std::filesystem::path{};
      const auto dir = std::filesystem::path(output) / "guest-shaders";
      std::error_code error;
      std::filesystem::create_directories(dir, error);
      return error ? std::filesystem::path{} : dir;
    }();
    const auto main_color_info = regs.Get<xenos::reg::RB_COLOR_INFO>();
    const auto main_surface_info = regs.Get<xenos::reg::RB_SURFACE_INFO>();
    bool is_main_scene_rt = (main_color_info.color_base == 0 &&
        main_color_info.color_format ==
            xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
        main_surface_info.surface_pitch == 1360) ||
        (main_color_info.color_base == 720 &&
        main_color_info.color_format ==
            xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
        main_surface_info.surface_pitch == 1280);
    if (!guest_shader_dump_dir.empty() && is_main_scene_rt) {
      static std::unordered_set<uint64_t> dumped_guest_shaders;
      for (auto *shader : {vs, ps}) {
        if (!shader)
          continue;
        const bool vertex_shader = shader == vs;
        const uint64_t hash = shader->GetUcodeDataHash();
        const uint64_t key = hash ^ (uint64_t(vertex_shader) << 63);
        if (!dumped_guest_shaders.insert(key).second)
          continue;
        const char *stage = vertex_shader ? "vs" : "ps";
        std::ofstream dump(
            guest_shader_dump_dir / (std::string(stage) + "_" +
                                     std::to_string(hash) + ".txt"));
        if (dump)
          dump << "stage=" << stage << " hash=" << hash
               << " dwords=" << shader->GetUcodeDwordCount() << '\n'
               << shader->GetUcodeDisassembly();
      }
    }
    if (IronManMetadataEnabled()) {
      if (vs)
        for (const auto &binding : vs->Bindings()) {
          const auto fetch = regs.GetVertexFetch(binding.fetch_constant);
          if (fetch.type != xenos::FetchConstantType::kVertex)
            continue;
          std::vector<u32> desc = {fetch.dword_0, fetch.dword_1,
                                   binding.stride_words,
                                   u32(binding.attributes.size())};
          for (const auto &attribute : binding.attributes) {
            const auto &a = attribute.fetch_instr.attributes;
            desc.insert(desc.end(),
                        {u32(a.data_format), u32(a.offset),
                         u32(a.is_signed) | (u32(a.is_integer) << 1),
                         u32(a.signed_rf_mode)});
          }
          IronManResource(1, binding.fetch_constant, fetch.address << 2,
                         desc.data(), u32(desc.size()), nullptr, 0);
        }
      for (auto *shader : {vs, ps})
        if (shader) {
          u32 sd[4] = {u32(shader->GetUcodeDataHash()),
                       u32(shader->GetUcodeDataHash() >> 32),
                       u32(shader->GetType()),
                       u32(shader->GetUcodeDwordCount())};
          IronManResource(5, u32(shader->GetType()), sd[0], sd, 4,
                         reinterpret_cast<const u8 *>(shader->GetUcodeDwords()),
                         u32(shader->GetUcodeDwordCount() * 4));
          for (const auto &binding : shader->GetTextureBindings()) {
            const auto fetch = regs.GetTextureFetch(binding.fetch_constant);
            if (fetch.type != xenos::FetchConstantType::kTexture)
              continue;
            IronManResource(2, binding.fetch_constant, fetch.base_address << 12,
                           &fetch.dword_0, 6, nullptr, 0);
          }
        }
    }
    profile.Next(1);
    // One draw of 16 is measured and counted 16 times.
    static uint32_t prepared = 0;
    const bool timed = prepared++ % 16 == 0;
    const auto prepare_start = timed ? std::chrono::steady_clock::now()
                                     : std::chrono::steady_clock::time_point{};
    double translation_ms = 0;
    struct Time {
      std::chrono::steady_clock::time_point start;
      double &translation;
      bool timed;
      ~Time() {
        if (timed || translation)
          IronManPreparationTime(
              timed ? 16 * std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - start)
                               .count()
                    : 0,
              translation);
      }
    } time{prepare_start, translation_ms, timed};
    const bool polygonal = draw_state::IsPrimitivePolygonal(regs);
    if (!info.memexport &&
        !draw_state::IsRasterizationDone(regs, polygonal, false)) {
      IronManSkip(7);
      return true;
    }
    if (ps &&
        !draw_state::IsPixelShaderNeededWithRasterization(*ps, regs, false))
      ps = nullptr;
    if (!vs || info.memexport ||
        (major && regs.Get<xenos::reg::VGT_OUTPUT_PATH_CNTL>().path_select ==
                      xenos::VGTOutputPath::kTessellationEnable)) {
      IronManSkip(1);
      return true;
    }
    const auto vte = regs.Get<xenos::reg::PA_CL_VTE_CNTL>();
    const bool list = primitive == xenos::PrimitiveType::kTriangleList;
    const bool strip = primitive == xenos::PrimitiveType::kTriangleStrip;
    const bool fan = primitive == xenos::PrimitiveType::kTriangleFan;
    const bool quad = primitive == xenos::PrimitiveType::kQuadList;
    const bool rect = primitive == xenos::PrimitiveType::kRectangleList;
    const bool point = primitive == xenos::PrimitiveType::kPointList;
    if (!list && !strip && !fan && !quad && !rect && !point) {
      uint32_t state[] = {regs.Get<xenos::reg::RB_MODECONTROL>().value,
                          regs.Get<xenos::reg::RB_DEPTHCONTROL>().value,
                          regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>().value,
                          count};
      IronManResource(7, uint32_t(primitive), uint32_t(info.vs_hash), state, 4,
                     nullptr, 0);
      IronManSkip(3);
      return true;
    }
    if (!count || count > 1048576) {
      IronManSkip(4);
      return true;
    }
    // The capture snapshot above is bounded; execution reads the complete IB.
    const uint32_t stride =
        ib && ib->format == xenos::IndexFormat::kInt16 ? 2 : 4;
    const uint8_t *full_indices =
        ib ? GetPhysicalForRead(physical_memory_, ib->guest_base,
                                size_t(count) * stride)
           : nullptr;
    if (ib && (!full_indices || size_t(count) * stride > ib->length)) {
      IronManSkip(4);
      return true;
    }
    const auto program = regs.Get<xenos::reg::SQ_PROGRAM_CNTL>();
    const auto particle_surface = regs.Get<xenos::reg::RB_SURFACE_INFO>();
    const auto particle_color = regs.Get<xenos::reg::RB_COLOR_INFO>();
    const auto particle_blend = regs.Get<xenos::reg::RB_BLENDCONTROL>();
    const bool screen_space =
        vte.vtx_xy_fmt || regs.Get<xenos::reg::PA_CL_CLIP_CNTL>().clip_disable;
    // The previous heuristic also matched a guest texture-copy shader and
    // changed opaque copies into alpha blends. Preserve guest state until an
    // actual reticle packet, including its textures/vertex data, is identified.
    const bool is_main_rt =
      particle_surface.msaa_samples == xenos::MSAASamples::k1X &&
      (regs.Get<xenos::reg::RB_COLOR_MASK>().value & 15) != 0;
    const bool opaque_blend =
        (particle_blend.value & 0x1fff1fff) == 0x00010001;
    // HUD reticles need alpha cutout whether drawn opaque (one/zero, alpha as
    // a cutout mask) or alpha-blended (destination != zero). Opaque offscreen
    // copies are handled by IssueCopy and never reach this path.
    const bool alpha_blend = uint32_t(particle_blend.color_destblend) != 0;
    const auto depthcontrol = regs.Get<xenos::reg::RB_DEPTHCONTROL>();
    const bool depth_always =
        !depthcontrol.z_enable || depthcontrol.zfunc == xenos::CompareFunction::kAlways;
    // The target-lock reticle is a SMALL textured triangle/quad list (never a
    // rectangle primitive) drawn either as a 2D screen-space HUD element (the
    // arc is screen_space == true) or a 3D-projected marker, over the full-size
    // 1280x720 scene/HUD buffer. Force alpha blending (SRC_ALPHA/INV_SRC_ALPHA)
    // for it so the black pentagon behind the green arc becomes transparent.
    //
    // Full-screen post-process / tone-map / resolve passes (draws 327+, 768,
    // 808, 843+...) and the small offscreen radar / shadow blits (draws
    // 299-326) share the same ps/texture/opaque-blend/depth-always signature and
    // write alpha == 0; forcing alpha on them discarded the whole 3D frame.
    // Reject them by requiring a FULL-SIZE render target AND a sub-viewport
    // scissor, so only a small over-screen reticle quad is ever matched.
    draw_state::Scissor hud_scissor;
    draw_state::GetScissor(regs, hud_scissor);
    const uint32_t hud_target_w = particle_surface.surface_pitch;
    const uint32_t hud_target_h =
        hud_target_w >= 640 ? 720u : std::max(128u, hud_target_w);
    const bool hud_full_screen =
        hud_scissor.offset[0] == 0 && hud_scissor.offset[1] == 0 &&
        hud_scissor.extent[0] >= hud_target_w &&
        hud_scissor.extent[1] >= hud_target_h;
    const bool reticle_pass = hud_target_w >= 1280 && !hud_full_screen &&
                              count > 4 && count <= 64 && !rect;
    const bool hud_alpha =
        is_main_rt && ps && reticle_pass &&
        !ps->GetTextureBindingsAfterTranslation().empty() &&
        (opaque_blend || alpha_blend) &&
        depth_always &&
        ps->GetWritesColorTargets() >= 1;
    const bool direct_particle =
        !screen_space && ps && ps->GetWritesColorTargets() == 1 &&
        (regs.Get<xenos::reg::RB_COLOR_MASK>().value & 15) &&
        particle_surface.surface_pitch == 640 &&
        particle_surface.msaa_samples == xenos::MSAASamples::k4X &&
        particle_color.color_base == 720 &&
        particle_color.color_format ==
            xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
        uint32_t(particle_blend.color_destblend) != 0 &&
        !regs.Get<xenos::reg::RB_DEPTHCONTROL>().z_write_enable;
    auto translate = [&](CaptureShader *shader,
                         bool vertex) -> Shader::Translation * {
      if (!shader)
        return nullptr;
      DXBCShaderTranslator::Modification modification(
          vertex ? translator_.GetDefaultVertexShaderModification(
                       shader->GetDynamicAddressableRegisterCount(
                           program.vs_num_reg))
                 : translator_.GetDefaultPixelShaderModification(
                       shader->GetDynamicAddressableRegisterCount(
                           program.ps_num_reg)));
      if (vertex)
        modification.vertex.output_point_size =
            point && (shader->GetWritesPointSizeEdgeFlagKillVertex() & 1);
      if (!vertex && program.param_gen) {
        const auto pos = regs.Get<xenos::reg::SQ_CONTEXT_MISC>().param_gen_pos;
        modification.pixel.param_gen_enable = pos < 16;
        modification.pixel.param_gen_interpolator = pos < 16 ? pos : 0;
        modification.pixel.param_gen_point = point;
      }
      // Native full-size particle rasterization retains the guest's half-size
      // VPOS contract. Bit 63 is private to this target's translator copy.
      if (!vertex && direct_particle)
        modification.value |= uint64_t(1) << 63;
      auto *t = shader->GetOrCreateTranslation(modification.value);
      if (!t->IsTranslated()) {
        const auto start = std::chrono::steady_clock::now();
        translator_.TranslateAnalyzedShader(*t);
        // ReXGlue 0.16.1 leaves publication to the caller, including failures.
        t->MarkTranslated();
        if (t->IsValid())
          KeepShader(*shader, modification.value);
        translation_ms += std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - start)
                              .count();
      }
      return t->IsValid() ? t : nullptr;
    };
    auto *tv = translate(vs, true);
    auto *tp = translate(ps, false);
    if (!tv || (ps && !tp)) {
      IronManSkip(1);
      return true;
    }
    // The bridge consumes these spans synchronously. Reuse scratch capacity
    // rather than allocating float/stream/texture vectors for every guest draw.
    auto &draw = scratch_draw_;
    draw.system = {};
    draw.vs_constants.clear();
    draw.ps_constants.clear();
    draw.streams.clear();
    draw.textures.clear();
    draw.samplers.clear();
    draw.indices = {};
    draw.alias_clear = false;
    draw.alias_clear_kind = NativeAliasClearKind::kNone;
    draw.alias_clear_reject = NativeAliasClearReject::kNone;
    draw.alias_clear_rect[0] = draw.alias_clear_rect[1] = 0;
    draw.alias_clear_rect[2] = draw.alias_clear_rect[3] = 0;
    draw.alias_clear_guest_rect = {};
    draw.alias_clear_mapped_rects.clear();
    draw.alias_clear_depth = 0;
    draw.alias_clear_stencil = 0;
    draw.direct_particle = direct_particle;
    draw.hud_alpha = hud_alpha;
    draw.registers = &regs;
    draw.rectangle = rect;
    draw.point = point;
    draw.point_size = point && (vs->GetWritesPointSizeEdgeFlagKillVertex() & 1);
    draw.vs = &tv->GetTranslatedBinary();
    draw.ps = tp ? &tp->GetTranslatedBinary() : nullptr;
    draw.color_targets_written = ps ? ps->GetWritesColorTargets() : 0;
    // screenFx_HDR_2x2_Desat_Bloom of the title's Shaders.pkg.
    draw.composite = ps && info.ps_hash == 0xb4912c3996b36229ull;
    // Makes colors out of the brightness and the two colors that a film has.
    draw.film = ps && info.ps_hash == 0x4bd58c0e01c5d9b0ull;
    draw.world = (vs->GetConstantRegisterMap().float_bitmap[0] & 0xff) == 0xff;
    draw.placed = (vs->GetConstantRegisterMap().float_bitmap[0] & 0xf) == 0xf;
    draw.ground = (vs->GetConstantRegisterMap().float_bitmap[0] >> 63 & 1) &&
                  (vs->GetConstantRegisterMap().float_bitmap[1] >> 31 & 1);
    draw.shape_key = rays_on.load(std::memory_order_relaxed)
                         ? ShapeKey(vs->GetConstantRegisterMap().float_bitmap, regs)
                         : 0;
    draw.vs_key =
        ShaderKey(info.vs_hash, tv->GetModification());
    draw.ps_key =
        tp ? ShaderKey(info.ps_hash, tp->GetModification()) : 0;
    const auto depth = draw_state::GetNormalizedDepthControl(regs);
    // Direct3D takes viewports up to 32767. The renderer enlarges them to its own size,
    // and those of direct particles by two more.
    u32 render_width, render_height;
    IronManRenderSize(&render_width, &render_height);
    const u32 enlarged = direct_particle ? 2 : 1;
    draw_state::GetHostViewport(settings_, regs, 1, 1, true,
                                32767 / enlarged * 1280 / std::max(1280u, render_width),
                                32767 / enlarged * 720 / std::max(720u, render_height),
                                false, depth, false, false,
                                ps && ps->IsDepthWritten(), draw.viewport);
    draw_state::GetScissor(regs, draw.scissor);

    // Rasterization with no covered pixels cannot write color, depth or
    // stencil. Memexport is rejected above. Avoid preparing hundreds of
    // invisible packets.
    if (!draw.viewport.xy_extent[0] || !draw.viewport.xy_extent[1] ||
        !draw.scissor.extent[0] || !draw.scissor.extent[1]) {
      IronManSkip(2);
      return true;
    }
    auto &sys = draw.system;
    // For the changes that Prepare-Runtime makes to the translator. With upscaling a scene has
    // another size, see SetSizes in native_d3d12.cpp. Row 3 is for the places of pixels, the
    // others are for textures.
    const float wide = float(render_width) / 1280, high = float(render_height) / 720;
    const float factors[2][4] = {{1 / wide, 1 / high, 1, 1}, {wide, high, 1, 1}};
    std::memcpy(sys.edram_rt_clamp, factors, sizeof(factors));
    // Non-ROV shaders read row 2 as uints to match HostWide/HostHigh exactly.
    const u32 host_pixels[2] = {render_width, render_height};
    std::memcpy(sys.edram_rt_clamp[2], host_pixels, sizeof(host_pixels));
    std::memcpy(sys.edram_rt_clamp[3], factors[0], sizeof(factors[0]));
    sys.flags = point ? 0 : DXBCShaderTranslator::kSysFlagPrimitivePolygonal;
    if (point) {
      auto limits = regs.Get<xenos::reg::PA_SU_POINT_MINMAX>();
      auto size = regs.Get<xenos::reg::PA_SU_POINT_SIZE>();
      sys.point_vertex_diameter_min = limits.min_size * (2.0f / 16);
      sys.point_vertex_diameter_max = limits.max_size * (2.0f / 16);
      sys.point_constant_diameter[0] = size.width * (2.0f / 16);
      sys.point_constant_diameter[1] = size.height * (2.0f / 16);
      sys.point_screen_diameter_to_ndc_radius[0] =
          1.0f / std::max(draw.viewport.xy_extent[0], 1u);
      sys.point_screen_diameter_to_ndc_radius[1] =
          1.0f / std::max(draw.viewport.xy_extent[1], 1u);
    }
    if (vte.vtx_xy_fmt)
      sys.flags |= DXBCShaderTranslator::kSysFlagXYDividedByW;
    if (vte.vtx_z_fmt)
      sys.flags |= DXBCShaderTranslator::kSysFlagZDividedByW;
    if (vte.vtx_w0_fmt)
      sys.flags |= DXBCShaderTranslator::kSysFlagWNotReciprocal;
    const auto colorcontrol = regs.Get<xenos::reg::RB_COLORCONTROL>();
    sys.flags |=
        uint32_t(colorcontrol.alpha_test_enable ? colorcontrol.alpha_func
                 : hud_alpha ? xenos::CompareFunction::kGreater
                             : xenos::CompareFunction::kAlways)
        << DXBCShaderTranslator::kSysFlagAlphaPassIfLessShift;
    sys.alpha_test_reference = regs.Get<float>(xenos::Register::RB_ALPHA_REF);
    if (hud_alpha && !colorcontrol.alpha_test_enable)
      sys.alpha_test_reference = 0.0f;
    // The SDK shader emits SV_Coverage from this value, including zero coverage
    // for zero alpha. Dropping it allowed opaque black HUD cutout backgrounds.
    sys.alpha_to_mask = colorcontrol.alpha_to_mask_enable
                            ? (colorcontrol.value >> 24) | (1u << 8)
                            : 0;
    sys.vertex_index_endian = xenos::Endian::kNone;
    sys.vertex_index_offset =
        regs.Get<xenos::reg::VGT_INDX_OFFSET>().indx_offset;
    sys.vertex_index_min = regs.Get<xenos::reg::VGT_MIN_VTX_INDX>().min_indx;
    sys.vertex_index_max = regs.Get<xenos::reg::VGT_MAX_VTX_INDX>().max_indx;
    std::copy_n(draw.viewport.ndc_scale, 3, sys.ndc_scale);
    std::copy_n(draw.viewport.ndc_offset, 3, sys.ndc_offset);
    for (unsigned i = 0; i < 4; ++i) {
      auto ci = regs.Get<xenos::reg::RB_COLOR_INFO>(
          xenos::reg::RB_COLOR_INFO::kRTRegisterIndices[i]);
      sys.color_exp_bias[i] = std::exp2(float(ci.color_exp_bias));
      // Native SNORM host targets represent Xenos fixed16's -32..32 range
      // in -1..1. The resolve restores the factor of 32.
      if (ci.color_format == xenos::ColorRenderTargetFormat::k_16_16 ||
          ci.color_format == xenos::ColorRenderTargetFormat::k_16_16_16_16)
        sys.color_exp_bias[i] *= 1.0f / 32.0f;
      if (ci.color_format == xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA)
        sys.flags |= DXBCShaderTranslator::kSysFlagConvertColor0ToGamma << i;
    }
    static const float guest_material_scale = [] {
      const auto value =
          rex::platform::GetEnvironmentValue("IRONMAN_GUEST_MATERIAL_SCALE")
              .value_or("");
      if (value.empty())
        return 1.0f;
      const float scale = std::strtof(value.c_str(), nullptr);
      return std::isfinite(scale) ? std::clamp(scale, 0.1f, 2.0f) : 1.0f;
    }();
    // Diagnostic: log all PS hashes that target the main scene RT when
    // IRONMAN_GUEST_MATERIAL_SCALE is set, to identify the actual shaders used.
    if (guest_material_scale != 1.0f && ps &&
        main_color_info.color_base == 0 &&
        main_color_info.color_format ==
            xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
        regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch == 1360) {
      static std::unordered_set<uint64_t> logged_main_rt_ps;
      if (logged_main_rt_ps.insert(ps->GetUcodeDataHash()).second) {
        REXGPU_INFO("IRONMAN_MAIN_RT_PS ps_hash={} scale={}",
                    ps->GetUcodeDataHash(), guest_material_scale);
      }
    }
    // Diagnostic: log all RT configurations for the main desert PS hash.
    if (guest_material_scale != 1.0f && ps &&
        ps->GetUcodeDataHash() == 3330181725145007287ull) {
      static std::unordered_set<uint64_t> logged_desert_ps_rts;
      for (unsigned i = 0; i < 4; ++i) {
        auto ci = regs.Get<xenos::reg::RB_COLOR_INFO>(
            xenos::reg::RB_COLOR_INFO::kRTRegisterIndices[i]);
        auto si = regs.Get<xenos::reg::RB_SURFACE_INFO>();
        uint32_t color_base = ci.color_base;
        uint32_t color_format = uint32_t(ci.color_format);
        uint32_t exp_bias = ci.color_exp_bias;
        uint32_t surface_pitch = si.surface_pitch;
        uint64_t key = (ps->GetUcodeDataHash() << 32) | (color_base << 16) | (color_format << 8) | surface_pitch;
        if (logged_desert_ps_rts.insert(key).second) {
          REXGPU_INFO("IRONMAN_DESERT_PS_RT ps_hash={} rt={} color_base={} color_format={} pitch={} exp_bias={}",
                      ps->GetUcodeDataHash(), i, color_base, color_format, surface_pitch, exp_bias);
        }
      }
    }
    // Diagnostic: dump constant values for lighting PS (5464427714671139248)
    // when targeting main scene RT (base=720, pitch=1280) - log first non-zero per frame
    if (guest_material_scale != 1.0f && ps &&
        ps->GetUcodeDataHash() == 5464427714671139248ull &&
        main_color_info.color_base == 720 &&
        main_color_info.color_format == xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
        regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch == 1280) {
      static uint32_t last_draw_count = 0;
      static uint32_t last_nonzero_frame = 0;
      uint32_t draw_count = 0; // we don't have a global draw counter easily
      using rex::xenos::Register;
      const uint32_t base = static_cast<uint32_t>(Register::SHADER_CONSTANT_256_X) + 250 * 4;
      bool any_nonzero = false;
      float vals[4];
      for (uint32_t reg = 250; reg <= 255; ++reg) {
        uint32_t idx = reg - 250;
        const uint32_t* bank = &regs.values[base + idx * 4];
        std::memcpy(vals, bank, 16);
        if (vals[0] != 0 || vals[1] != 0 || vals[2] != 0 || vals[3] != 0) {
          any_nonzero = true;
        }
      }
      if (any_nonzero) {
        // Log the first time we see non-zero values
        static bool logged_nonzero = false;
        if (!logged_nonzero) {
          logged_nonzero = true;
          for (uint32_t reg = 250; reg <= 255; ++reg) {
            uint32_t idx = reg - 250;
            const uint32_t* bank = &regs.values[base + idx * 4];
            std::memcpy(vals, bank, 16);
            REXGPU_INFO("IRONMAN_LIGHTING_CONST_NZ c{}={:.4f},{:.4f},{:.4f},{:.4f}",
                        reg, vals[0], vals[1], vals[2], vals[3]);
          }
        }
      }
    }
    // Diagnostic: log texture fetch format for transition lighting PS (5464427714671139248)
    if (guest_material_scale != 1.0f && ps &&
        ps->GetUcodeDataHash() == 5464427714671139248ull &&
        main_color_info.color_base == 720 &&
        main_color_info.color_format == xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
        regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch == 1280) {
      static bool logged_tex = false;
      if (!logged_tex) {
        logged_tex = true;
        for (const auto& binding : ps->GetTextureBindings()) {
          const auto fetch = regs.GetTextureFetch(binding.fetch_constant);
          if (fetch.type == xenos::FetchConstantType::kTexture) {
            REXGPU_INFO("IRONMAN_LIGHTING_TEX fc={} base=0x{:X} pitch={} format={} dim={} swizzle={} dword0=0x{:08X} dword1=0x{:08X} dword2=0x{:08X} dword3=0x{:08X} dword4=0x{:08X} dword5=0x{:08X}",
                        binding.fetch_constant,
                        fetch.base_address << 12,
                        fetch.pitch,
                        uint32_t(fetch.format),
                        uint32_t(fetch.dimension),
                        fetch.swizzle,
                        fetch.dword_0,
                        fetch.dword_1,
                        fetch.dword_2,
                        fetch.dword_3,
                        fetch.dword_4,
                        fetch.dword_5);
          }
        }
      }
    }
    // Diagnostic: log texture fetch format for desert PS hashes (main scene RT, base=720, pitch=1280)
    static const uint64_t kDesertPsHashes[] = {
        3330181725145007287ull,   // pass-through, 519 draws
        8413585824623683814ull,   // scene, 122 draws, 297 dwords
        17065486103673174173ull,  // 42 draws
        16195025677069817118ull,  // 29 draws, 204 dwords
        8359358223926534261ull,   // 10 draws, 213 dwords
        13800346603310573240ull,  // 64 draws, 201 dwords
        9722593700336163182ull,   // 16 draws, 201 dwords
        5175555559700382190ull,   // 40 draws, 45 dwords, tri-list, sqrt on RGB
        339626693640054695ull     // 2 draws, 177 dwords
    };
    if (guest_material_scale != 1.0f && ps &&
        main_color_info.color_base == 720 &&
        main_color_info.color_format == xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
        regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch == 1280) {
      bool is_desert_ps = false;
      for (uint64_t hash : kDesertPsHashes) {
        if (ps->GetUcodeDataHash() == hash) {
          is_desert_ps = true;
          break;
        }
      }
      if (is_desert_ps) {
        static std::unordered_set<uint64_t> logged_desert_tex;
        if (logged_desert_tex.insert(ps->GetUcodeDataHash()).second) {
          for (const auto& binding : ps->GetTextureBindings()) {
            const auto fetch = regs.GetTextureFetch(binding.fetch_constant);
            if (fetch.type == xenos::FetchConstantType::kTexture) {
              REXGPU_INFO("IRONMAN_DESERT_TEX ps_hash={} fc={} base=0x{:X} pitch={} format={} dim={} swizzle={} dword0=0x{:08X} dword1=0x{:08X} dword2=0x{:08X} dword3=0x{:08X} dword4=0x{:08X} dword5=0x{:08X}",
                          ps->GetUcodeDataHash(),
                          binding.fetch_constant,
                          fetch.base_address << 12,
                          fetch.pitch,
                          uint32_t(fetch.format),
                          uint32_t(fetch.dimension),
                          fetch.swizzle,
                          fetch.dword_0,
                          fetch.dword_1,
                          fetch.dword_2,
                          fetch.dword_3,
                          fetch.dword_4,
                          fetch.dword_5);
            }
          }
        }
      }
    }
    // Target the main desert PS hash writing to the main scene RT (RT0, base=720, pitch=1280).
    if (guest_material_scale != 1.0f && ps &&
        ps->GetUcodeDataHash() == 3330181725145007287ull &&
        main_color_info.color_base == 720 &&
        main_color_info.color_format ==
            xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
        regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch == 1280) {
      sys.color_exp_bias[0] *= guest_material_scale;
      static std::unordered_set<uint64_t> logged_shader_scales;
      if (logged_shader_scales.insert(ps->GetUcodeDataHash()).second)
        REXGPU_INFO("IRONMAN_MATERIAL_SCALE ps_hash={} scale={} (desert main RT)",
                    ps->GetUcodeDataHash(), guest_material_scale);
    }
    // Also keep the original cutscene PS hashes for comparison.
    if (guest_material_scale != 1.0f && ps &&
        (ps->GetUcodeDataHash() == 10202554559477939669ull ||
         ps->GetUcodeDataHash() == 339626693640054695ull) &&
        main_color_info.color_base == 0 &&
        main_color_info.color_format ==
            xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
      regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch == 1360) {
      sys.color_exp_bias[0] *= guest_material_scale;
      static std::unordered_set<uint64_t> logged_shader_scales_cutscene;
      if (logged_shader_scales_cutscene.insert(ps->GetUcodeDataHash()).second)
        REXGPU_INFO("IRONMAN_MATERIAL_SCALE ps_hash={} scale={} (cutscene)",
                    ps->GetUcodeDataHash(), guest_material_scale);
    }
    profile.Next(2);
    ironman::d3d12::PackShaderConstants(
        regs, &vs->GetConstantRegisterMap(), xenos::ShaderType::kVertex,
        draw.vs_constants);
    SetGrassFade(*vs, regs, draw.vs_constants);
    // Scale lighting constants for the desert lighting PS at draw time.
    // This ensures we scale the constants after the guest has set them for this draw.
    if (ps && ps->GetUcodeDataHash() == 5464427714671139248ull &&
        main_color_info.color_base == 720 &&
        main_color_info.color_format == xenos::ColorRenderTargetFormat::k_8_8_8_8 &&
        regs.Get<xenos::reg::RB_SURFACE_INFO>().surface_pitch == 1280) {
    }
    ironman::d3d12::PackShaderConstants(
        regs, ps ? &ps->GetConstantRegisterMap() : nullptr,
        xenos::ShaderType::kPixel, draw.ps_constants);
    // screenFx_Swizzle. The title draws particles at half size with 4x MSAA
    // into the full-size scene, and before and after that it swaps the middle
    // two of every four pixels on each axis to match the sample order of EDRAM.
    // Here particles go straight into the scene (direct_particle), so both
    // passes must leave the pixels in place. c42.xy is one pixel of offset.
    if (ps && ps->GetUcodeDataHash() == 11455884218694628412ull &&
        std::countr_zero(ps->GetConstantRegisterMap().float_bitmap[0]) == 42)
      draw.ps_constants[0] = draw.ps_constants[1] = 0.0f;
    // The title has seven shaders for its shadow mask, for up to so many lights. Only they have
    // inverseWorldViewProjMatrix, inverseProjectionConstants and shadowMapMatrix in c70 to c78,
    // shadowMapDepthNearAndScale0 in c87 and nothing below.
    // The record is that of the last draw, so all of these are set for each.
    draw.shadow_mask = false;
    draw.holes = ps && ps->DoesKillPixels();
    draw.impostor = ps && ps->IsDepthWritten();
    draw.moves = false;
    draw.shine = ShineKind::kNone;
    draw.lit = false;
    draw.sun_slot = UINT32_MAX;
    draw.sun_component = 0;
    if (ps) {
      const auto &used = ps->GetConstantRegisterMap().float_bitmap;
      draw.shadow_mask = !used[0] && !(used[1] & 0x3f) && (used[1] >> 6 & 0x1ff) == 0x1ff &&
                         (used[1] >> 23 & 1);
      // What is a part of the level has lightMapSize in c92. Figures have SHCoeffsR to SHCoeffsB
      // in c100 to c102 for that, and vehicles and other things that move can have neither: they
      // are those with SpecularSharpness in c72 and localSunIntensity in c30. Only the shiny suits have EnvironmentMapTexture, and read it without a computed level of detail.
      const bool all = used[0] == ~0ull && used[1] == ~0ull;
      const auto has = [&](uint32_t c) { return c < 256 && (used[c / 64] >> (c % 64) & 1); };
      const bool figure = !all && (used[1] >> 36 & 7) == 7;
      draw.moves = figure || (!all && has(18) && has(30) && has(72) && !has(92));
      if (!all && has(18) && has(25) && has(40) && has(41)) {
        uint32_t slots = 0;
        for (const auto &binding : ps->GetTextureBindings()) {
          slots |= 1u << binding.fetch_constant;
          if (figure && !binding.fetch_instr.attributes.use_computed_lod) {
            draw.shine = ShineKind::kSuit;
            draw.shine_slots = {1, 2, binding.fetch_constant};
          }
        }
        // Metal has ColoredSpecularAmount in c75 or FresnelReflectanceParams in c79. Suits
        // have other things there, but also something in c70. The water has all of c70 to c76.
        if (draw.shine == ShineKind::kNone && has(72)) {
          if ((used[1] >> 6 & 0x7f) == 0x7f && has(32) && (slots & 0x10)) {
            draw.shine = ShineKind::kWater;
            draw.shine_slots = {4, 4, 4};
          } else if (!has(70) && !has(32) && (has(75) || has(79)) && (slots & 0xc) == 0xc) {
            draw.shine = ShineKind::kMetal;
            draw.shine_slots = {3, 2, 2};
          }
        }
      }
      const auto place_of = [&](uint32_t c) {
        uint32_t before = 0;
        for (uint32_t word = 0; word < c / 64; ++word)
          before += uint32_t(std::popcount(used[word]));
        return before + uint32_t(std::popcount(used[c / 64] & ((1ull << (c % 64)) - 1)));
      };
      if (draw.shine != ShineKind::kNone)
        for (size_t i = 0; i < draw.shine_constants.size(); ++i) {
          const uint32_t c = kShineConstants[size_t(draw.shine)][i];
          // The suits with StealthFactor have frameTime in c32 too.
          const bool there = has(c) && (draw.shine != ShineKind::kSuit || i < 4 || has(32));
          draw.shine_constants[i] = there ? place_of(c) : UINT32_MAX;
        }
      draw.lit = !all && has(25) && has(40) && has(41) && has(23) && has(30);
      if (draw.lit)
        draw.light_constants = {place_of(25), place_of(40), place_of(41), place_of(23),
                                place_of(30)};
      // directSunAndSkyLightMap comes with lightMapSize in c92, worldSunHueSat in c23 and
      // localSunIntensity in c30. frameDimensions in c42 is for the place in the shadow mask.
      constexpr uint64_t kLight = 1ull << 23 | 1ull << 30 | 1ull << 42;
      if ((used[0] & kLight) == kLight && !(used[0] & 0xffff) && (used[1] >> 28 & 1))
        draw.sun_slot = 0;
      // The ground has it in the alpha of terrainMegaTextureColor. It is the only one that finds
      // its constants while it runs, so all of them count as used.
      if (used[0] == ~0ull && used[1] == ~0ull) {
        draw.sun_slot = 9;
        draw.sun_component = 3;
      }
    }
    for (const auto &b : vs->Bindings()) {
      auto f = regs.GetVertexFetch(b.fetch_constant);
      if (f.type != xenos::FetchConstantType::kVertex || !f.size ||
          f.size > 4 * 1024 * 1024) {
        IronManSkip(4);
        return true;
      }
      const auto *data = GetPhysicalForRead(physical_memory_, f.address << 2,
                                            size_t(f.size) * 4);
      if (!data) {
        IronManSkip(4);
        return true;
      }
      draw.streams.push_back({b.fetch_constant, uint32_t(f.address << 2),
                              uint32_t(f.size * 4), data});
    }
    profile.Next(3);
    const bool restart =
        ib && regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>().multi_prim_ib_ena;
    const uint32_t reset =
        regs.Get<xenos::reg::VGT_MULTI_PRIM_IB_RESET_INDX>().reset_indx;
    uint64_t index_key = uint64_t(count) |
                         (uint64_t(uint32_t(primitive)) << 32) |
                         (uint64_t(restart) << 40);
    if (ib)
      index_key ^= HashXXH3(std::span<const uint8_t>(full_indices,
                                                     size_t(count) * stride)) ^
                   uint64_t(ib->guest_base) * 0x9e3779b97f4a7c15ull ^
                   (uint64_t(uint32_t(ib->endianness)) << 56) ^
                   (uint64_t(stride) << 48);
    index_key ^= uint64_t(reset) * 0x517cc1b727220a95ull;
    const ironman::d3d12::ConvertedIndices *converted = nullptr;
    if (auto found = converted_indices_.find(index_key);
        found != converted_indices_.end())
      converted = &found->second;
    else {
      static thread_local std::vector<uint32_t> index_storage;
      static thread_local std::vector<uint32_t> run;
      index_storage.clear();
      run.clear();
      run.reserve(count);
      index_storage.reserve(size_t(count) * 3);
      auto flush = [&]() {
        if (point)
          index_storage.insert(index_storage.end(), run.begin(), run.end());
        else if (list || rect) {
          for (size_t i = 0; i + 2 < run.size(); i += 3)
            index_storage.insert(index_storage.end(),
                                 {run[i], run[i + 1], run[i + 2]});
        } else if (strip) {
          for (size_t i = 2; i < run.size(); ++i) {
            if (i & 1)
              index_storage.insert(index_storage.end(),
                                   {run[i - 1], run[i - 2], run[i]});
            else
              index_storage.insert(index_storage.end(),
                                   {run[i - 2], run[i - 1], run[i]});
          }
        } else if (fan) {
          for (size_t i = 2; i < run.size(); ++i)
            index_storage.insert(index_storage.end(),
                                 {run[0], run[i - 1], run[i]});
        } else if (quad) {
          for (size_t i = 0; i + 3 < run.size(); i += 4)
            index_storage.insert(index_storage.end(),
                                 {run[i], run[i + 1], run[i + 3], run[i + 3],
                                  run[i + 1], run[i + 2]});
        }
        run.clear();
      };
      for (uint32_t i = 0; i < count; ++i) {
        uint32_t index = i;
        if (ib) {
          auto endian = ib->endianness;
          if (stride == 2) {
            if (endian == xenos::Endian::k8in32)
              endian = xenos::Endian::k8in16;
            else if (endian == xenos::Endian::k16in32)
              endian = xenos::Endian::kNone;
            uint16_t raw;
            std::memcpy(&raw, full_indices + i * 2, 2);
            index = xenos::GPUSwap(raw, endian);
          } else {
            std::memcpy(&index, full_indices + i * 4, 4);
            index = xenos::GPUSwap(index, endian);
          }
        }
        if (restart && index == reset)
          flush();
        else
          run.push_back(index);
      }
      flush();
      // Bound eviction work; clearing thousands of vectors during a particle
      // burst invalidated otherwise reusable HUD/world index buffers at once.
      if (converted_indices_.size() >= 4096)
        converted_indices_.erase(converted_indices_.begin());
      converted =
          &converted_indices_
               .emplace(index_key,
                        ironman::d3d12::ConvertedIndices{
                            index_storage,
                            ironman::d3d12::HighestIndex(index_storage)})
               .first->second;
    }
    draw.indices = converted->list;
    draw.index_key = index_key;
    {
      const uint32_t last_vertex = ironman::d3d12::LastVertex(
          *converted, sys.vertex_index_offset, xenos::kVertexIndexMask,
          sys.vertex_index_min, sys.vertex_index_max);
      size_t slot = 0;
      for (const auto &b : vs->Bindings()) {
        if (slot >= draw.streams.size())
          break;
        auto &stream = draw.streams[slot++];
        const uint64_t bytes =
            (uint64_t(last_vertex) + 1) * b.stride_words * 4;
        stream.used =
            bytes && bytes < stream.size ? uint32_t(bytes) : stream.size;
      }
    }
    profile.Next(4);
    // Vertex texture fetches need their own stage tables, not PS descriptors.
    if (!vs->GetTextureBindingsAfterTranslation().empty()) {
      IronManSkip(1);
      return true;
    }
    if (ps) {
      draw.samplers = ps->GetSamplerBindingsAfterTranslation();
      // Several translated SRV variants can reference one guest fetch.
      // The packet shares descriptor and residency preparation, not
      // resolved textures or guest bytes across draws.
      std::array<size_t, xenos::kTextureFetchConstantCount> first_binding;
      uint32_t prepared_fetches = 0;
      for (const auto &binding : ps->GetTextureBindingsAfterTranslation()) {
        const uint32_t fetch_bit = uint32_t{1} << binding.fetch_constant;
        if (prepared_fetches & fetch_bit) {
          auto texture = draw.textures[first_binding[binding.fetch_constant]];
          texture.binding = binding;
          draw.textures.push_back(texture);
          continue;
        }
        NativeTexture texture = PrepareTexture(binding);
        sys.texture_swizzled_signs[binding.fetch_constant / 4] |=
            uint32_t(texture.swizzled_signs) << ((binding.fetch_constant % 4) * 8);
        first_binding[binding.fetch_constant] = draw.textures.size();
        prepared_fetches |= fetch_bit;
        draw.textures.push_back(texture);
      }
    }
    draw.unlit = unlit_on.load(std::memory_order_relaxed) && ps && !screen_space && !point && !rect
                     ? UnlitOf(*vs, *ps)
                     : nullptr;
    draw.glows.clear();
    if (glows_on.load(std::memory_order_relaxed) && ps && !screen_space && !point && !rect) {
      const auto &used = ps->GetConstantRegisterMap().float_bitmap;
      // What adds to the picture gives off light, but for dust, which diffuseSkyLight in c36 lights.
      // The shaders of effects that add have exposureAndWhiteBalanceSquared in c37, but no fogColor
      // in c29.
      if (draw.placed && !draw.world && particle_color.color_base == 720 && alpha_blend &&
          !regs.Get<xenos::reg::RB_DEPTHCONTROL>().z_write_enable) {
        const bool adds = (particle_blend.color_destblend == xenos::BlendFactor::kOne &&
                           particle_blend.color_srcblend != xenos::BlendFactor::kZero) ||
                          ((used[0] >> 37 & 1) && !(used[0] >> 29 & 1));
        if (adds && !(used[0] >> 36 & 1))
          FindGlowsOf(*vs, draw);
        else
          NoteEffect(*vs, draw, "does not add");
      }
      else if (draw.world && draw.shine == ShineKind::kSuit)
        FindSuitLightsOf(*vs, draw, regs);
      else if (draw.placed && !draw.ground && !draw.impostor && draw.sun_slot == UINT32_MAX &&
               regs.Get<xenos::reg::RB_DEPTHCONTROL>().z_write_enable)
        FindLongShapeOf(*vs, draw);
    }
    // Iron Man clears RGBA8 EDRAM through a D24S8 view with 4x MSAA.
    // 640x360 at 4 samples and 1280x720 at 1 sample have the same tile pitch.
    // Recognize only the verified pass-through clear shader and constant,
    // axis-aligned rectangles; ordinary world geometry follows the normal path.
    const auto clear_control = regs.Get<xenos::reg::RB_DEPTHCONTROL>();
    const auto clear_info = regs.Get<xenos::reg::RB_DEPTH_INFO>();
    const auto surface = regs.Get<xenos::reg::RB_SURFACE_INFO>();
    const auto stencil = regs.Get<xenos::reg::RB_STENCILREFMASK>();
    const bool clear_state =
        clear_control.z_enable && clear_control.z_write_enable &&
        clear_control.zfunc == xenos::CompareFunction::kAlways &&
        clear_control.stencil_enable && !clear_control.backface_enable &&
        uint32_t(clear_control.stencilfunc) == 7 &&
        uint32_t(clear_control.stencilzpass) == 2 &&
        stencil.stencilwritemask == 255;
    const bool clear_shape = (rect && draw.indices.size() == 3) ||
                             (!rect && draw.indices.size() == 6);
    auto extract_clear_geometry =
        [&](std::array<std::array<float, 3>, 6> &positions, float &x0,
            float &y0, float &x1, float &y1, float &z) -> bool {
      const auto &stream = draw.streams[0];
      const auto fetch = regs.GetVertexFetch(stream.fetch);
      x0 = INFINITY;
      y0 = INFINITY;
      x1 = -INFINITY;
      y1 = -INFINITY;
      z = 0;
      bool valid = true;
      for (size_t i = 0; i < draw.indices.size(); ++i) {
        const uint32_t vertex =
            std::clamp((draw.indices[i] + sys.vertex_index_offset) &
                           xenos::kVertexIndexMask,
                       sys.vertex_index_min, sys.vertex_index_max);
        if (uint64_t(vertex) * 28 + 12 > stream.size) {
          valid = false;
          break;
        }
        for (unsigned c = 0; c < 3; ++c) {
          float v;
          std::memcpy(&v, stream.data + vertex * 28 + c * 4, 4);
          positions[i][c] = xenos::GPUSwap(v, fetch.endian);
          valid &= std::isfinite(positions[i][c]);
        }
        if (!i)
          z = positions[i][2];
        else
          valid &= positions[i][2] == z;
        x0 = std::min(x0, positions[i][0]);
        x1 = std::max(x1, positions[i][0]);
        y0 = std::min(y0, positions[i][1]);
        y1 = std::max(y1, positions[i][1]);
      }
      unsigned corners = 0;
      for (size_t i = 0; valid && i < draw.indices.size(); ++i) {
        const auto &p = positions[i];
        valid &= (p[0] == x0 || p[0] == x1) && (p[1] == y0 || p[1] == y1);
        corners |= 1u << ((p[0] == x1 ? 1 : 0) | (p[1] == y1 ? 2 : 0));
      }
      if (!rect)
        valid &= corners == 15;
      return valid && x1 > x0 && y1 > y0;
    };
    auto extract_clear_depth = [&](float z) {
      return (z * sys.ndc_scale[2] + sys.ndc_offset[2]) *
                 (draw.viewport.z_max - draw.viewport.z_min) +
             draw.viewport.z_min;
    };
    // Opt-in evidence for which depth-only packets the guest actually
    // intended as rectangular uniform writes. No effect on rendering.
    static const bool ui_depth_evidence =
        platform::GetEnvironmentValue("IRONMAN_NATIVE_UI_READBACK").value_or("") == "1";
    if (ui_depth_evidence && !ps && clear_shape && draw.streams.size() == 1 &&
        surface.surface_pitch == 160) {
      std::array<std::array<float, 3>, 6> positions{};
      float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
      if (extract_clear_geometry(positions, x0, y0, x1, y1, z)) {
        const auto key = HashXXH3(std::span<const uint8_t>(
            reinterpret_cast<const uint8_t *>(positions.data()), sizeof(positions)));
        static std::unordered_map<uint64_t, bool> seen;
        if (seen.size() < 8 && seen.emplace(key, true).second) {
          REXGPU_INFO("UI depth evidence: base={} format={} samples={} clear_state={} "
                      "bounds=[{},{},{},{}] normalized_depth={} stencil={} shader:\n{}",
                      uint32_t(clear_info.depth_base), uint32_t(clear_info.depth_format),
                      uint32_t(surface.msaa_samples), clear_state, x0, y0, x1, y1,
                      extract_clear_depth(z), uint32_t(stencil.stencilref),
                      vs->GetUcodeDisassembly());
        }
      }
    }
    if (vs->GetUcodeDataHash() == 751289524084006695ull && !ps &&
        draw.streams.size() == 1 && surface.surface_pitch == 640 &&
        surface.msaa_samples == xenos::MSAASamples::k4X &&
        clear_info.depth_base == 720 &&
        uint32_t(clear_info.depth_format) == 0 && clear_state && clear_shape) {
      std::array<std::array<float, 3>, 6> positions{};
      float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
      if (extract_clear_geometry(positions, x0, y0, x1, y1, z) &&
          x0 >= -0.5f && y0 >= -0.5f && x1 <= 639.5f && y1 <= 359.5f) {
        draw.alias_clear = true;
        draw.alias_clear_kind = NativeAliasClearKind::kBase720;
        draw.alias_clear_rect[0] = uint32_t(std::lround((x0 + 0.5f) * 2));
        draw.alias_clear_rect[1] = uint32_t(std::lround((y0 + 0.5f) * 2));
        draw.alias_clear_rect[2] = uint32_t(std::lround((x1 + 0.5f) * 2));
        draw.alias_clear_rect[3] = uint32_t(std::lround((y1 + 0.5f) * 2));
        draw.alias_clear_depth =
            std::clamp(extract_clear_depth(z), 0.0f, 1.0f);
        draw.alias_clear_stencil = stencil.stencilref;
      }
    }
    // Root cause (validated): the pitch-80, 4x MSAA HUD depth surface at depth
    // base 1440 needs its clear mirrored into the matching color tiles, i.e.
    // depth-to-color EDRAM alias synchronization. Without it the native
    // renderer never reproduced the guest HUD clear and the black targeting
    // polygon stayed visible. An intermediate implementation also used a
    // wrong 2x MSAA predicate and row-interleaved tile mapping; the validated
    // correction uses 4x MSAA with an x2 X/Y mapping to the 80x16 color tiles.
    const bool hud_alias_probe = IronManHudAliasProbeEnabled();
    if (hud_alias_probe && !ps && clear_info.depth_base == 1440) {
      draw.vs_hash = vs->GetUcodeDataHash();
      NativeHudAliasProbe probe{};
      probe.raw_vs_hash = draw.vs_hash;
      probe.translated_vs_key = draw.vs_key;
      probe.stream_count = uint32_t(draw.streams.size());
      probe.index_count = uint32_t(draw.indices.size());
      probe.rectangle = rect;
      probe.guest_pitch = surface.surface_pitch;
      probe.msaa = uint32_t(surface.msaa_samples);
      probe.msaa_samples = 1u << probe.msaa;
      probe.depth_format = uint32_t(clear_info.depth_format);
      probe.cond_vs_hash = probe.raw_vs_hash == 751289524084006695ull;
      probe.cond_no_ps = true;
      probe.cond_stream_count = probe.stream_count == 1;
      probe.cond_pitch = probe.guest_pitch == 80;
      probe.cond_msaa = surface.msaa_samples == xenos::MSAASamples::k4X;
      probe.cond_depth_base = clear_info.depth_base == 1440;
      probe.cond_depth_format = probe.depth_format == 0;
      probe.cond_shape = clear_shape;
      probe.cond_state = clear_state;
      probe.strict_candidate = probe.cond_vs_hash && probe.cond_no_ps &&
                               probe.cond_stream_count && probe.cond_pitch &&
                               probe.cond_msaa && probe.cond_depth_base &&
                               probe.cond_depth_format;
      IronManHudAliasProbeRecord(&probe);
    }
    const bool hud_alias_candidate =
        vs->GetUcodeDataHash() == 751289524084006695ull && !ps &&
        draw.streams.size() == 1 && surface.surface_pitch == 80 &&
        surface.msaa_samples == xenos::MSAASamples::k4X &&
        clear_info.depth_base == 1440 &&
        uint32_t(clear_info.depth_format) == 0;
    if (hud_alias_candidate) {
      draw.alias_clear_kind = NativeAliasClearKind::kHud1440;
      draw.alias_clear_stencil = stencil.stencilref;
      if (!clear_shape) {
        draw.alias_clear_reject = NativeAliasClearReject::kGeometry;
      } else {
        std::array<std::array<float, 3>, 6> positions{};
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
        if (!extract_clear_geometry(positions, x0, y0, x1, y1, z)) {
          draw.alias_clear_reject = NativeAliasClearReject::kGeometry;
        } else {
          const float clear_depth = extract_clear_depth(z);
          draw.alias_clear_depth = std::clamp(clear_depth, 0.0f, 1.0f);
          draw.alias_clear_guest_rect[0] = int32_t(std::lround(x0 + 0.5f));
          draw.alias_clear_guest_rect[1] = int32_t(std::lround(y0 + 0.5f));
          draw.alias_clear_guest_rect[2] = int32_t(std::lround(x1 + 0.5f));
          draw.alias_clear_guest_rect[3] = int32_t(std::lround(y1 + 0.5f));
          if (!clear_state) {
            draw.alias_clear_reject = NativeAliasClearReject::kStateMismatch;
          } else {
            NativeHudAliasCoverage coverage{};
            constexpr int32_t kHudDepthTileWidth = 40;
            constexpr int32_t kHudDepthTileHeight = 8;
            const int64_t scissor_left = draw.scissor.offset[0];
            const int64_t scissor_top = draw.scissor.offset[1];
            const int64_t scissor_right =
                scissor_left + draw.scissor.extent[0];
            const int64_t scissor_bottom =
                scissor_top + draw.scissor.extent[1];
            const int64_t viewport_left = draw.viewport.xy_offset[0];
            const int64_t viewport_top = draw.viewport.xy_offset[1];
            const int64_t viewport_right =
                viewport_left + draw.viewport.xy_extent[0];
            const int64_t viewport_bottom =
                viewport_top + draw.viewport.xy_extent[1];
            const int64_t clip_left = std::max(scissor_left, viewport_left);
            const int64_t clip_top = std::max(scissor_top, viewport_top);
            const int64_t clip_right = std::min(scissor_right, viewport_right);
            const int64_t clip_bottom = std::min(scissor_bottom, viewport_bottom);
            const float geometry_left = x0 + 0.5f;
            const float geometry_top = y0 + 0.5f;
            const float geometry_right = x1 + 0.5f;
            const float geometry_bottom = y1 + 0.5f;
            const float covered_left =
                std::max(geometry_left, float(clip_left));
            const float covered_top =
                std::max(geometry_top, float(clip_top));
            const float covered_right =
                std::min(geometry_right, float(clip_right));
            const float covered_bottom =
                std::min(geometry_bottom, float(clip_bottom));
            coverage.geometry[0] = x0;
            coverage.geometry[1] = y0;
            coverage.geometry[2] = x1;
            coverage.geometry[3] = y1;
            coverage.geometry_pixels[0] = geometry_left;
            coverage.geometry_pixels[1] = geometry_top;
            coverage.geometry_pixels[2] = geometry_right;
            coverage.geometry_pixels[3] = geometry_bottom;
            coverage.viewport[0] = int32_t(viewport_left);
            coverage.viewport[1] = int32_t(viewport_top);
            coverage.viewport[2] = int32_t(viewport_right);
            coverage.viewport[3] = int32_t(viewport_bottom);
            coverage.scissor[0] = int32_t(scissor_left);
            coverage.scissor[1] = int32_t(scissor_top);
            coverage.scissor[2] = int32_t(scissor_right);
            coverage.scissor[3] = int32_t(scissor_bottom);
            coverage.covered[0] = covered_left;
            coverage.covered[1] = covered_top;
            coverage.covered[2] = covered_right;
            coverage.covered[3] = covered_bottom;
            const auto pixel_aligned = [](float value) {
              return std::fabs(value - std::round(value)) <= 0.0001f;
            };
            if (covered_left >= covered_right || covered_top >= covered_bottom) {
              draw.alias_clear_reject = NativeAliasClearReject::kNoCoverage;
              coverage.fail =
                  uint32_t(NativeHudAliasCoverageFail::kNoCoverage);
            } else if (!pixel_aligned(covered_left) ||
                       !pixel_aligned(covered_top) ||
                       !pixel_aligned(covered_right) ||
                       !pixel_aligned(covered_bottom)) {
              draw.alias_clear_reject =
                  NativeAliasClearReject::kSampleCoverage;
              coverage.fail =
                  uint32_t(NativeHudAliasCoverageFail::kSampleCoverage);
            } else {
              const int32_t guest_left = int32_t(std::lround(covered_left));
              const int32_t guest_top = int32_t(std::lround(covered_top));
              const int32_t guest_right = int32_t(std::lround(covered_right));
              const int32_t guest_bottom = int32_t(std::lround(covered_bottom));
              coverage.covered_rect[0] = guest_left;
              coverage.covered_rect[1] = guest_top;
              coverage.covered_rect[2] = guest_right;
              coverage.covered_rect[3] = guest_bottom;
              draw.alias_clear_guest_rect[0] = guest_left;
              draw.alias_clear_guest_rect[1] = guest_top;
              draw.alias_clear_guest_rect[2] = guest_right;
              draw.alias_clear_guest_rect[3] = guest_bottom;
              if (guest_left % kHudDepthTileWidth != 0 ||
                  guest_right % kHudDepthTileWidth != 0 ||
                  guest_top % kHudDepthTileHeight != 0 ||
                  guest_bottom % kHudDepthTileHeight != 0) {
                draw.alias_clear_reject = NativeAliasClearReject::kPartialTile;
                coverage.fail =
                    uint32_t(NativeHudAliasCoverageFail::kPartialTile);
              } else if (clear_depth <
                             std::min(draw.viewport.z_min,
                                      draw.viewport.z_max) -
                                 0.000001f ||
                         clear_depth >
                             std::max(draw.viewport.z_min,
                                      draw.viewport.z_max) +
                                 0.000001f) {
                draw.alias_clear_reject = NativeAliasClearReject::kDepthClip;
                coverage.fail =
                    uint32_t(NativeHudAliasCoverageFail::kDepthClip);
              } else {
                const uint32_t mapped_left = uint32_t(guest_left) * 2;
                const uint32_t mapped_top = uint32_t(guest_top) * 2;
                const uint32_t mapped_right = uint32_t(guest_right) * 2;
                const uint32_t mapped_bottom = uint32_t(guest_bottom) * 2;
                draw.alias_clear_mapped_rects.push_back(
                    {mapped_left, mapped_top, mapped_right, mapped_bottom});
                coverage.mapped[0] = mapped_left;
                coverage.mapped[1] = mapped_top;
                coverage.mapped[2] = mapped_right;
                coverage.mapped[3] = mapped_bottom;
                coverage.accepted = true;
                draw.alias_clear = true;
              }
            }
          if (hud_alias_probe)
            IronManHudAliasCoverageRecord(&coverage);
          }
          }
      }
    }
    const bool hud03_probe = IronManHud03ProbeEnabled();
    const bool hud03_alias_clear = IronManHud03AliasClearEnabled();
    const bool hud03_tracking = hud03_probe || hud03_alias_clear ||
                                IronManHud03RadarReadbackEnabled();
    const bool hud03_relevant = !ps && surface.surface_pitch == 200;
    const bool hud03_candidate =
        vs->GetUcodeDataHash() == 751289524084006695ull && !ps &&
        draw.streams.size() == 1 && surface.surface_pitch == 200 &&
        surface.msaa_samples == xenos::MSAASamples::k4X &&
        uint32_t(clear_info.depth_format) == 0;
    if (hud03_relevant && hud03_tracking) {
      NativeHud03ClearProbe probe{};
      probe.raw_vs_hash = vs->GetUcodeDataHash();
      probe.translated_vs_key = draw.vs_key;
      probe.stream_count = uint32_t(draw.streams.size());
      probe.index_count = uint32_t(draw.indices.size());
      probe.guest_pitch = surface.surface_pitch;
      probe.msaa = uint32_t(surface.msaa_samples);
      probe.msaa_samples = 1u << probe.msaa;
      probe.depth_format = uint32_t(clear_info.depth_format);
      probe.depth_base = clear_info.depth_base;
      probe.depth_control = clear_control.value;
      probe.stencil_refmask = stencil.value;
      probe.depth_info = clear_info.value;
      probe.surface_info = surface.value;
      probe.rectangle = rect;
      probe.clear_shape = clear_shape;
      probe.clear_state = clear_state;
      probe.alias_candidate = hud03_candidate;
      probe.correction_enabled = hud03_alias_clear;
      probe.cond_vs_hash =
          vs->GetUcodeDataHash() == 751289524084006695ull;
      probe.cond_no_ps = !ps;
      probe.cond_stream_count = draw.streams.size() == 1;
      probe.cond_pitch = surface.surface_pitch == 200;
      probe.cond_msaa = surface.msaa_samples == xenos::MSAASamples::k4X;
      probe.cond_depth_base = clear_info.depth_base == 1440;
      probe.cond_depth_format = uint32_t(clear_info.depth_format) == 0;
      probe.depth_pitch_tiles = 5;
      probe.depth_tile_rows = 25;
      probe.depth_first_tile = clear_info.depth_base;
      probe.depth_last_tile = clear_info.depth_base + 124;
      probe.color_pitch_tiles = 5;
      probe.color_tile_rows = 25;
      probe.color_first_tile = probe.depth_first_tile;
      probe.color_last_tile = probe.depth_last_tile;
      if (clear_shape && draw.streams.size() == 1 && draw.streams[0].data &&
          draw.streams[0].size >= 12 &&
          (draw.indices.size() == 3 || draw.indices.size() == 6)) {
        std::array<std::array<float, 3>, 6> positions{};
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
        if (extract_clear_geometry(positions, x0, y0, x1, y1, z)) {
          probe.geometry[0] = x0;
          probe.geometry[1] = y0;
          probe.geometry[2] = x1;
          probe.geometry[3] = y1;
          probe.geometry_pixels[0] = x0 + 0.5f;
          probe.geometry_pixels[1] = y0 + 0.5f;
          probe.geometry_pixels[2] = x1 + 0.5f;
          probe.geometry_pixels[3] = y1 + 0.5f;
          const int64_t scissor_left = draw.scissor.offset[0];
          const int64_t scissor_top = draw.scissor.offset[1];
          const int64_t scissor_right =
              scissor_left + draw.scissor.extent[0];
          const int64_t scissor_bottom =
              scissor_top + draw.scissor.extent[1];
          const int64_t viewport_left = draw.viewport.xy_offset[0];
          const int64_t viewport_top = draw.viewport.xy_offset[1];
          const int64_t viewport_right =
              viewport_left + draw.viewport.xy_extent[0];
          const int64_t viewport_bottom =
              viewport_top + draw.viewport.xy_extent[1];
          probe.viewport[0] = int32_t(viewport_left);
          probe.viewport[1] = int32_t(viewport_top);
          probe.viewport[2] = int32_t(viewport_right);
          probe.viewport[3] = int32_t(viewport_bottom);
          probe.scissor[0] = int32_t(scissor_left);
          probe.scissor[1] = int32_t(scissor_top);
          probe.scissor[2] = int32_t(scissor_right);
          probe.scissor[3] = int32_t(scissor_bottom);
          const int64_t clip_left = std::max(scissor_left, viewport_left);
          const int64_t clip_top = std::max(scissor_top, viewport_top);
          const int64_t clip_right = std::min(scissor_right, viewport_right);
          const int64_t clip_bottom = std::min(scissor_bottom, viewport_bottom);
          const float covered_left =
              std::max(x0 + 0.5f, float(clip_left));
          const float covered_top =
              std::max(y0 + 0.5f, float(clip_top));
          const float covered_right =
              std::min(x1 + 0.5f, float(clip_right));
          const float covered_bottom =
              std::min(y1 + 0.5f, float(clip_bottom));
          probe.covered[0] = covered_left;
          probe.covered[1] = covered_top;
          probe.covered[2] = covered_right;
          probe.covered[3] = covered_bottom;
          const auto pixel_aligned = [](float value) {
            return std::fabs(value - std::round(value)) <= 0.0001f;
          };
          probe.sample_coverage =
              covered_left < covered_right && covered_top < covered_bottom &&
              pixel_aligned(covered_left) && pixel_aligned(covered_top) &&
              pixel_aligned(covered_right) && pixel_aligned(covered_bottom);
          if (probe.sample_coverage) {
            const int32_t guest_left = int32_t(std::lround(covered_left));
            const int32_t guest_top = int32_t(std::lround(covered_top));
            const int32_t guest_right = int32_t(std::lround(covered_right));
            const int32_t guest_bottom = int32_t(std::lround(covered_bottom));
            probe.covered_rect[0] = guest_left;
            probe.covered_rect[1] = guest_top;
            probe.covered_rect[2] = guest_right;
            probe.covered_rect[3] = guest_bottom;
            probe.tile_coverage = guest_left % 40 == 0 &&
                                  guest_right % 40 == 0 &&
                                  guest_top % 8 == 0 && guest_bottom % 8 == 0;
            probe.within_bounds = guest_left >= 0 && guest_top >= 0 &&
                                  guest_right <= 200 && guest_bottom <= 200;
            probe.mapped_rect[0] = uint32_t(guest_left) * 2;
            probe.mapped_rect[1] = uint32_t(guest_top) * 2;
            probe.mapped_rect[2] = uint32_t(guest_right) * 2;
            probe.mapped_rect[3] = uint32_t(guest_bottom) * 2;
            if (probe.within_bounds) {
              const int32_t depth_first_column = guest_left / 40;
              const int32_t depth_last_column = (guest_right - 1) / 40;
              const int32_t depth_first_row = guest_top / 8;
              const int32_t depth_last_row = (guest_bottom - 1) / 8;
              probe.depth_covered_tile_columns =
                  uint32_t(depth_last_column - depth_first_column + 1);
              probe.depth_covered_tile_rows =
                  uint32_t(depth_last_row - depth_first_row + 1);
              probe.depth_covered_first_tile =
                  probe.depth_first_tile + uint32_t(depth_first_row * 5 + depth_first_column);
              probe.depth_covered_last_tile =
                  probe.depth_first_tile + uint32_t(depth_last_row * 5 + depth_last_column);
              const int32_t color_first_column = guest_left * 2 / 80;
              const int32_t color_last_column = (guest_right * 2 - 1) / 80;
              const int32_t color_first_row = guest_top * 2 / 16;
              const int32_t color_last_row = (guest_bottom * 2 - 1) / 16;
              probe.color_covered_tile_columns =
                  uint32_t(color_last_column - color_first_column + 1);
              probe.color_covered_tile_rows =
                  uint32_t(color_last_row - color_first_row + 1);
              probe.color_covered_first_tile =
                  probe.color_first_tile + uint32_t(color_first_row * 5 + color_first_column);
              probe.color_covered_last_tile =
                  probe.color_first_tile + uint32_t(color_last_row * 5 + color_last_column);
            }
            const float clear_depth = extract_clear_depth(z);
            constexpr float kHud03DepthTolerance = 1.0f / 16777216.0f;
            probe.clear_depth = clear_depth;
            probe.depth_tolerance = kHud03DepthTolerance;
            probe.depth_valid =
                std::isfinite(clear_depth) &&
                clear_depth >= -kHud03DepthTolerance &&
                clear_depth <= 1.0f + kHud03DepthTolerance &&
                clear_depth >= std::min(draw.viewport.z_min,
                                       draw.viewport.z_max) -
                                   kHud03DepthTolerance &&
                clear_depth <= std::max(draw.viewport.z_min,
                                       draw.viewport.z_max) +
                                   kHud03DepthTolerance;
            probe.normalized_depth = std::clamp(clear_depth, 0.0f, 1.0f);
            probe.stencil = stencil.stencilref;
            if (probe.depth_valid) {
              uint32_t depth24 = uint32_t(std::nearbyint(
                  double(probe.normalized_depth) * 16777216.0));
              if (depth24 > 0x7fffff)
                --depth24;
              depth24 = std::min(depth24, 0xffffffu);
              probe.packed = (depth24 << 8) | (stencil.stencilref & 255);
            }
          }
        }
      }
      if (!hud03_candidate) {
        probe.reject_reason = uint32_t(NativeAliasClearReject::kStateMismatch);
      } else if (!clear_state) {
        probe.reject_reason = uint32_t(NativeAliasClearReject::kStateMismatch);
      } else if (!clear_shape || !probe.sample_coverage) {
        probe.reject_reason = uint32_t(NativeAliasClearReject::kSampleCoverage);
      } else if (!probe.tile_coverage) {
        probe.reject_reason = uint32_t(NativeAliasClearReject::kPartialTile);
      } else if (!probe.within_bounds) {
        probe.reject_reason = uint32_t(NativeAliasClearReject::kOutsideDestination);
      } else if (!probe.depth_valid) {
        probe.reject_reason = uint32_t(NativeAliasClearReject::kDepthClip);
      } else {
        probe.coverage_accepted = true;
      }
      if (hud03_probe)
        IronManHud03ClearProbeRecord(&probe);
      if (hud03_candidate && clear_state && probe.sample_coverage &&
          probe.tile_coverage && probe.within_bounds && probe.depth_valid) {
        draw.alias_clear_kind = NativeAliasClearKind::kHud1440Pitch200;
        draw.alias_clear_stencil = probe.stencil;
        draw.alias_clear_depth = probe.normalized_depth;
        draw.alias_clear_guest_rect[0] = probe.covered_rect[0];
        draw.alias_clear_guest_rect[1] = probe.covered_rect[1];
        draw.alias_clear_guest_rect[2] = probe.covered_rect[2];
        draw.alias_clear_guest_rect[3] = probe.covered_rect[3];
        draw.alias_clear = hud03_alias_clear;
      }
    }
    // Offscreen UI targets are cleared through a 4x D24S8 view of their color
    // tiles at base 1440. Pitch 80 belongs to the HUD path above. At pitch 200
    // only the 512-row menu card is cleared; shorter radar clears are left alone.
    if (draw.alias_clear_kind == NativeAliasClearKind::kNone &&
        vs->GetUcodeDataHash() == 751289524084006695ull && !ps &&
        draw.streams.size() == 1 && surface.surface_pitch != 80 &&
        surface.msaa_samples == xenos::MSAASamples::k4X &&
        clear_info.depth_base == 1440 &&
        uint32_t(clear_info.depth_format) == 0 && clear_state && clear_shape) {
      std::array<std::array<float, 3>, 6> positions{};
      float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
      if (extract_clear_geometry(positions, x0, y0, x1, y1, z) &&
          x0 >= -0.5f && y0 >= -0.5f &&
          (surface.surface_pitch != 200 || y1 >= 255.0f) &&
          x1 <= float(surface.surface_pitch) - 0.5f && y1 <= 359.5f) {
        draw.alias_clear = true;
        draw.alias_clear_kind = NativeAliasClearKind::kUi1440;
        draw.alias_clear_rect[0] = uint32_t(std::lround((x0 + 0.5f) * 2));
        draw.alias_clear_rect[1] = uint32_t(std::lround((y0 + 0.5f) * 2));
        draw.alias_clear_rect[2] = uint32_t(std::lround((x1 + 0.5f) * 2));
        draw.alias_clear_rect[3] = uint32_t(std::lround((y1 + 0.5f) * 2));
        draw.alias_clear_depth =
            std::clamp(extract_clear_depth(z), 0.0f, 1.0f);
        draw.alias_clear_stencil = stencil.stencilref;
      }
    }
    // The unaligned right edge of those targets is erased by a 1x color
    // rectangle. Apply a transparent-black one as a native clear as well.
    if (draw.alias_clear_kind == NativeAliasClearKind::kNone &&
        vs->GetUcodeDataHash() == 751289524084006695ull &&
        draw.streams.size() == 1 && rect && draw.indices.size() == 3 &&
        surface.msaa_samples == xenos::MSAASamples::k1X &&
        clear_info.depth_base == 1440 &&
        regs.Get<xenos::reg::RB_COLOR_INFO>().color_base == 1440 &&
        regs.Get<xenos::reg::RB_DEPTHCONTROL>().value == 0 &&
        (regs.Get<xenos::reg::RB_COLOR_MASK>().value & 15) == 15 &&
        (regs.Get<xenos::reg::RB_BLENDCONTROL>().value & 0x1fff1fff) ==
            0x00010001) {
      const auto &stream = draw.streams[0];
      const uint64_t first = std::clamp(
          (draw.indices[0] + sys.vertex_index_offset) & xenos::kVertexIndexMask,
          sys.vertex_index_min, sys.vertex_index_max);
      // Position is three floats, then four color floats, all zero bits.
      uint32_t color[4] = {1, 1, 1, 1};
      if (first * 28 + 28 <= stream.size)
        std::memcpy(color, stream.data + first * 28 + 12, sizeof(color));
      std::array<std::array<float, 3>, 6> positions{};
      float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
      if (!(color[0] | color[1] | color[2] | color[3]) &&
          extract_clear_geometry(positions, x0, y0, x1, y1, z) &&
          x0 >= -0.5f && y0 >= -0.5f &&
          x1 <= float(surface.surface_pitch) - 0.5f && y1 <= 719.5f) {
        draw.alias_clear = true;
        draw.alias_clear_kind = NativeAliasClearKind::kUi1440Strip;
        draw.alias_clear_rect[0] = uint32_t(std::lround(x0 + 0.5f));
        draw.alias_clear_rect[1] = uint32_t(std::lround(y0 + 0.5f));
        draw.alias_clear_rect[2] = uint32_t(std::lround(x1 + 0.5f));
        draw.alias_clear_rect[3] = uint32_t(std::lround(y1 + 0.5f));
        draw.alias_clear_depth = 0.0f;
        draw.alias_clear_stencil = 0;
      }
    }
    if (draw.alias_clear_kind == NativeAliasClearKind::kNone && !ps &&
        clear_state && clear_shape && !draw.color_targets_written &&
        draw.streams.size() == 1 && draw.streams[0].data &&
        surface.msaa_samples == xenos::MSAASamples::k4X &&
        regs.Get<xenos::reg::PA_CL_CLIP_CNTL>().clip_disable &&
        uint32_t(clear_info.depth_format) == 0 &&
        vs->IsDepthPositionPassthrough()) {
      std::array<std::array<float, 3>, 6> positions{};
      float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
      if (extract_clear_geometry(positions, x0, y0, x1, y1, z)) {
        const auto &s = draw.scissor;
        const auto &v = draw.viewport;
        // The recognized shader exports W=1. Verify the raster translation,
        // not just the apparent input rectangle, before treating it as tiles.
        const auto matches_pixel = [&](unsigned axis, float input) {
          const double ndc = double(input) * sys.ndc_scale[axis] + sys.ndc_offset[axis];
          const double pixel = v.xy_offset[axis] + double(v.xy_extent[axis]) * .5 *
              (1 + (axis == 0 ? ndc : -ndc));
          return std::abs(pixel - (double(input) + .5)) <= 1.0 / 1024;
        };
        unsigned corners = 0;
        for (size_t i = 0; i < draw.indices.size(); ++i)
          corners |= 1u << ((positions[i][0] == x1 ? 1 : 0) |
                            (positions[i][1] == y1 ? 2 : 0));
        const std::array bounds{
            std::max({x0 + .5f, float(s.offset[0]), float(v.xy_offset[0]), 0.f}),
            std::max({y0 + .5f, float(s.offset[1]), float(v.xy_offset[1]), 0.f}),
            std::min({x1 + .5f, float(int64_t(s.offset[0]) + s.extent[0]),
                      float(int64_t(v.xy_offset[0]) + v.xy_extent[0])}),
            std::min({y1 + .5f, float(int64_t(s.offset[1]) + s.extent[1]),
                      float(int64_t(v.xy_offset[1]) + v.xy_extent[1])})};
        const float depth = extract_clear_depth(z);
        constexpr float tolerance = 1.f / 16777216.f;
        if (std::popcount(corners) == (rect ? 3 : 4) &&
            matches_pixel(0, x0) && matches_pixel(0, x1) &&
            matches_pixel(1, y0) && matches_pixel(1, y1) &&
            bounds[0] < bounds[2] && bounds[1] < bounds[3] &&
            std::all_of(bounds.begin(), bounds.end(), [](float value) {
              return value >= 0 && value <= 8192 && value == std::round(value);
            }) &&
            std::isfinite(depth) && depth >= -tolerance && depth <= 1 + tolerance &&
            depth >= std::min(v.z_min, v.z_max) - tolerance &&
            depth <= std::max(v.z_min, v.z_max) + tolerance) {
          draw.alias_clear_kind = NativeAliasClearKind::kUniformDepth;
          for (size_t i = 0; i < bounds.size(); ++i)
            draw.alias_clear_guest_rect[i] = int32_t(bounds[i]);
          draw.alias_clear_depth = std::clamp(depth, 0.f, 1.f);
          draw.alias_clear_stencil = stencil.stencilref;
        }
      }
    }
    profile.Next(5);
    if (!draw.indices.empty()) {
      IronManDraw(&draw);
      // Clears are more than a draw, and quads can be clears, depending on the constants.
      // One shader gets constants of its own above.
      if (count > 6 && draw.alias_clear_kind == NativeAliasClearKind::kNone && !draw.alias_clear &&
          !(ps && ps->GetUcodeDataHash() == 11455884218694628412ull)) {
        last_vs_ = vs;
        last_ps_ = ps;
        last_info_ = info;
        uint32_t vertex_slots = 0, texture_slots = 0;
        for (const auto &binding : vs->Bindings())
          vertex_slots |= 1u << (binding.fetch_constant / 3);
        for (auto *shader : {vs, ps}) {
          if (!shader) continue;
          for (const auto &binding : shader->GetTextureBindings())
            texture_slots |= 1u << binding.fetch_constant;
          for (const auto &binding : shader->GetTextureBindingsAfterTranslation())
            texture_slots |= 1u << binding.fetch_constant;
        }
        last_draw_.Remember(request, regs.values, vertex_slots, texture_slots);
      }
    }
    return true;
  }

private:
  // Its place in a stream of the draw. The first attribute of all shaders is the position.
  ironman::d3d12::GlowAttribute AttributeOf(const CaptureShader &vs,
                                            const NativeIronManDraw &draw, size_t binding,
                                            size_t index) const {
    const auto &b = vs.Bindings()[binding];
    const auto &a = b.attributes[index].fetch_instr.attributes;
    const auto &stream = draw.streams[binding];
    return {stream.data, stream.used,   b.stride_words, uint32_t(std::max(a.offset, 0)),
            a.data_format, register_file_->GetVertexFetch(b.fetch_constant).endian, a.is_integer};
  }
  // Pieces of an effect have their color in the first three parts of a register, and how open
  // they are in the last one of the same.
  void FindGlowsOf(const CaptureShader &vs, NativeIronManDraw &draw) {
    using Format = xenos::VertexFormat;
    std::optional<ironman::d3d12::GlowAttribute> position, color, alpha;
    std::array<uint32_t, 3> order{0, 1, 2};
    uint32_t color_register = UINT32_MAX;
    for (const bool last : {false, true})
      for (size_t b = 0; b < std::min(vs.Bindings().size(), draw.streams.size()); ++b)
        for (size_t i = 0; i < vs.Bindings()[b].attributes.size(); ++i) {
          const auto &fetch = vs.Bindings()[b].attributes[i].fetch_instr;
          const auto &result = fetch.result;
          const uint32_t mask = result.GetUsedWriteMask();
          const auto format = fetch.attributes.data_format;
          if (last) {
            if (result.storage_index == color_register && mask == 8 && !alpha)
              alpha = AttributeOf(vs, draw, b, i);
          } else if (!position) {
            if (format == Format::k_32_32_32_FLOAT || format == Format::k_32_32_32_32_FLOAT)
              position = AttributeOf(vs, draw, b, i);
          } else if (!color && (mask & 7) == 7 &&
                     // The formats with a point count as integers too, as the title has them.
                     ((format == Format::k_8_8_8_8 && !fetch.attributes.is_integer) ||
                      format == Format::k_32_32_32_FLOAT ||
                      format == Format::k_32_32_32_32_FLOAT ||
                      format == Format::k_16_16_16_16_FLOAT)) {
            color = AttributeOf(vs, draw, b, i);
            color_register = result.storage_index;
            for (size_t k = 0; k < 3; ++k)
              order[k] = uint32_t(result.components[k]);
          }
        }
    if (!position || !color) {
      NoteEffect(vs, draw, position ? "has no color" : "has no position");
      return;
    }
    ironman::d3d12::Point texture{0.5f, 0.5f, 0.5f};
    for (const auto &t : draw.textures)
      if (t.binding.fetch_constant == 0 && t.data) {
        if (mean_colors_.size() > 4096)
          mean_colors_.clear();
        // Effects keep their textures for as long as they are loaded.
        uint64_t key = t.fetch_key;
        for (const uint32_t part : {t.size / 4, t.size / 2})
          if (part + 64 <= t.size)
            key = key * 0x9e3779b97f4a7c15ull ^
                  HashXXH3(std::span<const uint8_t>(t.data + part, 64));
        auto [known, fresh] = mean_colors_.try_emplace(key);
        if (fresh)
          known->second = ironman::d3d12::MeanColor(t.info.format, t.info.endianness,
                                                    t.fetch.swizzle, t.data, t.size);
        texture = known->second;
        break;
      }
    ironman::d3d12::FindGlows(*position, *color, order, alpha ? &*alpha : nullptr, draw.indices,
                              draw.system.vertex_index_offset, texture, draw.glows);
    if (draw.glows.empty()) {
      NoteEffect(vs, draw, "is dark");
      return;
    }
    char text[160];
    const auto &glow = draw.glows.front();
    std::snprintf(text, sizeof(text), "glows, power %g color %g %g %g texture %g %g %g",
                  glow.power, glow.color[0], glow.color[1], glow.color[2], texture[0], texture[1],
                  texture[2]);
    NoteEffect(vs, draw, text);
  }
  // Says once for each kind of effect what became of it.
  void NoteEffect(const CaptureShader &vs, const NativeIronManDraw &draw, const char *what) {
    const uint64_t key = draw.vs_key * 31 + draw.ps_key * 7 + uint8_t(what[0]) + uint8_t(what[4]);
    if (noted_effects_.size() >= 150 || !noted_effects_.insert(key).second)
      return;
    std::string formats;
    for (const auto &b : vs.Bindings())
      for (const auto &a : b.attributes)
        formats += ' ' + std::to_string(uint32_t(a.fetch_instr.attributes.data_format)) + '/' +
                   std::to_string(a.fetch_instr.result.GetUsedWriteMask()) +
                   (a.fetch_instr.attributes.is_integer ? "i" : "");
    REXGPU_INFO("IRONMAN_LIGHTS effect vs={:016x} ps={:016x} blend={:08x} indices={} formats{}: {}",
                draw.vs_key, draw.ps_key,
                register_file_->Get<xenos::reg::RB_BLENDCONTROL>().value, draw.indices.size(),
                formats, what);
  }
  // The shaders of grass make plants smaller from 90 m on, by 0.05 for each meter. Both numbers
  // are in c254 and c255, each in another place. src/grass_lod.cpp has others for each draw, and
  // puts them in the part of instanceParams, c91, that the shaders do not read.
  static void SetGrassFade(const CaptureShader &vs, const xenos::RegisterFile &regs,
                           std::vector<float> &constants) {
    const auto &map = vs.GetConstantRegisterMap().float_bitmap;
    const auto has = [&](uint32_t c) { return (map[c / 64] >> (c % 64) & 1) != 0; };
    if (!has(91) || !has(254) || !has(255) || !has(17))
      return;
    float params[4];
    std::memcpy(params, &regs.values[uint32_t(xenos::Register::SHADER_CONSTANT_000_X) + 91 * 4],
                sizeof(params));
    if (!(params[1] > 0) || !(params[2] > 0) || constants.size() < 8)
      return;
    // They are the last two that a shader can have.
    const auto last = constants.end() - 8;
    const auto start = std::find(last, constants.end(), -90.0f);
    const auto slope = std::find(last, constants.end(), 0.05f);
    if (start == constants.end() || slope == constants.end())
      return;
    *start = -params[1];
    *slope = params[2];
  }
  // See unlit.h. The registers are those of the title's own shaders, and all but a few of them,
  // which are for what is far away, have cloudMap or the light of a figure in SHCoeffsR to B.
  const UnlitShader *UnlitOf(const CaptureShader &vs, const CaptureShader &ps) {
    const auto [known, fresh] = unlit_shaders_.try_emplace({&vs, &ps});
    if (!fresh)
      return known->second.get();
    const auto &used = ps.GetConstantRegisterMap().float_bitmap;
    const auto has = [&](uint32_t c) { return (used[c / 64] >> (c % 64) & 1) != 0; };
    // worldSunHueSat, exposureAndWhiteBalance, groundEmission and skyEmission. Water has them
    // too, but no color of its own.
    const auto &vertex = vs.GetConstantRegisterMap().float_bitmap;
    const auto vertex_has = [&](uint32_t c) { return (vertex[c / 64] >> (c % 64) & 1) != 0; };
    // Grass has its light in the vertex shader: worldSunHueSat, worldSunIntensity and
    // skyEmission there, and instanceParams in c91.
    const bool grass = !has(23) && has(25) && has(29) && !has(40) && vertex_has(23) &&
                       vertex_has(33) && vertex_has(41) && vertex_has(91);
    if (!grass && (!has(23) || !has(25) || !has(40) || !has(41)))
      return nullptr;
    const bool all = used[0] == ~0ull && used[1] == ~0ull;  // The ground.
    const bool figure = !all && has(100) && has(101) && has(102);
    uint32_t textures = 0;
    for (const auto &binding : ps.GetTextureBindings())
      textures |= 1u << binding.fetch_constant;
    if (!all && !figure && has(70) && has(71) && has(73) && has(74) && has(75) && has(76))
      return nullptr;
    auto unlit = std::make_unique<UnlitShader>();
    // The light of the level, which each thing in it has a texture of its own for.
    if (!all && !figure)
      unlit->lit_by = textures & ((has(92) ? 1u : 0) | (has(93) ? 0x402u : 0));
    const auto put = [](std::vector<UnlitShader::Value> &to, const auto &map, uint32_t c,
                        std::array<float, 4> value) {
      if (!(map[c / 64] >> (c % 64) & 1))
        return;
      uint32_t before = uint32_t(std::popcount(map[c / 64] & ((1ull << (c % 64)) - 1)));
      for (uint32_t word = 0; word < c / 64; ++word)
        before += uint32_t(std::popcount(map[word]));
      to.push_back({before, value});
    };
    const auto set = [&](uint32_t c, std::array<float, 4> value) {
      put(unlit->pixel, used, c, value);
    };
    // fogParams: so far away that there is none. Or fogColor.
    put(unlit->no_fog, vertex, 28, {0, 1e30f, 1, 0});
    put(unlit->black_fog, used, 29, {});
    if (grass) {
      for (const uint32_t c : {23, 33})
        put(unlit->vertex, vertex, c, {});
      put(unlit->vertex, vertex, 41, {1, 1, 1, 1});
      put(unlit->dark_vertex, vertex, 41, {});
      set(25, {1, 1, 1, 1});
      std::vector<UnlitShader::Value> repeats;
      put(repeats, vertex, 91, {});
      if (!repeats.empty())
        unlit->repeats_at = repeats[0].place;
      known->second = std::move(unlit);
      return known->second.get();
    }
    // The sun.
    for (const uint32_t c : {23, 30, 33})
      set(c, {});
    // These are for effects that depend on where the camera is, and for things that glow.
    if (!all)
      for (const uint32_t c : {72, 74, 75, 76, 79, 81, 82, 83, 84, 86})
        if (c != 72 || !figure || !has(32))  // A suit that hides divides by StealthFactor.
          set(c, {});
    const float eighth = 1 / std::sqrt(8.0f);
    std::array<float, 4> exposure{eighth, eighth, eighth, eighth};
    if (figure) {
      // Next to nothing from the sky, as the shader takes the logarithm of its reflection.
      for (const uint32_t c : {40, 41})
        set(c, {1e-6f, 1e-6f, 1e-6f, 1e-6f});
      for (const uint32_t c : {100, 101, 102})
        set(c, {0, 0, 0, 1});
    } else if (!all && !has(21)) {
      // Leaves: they do not have objectSpaceUpVectorHalf, and get the same from above and below.
      for (const uint32_t c : {40, 41})
        set(c, {1, 1, 1, 1});
      exposure = {1, 1, 1, 1};
      unlit->white = textures & ((has(92) ? 1u : 0) | (has(93) ? 0x402u : 0));
    } else if (has(42)) {  // frameDimensions, for the place in cloudMap.
      for (const uint32_t c : {40, 41})
        set(c, {});
      // It has the first slot that nothing else of the shader has: the light of the level, the
      // two images for baseTexture and normalTexture, the blend of an impostor and what glows.
      uint32_t taken = 0xc;
      if (all)
        taken = 0;
      else
        taken |= (has(92) ? 1u : 0) | (has(93) ? 0x402u : 0) | (has(88) ? 0x10u : 0) |
                 (has(74) ? 0x20u : 0);
      const uint32_t left = textures & ~taken;
      if (!left)
        return nullptr;
      unlit->white = left & (~left + 1);
    } else {
      // As much light from below as the sky takes away, so that nothing shines.
      set(21, {0, 0, 0, 1});
      set(40, {-1, -1, -1, -1});
      set(41, {1, 1, 1, 1});
      exposure = {1, 1, 1, 1};
      unlit->white = textures & ((has(92) ? 1u : 0) | (has(93) ? 0x402u : 0));
    }
    set(25, exposure);
    // groundEmission, skyEmission and the light that the level gives to itself.
    for (const uint32_t c : {33, 40, 41})
      if (c != 33 || !all)  // The ground has its sun in that.
        put(unlit->dark_pixel, used, c, figure ? std::array{1e-6f, 1e-6f, 1e-6f, 1e-6f}
                                               : std::array<float, 4>{});
    if (figure)
      for (const uint32_t c : {100, 101, 102})
        put(unlit->dark_pixel, used, c, {});
    // LightEmissionTextureMultiplier. Suits have other things there.
    if (!all && !figure && has(74)) {
      unlit->glows = true;
      for (const uint32_t c : {23, 30, 33, 40, 41})
        put(unlit->glow_pixel, used, c, {});
      put(unlit->glow_pixel, used, 25, {0.25f, 0.25f, 0.25f, 0.25f});
    }
    known->second = std::move(unlit);
    return known->second.get();
  }
  // What has the form of a missile. Whether it flies is for missiles.h to say.
  void FindLongShapeOf(const CaptureShader &vs, NativeIronManDraw &draw) {
    if (vs.Bindings().empty() || draw.streams.empty() || draw.indices.size() < 24 ||
        draw.indices.size() > 12000 ||
        (vs.GetConstantRegisterMap().float_bitmap[1] >> 46 & 1))  // boneMatrices in c110.
      return;
    const auto &stream = draw.streams[0];
    if (stream.used < 64)
      return;
    uint64_t key = (uint64_t(stream.address) << 32 | stream.used) ^
                   HashXXH3(std::span<const uint8_t>(stream.data + stream.used / 2, 32));
    for (const uint64_t part : {draw.index_key, uint64_t(draw.indices.size()),
                                uint64_t(draw.system.vertex_index_offset), draw.vs_key})
      key = (key ^ part) * 0x9e3779b97f4a7c15ull;
    if (long_shapes_.size() > 16384)
      long_shapes_.clear();
    auto [known, fresh] = long_shapes_.try_emplace(key);
    if (fresh)
      for (size_t i = 0; i < vs.Bindings()[0].attributes.size(); ++i)
        if (const auto attribute = AttributeOf(vs, draw, 0, i); attribute.Words() >= 2) {
          known->second = ironman::d3d12::FindLongShape(attribute, draw.indices,
                                                        draw.system.vertex_index_offset);
          break;
        }
    if (!known->second.is)
      return;
    NativeGlow glow;
    glow.kind = GlowKind::kMissile;
    glow.from = known->second.from;
    glow.to = known->second.to;
    glow.name = key;
    draw.glows.push_back(glow);
  }
  void FindSuitLightsOf(const CaptureShader &vs, NativeIronManDraw &draw,
                        const xenos::RegisterFile &regs) {
    using Format = xenos::VertexFormat;
    if (vs.Bindings().empty() || draw.streams.empty() ||
        !(vs.GetConstantRegisterMap().float_bitmap[1] >> 46 & 1))  // boneMatrices in c110.
      return;
    const auto &stream = draw.streams[0];
    if (stream.used < 64)
      return;
    const uint64_t key = (uint64_t(stream.address) << 32 | stream.used) ^
                         HashXXH3(std::span<const uint8_t>(stream.data + stream.used / 2, 32));
    if (suit_lights_.size() > 256)
      suit_lights_.clear();
    auto [known, fresh] = suit_lights_.try_emplace(key);
    if (fresh) {
      std::optional<ironman::d3d12::GlowAttribute> position, weights, bones;
      for (size_t i = 0; i < vs.Bindings()[0].attributes.size(); ++i) {
        // After the position come the weights of four bones, and then their numbers.
        auto attribute = AttributeOf(vs, draw, 0, i);
        if (!position && attribute.Words() >= 3) {
          position = attribute;
        } else if (attribute.format == Format::k_8_8_8_8 && !bones) {
          attribute.is_integer = weights.has_value();
          (weights ? bones : weights) = attribute;
        }
      }
      if (position && weights && bones)
        known->second = ironman::d3d12::FindSuitLights(*position, *weights, *bones);
    }
    const auto *c = reinterpret_cast<const float *>(
        &regs.values[uint32_t(xenos::Register::SHADER_CONSTANT_000_X) + 110 * 4]);
    for (uint32_t i = 0; i < known->second.count; ++i) {
      const auto &light = known->second.lights[i];
      const float *bone = c + size_t(light.bone) * 12;
      NativeGlow glow;
      glow.kind = light.kind;
      for (size_t k = 0; k < 3; ++k) {
        const float *row = bone + k * 4;
        glow.from[k] =
            row[0] * light.at[0] + row[1] * light.at[1] + row[2] * light.at[2] + row[3];
        glow.to[k] = glow.from[k] + row[2];  // Suits look along z.
      }
      draw.glows.push_back(glow);
    }
  }
  NativeTexture PrepareTexture(const DXBCShader::TextureBinding &binding) {
    NativeTexture texture{};
    texture.binding = binding;
    texture.fetch = register_file_->GetTextureFetch(binding.fetch_constant);
    texture.fetch_key = HashXXH3(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(&texture.fetch),
        sizeof(texture.fetch)));
    auto metadata = texture_metadata_.find(texture.fetch_key);
    if (metadata == texture_metadata_.end()) {
      TextureMetadata entry{};
      if (texture.fetch.type == xenos::FetchConstantType::kTexture &&
          xenos::TextureInfo::FromFetchConstant(texture.fetch,
                                                &entry.info) &&
          (entry.info.dimension == xenos::DataDimension::k2DOrStacked ||
          entry.info.dimension == xenos::DataDimension::kCube) &&
          entry.info.memory.base_address &&
          entry.info.memory.base_size <= 32 * 1024 * 1024) {
        const auto layout = xenos::GetGuestTextureLayout(
            entry.info.dimension, texture.fetch.pitch,
            entry.info.width_minus_1 + 1, entry.info.height_minus_1 + 1,
            entry.info.depth_or_array_size_minus_1 + 1, entry.info.is_tiled,
            entry.info.format, entry.info.has_packed_mips, true, 0);
        entry.size = layout.base.level_data_extent_bytes;
        if (entry.size > 32 * 1024 * 1024)
          entry.size = 0;
      }
      if (texture_metadata_.size() > 8192)
        texture_metadata_.clear();
      metadata = texture_metadata_.emplace(texture.fetch_key, entry).first;
    }
    texture.info = metadata->second.info;
    texture.size = metadata->second.size;
    if (texture.size) {
      // Only immutable descriptor/layout metadata is cached. Resident
      // memory and dirty-page generations are validated afresh for
      // execution.
      texture.data = GetPhysicalForRead(
          physical_memory_, texture.info.memory.base_address, texture.size);
    }
    texture.swizzled_signs = xenos::SwizzleSigns(texture.fetch);
    return texture;
  }
  uint64_t swap_count_ = 0;
  std::unordered_map<uint64_t, ironman::d3d12::Point> mean_colors_;
  std::unordered_set<uint64_t> noted_effects_;
  std::unordered_map<uint64_t, ironman::d3d12::SuitLights> suit_lights_;
  std::unordered_map<uint64_t, ironman::d3d12::LongShape> long_shapes_;
  std::map<std::pair<const void *, const void *>, std::unique_ptr<UnlitShader>> unlit_shaders_;
  NativeIronManDraw scratch_draw_;
  // The last draw, whose results are still in scratch_draw_.
  ironman::d3d12::RepeatedDraw last_draw_;
  CaptureShader *last_vs_ = nullptr, *last_ps_ = nullptr;
  IronManDrawInfo last_info_{};
  const XenosSettings &settings_ = GetXenosSettings();
  GuestTranslator translator_{settings_};
  std::unordered_map<u64, std::unique_ptr<CaptureShader>> shaders_;
  std::unordered_map<u64, ironman::d3d12::ConvertedIndices> converted_indices_;
  struct TextureMetadata {
    xenos::TextureInfo info{};
    u32 size = 0;
  };
  std::unordered_map<u64, TextureMetadata> texture_metadata_;
  string::StringBuffer disassembly_;
};
} // namespace
IronManGraphicsDriver::IronManGraphicsDriver() = default;
IronManGraphicsDriver::~IronManGraphicsDriver() = default;
std::string IronManGraphicsDriver::ReadSetting(std::string_view name) const {
  if (settings_ == nullptr)
    return {};
  const auto setting = settings_->Find(name);
  return setting ? (*setting)->GetText() : std::string{};
}
namespace {
std::pair<uint32_t, uint32_t> ReadPair(const std::string &text, char between) {
  std::pair<uint32_t, uint32_t> both{0, 0};
  const char *end = text.data() + text.size();
  const auto first = std::from_chars(text.data(), end, both.first);
  if (first.ec == std::errc{} && first.ptr != end && *first.ptr == between)
    std::from_chars(first.ptr + 1, end, both.second);
  return both;
}
// "1920x1080", or "1080p" as in older files. "auto" becomes 0, which is the display.
std::pair<uint32_t, uint32_t> ReadSize(const std::string &text) {
  const auto size = ReadPair(text, 'x');
  if (size.first && !size.second && text.ends_with('p'))
    return {size.first * 16 / 9, size.first};
  return size;
}
} // namespace
void IronManGraphicsDriver::ApplyVideoSettings() {
  const auto number = [this](std::string_view name, int fallback) {
    const std::string text = ReadSetting(name);
    int value = fallback;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
  };
  IronManVideoOptions options;
  options.vsync = ReadSetting("ironman.video_vsync") == "true";
  options.keep_aspect = ReadSetting("ironman.video_aspect") != "stretch";
  options.anisotropy =
      uint32_t(std::clamp(number("ironman.video_anisotropy", 1), 1, 16));
  options.brightness =
      float(std::clamp(number("ironman.video_brightness", 100), 50, 200)) /
      100.0f;
  const std::string smoothing = ReadSetting("ironman.video_antialiasing");
  options.smoothing = smoothing == "fxaa" ? 1 : smoothing == "smaa" ? 2 : smoothing == "taa" ? 3 : 0;
  options.samples = smoothing == "msaa2x"   ? 2
                    : smoothing == "msaa4x" ? 4
                    : smoothing == "msaa8x" ? 8
                                            : 1;
  // It smooths edges by itself, so it takes the place of anti-aliasing.
  if (ReadSetting("ironman.video_upscaling") == "fsr3" && IronManCanUpscale()) {
    const std::string quality = ReadSetting("ironman.video_upscaling_quality");
    options.smoothing = 4;
    options.samples = 1;
    options.upscaling = quality == "native"        ? 1.0f
                        : quality == "ultra"       ? 1.3f
                        : quality == "balanced"    ? 1.7f
                        : quality == "performance" ? 2.0f
                        : quality == "ultra_performance" ? 3.0f
                                                   : 1.5f;
    if (quality == "auto") {
      // As SetFrameRate in graphics_menu.cpp has it.
      const int most = int(IronManDisplayRate());
      options.upscaling_rate = float(
          std::clamp(number("ironman.video_frame_rate", 60), 30, most >= 30 ? most : 1000));
    }
  }
  const std::string sharpening = ReadSetting("ironman.video_sharpening");
  options.hdr = ReadSetting("ironman.video_hdr") == "on";
  options.hdr_paper = float(number("ironman.video_hdr_paper_white", 200));
  options.hdr_peak = float(number("ironman.video_hdr_peak", 0));
  options.hdr_hud = float(number("ironman.video_hdr_ui", 200));
  options.hdr_shadows = float(number("ironman.video_hdr_shadows", 50)) / 100;
  options.sharpening = sharpening == "high"     ? 2.6f
                       : sharpening == "medium" ? 1.7f
                       : sharpening == "low"    ? 0.9f
                                                : 0.0f;
  options.rays = ReadSetting("ironman.video_ray_tracing") == "occlusion";
  const std::string sun = ReadSetting("ironman.video_sun_shadows");
  options.ray_level_shadows = sun == "all";
  options.ray_shadows = sun == "moving" || options.ray_level_shadows;
  options.ray_reflections = ReadSetting("ironman.video_reflections") == "on";
  options.ray_light = ReadSetting("ironman.video_global_illumination") == "on";
  const std::string ray_quality = ReadSetting("ironman.video_ray_quality");
  options.ray_quality = ray_quality == "low"     ? 0
                        : ray_quality == "high"  ? 2
                        : ray_quality == "ultra" ? 3
                                                 : 1;
  rays_on.store(options.rays || options.ray_shadows || options.ray_reflections ||
                    options.ray_light,
                std::memory_order_relaxed);
  options.paths = ReadSetting("ironman.video_path_tracing") == "on";
  if (options.paths) {
    // It has all of these in it, or needs what they find.
    options.rays = false;
    options.ray_shadows = options.ray_level_shadows = true;
    options.ray_reflections = options.ray_light = true;
    rays_on.store(true, std::memory_order_relaxed);
  }
  unlit_on.store(options.paths, std::memory_order_relaxed);
  // All light is a part of path tracing.
  options.lamps = options.paths || ReadSetting("ironman.video_enhanced_lighting") == "on";
  glows_on.store(options.lamps, std::memory_order_relaxed);
  IronManSetVideoOptions(&options);
  if (!ready_)
    return;
  if (std::string resolution = ReadSetting("ironman.video_resolution");
      resolution != resolution_) {
    const auto [width, height] = ReadSize(resolution);
    IronManChangeRenderSize(width, height);
    REXGPU_INFO("IRONMAN_VIDEO setting changed to {}", resolution);
    resolution_ = std::move(resolution);
  }
}
Result<void> IronManGraphicsDriver::SetSurface(const NativeWindow &w) {
  if (w.type != NativeWindow::Type::kWin32)
    return Err(ErrorCategory::kRuntime, "Native D3D12 needs a Win32 window");
  const std::string resolution = ReadSetting("ironman.video_resolution");
  const std::string shape = ReadSetting("ironman.video_shape");
  const auto [width, height] = ReadSize(resolution);
  resolution_ = resolution;
  const auto [wide, high] = ReadPair(shape, ':');
  IronManSelectRenderSize(w.window, width, height, high ? double(wide) / high : 0);
  ApplyVideoSettings();
  if (!IronManInitialize(w.window))
    return Err(ErrorCategory::kRuntime,
               "Native D3D12 initialization failed");
  IronManVideoStatus status;
  IronManGetVideoStatus(&status);
  REXGPU_INFO("IRONMAN_VIDEO setting={} shape={} render={}x{} output={}x{}", resolution, shape,
              status.render_width, status.render_height, status.output_width,
              status.output_height);
  PrepareShaders(*this);
  ready_ = true;
  return Ok();
}
bool IronManGraphicsDriver::BeginPresent() {
  if (!ready_)
    return false;
  ApplyVideoSettings();
  overlay_drawn_ = false;
  return true;
}
void IronManGraphicsDriver::RenderOverlays(ImDrawData &data) {
  static_assert(sizeof(ImDrawVert) == sizeof(IronManOverlayVertex) &&
                offsetof(ImDrawVert, uv) == offsetof(IronManOverlayVertex, u) &&
                offsetof(ImDrawVert, col) ==
                    offsetof(IronManOverlayVertex, color));
  static_assert(sizeof(ImDrawIdx) == sizeof(uint16_t));
  std::vector<std::vector<uint8_t>> pixels;
  std::vector<IronManOverlayTexture> created;
  std::vector<uint64_t> destroyed;
  if (data.Textures)
    for (ImTextureData *texture : *data.Textures) {
      const auto old = uint64_t(texture->TexID);
      if (texture->Status == ImTextureStatus_WantCreate ||
          texture->Status == ImTextureStatus_WantUpdates) {
        if (!texture->Pixels || texture->Width <= 0 || texture->Height <= 0)
          continue;
        const size_t count = size_t(texture->Width) * size_t(texture->Height);
        const auto *source = static_cast<const uint8_t *>(texture->GetPixels());
        auto &rgba = pixels.emplace_back(count * 4, uint8_t(255));
        if (texture->Format == ImTextureFormat_Alpha8)
          for (size_t i = 0; i < count; ++i)
            rgba[i * 4 + 3] = source[i];
        else
          std::memcpy(rgba.data(), source, count * 4);
        if (texture->Status == ImTextureStatus_WantUpdates && old)
          destroyed.push_back(old);
        const u64 id = next_texture_++;
        created.push_back({id, uint32_t(texture->Width),
                           uint32_t(texture->Height), rgba.data()});
        texture->SetTexID(ImTextureID(id));
        texture->SetStatus(ImTextureStatus_OK);
      } else if (texture->Status == ImTextureStatus_WantDestroy) {
        if (old)
          destroyed.push_back(old);
        texture->SetTexID(ImTextureID_Invalid);
        texture->SetStatus(ImTextureStatus_Destroyed);
      }
    }
  std::vector<IronManOverlayVertex> vertices;
  std::vector<uint16_t> indices;
  std::vector<IronManOverlayDraw> draws;
  vertices.reserve(size_t(std::max(data.TotalVtxCount, 0)));
  indices.reserve(size_t(std::max(data.TotalIdxCount, 0)));
  for (const ImDrawList *list : data.CmdLists) {
    const auto vertex_base = int32_t(vertices.size());
    const auto index_base = uint32_t(indices.size());
    const auto *first =
        reinterpret_cast<const IronManOverlayVertex *>(list->VtxBuffer.Data);
    vertices.insert(vertices.end(), first, first + list->VtxBuffer.Size);
    for (size_t i = size_t(vertex_base); i < vertices.size(); ++i) {
      vertices[i].x -= data.DisplayPos.x;
      vertices[i].y -= data.DisplayPos.y;
    }
    indices.insert(indices.end(), list->IdxBuffer.Data,
                   list->IdxBuffer.Data + list->IdxBuffer.Size);
    for (const ImDrawCmd &command : list->CmdBuffer) {
      if (command.UserCallback || !command.ElemCount)
        continue;
      draws.push_back({command.ElemCount, index_base + command.IdxOffset,
                       vertex_base + int32_t(command.VtxOffset),
                       uint64_t(command.GetTexID()),
                       {command.ClipRect.x - data.DisplayPos.x,
                        command.ClipRect.y - data.DisplayPos.y,
                        command.ClipRect.z - data.DisplayPos.x,
                        command.ClipRect.w - data.DisplayPos.y}});
    }
  }
  const IronManOverlayFrame frame{
      vertices.data(),           indices.data(),
      draws.data(),              created.data(),
      destroyed.data(),          uint32_t(vertices.size()),
      uint32_t(indices.size()),  uint32_t(draws.size()),
      uint32_t(created.size()),  uint32_t(destroyed.size()),
      data.DisplaySize.x,        data.DisplaySize.y};
  IronManSubmitOverlay(&frame);
  overlay_drawn_ = overlay_visible_ = true;
}
void IronManGraphicsDriver::EndPresent() {
  if (!overlay_drawn_ && overlay_visible_) {
    IronManSubmitOverlay(nullptr);
    overlay_visible_ = false;
  }
}
void IronManGraphicsDriver::CreateProvider(bool) {}
std::unique_ptr<CommandProcessor>
IronManGraphicsDriver::CreateCommandProcessor() {
  return std::make_unique<CaptureProcessor>(
      this, title_info_, *physical_memory_, *write_watch_, *guest_interrupts_);
}
} // namespace rex::gpu::null
