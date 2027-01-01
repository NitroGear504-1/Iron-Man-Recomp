// SPDX-License-Identifier: GPL-3.0-only
// The colors of all that rays can hit, for path tracing. The title's own shaders give these too,
// with the constants of unlit.h: each model is drawn once into one large image, where its
// triangles have the same place for as long as it is in use. Each two of them share a square. A
// ray knows which triangle it hits and where, and so where its color is, see ray_hits.hlsli.
// What has holes leaves them in alpha, where 1 is a hole and less than a half is none. What glows has a second place.
// The title's textures are sampled as they are, so each place is drawn a few times, a part of a
// pixel apart, and has the mean. Later it is drawn again now and then, as things change.
#pragma once

// Part of native_d3d12.cpp, which has the helpers and headers that this uses.

class Paint {
public:
  static constexpr uint32_t kWide = 8192, kHigh = 8192;
  static constexpr uint32_t kBlock = 128;  // As kPaintWide in ray_hits.hlsli.
  static constexpr uint32_t kColumns = kWide / kBlock, kRows = kHigh / kBlock;
  static constexpr uint32_t kSamples = 4;  // Of the first time.
  static constexpr uint32_t kMostNew = 48, kMostAgain = 12, kMostIndices = 1500000;
  static constexpr DXGI_FORMAT kColor = Unlit::kColor;
  static constexpr auto kRead = D3D12_RESOURCE_STATES(
      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

  // What is drawn in this frame: a draw of the title, and how often.
  struct Job {
    size_t draw = 0;
    uint64_t name = 0;
    uint32_t vertices = 0;
    uint32_t samples = 0, before = 0;  // How often it was drawn until now.
  };
  // One of these times, after the constants of the title for the system. As in kPaintGS.
  struct Tile {
    float size, wide, high, unused, shift[2], unused_too[2];
  };
  static_assert(sizeof(Tile) == 32);

  void Start(ID3D12Device *device, const std::filesystem::path &output) {
    device_ = device;
    output_ = output;
  }
  // With nothing in flight.
  void Set(bool on) {
    on_ = on && !failed_;
    if (!on_)
      ReleaseMemory();
  }
  bool On() const { return on_; }
  void Release() {
    ReleaseMemory();
    gs_.Reset();
    targets_.Reset();
    device_.Reset();
    on_ = false;
  }
  ID3D12Resource *Image() const { return image_.Get(); }
  // For a pipeline with the title's shaders.
  D3D12_SHADER_BYTECODE Squares() {
    if (!gs_)
      gs_ = CompileSquares();
    return {gs_->GetBufferPointer(), gs_->GetBufferSize()};
  }

  // Gives each model its place, and says what has to be drawn for that. `name_of` names what a
  // draw looks like, or gives 0 where it cannot be drawn yet.
  template <class NameOf, class FormOf, class GlowsOf>
  std::vector<Job> Plan(std::vector<RayTracing::Model> &models, uint64_t frame, NameOf &&name_of,
                        FormOf &&form_of, GlowsOf &&glows_of) {
    std::vector<Job> jobs;
    if (!on_ || failed_)
      return jobs;
    try {
      if (!image_)
        MakeImage();
    } catch (const std::exception &e) {
      Note(e.what());
      failed_ = true;
      ReleaseMemory();
      return jobs;
    }
    frame_ = frame;
    uint64_t indices = 0;
    size_t fresh = 0;
    std::vector<std::pair<uint64_t, size_t>> old;
    for (size_t i = 0; i < models.size(); ++i) {
      auto &model = models[i];
      const uint32_t vertices = model.repeats ? model.repeats * 3 : model.vertices;
      const uint64_t name = name_of(model);
      if (!name)
        continue;
      auto found = entries_.find(name);
      if (found == entries_.end()) {
        if (fresh >= kMostNew || indices > kMostIndices)
          continue;
        Entry entry;
        if (!Place(vertices / 3, model.holed, glows_of(model), entry)) {
          ++crowded_;
          continue;
        }
        entry.form = form_of(model);
        found = entries_.emplace(name, entry).first;
        ++fresh;
        indices += uint64_t(vertices) * kSamples * (entry.glow == UINT32_MAX ? 1 : 2);
        jobs.push_back({model.draw, name, vertices, kSamples, 0});
        found->second.samples = kSamples;
        found->second.painted = frame;
      } else if (found->second.samples == 0) {  // That frame was lost.
        if (indices > kMostIndices)
          continue;
        indices += uint64_t(vertices) * kSamples;
        jobs.push_back({model.draw, name, vertices, kSamples, 0});
        found->second.samples = kSamples;
        found->second.painted = frame;
      } else if (found->second.used != frame && found->second.painted + 20 < frame) {
        old.emplace_back(found->second.painted, i);
      }
      auto &entry = found->second;
      entry.used = frame;
      model.look.at = entry.at;
      model.look.size = entry.size | model.repeats << 8;
      model.look.glow = entry.glow;
      names_[model.draw] = name;
    }
    const size_t again = std::min<size_t>(old.size(), kMostAgain);
    std::ranges::partial_sort(old, old.begin() + ptrdiff_t(again));
    for (size_t k = 0; k < again && indices < kMostIndices; ++k) {
      const auto &model = models[old[k].second];
      const uint64_t name = names_[model.draw];
      auto &entry = entries_.find(name)->second;
      const uint32_t vertices = model.repeats ? model.repeats * 3 : model.vertices;
      indices += vertices;
      jobs.push_back({model.draw, name, vertices, 1, entry.samples});
      entry.samples = std::min(entry.samples + 1, 1u << 20);
      entry.painted = frame;
    }
    names_.clear();
    drawn_ += jobs.size();
    if (frame % 256 == 0)
      std::erase_if(entries_, [&](auto &item) {
        if (item.second.used + 1800 > frame)
          return false;
        Free(item.second);
        return true;
      });
    if (++frames_ % 600 == 60) {
      std::set<uint64_t> forms;
      for (const auto &[name, entry] : entries_)
        forms.insert(entry.form);
      Note("forms " + std::to_string(forms.size()) + ' ' +
           "painted " + std::to_string(entries_.size()) + " blocks " + std::to_string(taken_) +
           " of " + std::to_string(kColumns * kRows) + " models " + std::to_string(models.size()) +
           " drawn " + std::to_string(drawn_) + " no room " + std::to_string(crowded_));
      crowded_ = drawn_ = 0;
    }
    return jobs;
  }
  // Something that was planned was not drawn.
  void Drop(const Job &job) {
    if (const auto found = entries_.find(job.name); found != entries_.end())
      found->second.samples = job.before;
  }
  // From another thread, where a pipeline could not be made.
  void Stop() { on_ = false; }
  // Direct3D refused the frame, so nothing that it painted is there.
  void LoseFrame() {
    empty_ = true;
    for (auto &[name, entry] : entries_)
      entry.samples = 0;
  }

  void Begin(ID3D12GraphicsCommandList *list) {
    Barrier(list, image_.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto target = targets_->GetCPUDescriptorHandleForHeapStart();
    if (empty_)
      list->ClearRenderTargetView(target, kHole, 0, nullptr);
    empty_ = false;
    list->OMSetRenderTargets(1, &target, FALSE, nullptr);
  }
  void End(ID3D12GraphicsCommandList *list) {
    list->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    Barrier(list, image_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
  }
  // Sets where one of the times of a job goes, and how much it counts there.
  Tile SetTile(ID3D12GraphicsCommandList *list, const Job &job, uint32_t sample, bool glow) const {
    const auto &entry = entries_.find(job.name)->second;
    const uint32_t at = glow ? entry.glow : entry.at;
    const float high = float(entry.blocks * kBlock);
    const D3D12_VIEWPORT view{float(at & 0xffff), float(at >> 16), float(kBlock), high, 0, 1};
    const D3D12_RECT part{LONG(at & 0xffff), LONG(at >> 16), LONG((at & 0xffff) + kBlock),
                          LONG((at >> 16) + entry.blocks * kBlock)};
    const uint32_t number = job.before + sample;
    if (number == 0)
      list->ClearRenderTargetView(targets_->GetCPUDescriptorHandleForHeapStart(), kHole, 1, &part);
    list->RSSetViewports(1, &view);
    list->RSSetScissorRects(1, &part);
    const float share = 1.0f / float(std::min(number + 1, 8u));
    // Alpha is that of the first few times. What two of the four have comes to a half there.
    const float factor[4] = {share, share, share, number < kSamples ? 0.2929f : 0.0f};
    list->OMSetBlendFactor(factor);
    Tile tile{};
    tile.size = float(entry.size);
    tile.wide = float(kBlock / entry.size);
    tile.high = high;
    // The first one is right in the middle, so that no pixel of a triangle is left out.
    tile.shift[0] = number ? std::fmod(0.5f + float(number % 1024) * 0.7548777f, 1.0f) - 0.5f : 0;
    tile.shift[1] = number ? std::fmod(0.5f + float(number % 1024) * 0.5698403f, 1.0f) - 0.5f : 0;
    return tile;
  }
  bool Glows(const Job &job) const {
    const auto found = entries_.find(job.name);
    return found != entries_.end() && found->second.glow != UINT32_MAX;
  }
  static void SetBlend(D3D12_GRAPHICS_PIPELINE_STATE_DESC &p) {
    auto &blend = p.BlendState.RenderTarget[0];
    blend.BlendEnable = TRUE;
    blend.SrcBlend = D3D12_BLEND_BLEND_FACTOR;
    blend.DestBlend = D3D12_BLEND_INV_BLEND_FACTOR;
    blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
    blend.DestBlendAlpha = D3D12_BLEND_INV_BLEND_FACTOR;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
  }

private:
  static constexpr float kHole[4] = {0, 0, 0, 1};
  struct Entry {
    uint32_t at = 0, size = 0, glow = UINT32_MAX, blocks = 0;
    uint64_t used = 0, painted = 0;
    uint32_t samples = 0;
    uint64_t form = 0;  // For the log.
  };

  void Note(const std::string &text) {
    if (notes_++ < 300)
      std::ofstream(output_ / "path-tracing.txt", std::ios::app) << text << '\n';
  }
  void ReleaseMemory() {
    image_.Reset();
    entries_.clear();
    names_.clear();
    columns_.fill(0);
    taken_ = 0;
    empty_ = true;
  }
  // Larger squares for a few triangles than for many. What has holes needs more.
  bool Place(uint32_t triangles, bool holed, bool glows, Entry &entry) {
    const uint32_t squares = (triangles + 1) / 2;
    // Shadows of leaves and grass show each pixel of them.
    constexpr std::pair<uint32_t, uint32_t> kSolid[] = {{32, 1}, {16, 2}, {8, 8}, {4, kRows}},
                                            kHoled[] = {{128, 8}, {64, 8}, {32, 8}, {16, 12}, {8, 16},
                                                        {4, kRows}};
    for (const auto &[size, most] : holed ? std::span<const std::pair<uint32_t, uint32_t>>(kHoled)
                                          : std::span<const std::pair<uint32_t, uint32_t>>(kSolid)) {
      const uint32_t each = (kBlock / size) * (kBlock / size);
      const uint32_t blocks = (squares + each - 1) / each;
      if (!blocks || blocks > most)
        continue;
      entry.size = size;
      entry.blocks = blocks;
      entry.at = Take(blocks);
      if (entry.at == UINT32_MAX) {
        MakeRoom();
        entry.at = Take(blocks);
      }
      if (entry.at == UINT32_MAX)
        continue;
      // Without room for that it does not glow, which is no reason to have no color.
      entry.glow = glows ? Take(blocks) : UINT32_MAX;
      return true;
    }
    return false;
  }
  // What is not in view now gives up its place. Frames before this one are drawn before this
  // one writes there.
  void MakeRoom() {
    if (room_made_ == frame_)
      return;
    room_made_ = frame_;
    std::erase_if(entries_, [&](auto &item) {
      if (item.second.used + 60 > frame_)
        return false;
      Free(item.second);
      return true;
    });
  }
  // Blocks below each other.
  uint32_t Take(uint32_t count) {
    const uint64_t mask = count >= 64 ? ~0ull : (1ull << count) - 1;
    for (uint32_t column = 0; column < kColumns; ++column) {
      const uint64_t taken = columns_[column];
      if (taken == ~0ull)
        continue;
      for (uint32_t row = 0; row + count <= kRows; ++row)
        if (!(taken & mask << row)) {
          columns_[column] |= mask << row;
          taken_ += count;
          return column * kBlock | row * kBlock << 16;
        }
    }
    return UINT32_MAX;
  }
  void Free(const Entry &entry) {
    const uint64_t mask = entry.blocks >= 64 ? ~0ull : (1ull << entry.blocks) - 1;
    for (const uint32_t at : {entry.at, entry.glow})
      if (at != UINT32_MAX) {
        columns_[(at & 0xffff) / kBlock] &= ~(mask << (at >> 16) / kBlock);
        taken_ -= entry.blocks;
      }
  }
  void MakeImage() {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = kWide;
    desc.Height = kHigh;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = kColor;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = kColor;
    std::copy_n(kHole, 4, clear.Color);
    const auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
    Check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kRead, &clear,
                                           IID_PPV_ARGS(&image_)),
          "Image for the colors that rays hit");
    if (!targets_) {
      D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
      heap_desc.NumDescriptors = 1;
      heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
      Check(device_->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&targets_)),
            "Target heap for the colors that rays hit");
    }
    device_->CreateRenderTargetView(image_.Get(), nullptr,
                                    targets_->GetCPUDescriptorHandleForHeapStart());
    empty_ = true;
  }
  static ComPtr<ID3DBlob> CompileSquares() {
    using System = rex::gpu::DXBCShaderTranslator::SystemConstants;
    constexpr size_t kSystem = (sizeof(System) + 15) / 16;
    // As the other one for the title's shaders, see rectangle_gs.
    std::string code = "#define SYSTEM " + std::to_string(kSystem) + "\nstruct V{";
    std::string copy;
    for (unsigned i = 0; i < 16; ++i) {
      const std::string number = std::to_string(i);
      code += "float4 t" + number + ":TEXCOORD" + number + ";";
      copy += "corner.t" + number + "=input[i].t" + number + "+(input[1].t" + number +
              "-input[0].t" + number + ")*move.x+(input[2].t" + number + "-input[0].t" + number +
              ")*move.y;";
    }
    code += "float4 p:SV_Position;};\n#define COPY " + copy + "\n";
    code += kPaintGS;
    ComPtr<ID3DBlob> shader, error;
    if (FAILED(D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr, "main", "gs_5_0",
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &shader, &error)))
      throw std::runtime_error(
          std::string("Shader for the colors that rays hit: ") +
          (error ? static_cast<const char *>(error->GetBufferPointer()) : "not compiled"));
    return shader;
  }
  // The first triangle of a square has the pixels whose x and y come to less than its size, and
  // the second one the rest, from the other corner. See TexelOf in ray_hits.hlsli.
  static constexpr char kPaintGS[] = R"hlsl(
cbuffer S : register(b0) {
  float4 system[SYSTEM];
  float4 tile;   // The size of a square, how many are beside each other and how high all are.
  float4 shift;
};
[maxvertexcount(3)]
void main(triangle V input[3], uint number : SV_PrimitiveID, inout TriangleStream<V> strip) {
  uint square = number >> 1, wide = uint(tile.y + 0.5);
  float2 first = float2(square % wide, square / wide) * tile.x;
  // Another time has the same pixels, but what is a part of a pixel beside them.
  float2 move = shift.xy / tile.x;
  [unroll]
  for (uint i = 0; i < 3; ++i) {
    float2 along = float2(i == 1 ? 1 : 0, i == 2 ? 1 : 0);
    float2 spot = (number & 1) != 0 ? tile.x - along * (tile.x - 0.5) : along * (tile.x + 0.5);
    V corner;
    COPY
    spot += first;
    corner.p = float4(spot.x / 64 - 1, 1 - spot.y * 2 / tile.z, 0.5, 1);
    strip.Append(corner);
  }
}
)hlsl";

  ComPtr<ID3D12Device> device_;
  std::filesystem::path output_;
  ComPtr<ID3D12Resource> image_;
  ComPtr<ID3D12DescriptorHeap> targets_;
  ComPtr<ID3DBlob> gs_;
  std::unordered_map<uint64_t, Entry> entries_;
  std::unordered_map<size_t, uint64_t> names_;
  std::array<uint64_t, kColumns> columns_{};
  uint32_t taken_ = 0, notes_ = 0;
  uint64_t frame_ = 0, frames_ = 0, drawn_ = 0, crowded_ = 0, room_made_ = UINT64_MAX;
  std::atomic<bool> on_{false};
  bool failed_ = false, empty_ = true;
};
