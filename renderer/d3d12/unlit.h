// SPDX-License-Identifier: GPL-3.0-only
// The colors of what is in view without any light, as path tracing needs them. The title's own
// shaders give them: all of its materials take the light from the same registers, and add that
// of its small lights, which are in a picture of their own (cloudMap). With no sun, sky or fog
// and with that picture all white, what is left is the color of the surface, 8 times.
// guest_driver.cpp finds what has to change for a shader, see UnlitShader in gpu_draw.h.
#pragma once

// Part of native_d3d12.cpp, which has the helpers and headers that this uses.

class Unlit {
public:
  static constexpr DXGI_FORMAT kColor = DXGI_FORMAT_R8G8B8A8_UNORM;
  static constexpr DXGI_FORMAT kDepth = DXGI_FORMAT_D32_FLOAT;
  static constexpr auto kRead = D3D12_RESOURCE_STATES(
      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

  void Start(ID3D12Device *device, const std::filesystem::path &output) {
    device_ = device;
    output_ = output;
  }
  void Set(bool on) {
    on_ = on && !failed_;
    if (!on_)
      ReleaseImages();
  }
  bool On() const { return on_; }
  void ReleaseImages() {
    color_.Reset();
    depth_.Reset();
    glow_.Reset();
  }
  void Release() {
    ReleaseImages();
    targets_.Reset();
    depths_.Reset();
    device_.Reset();
  }
  // What a frame needs is made here, before anything is recorded. False if that fails.
  bool Prepare(Frame &f) {
    if (!on_ || failed_)
      return false;
    try {
      if (room_width_ != RoomWidth() || room_height_ != RoomHeight())
        for (auto image : {std::ref(color_), std::ref(depth_), std::ref(glow_)})
          if (image.get())
            f.uploads.push_back(std::move(image.get()));
      room_width_ = RoomWidth();
      room_height_ = RoomHeight();
      if (!color_ || !depth_ || !glow_)
        MakeImages();
      return true;
    } catch (const std::exception &e) {
      std::fprintf(stderr, "NATIVE_UNLIT %s\n", e.what());
      Note(e.what());
      ReleaseImages();
      return on_ = !(failed_ = true);
    }
  }
  void Begin(ID3D12GraphicsCommandList *list) {
    Barrier(list, color_.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(list, depth_.Get(), kRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    const auto target = targets_->GetCPUDescriptorHandleForHeapStart();
    const auto depth = depths_->GetCPUDescriptorHandleForHeapStart();
    constexpr float kNothing[4] = {};
    list->ClearRenderTargetView(target, kNothing, 0, nullptr);
    list->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
    list->OMSetRenderTargets(1, &target, FALSE, &depth);
  }
  // What glows, after the colors: only what is right at the surfaces that are there then.
  void BeginGlow(ID3D12GraphicsCommandList *list) {
    Barrier(list, glow_.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
    auto target = targets_->GetCPUDescriptorHandleForHeapStart();
    target.ptr += device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const auto depth = depths_->GetCPUDescriptorHandleForHeapStart();
    constexpr float kNothing[4] = {};
    list->ClearRenderTargetView(target, kNothing, 0, nullptr);
    list->OMSetRenderTargets(1, &target, FALSE, &depth);
  }
  // The same targets for another list, between the beginning and the end.
  void Bind(ID3D12GraphicsCommandList *list, bool glow) const {
    auto target = targets_->GetCPUDescriptorHandleForHeapStart();
    if (glow)
      target.ptr += device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const auto depth = depths_->GetCPUDescriptorHandleForHeapStart();
    list->OMSetRenderTargets(1, &target, FALSE, &depth);
  }
  void EndGlow(ID3D12GraphicsCommandList *list) {
    Barrier(list, glow_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
  }
  ID3D12Resource *Color() const { return color_.Get(); }
  ID3D12Resource *Depth() const { return depth_.Get(); }
  ID3D12Resource *Glow() const { return glow_.Get(); }
  void End(ID3D12GraphicsCommandList *list) {
    list->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    Barrier(list, color_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
    Barrier(list, depth_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, kRead);
  }
  // For unlit.txt, now and then: how much of what is solid has its color.
  void Count(size_t solid, size_t planned, size_t drawn) {
    if (frames_++ % 600 == 60)
      Note("solid " + std::to_string(solid) + " with a color " + std::to_string(planned) +
           " drawn " + std::to_string(drawn));
  }

private:
  void Note(const std::string &text) {
    if (notes_++ < 400)
      std::ofstream(output_ / "unlit.txt", std::ios::app) << text << '\n';
  }
  void MakeImages() {
    const auto make = [&](DXGI_FORMAT format, DXGI_FORMAT cleared, D3D12_RESOURCE_FLAGS flags,
                          ComPtr<ID3D12Resource> &to) {
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = room_width_;
      desc.Height = room_height_;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.SampleDesc.Count = 1;
      desc.Format = format;
      desc.Flags = flags;
      D3D12_CLEAR_VALUE clear{};
      clear.Format = cleared;
      Check(MakeTarget(device_.Get(), desc, kRead, &clear, IID_PPV_ARGS(to.ReleaseAndGetAddressOf())),
            "Image for unlit colors");
    };
    make(kColor, kColor, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, color_);
    make(kColor, kColor, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, glow_);
    make(DXGI_FORMAT_R32_TYPELESS, kDepth, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, depth_);
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.NumDescriptors = 2;
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    if (!targets_)
      Check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&targets_)), "Unlit target heap");
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    if (!depths_)
      Check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&depths_)), "Unlit depth heap");
    auto target = targets_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(color_.Get(), nullptr, target);
    target.ptr += device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    device_->CreateRenderTargetView(glow_.Get(), nullptr, target);
    D3D12_DEPTH_STENCIL_VIEW_DESC view{};
    view.Format = kDepth;
    view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(depth_.Get(), &view,
                                    depths_->GetCPUDescriptorHandleForHeapStart());
  }
  ComPtr<ID3D12Device> device_;
  std::filesystem::path output_;
  ComPtr<ID3D12Resource> color_, depth_, glow_;
  ComPtr<ID3D12DescriptorHeap> targets_, depths_;
  uint32_t notes_ = 0;
  uint32_t room_width_ = 0, room_height_ = 0;  // See RoomWidth.
  uint64_t frames_ = 0;
  bool on_ = false, failed_ = false;
};
