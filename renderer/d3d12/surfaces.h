// SPDX-License-Identifier: GPL-3.0-only
// Which way the surface of each second pixel faces, for the ray tracing and for the lights of
// lamps.h. See surface.hlsl. It is found once from the depth that the title has for its shadows,
// and once from that of the finished scene.
#pragma once

// Part of native_d3d12.cpp, which has the helpers and headers that this uses.

class Surfaces {
public:
  static constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R32G32_UINT;
  static constexpr auto kRead = D3D12_RESOURCE_STATES(
      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

  void Start(ID3D12Device *device) {
    device_ = device;
    view_step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  }
  // What a frame needs is made here, before anything is recorded. False if that fails.
  bool Prepare(uint32_t width, uint32_t height, bool rays_possible, Frame &f) {
    if (failed_)
      return false;
    try {
      MakePipelines(rays_possible);
      if (room_width_ != RoomWidth() || room_height_ != RoomHeight())
        for (auto &image : images_)
          if (image)
            f.uploads.push_back(std::move(image));
      room_width_ = RoomWidth();
      room_height_ = RoomHeight();
      width_ = width;
      height_ = height;
      for (auto &image : images_)
        MakeImage(image);
      return true;
    } catch (const std::exception &e) {
      std::fprintf(stderr, "NATIVE_SURFACES %s\n", e.what());
      ReleaseImages();
      return !(failed_ = true);
    }
  }
  void ReleaseImages() {
    for (auto &image : images_)
      image.Reset();
    width_ = height_ = 0;
  }
  void Release() {
    ReleaseImages();
    for (auto *pipelines : {&find_, &smooth_})
      for (auto &pipeline : *pipelines)
        pipeline.Reset();
    root_.Reset();
    device_.Reset();
  }
  ID3D12Resource *Result() const { return images_[0].Get(); }

  // `scene` is what rays can hit, or 0. With `writable` the depth is one that can be written,
  // before and after.
  void Record(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
              const std::array<float, 16> &to_place, D3D12_GPU_VIRTUAL_ADDRESS scene,
              ID3D12Resource *depth, DXGI_FORMAT depth_format, uint32_t depth_samples,
              bool writable) {
    constexpr auto kDepthRead = D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_DEPTH_READ | kRead);
    constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (writable)
      Barrier(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, kDepthRead);
    const uint32_t wide = (width_ + 1) / 2, high = (height_ + 1) / 2;
    const bool many = depth_samples > 1, rays = scene && find_[2 + many];
    Constants constants{};
    std::ranges::copy(to_place, constants.to_place);
    constants.full_size[0] = width_;
    constants.full_size[1] = height_;
    list->SetComputeRootSignature(root_.Get());
    if (rays)
      list->SetComputeRootShaderResourceView(1, scene);
    // The last one has to end in the first image. The reach is the same part of any picture.
    const int passes = high >= 900 ? 5 : high >= 450 ? 4 : 3;
    uint32_t to = passes % 2;
    for (int pass = 0; pass <= passes; ++pass) {
      constants.apart = pass ? 1 << (passes - pass) : 0;
      Barrier(list, images_[to].Get(), kRead, kWrite);
      list->SetPipelineState(pass ? smooth_[many].Get() : find_[(rays ? 2 : 0) + many].Get());
      list->SetComputeRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
      list->SetComputeRootDescriptorTable(2, Table(f, view_index, depth, depth_format,
                                                   depth_samples, pass ? images_[1 - to].Get() : nullptr,
                                                   images_[to].Get()));
      list->Dispatch((wide + 7) / 8, (high + 7) / 8, 1);
      Barrier(list, images_[to].Get(), kWrite, kRead);
      to = 1 - to;
    }
    if (writable)
      Barrier(list, depth, kDepthRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
  }

private:
  // As in surface.hlsl.
  struct Constants {
    float to_place[16];
    uint32_t full_size[2];
    int32_t apart;
    uint32_t unused;
  };
  static_assert(sizeof(Constants) == 20 * 4);

  void MakeImage(ComPtr<ID3D12Resource> &image) {
    if (image)
      return;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = (room_width_ + 1) / 2;
    desc.Height = (room_height_ + 1) / 2;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = kFormat;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    Check(MakeTarget(device_.Get(), desc, kRead, nullptr, IID_PPV_ARGS(&image)),
          "Image for surfaces");
  }
  // The depth and the image from before, and the one that is written.
  D3D12_GPU_DESCRIPTOR_HANDLE Table(Frame &f, uint32_t &view_index, ID3D12Resource *depth,
                                    DXGI_FORMAT depth_format, uint32_t depth_samples,
                                    ID3D12Resource *from, ID3D12Resource *to) {
    if (view_index + 3 > FrameDescriptorCount)
      throw std::runtime_error("Descriptor capacity for surfaces");
    auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
    auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(view_index) * view_step_;
    gpu.ptr += UINT64(view_index) * view_step_;
    view_index += 3;
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Format = depth_format;
    if (depth_samples > 1) {
      view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
    } else {
      view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      view.Texture2D.MipLevels = 1;
    }
    device_->CreateShaderResourceView(depth, &view, cpu);
    cpu.ptr += view_step_;
    view.Format = kFormat;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D = {};
    view.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(from, &view, cpu);
    cpu.ptr += view_step_;
    D3D12_UNORDERED_ACCESS_VIEW_DESC written{};
    written.Format = kFormat;
    written.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    device_->CreateUnorderedAccessView(to, nullptr, &written, cpu);
    return gpu;
  }
  void MakePipelines(bool rays_possible) {
    if (root_)
      return;
    const D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 1, 0, 0},
                                              {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 2}};
    D3D12_ROOT_PARAMETER parameters[3]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {0, 0, sizeof(Constants) / 4};
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[2].DescriptorTable = {2, ranges};
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = 3;
    desc.pParameters = parameters;
    ComPtr<ID3DBlob> blob, error;
    ComPtr<ID3D12RootSignature> root;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error),
          "Serialize root for surfaces");
    Check(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                       IID_PPV_ARGS(&root)),
          "Root signature for surfaces");
    const auto make = [&](ComPtr<ID3D12PipelineState> &to, const void *code, size_t size) {
      D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
      p.pRootSignature = root.Get();
      p.CS = {code, size};
      Check(device_->CreateComputePipelineState(&p, IID_PPV_ARGS(&to)), "Pipeline for surfaces");
    };
    for (const bool many : {false, true})
      for (const bool smooth : {false, true}) {
        const D3D_SHADER_MACRO defines[] = {{many ? "MANY_SAMPLES" : "ONE_SAMPLE", "1"},
                                            {smooth ? "SMOOTH" : "FIND", "1"},
                                            {}};
        ComPtr<ID3DBlob> shader, messages;
        if (FAILED(D3DCompile(kSurfaceCS, std::strlen(kSurfaceCS), nullptr, defines, nullptr,
                              "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &shader,
                              &messages)))
          throw std::runtime_error(
              std::string("Shader for surfaces: ") +
              (messages ? static_cast<const char *>(messages->GetBufferPointer())
                        : "not compiled"));
        make((smooth ? smooth_ : find_)[many], shader->GetBufferPointer(),
             shader->GetBufferSize());
      }
    if (rays_possible && sizeof(kRaysSurface) > 1) {
      make(find_[2], kRaysSurface, sizeof(kRaysSurface));
      make(find_[3], kRaysSurfaceMany, sizeof(kRaysSurfaceMany));
    }
    root_ = std::move(root);
  }

  ComPtr<ID3D12Device> device_;
  ComPtr<ID3D12RootSignature> root_;
  // For one and many samples. The last two are with rays.
  std::array<ComPtr<ID3D12PipelineState>, 4> find_;
  std::array<ComPtr<ID3D12PipelineState>, 4> smooth_;
  std::array<ComPtr<ID3D12Resource>, 2> images_;
  uint32_t width_ = 0, height_ = 0, view_step_ = 0;
  uint32_t room_width_ = 0, room_height_ = 0;  // See RoomWidth.
  bool failed_ = false;
};
