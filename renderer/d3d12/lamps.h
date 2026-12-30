// SPDX-License-Identifier: GPL-3.0-only
// Settings > Graphics > Enhanced Lighting: what glows lights up what is around it. glow.h finds
// the flashes, beams and flames of a frame and the eyes and the chest of suits. These become a
// few lights, which come and go softly. After the solid scene is drawn, and after the ray
// tracing has made it darker where it is closed in, each pixel gets their light times its own
// color. That color comes from how the title has lit the pixel before all of this. With any of
// Settings > Ray Tracing on, the lights have shadows.
#pragma once

// Part of native_d3d12.cpp, which has the helpers and headers that this uses.

class Lamps {
public:
  static constexpr size_t kMost = 24;
  // As in lamps.hlsl.
  struct Lamp {
    float from[3], radius, to[3], narrow, color[3], inside, way[3], unused;
  };
  struct Constants {
    float to_place[16];
    uint32_t full_size[2], count, unused;
    float exposure[4], ground[4], sky[4], sunlight[4];
    Lamp lamps[kMost];
  };
  // Something that glows, in the world.
  struct Glow {
    std::array<double, 3> from{}, to{};
    std::array<float, 3> color{};
    float power = 0;
    GlowKind kind = GlowKind::kPiece;
  };

  bool On() const { return on_; }
  void Start(ID3D12Device *device, const std::filesystem::path &output) {
    device_ = device;
    output_ = output;
    view_step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  }
  // With nothing in flight. `samples` are those of the picture.
  void Set(bool on, bool rays_possible, uint32_t samples) {
    on_ = false;
    if (!on) {
      ReleaseImages();
      held_.clear();
      return;
    }
    try {
      MakePipelines(rays_possible, samples);
      on_ = true;
    } catch (const std::exception &e) {
      Note(std::string("failed: ") + e.what());
      std::fprintf(stderr, "NATIVE_LAMPS %s\n", e.what());
    }
  }
  void Release() {
    ReleaseImages();
    for (auto &pipeline : light_)
      pipeline.Reset();
    apply_.Reset();
    root_.Reset();
    device_.Reset();
    on_ = false;
  }

  // The lights of a frame. Each goes on from the one that was near it in the last frame, so that
  // the flicker of single pieces does not show, and none is there or gone at once.
  void Follow(const std::vector<Glow> &glows, const std::array<double, 3> &eye, double seconds) {
    constexpr double kNear = 2, kSame = 0.5;
    const float step = float(1 - std::exp(-std::clamp(seconds, 0.001, 0.2) / 0.045));
    for (auto &held : held_)
      held.found = false;
    std::vector<Held> fresh;
    // The lamps of a level glow too, but it has their light already, so they get less. What is
    // near a suit is mostly of that.
    const auto near_suit = [&](const Glow &glow) {
      return std::ranges::any_of(glows, [&](const Glow &suit) {
        if (suit.kind == GlowKind::kPiece)
          return false;
        double along = 0, whole = 0, off = 0;
        for (size_t k = 0; k < 3; ++k) {
          along += (suit.from[k] - glow.from[k]) * (glow.to[k] - glow.from[k]);
          whole += (glow.to[k] - glow.from[k]) * (glow.to[k] - glow.from[k]);
        }
        const double part = whole > 1e-9 ? std::clamp(along / whole, 0.0, 1.0) : 0;
        for (size_t k = 0; k < 3; ++k) {
          const double way = glow.from[k] + (glow.to[k] - glow.from[k]) * part - suit.from[k];
          off += way * way;
        }
        return off < 5 * 5;
      });
    };
    for (const auto &glow : glows) {
      Held lamp;
      lamp.from = glow.from;
      lamp.to = glow.to;
      lamp.kind = glow.kind;
      if (glow.kind == GlowKind::kPiece) {
        // From a spark to an explosion the power goes up by many thousand times.
        const float size = std::pow(glow.power, 0.25f);
        const float strength = std::min(4.5f * size, 8.0f) * (near_suit(glow) ? 1.0f : 0.4f);
        lamp.radius = std::clamp(8 * size, 1.0f, 26.0f);
        for (size_t k = 0; k < 3; ++k)
          lamp.color[k] = strength * glow.color[k] * glow.color[k];
      } else {
        const bool eyes = glow.kind == GlowKind::kEyes;
        // Out of the surface, so that this is not lit from the side.
        for (size_t k = 0; k < 3; ++k)
          lamp.way[k] = float(glow.to[k] - glow.from[k]);
        const float whole =
            std::max(std::hypot(lamp.way[0], lamp.way[1], lamp.way[2]), 1e-6f);
        for (size_t k = 0; k < 3; ++k) {
          lamp.way[k] /= whole;
          lamp.from[k] += lamp.way[k] * 0.06;
          lamp.to[k] = lamp.from[k];
        }
        lamp.radius = eyes ? 9.0f : 6.0f;
        lamp.color = eyes ? std::array<float, 3>{0.8f, 0.95f, 1.1f}
                          : std::array<float, 3>{0.75f, 0.95f, 1.15f};
      }
      lamp.seen = {lamp.from[0] - eye[0], lamp.from[1] - eye[1], lamp.from[2] - eye[2]};
      const auto off = [](const std::array<double, 3> &a, const std::array<double, 3> &b) {
        return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
      };
      // In flight a light goes far in a frame, but the camera goes with it.
      Held *best = nullptr;
      double nearest = kNear;
      for (auto &held : held_) {
        const double away = std::min(std::max(off(held.from, lamp.from), off(held.to, lamp.to)),
                                     off(held.seen, lamp.seen) + 0.01);
        if (held.found || held.kind != lamp.kind || away >= nearest)
          continue;
        nearest = away;
        best = &held;
      }
      // Two parts of one effect or model are one light, and the stronger one counts.
      Held *same = nullptr;
      for (auto *lamps : {&held_, &fresh})
        for (auto &held : *lamps)
          if (held.found && held.kind == lamp.kind && off(held.from, lamp.from) < kSame &&
              off(held.to, lamp.to) < kSame)
            same = &held;
      if (same) {
        if (Bright(lamp.color) <= Bright(same->target))
          continue;
        best = same;
      }
      if (!best) {
        lamp.target = lamp.color;
        lamp.radius_before = lamp.radius;
        for (auto &value : lamp.color)
          value *= step;
        lamp.found = true;
        fresh.push_back(lamp);
        continue;
      }
      if (!best->found) {
        best->before = best->color;
        best->radius_before = best->radius;
      }
      best->found = true;
      best->from = lamp.from;
      best->to = lamp.to;
      best->seen = lamp.seen;
      best->way = lamp.way;
      best->target = lamp.color;
      best->radius = best->radius_before + (lamp.radius - best->radius_before) * step;
      for (size_t k = 0; k < 3; ++k)
        best->color[k] = best->before[k] + (lamp.color[k] - best->before[k]) * step;
    }
    for (auto &held : held_)
      if (!held.found)
        for (auto &value : held.color)
          value *= 1 - step;
    held_.insert(held_.end(), fresh.begin(), fresh.end());
    for (auto &held : held_) {
      const double away = std::hypot(held.from[0] - eye[0], held.from[1] - eye[1],
                                     held.from[2] - eye[2]);
      held.weight = Bright(held.color) * held.radius * held.radius / (away * away + 25);
    }
    std::erase_if(held_, [](const Held &held) {
      return !(Bright(held.color) > 0.02f) || !std::isfinite(held.weight);
    });
    std::ranges::sort(held_, [](const Held &a, const Held &b) { return a.weight > b.weight; });
    if (held_.size() > kMost * 2)
      held_.resize(kMost * 2);
    if (++frames_ % 600 == 1 && notes_ < 200 && !held_.empty()) {
      ++notes_;
      std::ostringstream text;
      text << "glows " << glows.size() << " lights " << held_.size();
      for (size_t i = 0; i < std::min<size_t>(held_.size(), 6); ++i) {
        const auto &h = held_[i];
        text << " [" << int(h.kind) << " at " << h.from[0] - eye[0] << ',' << h.from[1] - eye[1]
             << ',' << h.from[2] - eye[2] << " long "
             << std::hypot(h.to[0] - h.from[0], h.to[1] - h.from[1], h.to[2] - h.from[2])
             << " radius " << h.radius << " color " << h.color[0] << ',' << h.color[1] << ','
             << h.color[2] << ']';
      }
      Note(text.str());
    }
  }
  bool Any() const { return on_ && !held_.empty(); }
  void Forget() { held_.clear(); }
  void Fill(Constants &constants, const std::array<double, 3> &eye) const {
    constants.count = uint32_t(std::min(held_.size(), kMost));
    for (uint32_t i = 0; i < constants.count; ++i) {
      const auto &held = held_[i];
      auto &lamp = constants.lamps[i];
      for (size_t k = 0; k < 3; ++k) {
        lamp.from[k] = float(held.from[k] - eye[k]);
        lamp.to[k] = float(held.to[k] - eye[k]);
        lamp.color[k] = held.color[k];
        lamp.way[k] = held.way[k];
      }
      lamp.radius = held.radius;
      lamp.narrow = held.kind == GlowKind::kPiece ? -2.0f
                    : held.kind == GlowKind::kEyes ? 0.55f
                                                   : 0.1f;
      // A flash comes from a hand and a flame from a boot, which are not in their way.
      lamp.inside = held.kind == GlowKind::kPiece ? 0.45f : 0.15f;
    }
  }

  // Keeps the picture as the title has lit it, before ray tracing changes it.
  void KeepPicture(ID3D12GraphicsCommandList *list, Frame &f, ID3D12Resource *single,
                   uint32_t width, uint32_t height, bool other_later) {
    if (width_ != width || height_ != height) {
      for (auto image : {std::ref(before_), std::ref(now_), std::ref(result_)})
        if (image.get())
          f.uploads.push_back(std::move(image.get()));
      width_ = width;
      height_ = height;
    }
    MakeImage(before_, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
    MakeImage(result_, DXGI_FORMAT_R11G11B10_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    if (other_later)
      MakeImage(now_, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
    changed_ = other_later;
    Copy(list, single, before_.Get());
  }
  // `scene` is what rays can hit, or 0.
  void Record(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
              D3D12_GPU_VIRTUAL_ADDRESS constants, D3D12_GPU_VIRTUAL_ADDRESS scene,
              ID3D12Resource *depth, uint32_t depth_samples, ID3D12Resource *single,
              D3D12_CPU_DESCRIPTOR_HANDLE picture) {
    constexpr auto kDepthRead = D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_DEPTH_READ | kRead);
    if (changed_)
      Copy(list, single, now_.Get());
    Barrier(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, kDepthRead);
    Barrier(list, result_.Get(), kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const bool rays = scene && light_[2];
    list->SetComputeRootSignature(root_.Get());
    list->SetPipelineState(light_[(rays ? 2 : 0) + (depth_samples > 1)].Get());
    list->SetComputeRootConstantBufferView(0, constants);
    if (rays)
      list->SetComputeRootShaderResourceView(1, scene);
    list->SetComputeRootDescriptorTable(2, Table(f, view_index, depth, depth_samples, true));
    list->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
    Barrier(list, result_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kRead);

    const D3D12_VIEWPORT viewport{0, 0, float(width_), float(height_), 0, 1};
    const D3D12_RECT area{0, 0, LONG(width_), LONG(height_)};
    list->SetGraphicsRootSignature(root_.Get());
    list->SetPipelineState(apply_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &area);
    list->OMSetRenderTargets(1, &picture, FALSE, nullptr);
    list->SetGraphicsRootConstantBufferView(0, constants);
    list->SetGraphicsRootDescriptorTable(2, Table(f, view_index, depth, depth_samples, false));
    list->DrawInstanced(3, 1, 0, 0);
    Barrier(list, depth, kDepthRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
  }

private:
  static constexpr auto kRead = D3D12_RESOURCE_STATES(
      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  struct Held {
    std::array<double, 3> from{}, to{}, seen{};  // The last one is `from` as the camera has it.
    std::array<float, 3> color{}, way{}, before{}, target{};
    float radius = 0, radius_before = 0;
    double weight = 0;
    GlowKind kind = GlowKind::kPiece;
    bool found = false;
  };
  static float Bright(const std::array<float, 3> &color) {
    return std::max({color[0], color[1], color[2]});
  }
  void Note(const std::string &text) {
    std::ofstream(output_ / "lights.txt", std::ios::app) << text << '\n';
  }
  void ReleaseImages() {
    before_.Reset();
    now_.Reset();
    result_.Reset();
    width_ = height_ = 0;
  }
  void MakeImage(ComPtr<ID3D12Resource> &image, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) {
    if (image)
      return;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width_;
    desc.Height = height_;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.Flags = flags;
    const auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
    Check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kRead, nullptr,
                                           IID_PPV_ARGS(&image)),
          "Image for lights");
  }
  void Copy(ID3D12GraphicsCommandList *list, ID3D12Resource *single, ID3D12Resource *image) {
    Barrier(list, single, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Barrier(list, image, kRead, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
    from.pResource = single;
    to.pResource = image;
    from.Type = to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX all{0, 0, 0, width_, height_, 1};
    list->CopyTextureRegion(&to, 0, 0, 0, &from, &all);
    Barrier(list, single, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(list, image, D3D12_RESOURCE_STATE_COPY_DEST, kRead);
  }
  // The depth, the picture before and now, and the light, which the first pass writes.
  D3D12_GPU_DESCRIPTOR_HANDLE Table(Frame &f, uint32_t &view_index, ID3D12Resource *depth,
                                    uint32_t depth_samples, bool writes) {
    if (view_index + 5 > FrameDescriptorCount)
      throw std::runtime_error("Descriptor capacity for lights");
    auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
    auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(view_index) * view_step_;
    gpu.ptr += UINT64(view_index) * view_step_;
    view_index += 5;
    const std::pair<ID3D12Resource *, DXGI_FORMAT> images[4] = {
        {depth, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS},
        {before_.Get(), DXGI_FORMAT_R8G8B8A8_UNORM},
        {changed_ ? now_.Get() : before_.Get(), DXGI_FORMAT_R8G8B8A8_UNORM},
        {writes ? nullptr : result_.Get(), DXGI_FORMAT_R11G11B10_FLOAT}};
    for (size_t i = 0; i < 4; ++i) {
      D3D12_SHADER_RESOURCE_VIEW_DESC view{};
      view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      view.Format = images[i].second;
      if (i == 0 && depth_samples > 1) {
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
      } else {
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
      }
      device_->CreateShaderResourceView(images[i].first, &view, cpu);
      cpu.ptr += view_step_;
    }
    D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_R11G11B10_FLOAT;
    view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    device_->CreateUnorderedAccessView(writes ? result_.Get() : nullptr, nullptr, &view, cpu);
    return gpu;
  }
  static ComPtr<ID3DBlob> Compile(const char *code, const char *profile, bool many) {
    const D3D_SHADER_MACRO defines[] = {{many ? "MANY_SAMPLES" : "ONE_SAMPLE", "1"}, {}};
    ComPtr<ID3DBlob> shader, error;
    if (FAILED(D3DCompile(code, std::strlen(code), nullptr, defines, nullptr, "main", profile,
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &shader, &error)))
      throw std::runtime_error(
          std::string("Shader for lights: ") +
          (error ? static_cast<const char *>(error->GetBufferPointer()) : "not compiled"));
    return shader;
  }
  void MakePipelines(bool rays_possible, uint32_t samples) {
    if (!root_) {
      const D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 4, 1, 0, 0},
                                                {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 4}};
      D3D12_ROOT_PARAMETER parameters[3]{};
      parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      parameters[2].DescriptorTable = {2, ranges};
      D3D12_ROOT_SIGNATURE_DESC desc{};
      desc.NumParameters = 3;
      desc.pParameters = parameters;
      ComPtr<ID3DBlob> blob, error;
      ComPtr<ID3D12RootSignature> root;
      Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error),
            "Serialize root for lights");
      Check(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                         IID_PPV_ARGS(&root)),
            "Root signature for lights");
      const auto make = [&](ComPtr<ID3D12PipelineState> &to, const void *code, size_t size) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
        p.pRootSignature = root.Get();
        p.CS = {code, size};
        Check(device_->CreateComputePipelineState(&p, IID_PPV_ARGS(&to)), "Pipeline for lights");
      };
      for (const bool many : {false, true}) {
        const auto code = Compile(kLampsCS, "cs_5_0", many);
        make(light_[many], code->GetBufferPointer(), code->GetBufferSize());
      }
      if (rays_possible && sizeof(kRaysLamps) > 1) {
        make(light_[2], kRaysLamps, sizeof(kRaysLamps));
        make(light_[3], kRaysLampsMany, sizeof(kRaysLampsMany));
      }
      root_ = std::move(root);
    }
    if (apply_ && samples_ == samples)
      return;
    const auto vs = Compile(ironman::d3d12::kFullScreenVS, "vs_5_0", false);
    const auto ps = Compile(kApplyPS, "ps_5_0", samples > 1);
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
    p.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.SampleDesc.Count = samples;
    ComPtr<ID3D12PipelineState> apply;
    Check(device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&apply)), "Apply lights");
    apply_ = std::move(apply);
    samples_ = samples;
  }
  // The light that a pixel has from the title says what color it is. In the shade it only has
  // that of the sky and the ground. If it would have to be too bright for that, the sun is on it.
  static constexpr char kApplyPS[] = R"hlsl(
cbuffer LampSettings : register(b0) {
  row_major float4x4 to_place;
  uint2 full_size;
  uint count;
  uint unused;
  float4 exposure, ground, sky, sunlight;
};
Texture2D<float4> before : register(t2);
Texture2D<float4> now : register(t3);
Texture2D<float3> light : register(t4);
float4 main(float4 position : SV_Position) : SV_Target {
  int3 pixel = int3(position.xy, 0);
  float3 more = light.Load(pixel);
  if (max(more.r, max(more.g, more.b)) < 0.002)
    discard;
  float3 scale = max(exposure.rgb, 0.001);
  float3 first = before.Load(pixel).rgb / scale, color = now.Load(pixel).rgb / scale;
  first *= first;
  color *= color;
  float3 open = (ground.rgb + sky.rgb) * 0.5;
  // Where the title has next to no light, nothing says the color, so it goes to a gray.
  const float little = 0.03;
  float3 shaded = (first + 0.25 * little) / (open + little);
  float3 sunny = (first + 0.25 * little) / (open + sunlight.rgb * 0.5 + little);
  float bright = max(shaded.r, max(shaded.g, shaded.b));
  float3 own = min(lerp(shaded, sunny, smoothstep(0.45, 1.1, bright)), 0.85);
  return float4(saturate(sqrt(color + own * more) * scale), 1);
}
)hlsl";

  ComPtr<ID3D12Device> device_;
  std::filesystem::path output_;
  std::atomic<bool> on_{false};
  ComPtr<ID3D12RootSignature> root_;
  std::array<ComPtr<ID3D12PipelineState>, 4> light_;  // Without and with rays, for one and many samples.
  ComPtr<ID3D12PipelineState> apply_;
  uint32_t samples_ = 0, view_step_ = 0, width_ = 0, height_ = 0, notes_ = 0;
  uint64_t frames_ = 0;
  ComPtr<ID3D12Resource> before_, now_, result_;
  bool changed_ = false;
  std::vector<Held> held_;
};
