// SPDX-License-Identifier: GPL-3.0-only
// Settings > Graphics > Upscaling: AMD FSR 3, which makes the finished scene larger before the
// HUD is on it. The method is AMD's own source in fsr3, without changes. This is what that needs
// of Direct3D 12: images, pipelines and the passes in a command list.
#pragma once

// Part of native_d3d12.cpp, which has the helpers and headers that this uses.

class Upscaler {
  // What an image is in between two frames, so that a frame that Direct3D refuses leaves nothing
  // behind.
  static constexpr auto kRest = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  static constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
  static constexpr uint32_t kSlots = 10;                 // t0 to t9 and u0 to u9.
  static constexpr uint32_t kMainValues = 40, kOtherValues = 8;  // Of b0 and b1.

  struct Image {
    ComPtr<ID3D12Resource> owned, upload;
    ID3D12Resource *texture = nullptr;
    DXGI_FORMAT view = DXGI_FORMAT_UNKNOWN;
    FfxResourceDescription description{};
    D3D12_RESOURCE_STATES state = kRest;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    bool filled = true;                                  // Whether it has its first content.
  };
  struct Name {
    const wchar_t *name;
    uint32_t slot;
  };
  struct Pass {
    FfxPass id;
    const void *code;
    size_t size;
    std::vector<Name> reads, writes;
    bool second;                                         // Whether it has b1.
  };

  ID3D12Device *device_ = nullptr;
  uint32_t view_step_ = 0;
  bool possible_ = false, ready_ = false, reset_ = true, failed_ = false;
  uint32_t from_width_ = 0, from_height_ = 0, width_ = 0, height_ = 0;
  bool changes_ = false;
  bool wide_ = false;
  size_t depth_index_ = 0;
  ComPtr<ID3D12RootSignature> root_;
  std::vector<ComPtr<ID3D12PipelineState>> pipelines_;
  ComPtr<ID3D12PipelineState> stretch_;
  ComPtr<ID3D12DescriptorHeap> clears_;                  // Not seen by shaders, as clears need.
  std::vector<Image> images_;                            // The first one stands for none.
  size_t own_ = 1;                                       // From here on, those of others.
  std::vector<FfxGpuJobDescription> jobs_;
  std::array<std::array<uint32_t, 64>, 16> constants_{};
  uint32_t next_constants_ = 0;
  std::unique_ptr<FfxFsr3UpscalerContext> context_;
  FfxResource depth_{}, nearest_{}, motion_{}, result_{}, scene_depth_{};
  // Of the frame that is recorded.
  ID3D12GraphicsCommandList *list_ = nullptr;
  Frame *frame_ = nullptr;
  uint32_t *view_index_ = nullptr;

public:
  bool Possible() const { return possible_; }
  bool Ready() const { return ready_; }

  void Start(ID3D12Device *device) {
    device_ = device;
    view_step_ =
        device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_2};
    possible_ = sizeof(kFsr3_accumulate) > 64 && sizeof(kFsr3_prepare_inputs) > 64 &&
                SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model,
                                                      sizeof(model))) &&
                model.HighestShaderModel >= D3D_SHADER_MODEL_6_2;
  }
  // Only with nothing in flight. From images of one size to another. With `changes` the scene can
  // be in any part of those, see Record, and the first size can be another one later without
  // losing the picture. With `wide` the result is for WideScene.
  void Make(uint32_t from_width, uint32_t from_height, uint32_t width, uint32_t height,
            bool changes, bool wide) {
    if (ready_ && wide == wide_ && changes == changes_ && width == width_ && height == height_) {
      if (from_width == from_width_ && from_height == from_height_)
        return;
      if (changes) {
        const size_t index = MakeDepth(from_width, from_height);
        std::swap(images_[depth_index_], images_[index]);
        images_.pop_back();
        scene_depth_ = Outside(depth_index_);
        from_width_ = from_width;
        from_height_ = from_height;
        return;
      }
    }
    Drop();
    if (!possible_)
      throw std::runtime_error("FSR 3 is not possible here");
    from_width_ = from_width;
    from_height_ = from_height;
    changes_ = changes;
    wide_ = wide;
    width_ = width;
    height_ = height;
    try {
      MakeRoot();
      images_.resize(1);
      own_ = 1;
      FfxFsr3UpscalerContextDescription description{};
      description.flags = FFX_FSR3UPSCALER_ENABLE_DEPTH_INVERTED;
      description.maxRenderSize = {from_width, from_height};
      if (changes) {
        description.flags |= FFX_FSR3UPSCALER_ENABLE_DYNAMIC_RESOLUTION;
        description.maxRenderSize = {width, height};
      }
      description.maxUpscaleSize = {width, height};
      description.backendInterface = Interface();
      context_ = std::make_unique<FfxFsr3UpscalerContext>();
      if (const auto code = ffxFsr3UpscalerContextCreate(context_.get(), &description);
          code != FFX_OK) {
        context_.reset();
        throw std::runtime_error("FSR 3 gave " + std::to_string(uint32_t(code)));
      }
      FfxFsr3UpscalerSharedResourceDescriptions shared{};
      ffxFsr3UpscalerGetSharedResourceDescriptions(context_.get(), &shared);
      depth_ = Outside(MakeImage(shared.dilatedDepth));
      motion_ = Outside(MakeImage(shared.dilatedMotionVectors));
      nearest_ = Outside(MakeImage(shared.reconstructedPrevNearestDepth));
      result_ = Outside(MakeImage(Describe(wide ? FFX_SURFACE_FORMAT_R10G10B10A2_UNORM
                                                : FFX_SURFACE_FORMAT_R8G8B8A8_UNORM,
                                           width, height)));
      depth_index_ = MakeDepth(from_width, from_height);
      scene_depth_ = Outside(depth_index_);
      own_ = images_.size();
      ready_ = reset_ = true;
    } catch (...) {
      Drop();
      throw;
    }
  }
  // Only with nothing in flight.
  void Drop() {
    if (context_)
      ffxFsr3UpscalerContextDestroy(context_.get());
    context_.reset();
    images_.clear();
    jobs_.clear();
    own_ = 1;
    ready_ = false;
  }
  void Release() {
    Drop();
    pipelines_.clear();
    stretch_.Reset();
    clears_.Reset();
    root_.Reset();
    device_ = nullptr;
    possible_ = false;
  }
  // The next picture has nothing to do with the last one.
  void Forget() { reset_ = true; }
  // Whether the last frame had to go without those before it.
  bool Lost() const { return reset_; }
  // Direct3D refused the frame, so none of what it recorded was done.
  void LoseFrame() {
    reset_ = true;
    for (auto &image : images_)
      image.filled = !image.upload;
  }

  // Keeps the depth of the scene for Record. It is a depth buffer that can be written, before and
  // after. Tells whether it is one that Record can use.
  bool KeepDepth(ID3D12GraphicsCommandList *list, ID3D12Resource *depth) {
    auto *to = static_cast<ID3D12Resource *>(scene_depth_.resource);
    const auto a = to->GetDesc(), b = depth->GetDesc();
    if (a.Width != b.Width || a.Height != b.Height || b.SampleDesc.Count != 1)
      return false;
    Barrier(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Barrier(list, to, kRest, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(to, depth);
    Barrier(list, to, D3D12_RESOURCE_STATE_COPY_DEST, kRest);
    Barrier(list, depth, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    return true;
  }
  // Makes `large` out of `scene`, both render targets before and after. `velocity` has how far
  // each pixel moved since the last frame, in pixels, and is for pixel shaders before and after.
  // Without it, the picture is only stretched. With `wide` only Result has it.
  void Record(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
              ID3D12Resource *scene, ID3D12Resource *large, ID3D12Resource *velocity,
              const float jitter[2], const ironman::d3d12::Lens &lens, float milliseconds,
              uint32_t scene_wide, uint32_t scene_high) {
    list_ = list;
    frame_ = &f;
    view_index_ = &view_index;
    Barrier(list, scene, D3D12_RESOURCE_STATE_RENDER_TARGET, kRest);
    list->SetComputeRootSignature(root_.Get());
    if (velocity) {
      Barrier(list, velocity, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kRest);
      Fill();
      FfxFsr3UpscalerDispatchDescription d{};
      d.commandList = list;
      d.color = Input(scene);
      d.depth = scene_depth_;
      d.motionVectors = Input(velocity);
      d.dilatedDepth = depth_;
      d.dilatedMotionVectors = motion_;
      d.reconstructedPrevNearestDepth = nearest_;
      d.output = result_;
      d.jitterOffset = {jitter[0], jitter[1]};
      d.motionVectorScale = {-1, -1};  // It asks for the way back.
      d.renderSize = {scene_wide, scene_high};
      d.upscaleSize = {width_, height_};
      d.frameTimeDelta = milliseconds;
      d.preExposure = 1;
      d.outputScale = wide_ ? 0.5f : 1.0f;  // WideScene::kScale.
      d.reset = reset_;
      d.cameraNear = lens.far_plane;   // In this order for a reversed depth.
      d.cameraFar = lens.near_plane;
      d.cameraFovAngleVertical = lens.angle;
      d.viewSpaceToMetersFactor = 1;
      failed_ = false;
      failed_ |= ffxFsr3UpscalerContextDispatch(context_.get(), &d) != FFX_OK;
      reset_ = failed_;
      Barrier(list, velocity, kRest, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    } else {
      reset_ = true;
    }
    if (reset_)
      Stretch(scene, float(scene_wide) / from_width_, float(scene_high) / from_height_);
    for (auto &image : images_)
      To(image, kRest);
    Barrier(list, scene, kRest, D3D12_RESOURCE_STATE_RENDER_TARGET);
    auto *result = Result();
    if (wide_)
      return;
    Barrier(list, result, kRest, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Barrier(list, large, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(large, result);
    Barrier(list, large, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(list, result, D3D12_RESOURCE_STATE_COPY_SOURCE, kRest);
  }

  // For compute shaders, after Record and until the next one.
  ID3D12Resource *Result() const { return static_cast<ID3D12Resource *>(result_.resource); }

private:
  static const std::vector<Pass> &Passes() {
    // The names that ffx_fsr3upscaler.cpp knows them by, and the registers of the shaders.
    static const std::vector<Pass> passes = {
        {FFX_FSR3UPSCALER_PASS_PREPARE_INPUTS, kFsr3_prepare_inputs, sizeof(kFsr3_prepare_inputs),
         {{L"r_input_motion_vectors", 0}, {L"r_input_depth", 1}, {L"r_input_color_jittered", 2}},
         {{L"rw_dilated_motion_vectors", 0}, {L"rw_dilated_depth", 1},
          {L"rw_reconstructed_previous_nearest_depth", 2}, {L"rw_farthest_depth", 3},
          {L"rw_current_luma", 4}},
         false},
        {FFX_FSR3UPSCALER_PASS_LUMA_PYRAMID, kFsr3_luma_pyramid, sizeof(kFsr3_luma_pyramid),
         {{L"r_current_luma", 0}, {L"r_farthest_depth", 1}},
         {{L"rw_spd_global_atomic", 0}, {L"rw_frame_info", 1}, {L"rw_spd_mip0", 2},
          {L"rw_spd_mip1", 3}, {L"rw_spd_mip2", 4}, {L"rw_spd_mip3", 5}, {L"rw_spd_mip4", 6},
          {L"rw_spd_mip5", 7}, {L"rw_farthest_depth_mip1", 8}},
         true},
        {FFX_FSR3UPSCALER_PASS_SHADING_CHANGE_PYRAMID, kFsr3_shading_change_pyramid,
         sizeof(kFsr3_shading_change_pyramid),
         {{L"r_current_luma", 0}, {L"r_previous_luma", 1}, {L"r_dilated_motion_vectors", 2},
          {L"r_input_exposure", 3}},
         {{L"rw_spd_global_atomic", 0}, {L"rw_spd_mip0", 1}, {L"rw_spd_mip1", 2},
          {L"rw_spd_mip2", 3}, {L"rw_spd_mip3", 4}, {L"rw_spd_mip4", 5}, {L"rw_spd_mip5", 6}},
         true},
        {FFX_FSR3UPSCALER_PASS_SHADING_CHANGE, kFsr3_shading_change, sizeof(kFsr3_shading_change),
         {{L"r_spd_mips", 0}}, {{L"rw_shading_change", 0}}, false},
        {FFX_FSR3UPSCALER_PASS_PREPARE_REACTIVITY, kFsr3_prepare_reactivity,
         sizeof(kFsr3_prepare_reactivity),
         {{L"r_reconstructed_previous_nearest_depth", 0}, {L"r_dilated_motion_vectors", 1},
          {L"r_dilated_depth", 2}, {L"r_reactive_mask", 3},
          {L"r_transparency_and_composition_mask", 4}, {L"r_accumulation", 5},
          {L"r_shading_change", 6}, {L"r_current_luma", 7}, {L"r_input_exposure", 8}},
         {{L"rw_dilated_reactive_masks", 0}, {L"rw_new_locks", 1}, {L"rw_accumulation", 2}},
         false},
        {FFX_FSR3UPSCALER_PASS_LUMA_INSTABILITY, kFsr3_luma_instability,
         sizeof(kFsr3_luma_instability),
         {{L"r_input_exposure", 0}, {L"r_dilated_reactive_masks", 1},
          {L"r_dilated_motion_vectors", 2}, {L"r_frame_info", 3}, {L"r_luma_history", 4},
          {L"r_farthest_depth_mip1", 5}, {L"r_current_luma", 6}},
         {{L"rw_luma_history", 0}, {L"rw_luma_instability", 1}}, false},
        {FFX_FSR3UPSCALER_PASS_ACCUMULATE, kFsr3_accumulate, sizeof(kFsr3_accumulate),
         {{L"r_input_exposure", 0}, {L"r_dilated_reactive_masks", 1},
          {L"r_dilated_motion_vectors", 2}, {L"r_internal_upscaled_color", 3},
          {L"r_lanczos_lut", 4}, {L"r_farthest_depth_mip1", 5}, {L"r_current_luma", 6},
          {L"r_luma_instability", 7}, {L"r_input_color_jittered", 8}},
         {{L"rw_internal_upscaled_color", 0}, {L"rw_upscaled_output", 1}, {L"rw_new_locks", 2}},
         false},
    };
    return passes;
  }
  static constexpr char kStretchCS[] = R"hlsl(
cbuffer Settings : register(b0) { float2 size; float2 part; float scale; };
Texture2D<float4> scene : register(t0);
SamplerState linear_clamp : register(s1);
RWTexture2D<float4> result : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (all(float2(id.xy) < size))
    result[id.xy] = float4(scene.SampleLevel(linear_clamp, (float2(id.xy) + 0.5) / size * part, 0).rgb * scale, 1);
}
)hlsl";

  static DXGI_FORMAT Format(FfxSurfaceFormat format) {
    switch (format) {
    case FFX_SURFACE_FORMAT_R32G32B32A32_FLOAT: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case FFX_SURFACE_FORMAT_R32G32_FLOAT: return DXGI_FORMAT_R32G32_FLOAT;
    case FFX_SURFACE_FORMAT_R32_UINT: return DXGI_FORMAT_R32_UINT;
    case FFX_SURFACE_FORMAT_R8G8B8A8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case FFX_SURFACE_FORMAT_R10G10B10A2_UNORM: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case FFX_SURFACE_FORMAT_R16G16_FLOAT: return DXGI_FORMAT_R16G16_FLOAT;
    case FFX_SURFACE_FORMAT_R16_FLOAT: return DXGI_FORMAT_R16_FLOAT;
    case FFX_SURFACE_FORMAT_R16_SNORM: return DXGI_FORMAT_R16_SNORM;
    case FFX_SURFACE_FORMAT_R8_UNORM: return DXGI_FORMAT_R8_UNORM;
    case FFX_SURFACE_FORMAT_R32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
    default: throw std::runtime_error("FSR 3 image format " + std::to_string(int(format)));
    }
  }
  static FfxCreateResourceDescription Describe(FfxSurfaceFormat format, uint32_t width,
                                               uint32_t height) {
    FfxCreateResourceDescription d{};
    d.resourceDescription.type = FFX_RESOURCE_TYPE_TEXTURE2D;
    d.resourceDescription.format = format;
    d.resourceDescription.width = width;
    d.resourceDescription.height = height;
    d.resourceDescription.depth = d.resourceDescription.mipCount = 1;
    d.resourceDescription.usage = FFX_RESOURCE_USAGE_UAV;
    d.initData.type = FFX_RESOURCE_INIT_DATA_TYPE_UNINITIALIZED;
    return d;
  }
  // As AMD's source gets the images that are not its own.
  FfxResource Outside(size_t index) const {
    FfxResource r{};
    r.resource = images_[index].texture;
    r.description = images_[index].description;
    r.state = FFX_RESOURCE_STATE_COMPUTE_READ;
    return r;
  }
  static FfxResource Input(ID3D12Resource *texture) {
    const auto desc = texture->GetDesc();
    FfxResource r{};
    r.resource = texture;
    r.description.type = FFX_RESOURCE_TYPE_TEXTURE2D;
    r.description.width = uint32_t(desc.Width);
    r.description.height = desc.Height;
    r.description.depth = r.description.mipCount = 1;
    r.state = FFX_RESOURCE_STATE_COMPUTE_READ;
    return r;
  }
  size_t MakeImage(const FfxCreateResourceDescription &d) {
    const auto &wanted = d.resourceDescription;
    if (wanted.type != FFX_RESOURCE_TYPE_TEXTURE2D)
      throw std::runtime_error("FSR 3 asked for something that is no image");
    Image image;
    image.view = Format(wanted.format);
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = std::max(1u, wanted.width);
    desc.Height = std::max(1u, wanted.height);
    desc.DepthOrArraySize = 1;
    desc.MipLevels = UINT16(wanted.mipCount);  // All of them with 0.
    desc.SampleDesc.Count = 1;
    desc.Format = image.view;
    if (wanted.usage & FFX_RESOURCE_USAGE_UAV)
      desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
    Check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kRest, nullptr,
                                           IID_PPV_ARGS(&image.owned)),
          "FSR 3 image");
    image.texture = image.owned.Get();
    image.description = wanted;
    image.description.mipCount = image.texture->GetDesc().MipLevels;
    const auto &data = d.initData;
    if (data.type == FFX_RESOURCE_INIT_DATA_TYPE_BUFFER ||
        data.type == FFX_RESOURCE_INIT_DATA_TYPE_VALUE) {
      desc = image.texture->GetDesc();
      UINT rows = 0;
      UINT64 row_bytes = 0, bytes = 0;
      device_->GetCopyableFootprints(&desc, 0, 1, 0, &image.footprint, &rows, &row_bytes, &bytes);
      image.upload = Buffer(device_, bytes, D3D12_HEAP_TYPE_UPLOAD,
                            D3D12_RESOURCE_STATE_GENERIC_READ);
      uint8_t *mapped = nullptr;
      const D3D12_RANGE none{0, 0};
      Check(image.upload->Map(0, &none, reinterpret_cast<void **>(&mapped)), "FSR 3 table map");
      for (UINT y = 0; y < rows; ++y) {
        uint8_t *row = mapped + size_t(y) * image.footprint.Footprint.RowPitch;
        const size_t at = size_t(y) * row_bytes;
        if (data.type == FFX_RESOURCE_INIT_DATA_TYPE_VALUE)
          std::memset(row, data.value, row_bytes);
        else if (at < data.size)
          std::memcpy(row, static_cast<const uint8_t *>(data.buffer) + at,
                      std::min<size_t>(row_bytes, data.size - at));
      }
      image.upload->Unmap(0, nullptr);
      image.filled = false;
    }
    images_.push_back(std::move(image));
    return images_.size() - 1;
  }
  size_t MakeDepth(uint32_t width, uint32_t height) {
    Image image;
    image.view = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R32G8X24_TYPELESS;
    Check(MakeTarget(device_, desc, kRest, nullptr, IID_PPV_ARGS(&image.owned)), "FSR 3 depth");
    image.texture = image.owned.Get();
    image.description = Describe(FFX_SURFACE_FORMAT_R32_FLOAT, width, height).resourceDescription;
    images_.push_back(std::move(image));
    return images_.size() - 1;
  }
  void MakeRoot() {
    if (root_)
      return;
    const D3D12_DESCRIPTOR_RANGE ranges[2] = {
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kSlots, 0, 0, 0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, kSlots, 0, 0, kSlots}};
    D3D12_ROOT_PARAMETER parameters[3]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {0, 0, kMainValues};
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[1].Constants = {1, 0, kOtherValues};
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[2].DescriptorTable = {2, ranges};
    D3D12_STATIC_SAMPLER_DESC samplers[2]{};
    for (UINT i = 0; i < 2; ++i) {
      samplers[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
      samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW =
          D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
      samplers[i].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
      samplers[i].ShaderRegister = i;
    }
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = 3;
    desc.pParameters = parameters;
    desc.NumStaticSamplers = 2;
    desc.pStaticSamplers = samplers;
    ComPtr<ID3DBlob> blob, error;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error),
          "Serialize FSR 3 root");
    ComPtr<ID3D12RootSignature> root;
    Check(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                       IID_PPV_ARGS(&root)),
          "FSR 3 root signature");
    const auto make = [&](const void *code, size_t size) {
      D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
      p.pRootSignature = root.Get();
      p.CS = {code, size};
      ComPtr<ID3D12PipelineState> result;
      Check(device_->CreateComputePipelineState(&p, IID_PPV_ARGS(&result)), "FSR 3 pipeline");
      return result;
    };
    std::vector<ComPtr<ID3D12PipelineState>> pipelines;
    for (const auto &pass : Passes())
      pipelines.push_back(make(pass.code, pass.size));
    ComPtr<ID3DBlob> stretch;
    Check(D3DCompile(kStretchCS, sizeof(kStretchCS) - 1, nullptr, nullptr, nullptr, "main",
                     "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &stretch, &error),
          "Stretching shader");
    stretch_ = make(stretch->GetBufferPointer(), stretch->GetBufferSize());
    D3D12_DESCRIPTOR_HEAP_DESC views{};
    views.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    views.NumDescriptors = 1;
    Check(device_->CreateDescriptorHeap(&views, IID_PPV_ARGS(&clears_)), "FSR 3 clears");
    pipelines_ = std::move(pipelines);
    root_ = std::move(root);
  }

  void To(Image &image, D3D12_RESOURCE_STATES state) {
    if (image.owned && image.state != state) {
      Barrier(list_, image.texture, image.state, state);
      image.state = state;
    }
  }
  // The tables, before their first use.
  void Fill() {
    for (auto &image : images_) {
      if (image.filled)
        continue;
      To(image, D3D12_RESOURCE_STATE_COPY_DEST);
      D3D12_TEXTURE_COPY_LOCATION to{}, from{};
      to.pResource = image.texture;
      to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      from.pResource = image.upload.Get();
      from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      from.PlacedFootprint = image.footprint;
      list_->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      To(image, kRest);
      image.filled = true;
    }
  }
  std::pair<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> Places(uint32_t count) {
    if (*view_index_ + count > FrameDescriptorCount)
      throw std::runtime_error("FSR 3 descriptor capacity");
    auto cpu = frame_->views->GetCPUDescriptorHandleForHeapStart();
    auto gpu = frame_->views->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(*view_index_) * view_step_;
    gpu.ptr += UINT64(*view_index_) * view_step_;
    *view_index_ += count;
    return {cpu, gpu};
  }
  // Without an image, a view of nothing.
  void Read(const Image *image, D3D12_CPU_DESCRIPTOR_HANDLE place) {
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = image ? image->view : DXGI_FORMAT_R8G8B8A8_UNORM;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = image ? UINT(-1) : 1;
    device_->CreateShaderResourceView(image ? image->texture : nullptr, &view, place);
  }
  void Write(const Image *image, uint32_t mip, D3D12_CPU_DESCRIPTOR_HANDLE place) {
    if (image && mip >= image->description.mipCount)
      image = nullptr;
    D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
    view.Format = image ? image->view : DXGI_FORMAT_R8G8B8A8_UNORM;
    view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipSlice = image ? mip : 0;
    device_->CreateUnorderedAccessView(image ? image->texture : nullptr, nullptr, &view, place);
  }
  void WaitForWrites() {
    D3D12_RESOURCE_BARRIER wait{};
    wait.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    list_->ResourceBarrier(1, &wait);
  }
  void Stretch(ID3D12Resource *scene, float part_wide, float part_high) {
    Image from;
    from.texture = scene;
    from.view = scene->GetDesc().Format;
    auto &to = images_[Find(result_.resource)];
    To(to, kWrite);
    auto [cpu, gpu] = Places(kSlots * 2);
    for (uint32_t i = 0; i < kSlots; ++i) {
      Read(i ? nullptr : &from, cpu);
      cpu.ptr += view_step_;
    }
    for (uint32_t i = 0; i < kSlots; ++i) {
      Write(i ? nullptr : &to, 0, cpu);
      cpu.ptr += view_step_;
    }
    const float size[5] = {float(width_), float(height_), part_wide, part_high,
                           wide_ ? 0.5f : 1.0f};
    list_->SetPipelineState(stretch_.Get());
    list_->SetComputeRoot32BitConstants(0, 5, size, 0);
    list_->SetComputeRootDescriptorTable(2, gpu);
    list_->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
  }
  void Clear(const FfxClearFloatJobDescription &job) {
    auto &image = images_.at(size_t(job.target.internalIndex));
    To(image, kWrite);
    for (uint32_t mip = 0; mip < image.description.mipCount; ++mip) {
      const auto [cpu, gpu] = Places(1);
      const auto own = clears_->GetCPUDescriptorHandleForHeapStart();
      Write(&image, mip, cpu);
      Write(&image, mip, own);
      if (image.view == DXGI_FORMAT_R32_UINT) {
        UINT values[4];
        for (size_t i = 0; i < 4; ++i)
          values[i] = UINT(job.color[i]);
        list_->ClearUnorderedAccessViewUint(gpu, own, image.texture, values, 0, nullptr);
      } else {
        list_->ClearUnorderedAccessViewFloat(gpu, own, image.texture, job.color, 0, nullptr);
      }
    }
  }
  void Run(const FfxComputeJobDescription &job) {
    const size_t which = size_t(job.pipeline.passId);
    const auto &pass = Passes().at(which);
    std::array<const Image *, kSlots> reads{}, writes{};
    std::array<uint32_t, kSlots> mips{};
    for (uint32_t i = 0; i < job.pipeline.srvTextureCount; ++i)
      if (const int32_t index = job.srvTextures[i].resource.internalIndex; index > 0) {
        auto &image = images_.at(size_t(index));
        To(image, kRest);
        reads.at(job.pipeline.srvTextureBindings[i].slotIndex) = &image;
      }
    for (uint32_t i = 0; i < job.pipeline.uavTextureCount; ++i)
      if (const int32_t index = job.uavTextures[i].resource.internalIndex; index > 0) {
        auto &image = images_.at(size_t(index));
        To(image, kWrite);
        const uint32_t slot = job.pipeline.uavTextureBindings[i].slotIndex;
        writes.at(slot) = &image;
        mips.at(slot) = job.uavTextures[i].mip;
      }
    auto [cpu, gpu] = Places(kSlots * 2);
    for (const auto *image : reads) {
      Read(image, cpu);
      cpu.ptr += view_step_;
    }
    for (uint32_t i = 0; i < kSlots; ++i) {
      Write(writes[i], mips[i], cpu);
      cpu.ptr += view_step_;
    }
    WaitForWrites();
    list_->SetPipelineState(pipelines_[which].Get());
    list_->SetComputeRoot32BitConstants(0, kMainValues, job.cbs[0].data, 0);
    if (pass.second)
      list_->SetComputeRoot32BitConstants(1, kOtherValues, job.cbs[1].data, 0);
    list_->SetComputeRootDescriptorTable(2, gpu);
    list_->Dispatch(job.dimensions[0], job.dimensions[1], job.dimensions[2]);
  }
  size_t Find(const void *texture) const {
    for (size_t i = 1; i < images_.size(); ++i)
      if (images_[i].texture == texture)
        return i;
    return 0;
  }

  // ---- What AMD's source calls. No exception may go through it. ----
  static Upscaler &Of(FfxInterface *i) { return *static_cast<Upscaler *>(i->scratchBuffer); }
  template <class Work> static FfxErrorCode Try(Work &&work) {
    try {
      work();
      return FFX_OK;
    } catch (const std::exception &e) {
      std::fprintf(stderr, "NATIVE_UPSCALING %s\n", e.what());
      return FFX_ERROR_BACKEND_API_ERROR;
    }
  }
  FfxInterface Interface() {
    FfxInterface i{};
    i.scratchBuffer = this;
    i.scratchBufferSize = sizeof(*this);
    i.device = device_;
    i.fpGetSDKVersion = [](FfxInterface *) -> FfxVersionNumber {
      return FFX_SDK_MAKE_VERSION(FFX_SDK_VERSION_MAJOR, FFX_SDK_VERSION_MINOR,
                                  FFX_SDK_VERSION_PATCH);
    };
    i.fpGetEffectGpuMemoryUsage = [](FfxInterface *, FfxUInt32, FfxEffectMemoryUsage *usage) {
      *usage = {};
      return FfxErrorCode(FFX_OK);
    };
    i.fpCreateBackendContext = [](FfxInterface *, FfxEffect, FfxEffectBindlessConfig *,
                                  FfxUInt32 *id) {
      *id = 0;
      return FfxErrorCode(FFX_OK);
    };
    i.fpDestroyBackendContext = [](FfxInterface *, FfxUInt32) { return FfxErrorCode(FFX_OK); };
    // The plain shaders of model 6.2, which each adapter with that can do.
    i.fpGetDeviceCapabilities = [](FfxInterface *, FfxDeviceCapabilities *c) {
      *c = {};
      c->maximumSupportedShaderModel = FFX_SHADER_MODEL_6_2;
      return FfxErrorCode(FFX_OK);
    };
    i.fpCreateResource = [](FfxInterface *self, const FfxCreateResourceDescription *d, FfxUInt32,
                            FfxResourceInternal *out) {
      return Try([&] { out->internalIndex = int32_t(Of(self).MakeImage(*d)); });
    };
    i.fpRegisterResource = [](FfxInterface *self, const FfxResource *in, FfxUInt32,
                              FfxResourceInternal *out) {
      return Try([&] {
        auto &u = Of(self);
        auto *texture = static_cast<ID3D12Resource *>(in->resource);
        size_t index = texture ? u.Find(texture) : 0;
        if (texture && !index) {
          Image image;
          image.texture = texture;
          image.view = texture->GetDesc().Format;
          image.description = in->description;
          u.images_.push_back(std::move(image));
          index = u.images_.size() - 1;
        }
        out->internalIndex = int32_t(index);
      });
    };
    i.fpUnregisterResources = [](FfxInterface *self, FfxCommandList, FfxUInt32) {
      auto &u = Of(self);
      u.images_.resize(std::min(u.images_.size(), u.own_));
      return FfxErrorCode(FFX_OK);
    };
    i.fpGetResource = [](FfxInterface *self, FfxResourceInternal r) {
      return Of(self).Outside(size_t(r.internalIndex));
    };
    i.fpGetResourceDescription = [](FfxInterface *self, FfxResourceInternal r) {
      return Of(self).images_[size_t(r.internalIndex)].description;
    };
    i.fpDestroyResource = [](FfxInterface *, FfxResourceInternal, FfxUInt32) {
      return FfxErrorCode(FFX_OK);  // Drop does that for all of them.
    };
    i.fpStageConstantBufferDataFunc = [](FfxInterface *self, void *data, FfxUInt32 size,
                                         FfxConstantBuffer *out) {
      auto &u = Of(self);
      auto &place = u.constants_[u.next_constants_++ % u.constants_.size()];
      if (size > sizeof(place))
        return FfxErrorCode(FFX_ERROR_OUT_OF_RANGE);
      place.fill(0);
      std::memcpy(place.data(), data, size);
      out->num32BitEntries = size / 4;
      out->data = place.data();
      return FfxErrorCode(FFX_OK);
    };
    i.fpCreatePipeline = [](FfxInterface *, FfxEffect, FfxPass id, uint32_t,
                            const FfxPipelineDescription *, FfxUInt32, FfxPipelineState *out) {
      *out = {};
      const auto &passes = Passes();
      for (size_t k = 0; k < passes.size(); ++k) {
        const auto &pass = passes[k];
        if (pass.id != id)
          continue;
        out->passId = uint32_t(k);
        const auto bind = [](const std::vector<Name> &names, FfxResourceBinding *to) {
          for (const auto &[name, slot] : names) {
            to->slotIndex = slot;
            std::copy_n(name, std::char_traits<wchar_t>::length(name) + 1, to->name);
            ++to;
          }
          return uint32_t(names.size());
        };
        out->srvTextureCount = bind(pass.reads, out->srvTextureBindings);
        out->uavTextureCount = bind(pass.writes, out->uavTextureBindings);
        out->constCount = bind({{L"cbFSR3Upscaler", 0}}, out->constantBufferBindings);
        if (pass.second)
          out->constCount += bind({{L"cbSPD", 1}}, out->constantBufferBindings + 1);
      }
      return FfxErrorCode(FFX_OK);  // The passes that are not used here have nothing.
    };
    i.fpDestroyPipeline = [](FfxInterface *, FfxPipelineState *, FfxUInt32) {
      return FfxErrorCode(FFX_OK);
    };
    i.fpScheduleGpuJob = [](FfxInterface *self, const FfxGpuJobDescription *job) {
      return Try([&] { Of(self).jobs_.push_back(*job); });
    };
    i.fpExecuteGpuJobs = [](FfxInterface *self, FfxCommandList, FfxUInt32) {
      auto &u = Of(self);
      const auto code = Try([&] {
        for (const auto &job : u.jobs_)
          if (job.jobType == FFX_GPU_JOB_CLEAR_FLOAT)
            u.Clear(job.clearJobDescriptor);
          else if (job.jobType == FFX_GPU_JOB_COMPUTE)
            u.Run(job.computeJobDescriptor);
      });
      u.jobs_.clear();
      u.next_constants_ = 0;
      u.failed_ |= code != FFX_OK;  // The caller does not look at it.
      return code;
    };
    return i;
  }
};
