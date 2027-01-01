// SPDX-License-Identifier: GPL-3.0-only
// Draws the SDK's in-game menus on top of the presented frame.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12.h>
#include <d3dcompiler.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bridge.h"
#include "hdr.h"

namespace ironman::d3d12 {

// Submit runs on the SDK present thread. Record, Clear and Release run on the
// thread that owns the command list. Texture changes and the frame that uses
// them are published together, so a frame never names a missing texture.
class OverlayRenderer {
  template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
  static constexpr unsigned kSlots = 3, kViews = 64;

  struct Frame {
    std::vector<IronManOverlayVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<IronManOverlayDraw> draws;
    float width = 0, height = 0;
  };
  struct Pixels {
    uint64_t id;
    uint32_t width, height;
    std::vector<uint8_t> rgba;
  };
  struct Slot {
    std::vector<ComPtr<ID3D12Resource>> keep;
    ComPtr<ID3D12Resource> geometry;
    uint64_t capacity = 0;
  };

  std::mutex mutex_;
  std::shared_ptr<const Frame> frame_;
  std::vector<Pixels> created_;
  std::vector<uint64_t> destroyed_;

  std::array<Slot, kSlots> slots_;
  std::unordered_map<uint64_t, ComPtr<ID3D12Resource>> textures_;
  ComPtr<ID3D12DescriptorHeap> views_;
  ComPtr<ID3D12RootSignature> root_;
  ComPtr<ID3D12PipelineState> pipeline_, hdr_pipeline_;

  static void Require(HRESULT result, const char *what) {
    if (FAILED(result))
      throw std::runtime_error(std::string("Overlay ") + what +
                               " HRESULT=" + std::to_string(uint32_t(result)));
  }

  static ComPtr<ID3D12Resource> Upload(ID3D12Device *device, uint64_t bytes) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> result;
    Require(device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&result)),
            "upload buffer");
    return result;
  }

  void Create(ID3D12Device *device, DXGI_FORMAT format) {
    const std::string code = std::string(kHdrSignal) + R"hlsl(
cbuffer Transform : register(b0) { float2 scale; float nits; };
Texture2D<float4> image : register(t0);
SamplerState image_sampler : register(s0);
struct Pixel {
  float4 position : SV_Position;
  float4 color : COLOR0;
  float2 uv : TEXCOORD0;
};
Pixel Vertex(float2 position : POSITION, float2 uv : TEXCOORD0, float4 color : COLOR0) {
  Pixel result;
  result.position = float4(position * scale + float2(-1, 1), 0, 1);
  result.color = color;
  result.uv = uv;
  return result;
}
float4 Shade(Pixel input) : SV_Target {
  return input.color * image.Sample(image_sampler, input.uv);
}
// Into an HDR10 picture, with `nits` for white.
float4 ShadeHdr(Pixel input) : SV_Target {
  float4 color = Shade(input);
  return float4(HdrSignal(pow(saturate(color.rgb), 2.2) * nits), color.a);
}
)hlsl";
    ComPtr<ID3DBlob> vertex, pixel, hdr_pixel, blob, error;
    Require(D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr,
                       "Vertex", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                       &vertex, &error),
            "vertex shader");
    Require(D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr,
                       "Shade", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                       &pixel, &error),
            "pixel shader");
    Require(D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr,
                       "ShadeHdr", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                       &hdr_pixel, &error),
            "HDR pixel shader");
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = {0, 0, 3};
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {1, &range};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW =
        D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxAnisotropy = 1;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC signature{};
    signature.NumParameters = 2;
    signature.pParameters = params;
    signature.NumStaticSamplers = 1;
    signature.pStaticSamplers = &sampler;
    signature.Flags =
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    Require(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1,
                                        &blob, &error),
            "root serialization");
    Require(device->CreateRootSignature(0, blob->GetBufferPointer(),
                                        blob->GetBufferSize(),
                                        IID_PPV_ARGS(&root_)),
            "root signature");
    const D3D12_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
    state.pRootSignature = root_.Get();
    state.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
    state.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
    state.InputLayout = {layout, 3};
    state.SampleMask = UINT_MAX;
    state.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    state.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    state.RasterizerState.DepthClipEnable = TRUE;
    state.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    state.DepthStencilState.FrontFace = {
        D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
        D3D12_COMPARISON_FUNC_ALWAYS};
    state.DepthStencilState.BackFace = state.DepthStencilState.FrontFace;
    auto &blend = state.BlendState.RenderTarget[0];
    blend.BlendEnable = TRUE;
    blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
    blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.RenderTargetWriteMask = 15;
    state.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    state.NumRenderTargets = 1;
    state.RTVFormats[0] = format;
    state.SampleDesc.Count = 1;
    Require(device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&pipeline_)),
            "pipeline");
    state.PS = {hdr_pixel->GetBufferPointer(), hdr_pixel->GetBufferSize()};
    state.RTVFormats[0] = DXGI_FORMAT_R10G10B10A2_UNORM;
    Require(device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&hdr_pipeline_)),
            "HDR pipeline");
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap.NumDescriptors = kSlots * kViews;
    heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    Require(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&views_)),
            "view heap");
  }

  void CreateTexture(ID3D12Device *device, ID3D12GraphicsCommandList *list,
                     Slot &slot, const Pixels &pixels) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = pixels.width;
    desc.Height = pixels.height;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    ComPtr<ID3D12Resource> texture;
    Require(device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&texture)),
            "texture");
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    uint64_t bytes = 0;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr,
                                  &bytes);
    auto staging = Upload(device, bytes);
    uint8_t *mapped = nullptr;
    const D3D12_RANGE none{0, 0};
    Require(staging->Map(0, &none, reinterpret_cast<void **>(&mapped)),
            "texture map");
    for (uint32_t y = 0; y < pixels.height; ++y)
      std::memcpy(mapped + footprint.Offset +
                      size_t(y) * footprint.Footprint.RowPitch,
                  pixels.rgba.data() + size_t(y) * pixels.width * 4,
                  size_t(pixels.width) * 4);
    staging->Unmap(0, nullptr);
    D3D12_TEXTURE_COPY_LOCATION source{}, target{};
    source.pResource = staging.Get();
    source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    source.PlacedFootprint = footprint;
    target.pResource = texture.Get();
    target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {texture.Get(), 0, D3D12_RESOURCE_STATE_COPY_DEST,
                          D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE};
    list->ResourceBarrier(1, &barrier);
    slot.keep.push_back(std::move(staging));
    textures_[pixels.id] = std::move(texture);
  }

public:
  void Submit(const IronManOverlayFrame *source) {
    std::shared_ptr<Frame> next;
    if (source) {
      next = std::make_shared<Frame>();
      next->vertices.assign(source->vertices,
                            source->vertices + source->vertex_count);
      next->indices.assign(source->indices,
                           source->indices + source->index_count);
      next->draws.assign(source->draws, source->draws + source->draw_count);
      next->width = source->width;
      next->height = source->height;
    }
    std::lock_guard lock(mutex_);
    if (source) {
      for (uint32_t i = 0; i < source->created_count; ++i) {
        const auto &t = source->created[i];
        created_.push_back({t.id, t.width, t.height,
                            {t.rgba, t.rgba + size_t(t.width) * t.height * 4}});
      }
      destroyed_.insert(destroyed_.end(), source->destroyed,
                        source->destroyed + source->destroyed_count);
    }
    frame_ = std::move(next);
  }

  // The caller has waited for the previous use of `index` to finish and has
  // the target bound in the render-target state. This replaces the bound
  // descriptor heaps, root signature and pipeline.
  void Record(ID3D12Device *device, ID3D12GraphicsCommandList *list,
              unsigned index, uint32_t width, uint32_t height,
              DXGI_FORMAT format, float hdr_nits = 0) {
    auto &slot = slots_[index];
    slot.keep.clear();
    std::shared_ptr<const Frame> frame;
    std::vector<Pixels> created;
    std::vector<uint64_t> destroyed;
    {
      std::lock_guard lock(mutex_);
      frame = frame_;
      created.swap(created_);
      destroyed.swap(destroyed_);
    }
    for (const auto &pixels : created)
      CreateTexture(device, list, slot, pixels);
    for (const uint64_t id : destroyed)
      if (auto found = textures_.find(id); found != textures_.end()) {
        slot.keep.push_back(std::move(found->second));
        textures_.erase(found);
      }
    if (!frame || frame->draws.empty() || frame->width <= 0 ||
        frame->height <= 0)
      return;
    if (!pipeline_)
      Create(device, format);

    const uint64_t vertex_bytes =
        frame->vertices.size() * sizeof(IronManOverlayVertex);
    const uint64_t index_bytes = frame->indices.size() * sizeof(uint16_t);
    if (slot.capacity < vertex_bytes + index_bytes) {
      slot.capacity = std::max<uint64_t>(262144, (vertex_bytes + index_bytes) * 2);
      slot.geometry = Upload(device, slot.capacity);
    }
    uint8_t *mapped = nullptr;
    const D3D12_RANGE none{0, 0};
    Require(slot.geometry->Map(0, &none, reinterpret_cast<void **>(&mapped)),
            "geometry map");
    std::memcpy(mapped, frame->vertices.data(), vertex_bytes);
    std::memcpy(mapped + vertex_bytes, frame->indices.data(), index_bytes);
    slot.geometry->Unmap(0, nullptr);

    ID3D12DescriptorHeap *heaps[] = {views_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetPipelineState(hdr_nits > 0 ? hdr_pipeline_.Get() : pipeline_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D12_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    list->RSSetViewports(1, &viewport);
    const float transform[] = {2.0f / frame->width, -2.0f / frame->height, hdr_nits};
    list->SetGraphicsRoot32BitConstants(0, 3, transform, 0);
    const auto address = slot.geometry->GetGPUVirtualAddress();
    const D3D12_VERTEX_BUFFER_VIEW vertices{address, UINT(vertex_bytes),
                                            sizeof(IronManOverlayVertex)};
    const D3D12_INDEX_BUFFER_VIEW indices{address + vertex_bytes,
                                          UINT(index_bytes),
                                          DXGI_FORMAT_R16_UINT};
    list->IASetVertexBuffers(0, 1, &vertices);
    list->IASetIndexBuffer(&indices);

    const UINT step = device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    std::vector<uint64_t> bound;
    const float x_scale = float(width) / frame->width;
    const float y_scale = float(height) / frame->height;
    for (const auto &draw : frame->draws) {
      const auto texture = textures_.find(draw.texture);
      if (texture == textures_.end())
        continue;
      auto position = std::find(bound.begin(), bound.end(), draw.texture);
      const size_t view = size_t(position - bound.begin());
      if (view >= kViews)
        continue;
      const size_t offset = (size_t(index) * kViews + view) * step;
      if (position == bound.end()) {
        bound.push_back(draw.texture);
        auto cpu = views_->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += offset;
        device->CreateShaderResourceView(texture->second.Get(), nullptr, cpu);
      }
      const D3D12_RECT scissor{
          LONG(std::clamp(draw.clip[0] * x_scale, 0.0f, float(width))),
          LONG(std::clamp(draw.clip[1] * y_scale, 0.0f, float(height))),
          LONG(std::clamp(draw.clip[2] * x_scale, 0.0f, float(width))),
          LONG(std::clamp(draw.clip[3] * y_scale, 0.0f, float(height)))};
      if (scissor.right <= scissor.left || scissor.bottom <= scissor.top)
        continue;
      auto gpu = views_->GetGPUDescriptorHandleForHeapStart();
      gpu.ptr += offset;
      list->SetGraphicsRootDescriptorTable(1, gpu);
      list->RSSetScissorRects(1, &scissor);
      list->DrawIndexedInstanced(draw.index_count, 1, draw.first_index,
                                 draw.base_vertex, 0);
    }
  }

  // The GPU must be idle.
  void Release() {
    slots_ = {};
    textures_.clear();
    views_.Reset();
    root_.Reset();
    pipeline_.Reset();
    hdr_pipeline_.Reset();
  }
};

} // namespace ironman::d3d12
