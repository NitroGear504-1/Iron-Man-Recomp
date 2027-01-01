// SPDX-License-Identifier: GPL-3.0-only
// Settings > Ray Tracing > Path Tracing: all light but that which comes straight from the sun is
// found by rays that go from surface to surface, see path_tracing.hlsl. They know the colors of
// all that they hit, see paint.h. While it is on, the title's own materials have no light of the
// sky and none that is part of the level: what they draw has the light of the sun, with its
// shadow from ray_tracing.h, what shines and what glows. This adds the rest to that, times the
// colors of unlit.h.
#pragma once

// Part of native_d3d12.cpp, which has the helpers and headers that this uses.

class PathTracing {
public:
  static constexpr auto kRead = D3D12_RESOURCE_STATES(
      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  static constexpr DXGI_FORMAT kLight = DXGI_FORMAT_R16G16B16A16_FLOAT;
  static constexpr uint32_t kPlaces = 1u << 20;  // Of 16 bytes, see path_tracing.hlsl.
  // As in path_read.hlsli.
  struct Constants {
    float to_place[16], to_pixel[16], to_past[16];
    uint32_t full_size[2], half_size[2];
    float eye[3];
    uint32_t epoch;
    float moved[3];
    uint32_t past_known;
    float exposure[3];
    uint32_t frame;
    float ground[3];
    uint32_t paths;
    float sky[3];
    uint32_t bounces;
    float sun[3];
    uint32_t most_past;
    float sunlight[3];
    uint32_t lamps_known, learn_size[2], spacing, unused;
  };
  static_assert(sizeof(Constants) == 84 * 4);
  // What comes from other passes.
  struct Images {
    ID3D12Resource *depth = nullptr;  // It can be written before and after.
    uint32_t depth_samples = 1;
    ID3D12Resource *color = nullptr, *color_depth = nullptr, *glow = nullptr;
    ID3D12Resource *surfaces = nullptr, *lamps = nullptr;
    ID3D12Resource *memory = nullptr;  // See ray_memory.hlsli.
    ID3D12Resource *paint = nullptr;   // See ray_hits.hlsli for these.
    D3D12_GPU_VIRTUAL_ADDRESS looks = 0, normals = 0;
    ID3D12Resource *single = nullptr;  // The picture with one sample,
    D3D12_CPU_DESCRIPTOR_HANDLE picture{};  // and with all, as a render target.
  };

  void Start(ID3D12Device *device, const std::filesystem::path &output) {
    device_ = device;
    output_ = output;
    view_step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  }
  void Set(bool on) {
    on_ = on && !failed_;
    if (!on_)
      ReleaseImages();
  }
  bool On() const { return on_; }
  void ReleaseImages() {
    for (auto *image : Images_())
      image->Reset();
    materials_.Reset();
    stored_.Reset();
    width_ = height_ = 0;
    past_known_ = false;
  }
  void Release() {
    ReleaseImages();
    for (auto &pipeline : passes_)
      pipeline.Reset();
    show_.Reset();
    root_.Reset();
    device_.Reset();
  }
  // What a frame needs is made here, before anything is recorded. False if that fails.
  // With the highest `quality` each pixel has paths of its own, if there are not too many.
  bool Prepare(uint32_t width, uint32_t height, uint32_t samples, uint32_t quality, Frame &f) {
    if (!on_ || failed_)
      return false;
    try {
      MakePipelines(samples);
      // By the size of the images, so that it stays as it is while the size in use changes.
      const uint32_t spacing =
          quality >= 3 && uint64_t(RoomWidth()) * RoomHeight() <= kMostWhole ? 1 : 2;
      if (room_width_ != RoomWidth() || room_height_ != RoomHeight() || spacing_ != spacing) {
        for (auto *image : Images_())
          if (image->Get())
            f.uploads.push_back(std::move(*image));
        past_known_ = false;
      }
      room_width_ = RoomWidth();
      room_height_ = RoomHeight();
      width_ = width;
      height_ = height;
      spacing_ = spacing;
      const uint32_t wide = (room_width_ + spacing_ - 1) / spacing_,
                     high = (room_height_ + spacing_ - 1) / spacing_;
      for (auto image : {std::ref(light_[0]), std::ref(light_[1]), std::ref(past_[0]),
                         std::ref(past_[1])})
        MakeImage(image.get(), kLight, wide, high, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
      for (auto &image : away_)
        MakeImage(image, kAway, wide, high, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
      if (spacing == 1)
        MakeImage(surfaces_, Surfaces::kFormat, wide, high,
                  D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
      if (!picture_)
        picture_ = SharedPicture(device_.Get(), room_width_, room_height_);
      for (const auto &[buffer, each] : {std::pair{std::ref(materials_), 16u},
                                         std::pair{std::ref(stored_), 8u}}) {
        if (buffer.get())
          continue;
        auto desc = BufferDesc(uint64_t(kPlaces) * each);
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
        Check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                               D3D12_RESOURCE_STATE_COMMON, nullptr,
                                               IID_PPV_ARGS(&buffer.get())),
              "Memory for path tracing");
      }
      return true;
    } catch (const std::exception &e) {
      std::fprintf(stderr, "NATIVE_PATH_TRACING %s\n", e.what());
      std::ofstream(output_ / "path-tracing.txt", std::ios::app) << e.what() << '\n';
      ReleaseImages();
      return on_ = !(failed_ = true);
    }
  }
  // A frame without this has nothing for the next one.
  void Skip() { past_known_ = false; }
  // Fills in what only this knows. All else is there.
  void Fill(Constants &constants, uint32_t quality, uint64_t frame) {
    constants.full_size[0] = width_;
    constants.full_size[1] = height_;
    constants.half_size[0] = Wide();
    constants.half_size[1] = High();
    constants.spacing = spacing_;
    constants.learn_size[0] = std::min(width_, 480u);
    constants.learn_size[1] = std::min(height_, 270u);
    float far_off = 0;
    for (size_t k = 0; k < 3; ++k) {
      constants.moved[k] = constants.eye[k] - past_eye_[k];
      far_off += std::abs(constants.moved[k]);
      past_eye_[k] = constants.eye[k];
    }
    constants.past_known = past_known_ && far_off < 60 && constants.epoch == past_epoch_;
    std::ranges::copy(past_to_pixel_, constants.to_past);
    std::ranges::copy(constants.to_pixel, past_to_pixel_.begin());
    past_epoch_ = constants.epoch;
    constants.frame = uint32_t(frame);
    // The store has all turns after the last one.
    constants.paths = spacing_ == 1 ? 2 : std::array{1u, 2u, 4u, 6u}[quality];
    constants.bounces = std::array{2u, 3u, 3u, 4u}[quality];
    constants.most_past = std::array{48u, 40u, 32u, 32u}[quality];
    past_known_ = true;
  }
  // The light by place, see ray_store.hlsli.
  ID3D12Resource *Stored() const { return stored_.Get(); }
  void Record(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
              D3D12_GPU_VIRTUAL_ADDRESS constants, D3D12_GPU_VIRTUAL_ADDRESS scene,
              const Images &given) {
    Images from = given;
    constexpr auto kDepthRead = D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_DEPTH_READ | kRead);
    constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    Copy(list, from.single);
    Barrier(list, from.depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, kDepthRead);
    Barrier(list, from.memory, D3D12_RESOURCE_STATE_COMMON, kWrite);
    Barrier(list, materials_.Get(), D3D12_RESOURCE_STATE_COMMON, kWrite);
    Barrier(list, stored_.Get(), D3D12_RESOURCE_STATE_COMMON, kWrite);
    const bool many = from.depth_samples > 1;
    const uint32_t wide = Wide(), high = High();
    const size_t now = current_ ^= 1, then = 1 - now;
    list->SetComputeRootSignature(root_.Get());
    list->SetComputeRootConstantBufferView(0, constants);
    list->SetComputeRootShaderResourceView(1, scene);
    list->SetComputeRootUnorderedAccessView(2, from.memory->GetGPUVirtualAddress());
    list->SetComputeRootUnorderedAccessView(3, materials_->GetGPUVirtualAddress());
    list->SetComputeRootShaderResourceView(6, from.looks);
    list->SetComputeRootShaderResourceView(7, from.normals);
    list->SetComputeRootUnorderedAccessView(8, stored_->GetGPUVirtualAddress());
    size_t away = then;
    const auto pass = [&](size_t which, ID3D12Resource *found, ID3D12Resource *to,
                          ID3D12Resource *to_away, int32_t shift, uint32_t apart, uint32_t x,
                          uint32_t y, bool first = false, ID3D12Resource *to_surfaces = nullptr) {
      const int32_t values[3] = {shift, int32_t(apart), first};
      for (auto *image : {to, to_away, to_surfaces})
        if (image)
          Barrier(list, image, kRead, kWrite);
      list->SetPipelineState(passes_[which * 2 + many].Get());
      list->SetComputeRoot32BitConstants(4, 3, values, 0);
      list->SetComputeRootDescriptorTable(5, Table(f, view_index, from, found, away_[away].Get(),
                                                   past_[then].Get(), to, to_away, to_surfaces));
      list->Dispatch((x + 7) / 8, (y + 7) / 8, 1);
      for (auto *image : {to, to_away, to_surfaces})
        if (image)
          Barrier(list, image, kWrite, kRead);
    };
    if (spacing_ == 1) {
      pass(4, nullptr, nullptr, nullptr, 0, 1, wide, high, false, surfaces_.Get());
      from.surfaces = surfaces_.Get();
    }
    pass(0, nullptr, nullptr, nullptr, 0, 1, std::min(width_, 480u), std::min(height_, 270u));
    D3D12_RESOURCE_BARRIER wait{};
    wait.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    list->ResourceBarrier(1, &wait);
    pass(1, nullptr, light_[0].Get(), nullptr, 0, 1, wide, high);
    pass(2, light_[0].Get(), past_[now].Get(), away_[now].Get(), 0, 1, wide, high);
    away = now;
    pass(3, past_[now].Get(), light_[1].Get(), nullptr, -2, 1, wide, high, true);
    pass(3, light_[1].Get(), light_[0].Get(), nullptr, -2, 4, wide, high);
    pass(3, light_[0].Get(), light_[1].Get(), nullptr, -1, 8, wide, high);
    pass(3, light_[1].Get(), light_[0].Get(), nullptr, -1, 2, wide, high);
    pass(3, light_[0].Get(), light_[1].Get(), nullptr, -1, 1, wide, high);
    Barrier(list, materials_.Get(), kWrite, D3D12_RESOURCE_STATE_COMMON);
    Barrier(list, stored_.Get(), kWrite, D3D12_RESOURCE_STATE_COMMON);
    Barrier(list, from.memory, kWrite, D3D12_RESOURCE_STATE_COMMON);

    const D3D12_VIEWPORT viewport{0, 0, float(width_), float(height_), 0, 1};
    const D3D12_RECT area{0, 0, LONG(width_), LONG(height_)};
    list->SetGraphicsRootSignature(root_.Get());
    list->SetPipelineState(show_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &area);
    list->OMSetRenderTargets(1, &from.picture, FALSE, nullptr);
    list->SetGraphicsRootConstantBufferView(0, constants);
    list->SetGraphicsRootDescriptorTable(
        5, Table(f, view_index, from, light_[1].Get(), nullptr, from.lamps, nullptr, nullptr,
                 nullptr));
    list->DrawInstanced(3, 1, 0, 0);
    Barrier(list, from.depth, kDepthRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
  }

private:
  static constexpr uint64_t kMostWhole = 2560 * 1440;
  static constexpr DXGI_FORMAT kAway = DXGI_FORMAT_R32G32_FLOAT;
  // Of the image that has the paths.
  uint32_t Wide() const { return (width_ + spacing_ - 1) / spacing_; }
  uint32_t High() const { return (height_ + spacing_ - 1) / spacing_; }
  std::array<ComPtr<ID3D12Resource> *, 8> Images_() {
    return {&light_[0], &light_[1], &past_[0], &past_[1],
            &away_[0],  &away_[1],  &picture_, &surfaces_};
  }
  void MakeImage(ComPtr<ID3D12Resource> &image, DXGI_FORMAT format, uint32_t width,
                 uint32_t height, D3D12_RESOURCE_FLAGS flags) {
    if (image)
      return;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.Flags = flags;
    Check(MakeTarget(device_.Get(), desc, kRead, nullptr, IID_PPV_ARGS(&image)),
          "Image for path tracing");
  }
  void Copy(ID3D12GraphicsCommandList *list, ID3D12Resource *single) {
    Barrier(list, single, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Barrier(list, picture_.Get(), kRead, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
    from.pResource = single;
    to.pResource = picture_.Get();
    from.Type = to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX all{0, 0, 0, width_, height_, 1};
    list->CopyTextureRegion(&to, 0, 0, 0, &from, &all);
    Barrier(list, single, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(list, picture_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
  }
  // t1 to t10, u0, u3 and u5. The eighth is the mean of the last frame, or at the end the lamps.
  D3D12_GPU_DESCRIPTOR_HANDLE Table(Frame &f, uint32_t &view_index, const Images &from,
                                    ID3D12Resource *found, ID3D12Resource *past_away,
                                    ID3D12Resource *eighth, ID3D12Resource *to,
                                    ID3D12Resource *to_away, ID3D12Resource *to_surfaces) {
    if (view_index + 13 > FrameDescriptorCount)
      throw std::runtime_error("Descriptor capacity for path tracing");
    auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
    auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(view_index) * view_step_;
    gpu.ptr += UINT64(view_index) * view_step_;
    view_index += 13;
    const std::pair<ID3D12Resource *, DXGI_FORMAT> images[10] = {
        {from.depth, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS},
        {from.color, Unlit::kColor},
        {from.color_depth, DXGI_FORMAT_R32_FLOAT},
        {from.glow, Unlit::kColor},
        {from.surfaces, Surfaces::kFormat},
        {found, kLight},
        {past_away, kAway},
        {eighth, eighth == from.lamps ? Lamps::kLight : kLight},
        {picture_.Get(), SceneFormat()},
        {from.paint, Unlit::kColor}};
    for (size_t i = 0; i < 10; ++i) {
      D3D12_SHADER_RESOURCE_VIEW_DESC view{};
      view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      view.Format = images[i].second;
      if (i == 0 && from.depth_samples > 1) {
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
      } else {
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
      }
      device_->CreateShaderResourceView(images[i].first, &view, cpu);
      cpu.ptr += view_step_;
    }
    for (const auto &[image, format] :
         {std::pair{to, kLight}, std::pair{to_away, kAway},
          std::pair{to_surfaces, Surfaces::kFormat}}) {
      D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
      view.Format = format;
      view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
      device_->CreateUnorderedAccessView(image, nullptr, &view, cpu);
      cpu.ptr += view_step_;
    }
    return gpu;
  }
  static ComPtr<ID3DBlob> Compile(const std::string &code, const char *profile, bool many) {
    const D3D_SHADER_MACRO defines[] = {{many ? "MANY_SAMPLES" : "ONE_SAMPLE", "1"}, {}};
    ComPtr<ID3DBlob> shader, error;
    if (FAILED(D3DCompile(code.data(), code.size(), nullptr, defines, nullptr, "main", profile,
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &shader, &error)))
      throw std::runtime_error(
          std::string("Shader for path tracing: ") +
          (error ? static_cast<const char *>(error->GetBufferPointer()) : "not compiled"));
    return shader;
  }
  void MakePipelines(uint32_t samples) {
    if (!root_) {
      if (sizeof(kRaysPathRays) <= 1)
        throw std::runtime_error("No shaders for path tracing");
      const D3D12_DESCRIPTOR_RANGE ranges[4] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 10, 1, 0, 0},
                                                {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 10},
                                                {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 3, 0, 11},
                                                {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 5, 0, 12}};
      D3D12_ROOT_PARAMETER parameters[9]{};
      parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      parameters[2].Descriptor.ShaderRegister = 1;
      parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      parameters[3].Descriptor.ShaderRegister = 2;
      parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
      parameters[4].Constants = {1, 0, 3};
      parameters[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      parameters[5].DescriptorTable = {4, ranges};
      for (UINT i = 0; i < 2; ++i) {
        parameters[6 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        parameters[6 + i].Descriptor = {i, 1};
      }
      parameters[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      parameters[8].Descriptor.ShaderRegister = 4;
      D3D12_ROOT_SIGNATURE_DESC desc{};
      desc.NumParameters = 9;
      desc.pParameters = parameters;
      ComPtr<ID3DBlob> blob, error;
      ComPtr<ID3D12RootSignature> root;
      Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error),
            "Serialize root for path tracing");
      Check(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                         IID_PPV_ARGS(&root)),
            "Root signature for path tracing");
      const std::pair<const void *, size_t> codes[10] = {
          {kRaysPathLearn, sizeof(kRaysPathLearn)},
          {kRaysPathLearnMany, sizeof(kRaysPathLearnMany)},
          {kRaysPathRays, sizeof(kRaysPathRays)},
          {kRaysPathRaysMany, sizeof(kRaysPathRaysMany)},
          {kRaysPathPast, sizeof(kRaysPathPast)},
          {kRaysPathPastMany, sizeof(kRaysPathPastMany)},
          {kRaysPathSmooth, sizeof(kRaysPathSmooth)},
          {kRaysPathSmoothMany, sizeof(kRaysPathSmoothMany)},
          {kRaysPathSpread, sizeof(kRaysPathSpread)},
          {kRaysPathSpreadMany, sizeof(kRaysPathSpreadMany)}};
      for (size_t i = 0; i < 10; ++i) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
        p.pRootSignature = root.Get();
        p.CS = {codes[i].first, codes[i].second};
        Check(device_->CreateComputePipelineState(
                  &p, IID_PPV_ARGS(passes_[i].ReleaseAndGetAddressOf())),
              "Pipeline for path tracing");
      }
      root_ = std::move(root);
    }
    if (show_ && samples_ == samples && format_ == SceneFormat())
      return;
    const auto vs = Compile(ironman::d3d12::kFullScreenVS, "vs_5_0", false);
    const auto ps = Compile(std::string(kPathRead) + kSurfaceRead + kPathShowPS, "ps_5_0", samples > 1);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = root_.Get();
    p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    p.SampleMask = UINT_MAX;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.BlendState.RenderTarget[0].RenderTargetWriteMask = 7;  // Alpha has the title's glow.
    p.NumRenderTargets = 1;
    p.RTVFormats[0] = SceneFormat();
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.SampleDesc.Count = samples;
    ComPtr<ID3D12PipelineState> show;
    Check(device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&show)), "Show path tracing");
    show_ = std::move(show);
    samples_ = samples;
    format_ = SceneFormat();
  }
  // After path_read.hlsli and surface_read.hlsli.
  static constexpr char kPathShowPS[] = R"hlsl(
Texture2D<float4> found : register(t6);
Texture2D<float3> lamps : register(t8);
Texture2D<float4> picture : register(t9);
float4 main(float4 position : SV_Position) : SV_Target {
  int2 pixel = int2(position.xy);
  float z = DepthAt(pixel);
  // What has no color of its own here still has all of its light from the title.
  if (z <= 0 || color_depth.Load(int3(pixel, 0)) < z * 0.98)
    discard;
  int2 corner;
  float sure;
  float4 corners = CornersOf(pixel, PlaceOf(pixel, z), corner, sure);
  float4 sum = float4(0, 0, 0, 0), all = float4(0, 0, 0, 0);
  for (int i = 0; i < 4; ++i) {
    int2 other = clamp(corner + int2(i & 1, i >> 1), int2(0, 0), int2(half_size) - 1);
    float4 value = found.Load(int3(other, 0));
    if (value.a > 0) {
      sum += float4(value.rgb, 1) * corners[i];
      all += float4(value.rgb, 1);
    }
  }
  // Something thin, which none of the four is on, has the light that is around it.
  float3 light = sum.w > 1e-4 ? sum.rgb / sum.w : all.rgb / max(all.w, 1);
  // Never all black, as eyes get used to the dark.
  light += (ground + sky) * 0.01;
  if (lamps_known)
    light += lamps.Load(int3(pixel, 0));
  float3 own = color.Load(int3(pixel, 0)).rgb, scale = max(exposure, 0.001);
  float3 before = picture.Load(int3(pixel, 0)).rgb / scale;
  return float4(clamp(sqrt(before * before + own * own * light) * scale, 0, 4), 1);
}
)hlsl";

  ComPtr<ID3D12Device> device_;
  std::filesystem::path output_;
  ComPtr<ID3D12RootSignature> root_;
  // What the surfaces look like, the paths, the mean with the past, the smoothing and which way
  // each pixel faces, each for one and many samples.
  std::array<ComPtr<ID3D12PipelineState>, 10> passes_;
  ComPtr<ID3D12PipelineState> show_;
  std::array<ComPtr<ID3D12Resource>, 2> light_, past_, away_;
  DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
  ComPtr<ID3D12Resource> picture_, materials_, stored_, surfaces_;
  std::array<float, 16> past_to_pixel_{};
  std::array<float, 3> past_eye_{};
  uint32_t past_epoch_ = 0, view_step_ = 0, width_ = 0, height_ = 0, samples_ = 0,
           spacing_ = 2;
  size_t current_ = 0;
  uint32_t room_width_ = 0, room_height_ = 0;  // See RoomWidth.
  bool on_ = false, failed_ = false, past_known_ = false;
};
