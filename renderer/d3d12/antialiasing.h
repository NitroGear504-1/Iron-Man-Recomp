// SPDX-License-Identifier: GPL-3.0-only
// Settings > Video > Anti-Aliasing: FXAA, SMAA and TAA, which work on the finished scene
// before the HUD is on it. MSAA is not here: its targets just have more samples. Sharpening
// is, as the last pass for all of them.
#pragma once

// Part of native_d3d12.cpp, which has the helpers and headers that this uses.

// With kUpscale it only makes the motion vectors, for upscaler.h.
enum class SmoothingMode : uint32_t { kNone, kFxaa, kSmaa, kTaa, kUpscale };

class Antialiasing {
  // What an image is in between two passes. A frame that Direct3D refuses then leaves
  // nothing behind.
  static constexpr auto kRest = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
  enum View { kScene, kVelocity, kKept0, kKept1, kEdges, kBlends, kAreas, kSearches, kViews };
  static constexpr uint32_t kTableSize = 5;
  struct Image {
    ComPtr<ID3D12Resource> texture;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
  };
  // In 32-bit values, as in kAntialiasingCommon.
  struct Constants {
    float motion[16]{};
    float size[4]{};
    float jitter[2]{};
    uint32_t first = 0;
    float unused = 0;
  };
  static_assert(sizeof(Constants) == 24 * 4);

  ID3D12Device *device_ = nullptr;
  SmoothingMode mode_ = SmoothingMode::kNone;
  uint32_t width_ = 0, height_ = 0;            // What is in use of the images,
  uint32_t room_width_ = 0, room_height_ = 0;  // and their size. See RoomWidth.
  std::array<Image, kViews> images_;
  ComPtr<ID3D12DescriptorHeap> targets_;
  uint32_t target_step_ = 0, view_step_ = 0;
  ComPtr<ID3D12RootSignature> root_, stream_root_;
  ComPtr<ID3D12PipelineState> fxaa_, edges_, weights_, blend_, camera_, object_, temporal_,
      sharpen_;
  ComPtr<ID3D12Resource> streams_[2], counters_;
  uint64_t stream_size_ = 0;
  uint32_t kept_ = 0;           // Which of the two has the last picture.
  uint64_t kept_frame_ = 0;     // And which frame that was. 0 without one.
  bool lookups_ready_ = false;
  float sharpness_ = 0;
  uint32_t sharpen_samples_ = 0;  // Of the targets that its pipeline is for.

public:
  bool Sharpens() const { return sharpness_ > 0 && sharpen_; }
  SmoothingMode Mode() const { return mode_; }
  // Whether it needs to know how things moved.
  bool Moves() const { return mode_ == SmoothingMode::kTaa || mode_ == SmoothingMode::kUpscale; }
  // The motion vectors, between two passes.
  ID3D12Resource *Velocity() const { return images_[kVelocity].texture.Get(); }
  ID3D12RootSignature *StreamRoot() const { return stream_root_.Get(); }

  // `like` is the root signature of the title's own shaders, which the pass that writes
  // vertices needs once more with one flag.
  void Start(ID3D12Device *device, const D3D12_ROOT_SIGNATURE_DESC &like) {
    device_ = device;
    target_step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    view_step_ =
        device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto stream = like;
    stream.Flags |= D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT;
    stream_root_ = Root(stream);

    D3D12_ROOT_PARAMETER parameters[4]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {0, 0, sizeof(Constants) / 4};
    for (UINT i = 1; i < 3; ++i) {
      parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      parameters[i].Descriptor.ShaderRegister = 7 + i;
      parameters[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    }
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kTableSize, 0, 0, 0};
    parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[3].DescriptorTable = {1, &range};
    parameters[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC samplers[2]{};
    for (UINT i = 0; i < 2; ++i) {
      samplers[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_POINT
                             : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
      samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW =
          D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
      samplers[i].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
      samplers[i].ShaderRegister = i;
      samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = 4;
    desc.pParameters = parameters;
    desc.NumStaticSamplers = 2;
    desc.pStaticSamplers = samplers;
    root_ = Root(desc);
  }
  // Only with nothing in flight.
  void SetMode(SmoothingMode mode) {
    if (mode != mode_)
      ReleaseImages();
    mode_ = mode;
    if (mode == SmoothingMode::kFxaa && !fxaa_)
      fxaa_ = Pipeline(kFullScreenVS, std::string(kAntialiasingCommon) + kFastPS, "main",
                       {DXGI_FORMAT_R8G8B8A8_UNORM}, 7);
    if (mode == SmoothingMode::kSmaa && !blend_) {
      const std::string code = std::string(kAntialiasingCommon) + kSmaaBefore +
                               ironman::d3d12::kSmaaLibrary + kSmaaPasses;
      edges_ = Pipeline(kFullScreenVS, code, "EdgesPS", {DXGI_FORMAT_R8G8_UNORM}, 15);
      weights_ = Pipeline(kFullScreenVS, code, "WeightsPS", {DXGI_FORMAT_R8G8B8A8_UNORM}, 15);
      blend_ = Pipeline(kFullScreenVS, code, "BlendPS", {DXGI_FORMAT_R8G8B8A8_UNORM}, 7);
    }
    const std::string common = kAntialiasingCommon;
    if (Moves() && !object_) {
      camera_ = Pipeline(kFullScreenVS, common + kCameraMotionPS, "main",
                         {DXGI_FORMAT_R16G16B16A16_FLOAT}, 15);
      object_ = Pipeline(common + kObjectMotionVS, common + kObjectMotionPS, "main",
                         {DXGI_FORMAT_R16G16B16A16_FLOAT}, 15, true);
    }
    if (mode == SmoothingMode::kTaa && !temporal_) {
      temporal_ = Pipeline(kFullScreenVS, common + kTemporalPS, "main",
                           {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM}, 7);
    }
  }
  // See kSharpenPS, for targets with `samples`. With nothing in flight if there are more or
  // fewer than before.
  void SetSharpness(float sharpness, uint32_t samples) {
    sharpness_ = sharpness;
    if (sharpness <= 0 || (sharpen_ && sharpen_samples_ == samples))
      return;
    sharpen_ = Pipeline(kFullScreenVS, std::string(kAntialiasingCommon) + kSharpenPS, "main",
                        {DXGI_FORMAT_R8G8B8A8_UNORM}, 7, false, samples);
    sharpen_samples_ = samples;
  }
  // Only with nothing in flight.
  void ReleaseImages() {
    images_ = {};
    targets_.Reset();
    for (auto &stream : streams_)
      stream.Reset();
    stream_size_ = 0;
    room_width_ = room_height_ = 0;
    kept_frame_ = 0;
    lookups_ready_ = false;
  }
  void Release() {
    ReleaseImages();
    counters_.Reset();
    fxaa_.Reset();
    edges_.Reset();
    weights_.Reset();
    blend_.Reset();
    camera_.Reset();
    object_.Reset();
    temporal_.Reset();
    sharpen_.Reset();
    sharpness_ = 0;
    root_.Reset();
    stream_root_.Reset();
    mode_ = SmoothingMode::kNone;
    device_ = nullptr;
  }
  // The next picture has nothing to do with the last one.
  void ForgetPicture() { kept_frame_ = 0; }
  // Direct3D refused the frame, so none of what it recorded was done.
  void LoseFrame() {
    kept_frame_ = 0;
    lookups_ready_ = false;
  }

  // A pipeline that only writes the places of a title shader's vertices.
  D3D12_GRAPHICS_PIPELINE_STATE_DESC StreamPipeline(const std::vector<uint8_t> &vertex) const {
    static const D3D12_SO_DECLARATION_ENTRY entry{0, "SV_Position", 0, 0, 4, 0};
    static const UINT stride = 16;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = stream_root_.Get();
    p.VS = {vertex.data(), vertex.size()};
    p.StreamOutput = {&entry, 1, &stride, 1, D3D12_SO_NO_RASTERIZED_STREAM};
    p.SampleMask = UINT_MAX;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.SampleDesc.Count = 1;
    return p;
  }

  // Something in the scene that moved by itself.
  struct Object {
    size_t draw = 0;
    ID3D12PipelineState *pipeline = nullptr;
    uint32_t vertices = 0;
    const float *before = nullptr;      // Its constants in the last frame.
    size_t before_bytes = 0;
    D3D12_GPU_VIRTUAL_ADDRESS before_address = 0;
  };
  static constexpr uint32_t kMostVertices = 1 << 20;

  // Makes the motion vectors. `bind` sets everything of a draw for the title's root
  // signature but its pipeline and the constants of the vertex shader, `constants` gives
  // the address of these for this frame.
  template <class Bind>
  void RecordMotion(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
                    ID3D12Resource *depth, D3D12_CPU_DESCRIPTOR_HANDLE depth_view,
                    const ironman::d3d12::Matrix &motion, const float jitter[2],
                    const std::vector<Object> &objects,
                    D3D12_GPU_VIRTUAL_ADDRESS zeros, ID3D12Resource *zero_buffer,
                    Bind &&bind) {
    MakeImages(depth->GetDesc(), f);
    uint64_t vertices = 0;
    for (const auto &object : objects)
      vertices += object.vertices;
    if (vertices) {
      MakeStreams(vertices * 16, f);
      // How much each stream has is counted by the GPU, from zero.
      Barrier(list, counters_.Get(), D3D12_RESOURCE_STATE_COMMON,
              D3D12_RESOURCE_STATE_COPY_DEST);
      list->CopyBufferRegion(counters_.Get(), 0, zero_buffer,
                             zeros - zero_buffer->GetGPUVirtualAddress(), 64);
      Barrier(list, counters_.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
              D3D12_RESOURCE_STATE_STREAM_OUT);
      list->SetGraphicsRootSignature(stream_root_.Get());
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      for (UINT pass = 0; pass < 2; ++pass) {
        Barrier(list, streams_[pass].Get(), D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_STATE_STREAM_OUT);
        const D3D12_STREAM_OUTPUT_BUFFER_VIEW view{
            streams_[pass]->GetGPUVirtualAddress(), vertices * 16,
            counters_->GetGPUVirtualAddress() + pass * 32};
        list->SOSetTargets(0, 1, &view);
        for (const auto &object : objects) {
          list->SetPipelineState(object.pipeline);
          bind(object, pass == 1);
          list->DrawIndexedInstanced(object.vertices, 1, 0, 0, 0);
        }
        list->SOSetTargets(0, 1, nullptr);
        Barrier(list, streams_[pass].Get(), D3D12_RESOURCE_STATE_STREAM_OUT,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
      }
      Barrier(list, counters_.Get(), D3D12_RESOURCE_STATE_STREAM_OUT,
              D3D12_RESOURCE_STATE_COMMON);
    }

    constexpr auto kDepthRead = D3D12_RESOURCE_STATES(
        D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Barrier(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, kDepthRead);
    Barrier(list, images_[kVelocity].texture.Get(), kRest, D3D12_RESOURCE_STATE_RENDER_TARGET);
    auto constants = Settings(jitter);
    for (size_t i = 0; i < 16; ++i)
      constants.motion[i] = float(motion[i]);
    const auto target = Target(kVelocity);
    list->OMSetRenderTargets(1, &target, FALSE, &depth_view);
    Begin(list);
    list->SetPipelineState(camera_.Get());
    list->SetGraphicsRoot32BitConstants(0, 24, &constants, 0);
    std::array<Bound, kTableSize> table{};
    table[0] = {depth, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS};
    list->SetGraphicsRootDescriptorTable(3, Table(f, view_index, table));
    list->DrawInstanced(3, 1, 0, 0);
    if (vertices) {
      list->SetPipelineState(object_.Get());
      list->SetGraphicsRootShaderResourceView(1, streams_[0]->GetGPUVirtualAddress());
      list->SetGraphicsRootShaderResourceView(2, streams_[1]->GetGPUVirtualAddress());
      for (const auto &object : objects) {
        list->SetGraphicsRoot32BitConstant(0, constants.first, 22);
        list->DrawInstanced(object.vertices, 1, 0, 0);
        constants.first += object.vertices;
      }
      for (auto &stream : streams_)
        Barrier(list, stream.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_COMMON);
    }
    Barrier(list, images_[kVelocity].texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRest);
    Barrier(list, depth, kDepthRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
  }

  // Smooths `picture`, which is a render target before and after. TAA needs the motion
  // vectors of this frame first.
  void Record(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
              ID3D12Resource *picture, D3D12_CPU_DESCRIPTOR_HANDLE picture_target,
              uint64_t frame, const float jitter[2]) {
    MakeImages(picture->GetDesc(), f);
    if (mode_ == SmoothingMode::kSmaa)
      UploadLookups(list, f);
    CopyPicture(list, picture);
    Begin(list);
    auto constants = Settings(jitter);
    const auto draw = [&](ID3D12PipelineState *pipeline, std::array<View, kTableSize> views,
                          UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE *targets) {
      std::array<Bound, kTableSize> table{};
      for (size_t i = 0; i < views.size(); ++i)
        if (views[i] != kViews)
          table[i] = {images_[views[i]].texture.Get(), images_[views[i]].format};
      list->OMSetRenderTargets(count, targets, FALSE, nullptr);
      list->SetPipelineState(pipeline);
      list->SetGraphicsRoot32BitConstants(0, 24, &constants, 0);
      list->SetGraphicsRootDescriptorTable(3, Table(f, view_index, table));
      list->DrawInstanced(3, 1, 0, 0);
    };
    if (mode_ == SmoothingMode::kFxaa) {
      draw(fxaa_.Get(), {kScene, kViews, kViews, kViews, kViews}, 1, &picture_target);
    } else if (mode_ == SmoothingMode::kSmaa) {
      // A pass must not read what it writes to, so each has only what it needs.
      const std::array<std::pair<View, ID3D12PipelineState *>, 2> parts = {
          {{kEdges, edges_.Get()}, {kBlends, weights_.Get()}}};
      for (const auto &[view, pipeline] : parts) {
        auto *texture = images_[view].texture.Get();
        Barrier(list, texture, kRest, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto target = Target(view);
        // The passes discard pixels without an edge.
        const float nothing[4]{};
        list->ClearRenderTargetView(target, nothing, 0, nullptr);
        if (view == kEdges)
          draw(pipeline, {kScene, kViews, kViews, kViews, kViews}, 1, &target);
        else
          draw(pipeline, {kViews, kEdges, kAreas, kSearches, kViews}, 1, &target);
        Barrier(list, texture, D3D12_RESOURCE_STATE_RENDER_TARGET, kRest);
      }
      draw(blend_.Get(), {kScene, kViews, kViews, kViews, kBlends}, 1, &picture_target);
    } else if (mode_ == SmoothingMode::kTaa) {
      const View last = View(kKept0 + kept_), next = View(kKept0 + (kept_ ^ 1));
      constants.first = std::bit_cast<uint32_t>(
          kept_frame_ && kept_frame_ + 1 == frame ? 0.0f : 1.0f);
      auto *texture = images_[next].texture.Get();
      Barrier(list, texture, kRest, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const D3D12_CPU_DESCRIPTOR_HANDLE targets[2] = {picture_target, Target(next)};
      draw(temporal_.Get(), {kScene, kVelocity, last, kViews, kViews}, 2, targets);
      Barrier(list, texture, D3D12_RESOURCE_STATE_RENDER_TARGET, kRest);
      kept_ ^= 1;
      kept_frame_ = frame;
    }
  }

  // Sharpens `picture`, which has one sample for each pixel and is a render target before and
  // after, into `target`. That can be the same or one with more samples.
  void RecordSharpening(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
                        ID3D12Resource *picture, D3D12_CPU_DESCRIPTOR_HANDLE target) {
    MakeImages(picture->GetDesc(), f);
    CopyPicture(list, picture);
    Begin(list);
    const float still[2]{};
    auto constants = Settings(still);
    constants.first = std::bit_cast<uint32_t>(sharpness_);
    std::array<Bound, kTableSize> table{};
    table[0] = {images_[kScene].texture.Get(), images_[kScene].format};
    list->OMSetRenderTargets(1, &target, FALSE, nullptr);
    list->SetPipelineState(sharpen_.Get());
    list->SetGraphicsRoot32BitConstants(0, 24, &constants, 0);
    list->SetGraphicsRootDescriptorTable(3, Table(f, view_index, table));
    list->DrawInstanced(3, 1, 0, 0);
  }

private:
  using CommonText = const char *;
  static constexpr CommonText kAntialiasingCommon = ironman::d3d12::kAntialiasingCommon;
  static constexpr CommonText kFullScreenVS = ironman::d3d12::kFullScreenVS;
  static constexpr CommonText kCameraMotionPS = ironman::d3d12::kCameraMotionPS;
  static constexpr CommonText kObjectMotionVS = ironman::d3d12::kObjectMotionVS;
  static constexpr CommonText kObjectMotionPS = ironman::d3d12::kObjectMotionPS;
  static constexpr CommonText kTemporalPS = ironman::d3d12::kTemporalPS;
  static constexpr CommonText kSharpenPS = ironman::d3d12::kSharpenPS;
  static constexpr CommonText kFastPS = ironman::d3d12::kFastPS;
  static constexpr CommonText kSmaaBefore = ironman::d3d12::kSmaaBefore;
  static constexpr CommonText kSmaaPasses = ironman::d3d12::kSmaaPasses;

  struct Bound {
    ID3D12Resource *texture = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
  };
  void CopyPicture(ID3D12GraphicsCommandList *list, ID3D12Resource *picture) {
    auto *copy = images_[kScene].texture.Get();
    Barrier(list, picture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Barrier(list, copy, kRest, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(copy, picture);
    Barrier(list, copy, D3D12_RESOURCE_STATE_COPY_DEST, kRest);
    Barrier(list, picture, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
  }
  ComPtr<ID3D12RootSignature> Root(const D3D12_ROOT_SIGNATURE_DESC &desc) {
    ComPtr<ID3DBlob> blob, error;
    ComPtr<ID3D12RootSignature> result;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error),
          "Serialize anti-aliasing root");
    Check(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                       IID_PPV_ARGS(&result)),
          "Anti-aliasing root signature");
    return result;
  }
  static ComPtr<ID3DBlob> Compile(const std::string &code, const char *entry,
                                  const char *profile) {
    ComPtr<ID3DBlob> shader, error;
    const HRESULT hr = D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr, entry,
                                  profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &shader, &error);
    if (FAILED(hr))
      throw std::runtime_error(
          std::string("Anti-aliasing shader ") + entry + ": " +
          (error ? static_cast<const char *>(error->GetBufferPointer()) : "not compiled"));
    return shader;
  }
  // `writes` is the color mask of the first target. The others take all.
  ComPtr<ID3D12PipelineState> Pipeline(const std::string &vertex, const std::string &pixel,
                                       const char *entry, std::vector<DXGI_FORMAT> formats,
                                       UINT8 writes, bool tested = false,
                                       uint32_t samples = 1) {
    const auto vs = Compile(vertex, "main", "vs_5_0");
    const auto ps = Compile(pixel, entry, "ps_5_0");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = root_.Get();
    p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    p.SampleMask = UINT_MAX;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    p.DepthStencilState.FrontFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                                     D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS};
    p.DepthStencilState.BackFace = p.DepthStencilState.FrontFace;
    if (formats[0] == DXGI_FORMAT_R16G16B16A16_FLOAT)
      p.DSVFormat = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    if (tested) {
      // Only where the object can be seen. It has the depth of the scene again, a little
      // nearer for rounding. The title's depth is reversed.
      p.DepthStencilState.DepthEnable = TRUE;
      p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
      p.RasterizerState.DepthBias = 16;
      p.RasterizerState.SlopeScaledDepthBias = 0.25f;
    }
    p.BlendState.IndependentBlendEnable = formats.size() > 1;
    for (size_t i = 0; i < formats.size(); ++i) {
      auto &b = p.BlendState.RenderTarget[i];
      b.RenderTargetWriteMask = i ? UINT8(15) : writes;
      b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE;
      b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ZERO;
      b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
      b.LogicOp = D3D12_LOGIC_OP_NOOP;
      p.RTVFormats[i] = formats[i];
    }
    p.NumRenderTargets = UINT(formats.size());
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.SampleDesc.Count = samples;
    ComPtr<ID3D12PipelineState> result;
    Check(device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&result)),
          "Anti-aliasing pipeline");
    return result;
  }
  void MakeImage(View view, DXGI_FORMAT format, uint32_t width, uint32_t height, bool target) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = format;
    if (target)
      desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = format;
    auto &image = images_[view];
    image.format = format;
    Check(MakeTarget(device_, desc, kRest, target ? &clear : nullptr,
                     IID_PPV_ARGS(&image.texture)),
          "Anti-aliasing image");
    if (target)
      device_->CreateRenderTargetView(image.texture.Get(), nullptr, Target(view));
  }
  void MakeImages(const D3D12_RESOURCE_DESC &like, Frame &f) {
    const bool of_scene = like.Width == RoomWidth() && like.Height == RoomHeight();
    width_ = of_scene ? RenderWidth() : uint32_t(like.Width);
    height_ = of_scene ? RenderHeight() : like.Height;
    if (room_width_ == like.Width && room_height_ == like.Height)
      return;
    // Frames before this one can still use the old ones. This frame ends after them.
    for (auto &image : images_)
      if (image.texture)
        f.uploads.push_back(std::move(image.texture));
    images_ = {};
    kept_frame_ = 0;
    lookups_ready_ = false;
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = kViews;
    Check(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&targets_)), "Anti-aliasing targets");
    const auto width = uint32_t(like.Width), height = like.Height;
    MakeImage(kScene, DXGI_FORMAT_R8G8B8A8_UNORM, width, height, true);
    if (mode_ == SmoothingMode::kSmaa) {
      MakeImage(kEdges, DXGI_FORMAT_R8G8_UNORM, width, height, true);
      MakeImage(kBlends, DXGI_FORMAT_R8G8B8A8_UNORM, width, height, true);
      MakeImage(kAreas, DXGI_FORMAT_R8G8_UNORM, AREATEX_WIDTH, AREATEX_HEIGHT, false);
      MakeImage(kSearches, DXGI_FORMAT_R8_UNORM, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, false);
    }
    if (Moves())
      MakeImage(kVelocity, DXGI_FORMAT_R16G16B16A16_FLOAT, width, height, true);
    if (mode_ == SmoothingMode::kTaa) {
      MakeImage(kKept0, DXGI_FORMAT_R10G10B10A2_UNORM, width, height, true);
      MakeImage(kKept1, DXGI_FORMAT_R10G10B10A2_UNORM, width, height, true);
    }
    room_width_ = width;
    room_height_ = height;
  }
  void MakeStreams(uint64_t bytes, Frame &f) {
    if (!counters_)
      counters_ = Buffer(device_, 64, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
    if (bytes <= stream_size_)
      return;
    stream_size_ = Align(bytes + bytes / 2, 65536);
    for (auto &stream : streams_) {
      // Frames before this one can still use the old one. This frame ends after them.
      if (stream)
        f.uploads.push_back(std::move(stream));
      stream = Buffer(device_, stream_size_, D3D12_HEAP_TYPE_DEFAULT,
                      D3D12_RESOURCE_STATE_COMMON);
    }
  }
  void UploadLookups(ID3D12GraphicsCommandList *list, Frame &f) {
    if (lookups_ready_)
      return;
    const struct {
      View view;
      const unsigned char *bytes;
      uint32_t width, height, texel;
    } parts[] = {{kAreas, areaTexBytes, AREATEX_WIDTH, AREATEX_HEIGHT, 2},
                 {kSearches, searchTexBytes, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1}};
    for (const auto &part : parts) {
      const uint32_t pitch = uint32_t(Align(part.width * part.texel, 256));
      auto upload = Buffer(device_, uint64_t(pitch) * part.height, D3D12_HEAP_TYPE_UPLOAD,
                           D3D12_RESOURCE_STATE_GENERIC_READ);
      uint8_t *mapped = nullptr;
      const D3D12_RANGE none{0, 0};
      Check(upload->Map(0, &none, reinterpret_cast<void **>(&mapped)), "SMAA table map");
      for (uint32_t y = 0; y < part.height; ++y)
        std::memcpy(mapped + size_t(y) * pitch,
                    part.bytes + size_t(y) * part.width * part.texel, part.width * part.texel);
      upload->Unmap(0, nullptr);
      auto *texture = images_[part.view].texture.Get();
      D3D12_TEXTURE_COPY_LOCATION to{}, from{};
      to.pResource = texture;
      to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      from.pResource = upload.Get();
      from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      from.PlacedFootprint.Footprint = {images_[part.view].format, part.width, part.height, 1,
                                        pitch};
      Barrier(list, texture, kRest, D3D12_RESOURCE_STATE_COPY_DEST);
      list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      Barrier(list, texture, D3D12_RESOURCE_STATE_COPY_DEST, kRest);
      f.uploads.push_back(std::move(upload));
    }
    lookups_ready_ = true;
  }
  D3D12_CPU_DESCRIPTOR_HANDLE Target(View view) const {
    auto handle = targets_->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += SIZE_T(view) * target_step_;
    return handle;
  }
  Constants Settings(const float jitter[2]) const {
    Constants constants;
    constants.size[0] = float(width_);
    constants.size[1] = float(height_);
    constants.size[2] = 1.0f / float(width_);
    constants.size[3] = 1.0f / float(height_);
    constants.jitter[0] = jitter[0];
    constants.jitter[1] = jitter[1];
    return constants;
  }
  void Begin(ID3D12GraphicsCommandList *list) {
    const D3D12_VIEWPORT viewport{0, 0, float(width_), float(height_), 0, 1};
    const D3D12_RECT all{0, 0, LONG(width_), LONG(height_)};
    list->SetGraphicsRootSignature(root_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &all);
  }
  D3D12_GPU_DESCRIPTOR_HANDLE Table(Frame &f, uint32_t &view_index,
                                    const std::array<Bound, kTableSize> &bound) {
    if (view_index + kTableSize > FrameDescriptorCount)
      throw std::runtime_error("Anti-aliasing descriptor capacity");
    auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
    auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(view_index) * view_step_;
    gpu.ptr += UINT64(view_index) * view_step_;
    view_index += kTableSize;
    for (const auto &[texture, format] : bound) {
      D3D12_SHADER_RESOURCE_VIEW_DESC view{};
      view.Format = format;
      view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      view.Texture2D.MipLevels = 1;
      view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      device_->CreateShaderResourceView(texture, &view, cpu);
      cpu.ptr += view_step_;
    }
    return gpu;
  }
};
