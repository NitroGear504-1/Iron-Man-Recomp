// SPDX-License-Identifier: GPL-3.0-only
// Part of native_d3d12.cpp, which has the helpers and headers that this uses.
//
// The shaders of the title do not stop at white. The picture that they draw to does, as it has 8
// bits. With HDR and FSR 3 the small picture of the scene has 16 bits with a sign and an exponent
// for each number, see SceneFormat, and what is brighter than white stays. The picture of full
// size that FSR 3 makes of it has 10 bits and half of each number, so up to twice of white before
// the square, which is more than four times as much light. This makes the picture of 8 bits out
// of it that the title draws the HUD on, and sharpens both.
class WideScene {
public:
  static constexpr float kScale = 0.5f;
  static constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R10G10B10A2_UNORM;

  void Start(ID3D12Device *device) {
    device_ = device;
    view_step_ =
        device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    target_step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  }
  // Only with nothing in flight. Throws if it is not possible.
  void Set(bool on) {
    if (!on) {
      sharp_.Reset();
      return;
    }
    if (!sharpen_)
      MakePipelines();
  }
  void Release() {
    sharp_.Reset();
    targets_.Reset();
    plain_.Reset();
    sharpen_.Reset();
    root_.Reset();
    device_.Reset();
  }
  // `result` is what FSR 3 has made, for compute shaders before and after. `large` is a render
  // target before and after. Gives the picture with all of its light.
  ID3D12Resource *Record(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
                         ID3D12Resource *result, D3D12_CPU_DESCRIPTOR_HANDLE large,
                         float sharpness) {
    const auto desc = result->GetDesc();
    const bool sharpens = sharpness > 0;
    if (sharp_) {
      const auto old = sharp_->GetDesc();
      if (!sharpens || old.Width != desc.Width || old.Height != desc.Height)
        f.uploads.push_back(std::move(sharp_));
    }
    if (sharpens && !sharp_) {
      D3D12_RESOURCE_DESC to{};
      to.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      to.Width = desc.Width;
      to.Height = desc.Height;
      to.DepthOrArraySize = to.MipLevels = 1;
      to.Format = kFormat;
      to.SampleDesc.Count = 1;
      to.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
      D3D12_CLEAR_VALUE clear{};
      clear.Format = kFormat;
      Check(MakeTarget(device_.Get(), to, kRead, &clear, IID_PPV_ARGS(&sharp_)),
            "Sharpened HDR scene");
      device_->CreateRenderTargetView(sharp_.Get(), nullptr, Target(1));
    }
    if (view_index + 1 > FrameDescriptorCount)
      throw std::runtime_error("Descriptor capacity for the HDR scene");
    auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
    auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(view_index) * view_step_;
    gpu.ptr += UINT64(view_index++) * view_step_;
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Format = kFormat;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(result, &view, cpu);

    Barrier(list, result, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kRead);
    const D3D12_CPU_DESCRIPTOR_HANDLE targets[2] = {large, Target(1)};
    if (sharpens)
      Barrier(list, sharp_.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
    list->OMSetRenderTargets(sharpens ? 2 : 1, targets, FALSE, nullptr);
    const D3D12_VIEWPORT viewport{0, 0, float(desc.Width), float(desc.Height), 0, 1};
    const D3D12_RECT area{0, 0, LONG(desc.Width), LONG(desc.Height)};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &area);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetPipelineState(sharpens ? sharpen_.Get() : plain_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const float constants[4] = {1.0f / float(desc.Width), 1.0f / float(desc.Height),
                                float(desc.Height), sharpness};
    list->SetGraphicsRoot32BitConstants(0, 4, constants, 0);
    list->SetGraphicsRootDescriptorTable(1, gpu);
    list->DrawInstanced(3, 1, 0, 0);
    if (sharpens)
      Barrier(list, sharp_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
    Barrier(list, result, kRead, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    return sharpens ? sharp_.Get() : result;
  }
  // Around the last pass of a frame, which reads what Record gave.
  void Show(ID3D12GraphicsCommandList *list, ID3D12Resource *picture, bool starts) const {
    if (picture == sharp_.Get())
      return;
    Barrier(list, picture, starts ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : kRead,
            starts ? kRead : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
  }

private:
  static constexpr auto kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
  static constexpr char kFinishPS[] = R"hlsl(
cbuffer Settings : register(b0) { float2 texel; float high; float sharpness; };
Texture2D<float4> scene : register(t0);
SamplerState linear_clamp : register(s0);
struct Output {
  float4 picture : SV_Target0;
#ifdef SHARPEN
  float4 wide : SV_Target1;
#endif
};
float3 ColorAt(float2 place) { return scene.SampleLevel(linear_clamp, place * texel, 0).rgb * 2; }
Output main(float4 position : SV_Position) {
  float2 at = position.xy;
  float3 color = scene.Load(int3(int2(at), 0)).rgb * 2;
#ifdef SHARPEN
  // As kSharpenPS in antialiasing_shaders.h.
  float reach = max(1.0, high / 1080);
  float a = reach * 0.75, b = reach * 2, c = reach * 1.4;
  float3 inner = ColorAt(at + float2(a, 0)) + ColorAt(at - float2(a, 0)) +
                 ColorAt(at + float2(0, a)) + ColorAt(at - float2(0, a));
  float3 outer = ColorAt(at + float2(b, 0)) + ColorAt(at - float2(b, 0)) +
                 ColorAt(at + float2(0, b)) + ColorAt(at - float2(0, b)) +
                 ColorAt(at + float2(c, c)) + ColorAt(at - float2(c, c)) +
                 ColorAt(at + float2(c, -c)) + ColorAt(at - float2(c, -c));
  float3 change = (color - inner / 8 - outer / 16) * sharpness;
  change /= 1 + abs(change) * 6;
  color = max(color + change, 0);
#endif
  Output output;
  output.picture = float4(saturate(color), 1);
#ifdef SHARPEN
  output.wide = float4(saturate(color * 0.5), 1);
#endif
  return output;
}
)hlsl";
  D3D12_CPU_DESCRIPTOR_HANDLE Target(uint32_t index) const {
    auto at = targets_->GetCPUDescriptorHandleForHeapStart();
    at.ptr += SIZE_T(index) * target_step_;
    return at;
  }
  static ComPtr<ID3DBlob> Compile(const char *code, size_t size, const char *model,
                                  const D3D_SHADER_MACRO *defines) {
    ComPtr<ID3DBlob> blob, error;
    const HRESULT hr = D3DCompile(code, size, nullptr, defines, nullptr, "main", model,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &error);
    if (FAILED(hr))
      throw std::runtime_error(
          "HDR scene shader: " +
          (error ? std::string(static_cast<const char *>(error->GetBufferPointer()),
                               error->GetBufferSize())
                 : std::to_string(uint32_t(hr))));
    return blob;
  }
  void MakePipelines() {
    const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER parameters[2]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {0, 0, 4};
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable = {1, &range};
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = 2;
    desc.pParameters = parameters;
    desc.NumStaticSamplers = 1;
    desc.pStaticSamplers = &sampler;
    ComPtr<ID3DBlob> blob, error;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error),
          "HDR scene root serialization");
    Check(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                       IID_PPV_ARGS(&root_)),
          "HDR scene root");
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap.NumDescriptors = 2;
    Check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&targets_)), "HDR scene targets");
    const auto vs = Compile(ironman::d3d12::kFullScreenVS,
                            std::strlen(ironman::d3d12::kFullScreenVS), "vs_5_0", nullptr);
    const D3D_SHADER_MACRO sharp[] = {{"SHARPEN", "1"}, {nullptr, nullptr}};
    ComPtr<ID3D12PipelineState> made[2];
    for (uint32_t i = 0; i < 2; ++i) {
      const auto ps = Compile(kFinishPS, sizeof(kFinishPS) - 1, "ps_5_0", i ? sharp : nullptr);
      D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
      p.pRootSignature = root_.Get();
      p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
      p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
      p.SampleMask = UINT_MAX;
      p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      p.RasterizerState.DepthClipEnable = TRUE;
      for (uint32_t k = 0; k <= i; ++k)
        p.BlendState.RenderTarget[k].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      p.BlendState.IndependentBlendEnable = TRUE;
      p.NumRenderTargets = i + 1;
      p.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
      if (i)
        p.RTVFormats[1] = kFormat;
      p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      p.SampleDesc.Count = 1;
      Check(device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&made[i])),
            "HDR scene pipeline");
    }
    plain_ = std::move(made[0]);
    sharpen_ = std::move(made[1]);
  }

  ComPtr<ID3D12Device> device_;
  ComPtr<ID3D12RootSignature> root_;
  ComPtr<ID3D12PipelineState> plain_, sharpen_;
  ComPtr<ID3D12DescriptorHeap> targets_;
  ComPtr<ID3D12Resource> sharp_;
  uint32_t view_step_ = 0, target_step_ = 0;
};
