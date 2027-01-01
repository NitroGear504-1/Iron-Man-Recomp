// SPDX-License-Identifier: GPL-3.0-only
// Settings > Graphics > Ray Tracing: how open each point of the scene is, found with rays, and
// less light where it is closed in, and the shadows of the sun. The title's own light is part
// of its levels, so the first is only added to it. The second takes the place of the shadows
// that the title makes for what moves, and of those in the light of its levels. The third are
// the reflections on suits, metal and water, in place of the color of the sky or the ground.
// The fourth is the light that surfaces give to each other, of which the title has none.
//
// The title has its models in many forms that only its vertex shaders can read. So these
// write once where the vertices come to be on the screen, and from there they go back to the
// space of the model. Direct3D makes a structure for rays of that, which is kept for as long
// as the model is in use. A model that bends gets a new one in each frame. All that a frame
// draws is then put into one structure for the whole scene.
#pragma once

// Part of native_d3d12.cpp, which has the helpers and headers that this uses.

class RayTracing {
public:
  // For what rays hit, as in ray_hits.hlsli: where its colors are, see paint.h, and the first of
  // its triangles in Normals().
  struct Look {
    uint32_t at = UINT32_MAX, size = 0, glow = UINT32_MAX, normals = UINT32_MAX;
  };
  // A model in the scene of this frame.
  struct Model {
    size_t draw = 0;
    uint64_t shape = 0;                     // Names its form, with its bones.
    bool bends = false;
    uint64_t vs = 0;                        // Its vertex shader, for the log.
    bool moves = false;                     // Not a part of the level.
    bool holed = false;                     // Only for rays that know where it has its holes.
    bool grass = false;
    uint32_t repeats = 0;                   // After so many triangles they look the same again.
    Look look;
    bool ground = false;                    // Light only stops at its upper side,
    bool turned = false;                    // which has its vertices counterclockwise.
    uint32_t vertices = 0;                  // Three for each triangle.
    ID3D12PipelineState *stream = nullptr;  // Writes them, or null while that is made.
    std::array<float, 12> place{};          // From the model to the world, from the camera.
    std::array<float, 16> to_model{};       // From x, y, 1, w to the model.
  };
  struct View {
    std::array<float, 16> to_place{};       // From a pixel and depth to the world.
    std::array<float, 16> to_pixel{};       // And back.
    std::array<float, 4> camera{};          // For the log.
    std::array<float, 3> sun{};             // Where it is, or 0 where that is not known.
    std::string sun_state;                  // For the log.
    // How the title lights things: from below, from above, and by the sun.
    std::array<float, 3> ground{}, sky{}, sunlight{};
    bool lit = false;                       // Whether these are known.
    bool cutouts = false;                   // Whether the map of these is drawn,
    std::array<float, 6> cutouts_from{};    // and the middle of each of its parts.
    // Draws whose camera is not the one of the scene. `lost` says that none was found.
    uint32_t others = 0;
    // Of shiny models: all, and those left out while a pipeline is made, for their place or for
    // their constants. The fifth are drawn, but
    // hide themselves. The sixth are all, with those that rays do not have.
    std::array<uint32_t, 6> shine_seen{};
    std::array<uint32_t, 3> shine_kinds{};  // Suits, metal and water.
    uint32_t left_out = 0;  // Neither solid nor with holes, as glass.
    bool lost = false;
  };
  struct Build {
    const Model *model;
    uint64_t scratch = 0;
    D3D12_GPU_VIRTUAL_ADDRESS structure = 0;
    uint32_t first = 0;
    uint32_t normals = UINT32_MAX;
  };
  // What passes take while path tracing is on: the colors of paint.h as a table, and for the
  // reflections the light by place.
  struct Painted {
    D3D12_GPU_DESCRIPTOR_HANDLE colors{};
    ID3D12Resource *stored = nullptr;
  };
  struct Plan {
    std::vector<Build> builds;
    uint32_t instances = 0, vertices = 0, slot = 0;
    bool built = false;  // On the GPU, by the first pass that needs it.
    D3D12_GPU_VIRTUAL_ADDRESS scene = 0;
    uint64_t scene_scratch = 0;
  };

  // Rays see no holes in a texture. So what has these, as fences and trees, is drawn from where
  // the sun is, with the title's own shaders, into three maps beside each other. These are how
  // far each goes to a side, and its depth. The last one is mostly in front of the camera.
  static constexpr uint32_t kCutoutSize = 4096;  // All of these also in ray_tracing.hlsl.
  static constexpr uint32_t kCutoutMaps = 3;
  static constexpr double kCutoutWide[kCutoutMaps] = {40, 200, 800};
  static constexpr double kCutoutDeep[kCutoutMaps] = {1200, 1200, 6000};
  static constexpr double kCutoutAhead = 550;
  static constexpr DXGI_FORMAT kCutoutFormat = DXGI_FORMAT_D16_UNORM;

  // Water has another side of what moves than the picture. So that is drawn once more, with the
  // title's own shaders, as a camera below the water would have it: a picture of half size.
  // `less` is how far below the water it is, for how high it is above it.
  struct Mirror {
    bool drawn = false;
    float less = 1, height = 0;
  };
  static constexpr DXGI_FORMAT kMirrorFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
  static constexpr DXGI_FORMAT kSettledFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
  static constexpr DXGI_FORMAT kMirrorDepth = DXGI_FORMAT_D32_FLOAT;
  // For the shaders that find what reflects, see kShineCommon.
  struct ShineObject {
    float to_world[3][4], eye[4], ground[4], sky[4], fresnel[4], look[4], waves[6][4];
  };

private:
  using Inputs = D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS;
  static constexpr float kSunReach = 500;         // Also in src/shadow_reach.cpp.
  static constexpr uint32_t kSlots = 3;           // Frames in flight.
  static constexpr uint32_t kMostNewModels = 24;  // In one frame, so that none takes long.
  static constexpr uint32_t kMostVertices = 3u << 19;
  static constexpr uint32_t kMostModels = 16384;
  // What the shader counts, to see whether the rays meet what the picture shows: how many
  // pixels it looked at, how many agree, for how many there is something in front of it, only
  // behind it or nothing, and how many of those that agree do so closely. From 8 on are the models of the first that are in front.
  static constexpr uint32_t kCounts = 32, kFirstWrong = 8, kMostWrong = 16;
  static constexpr uint32_t kPutIn = 24;  // What ray_depth.hlsl has put in.
  static constexpr uint64_t kKeptFrames = 600;
  static constexpr uint64_t kStructureAlign =
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT;
  static constexpr auto kStructure = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
  static constexpr auto kRead =
      D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

  // As in kRayCommon and kModelPlacesCS.
  struct Constants {
    float to_place[16], to_pixel[16];
    uint32_t full_size[2], half_size[2];
    float reach, fade_start, fade_end, strength;
    uint32_t rays;
    float turned;
    int32_t shift;
    uint32_t apart;
    float sun[3], softness;
    float cutouts_from[8];
  };
  static_assert(sizeof(Constants) == 56 * 4);
  // As in ray_shine.hlsl.
  struct ShineConstants {
    float to_place[16], to_pixel[16];
    uint32_t full_size[2], learn_size[2];
    float eye[3];
    uint32_t frame;
    float exposure[3];
    uint32_t epoch;
    float less, water_at;
    uint32_t mirrored, sky_taken;
  };
  static_assert(sizeof(ShineConstants) == 48 * 4);
  // As in ray_light.hlsl.
  struct LightConstants {
    float to_place[16];
    uint32_t full_size[2], half_size[2];
    float eye[3];
    uint32_t epoch;
    float exposure[3];
    int32_t shift;
    float ground[3], reach, sky[3], from, sun[3], fade_end, sunlight[3];
    uint32_t apart, sun_known, ray_count, unused[2];
  };
  static_assert(sizeof(LightConstants) == sizeof(ShineConstants));
  static constexpr uint32_t kMemoryEntries = 1u << 20;  // Of 8 bytes.
  // After these: how many pixels of water had a ray, how many of these hit the level, and how
  // many something that moves. They only grow. The last is how high the water is. In the times
  // they come after all other counts.
  static constexpr uint32_t kWaterCounts = 4;
  static constexpr uint8_t kStillMask = 1, kMovingMask = 2, kHoledMask = 4,
                           kGrassMask = 8;
  // Which way triangles face: first those of the models that are kept, then of those that bend.
  static constexpr uint32_t kKeptNormals = 3u << 20;
  struct ModelConstants {
    float to_model[16];
    uint32_t first, count, normals, unused;
  };
  static_assert(sizeof(ModelConstants) == 20 * 4);

  // Memory that each frame uses from its start.
  struct Arena {
    ComPtr<ID3D12Resource> buffer;
    uint64_t size = 0;
  };
  struct Slot {
    Arena stream, places, scratch, structures, scene;
    ComPtr<ID3D12Resource> instances, counter, times, counts, looks;
    Look *mapped_looks = nullptr;
    std::vector<std::pair<uint64_t, bool>> models;  // The shader of each, and if it bends.
    D3D12_RAYTRACING_INSTANCE_DESC *mapped = nullptr;
    const uint64_t *ticks = nullptr;
    bool timed = false, sun_timed = false, shine_timed = false, light_timed = false;
  };
  struct Kept {
    ComPtr<ID3D12Resource> structure;
    uint64_t bytes = 0, last_frame = 0, built_frame = 0;
    uint32_t normals = UINT32_MAX, triangles = 0;
  };

  ComPtr<ID3D12Device5> device_;
  bool possible_ = false;
  // An error in a frame turns these off, on the thread that records.
  std::atomic<bool> on_{false}, occlusion_{false}, sun_{false}, shine_{false},
      light_{false};
  ComPtr<ID3D12RootSignature> model_root_, root_;
  ComPtr<ID3D12PipelineState> places_, rays_[2], smooth_[2], apply_, rays_sun_, smooth_sun_, rays_sun_painted_, more_sun_painted_,
      apply_sun_, rays_depth_;
  uint32_t samples_ = 0;  // Of the picture that apply_ is for.
  // Of the reflections: the pass that finds what reflects, those with rays, and the last one.
  std::vector<D3D12_ROOT_PARAMETER> title_parameters_;
  ComPtr<ID3D12RootSignature> aim_root_, shine_root_;
  std::array<ComPtr<ID3DBlob>, 3> aim_ps_;
  ComPtr<ID3D12PipelineState> shine_settle_;
  ComPtr<ID3DBlob> impostor_ps_;
  ComPtr<ID3D12PipelineState> learn_[2], shine_rays_[4], apply_shine_;
  ComPtr<ID3D12PipelineState> light_rays_[2], light_smooth_[2], apply_light_;
  // The way of the reflection, what the title has made of it and its color, their depth, the
  // picture as it was, and what the rays found.
  DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
  ComPtr<ID3D12Resource> aim_, own_, tint_, shiny_depth_, picture_, found_, memory_;
  ComPtr<ID3D12Resource> mirror_, mirror_depth_;
  // What suits reflect, of this frame and the one before, see kShineSettleCS. Only with path tracing.
  std::array<ComPtr<ID3D12Resource>, 2> settled_;
  uint32_t settled_at_ = 0, settled_size_[2]{}, settled_epoch_ = 0;
  uint64_t settled_frame_ = 0;
  ComPtr<ID3D12DescriptorHeap> aim_targets_, aim_depth_;
  uint32_t target_step_ = 0, depth_step_ = 0, epoch_ = 1;
  std::array<float, 3> last_eye_{};
  std::array<uint32_t, kWaterCounts> water_before_{};
  float water_height_ = 0;
  uint32_t water_age_ = UINT32_MAX;  // In frames, since it was in view.
  std::array<Slot, kSlots> slots_;
  std::unordered_map<uint64_t, Kept> kept_;
  uint64_t kept_bytes_ = 0;
  ComPtr<ID3D12Resource> normals_;
  ironman::d3d12::Ranges free_normals_{kKeptNormals};
  std::array<ComPtr<ID3D12Resource>, 2> images_, sun_images_;  // Of half and of full size.
  ComPtr<ID3D12Resource> whole_depth_;  // See ray_depth.hlsl.
  std::array<ComPtr<ID3D12Resource>, 2> light_images_;         // Of half size.
  ComPtr<ID3D12Resource> cutouts_;
  ComPtr<ID3D12DescriptorHeap> cutouts_view_;
  uint32_t width_ = 0, height_ = 0, view_step_ = 0;
  uint32_t room_width_ = 0, room_height_ = 0;  // See RoomWidth.
  ID3D12Resource *surfaces_ = nullptr;
  uint32_t quality_ = 1;
  bool other_side_ = false;  // The pictures say that `turned` is wrong.
  ComPtr<ID3D12QueryHeap> queries_;
  double frequency_ = 1;
  std::ofstream log_;
  std::string sun_state_;
  uint32_t sun_states_ = 0;
  struct Totals {
    uint32_t frames = 0, timed = 0, models = 0, missing = 0, built = 0, bent = 0, others = 0, lost = 0, late = 0;
    uint64_t put_in = 0;
    std::array<uint64_t, 8> seen{};  // The last two are the ground, from above and below.
    std::array<float, 4> camera{};  // Its place, and how much of depth is the near plane.
    std::map<std::pair<uint64_t, bool>, uint32_t> wrong;
    uint32_t sun_timed = 0;
    double milliseconds = 0, sun_milliseconds = 0, shine_milliseconds = 0, light_milliseconds = 0;
    uint32_t light_timed = 0;
    uint32_t shine_timed = 0;
    uint64_t shiny = 0;
    std::array<float, 3> light{};  // The green of what is from below, above and the sun.
    std::array<uint64_t, 6> shine_seen{};
    std::array<uint64_t, 3> shine_kinds{};
    std::array<uint64_t, 3> water{};
    uint64_t moving = 0;
    uint64_t cutouts = 0, left_out = 0;
    std::array<float, 3> sun{};
  } totals_;

public:
  // What surfaces.h has found, for all passes until it is given again.
  void Take(ID3D12Resource *surfaces) { surfaces_ = surfaces; }
  bool Possible() const { return possible_; }
  // From 0 to 3: how many rays there are for each pixel. 1 is what was there before the setting.
  void SetQuality(uint32_t quality) { quality_ = std::min(quality, 3u); }
  uint32_t Quality() const { return quality_; }
  // The light of the level by place, see ray_memory.hlsli, if it is kept, and its epoch.
  ID3D12Resource *Memory() const { return Shine() || Light() ? memory_.Get() : nullptr; }
  uint32_t Epoch() const { return epoch_; }
  // Of each instance in the scene of a plan, and which way its triangles face.
  D3D12_GPU_VIRTUAL_ADDRESS Looks(const Plan &plan) const {
    return slots_[plan.slot].looks->GetGPUVirtualAddress();
  }
  D3D12_GPU_VIRTUAL_ADDRESS Normals() const { return normals_->GetGPUVirtualAddress(); }
  bool On() const { return on_; }
  bool Occlusion() const { return on_ && occlusion_; }
  bool Sun() const { return on_ && sun_; }
  bool Shine() const { return on_ && shine_; }
  bool Light() const { return on_ && light_; }
  // Whether water is in view, or was a moment ago, and how high it is.
  bool Water(float &height) const {
    height = water_height_;
    return Shine() && water_age_ < 60 && std::isfinite(water_height_);
  }

  // `like` is the root signature of the title's own shaders.
  void Start(ID3D12Device *device, uint64_t frequency, const std::filesystem::path &output,
             const D3D12_ROOT_SIGNATURE_DESC &like) {
    title_parameters_.assign(like.pParameters, like.pParameters + like.NumParameters);
    target_step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    depth_step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    frequency_ = double(frequency);
    log_.open(output / "ray-tracing.jsonl");
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
    D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_5};
    const bool built = sizeof(kRaysPlain) > 64 && sizeof(kRaysMany) > 64 &&
                       sizeof(kRaysSun) > 64 && sizeof(kRaysDepth) > 64 && sizeof(kRaysLearn) > 64 &&
                       sizeof(kRaysLearnMany) > 64 && sizeof(kRaysShine) > 64 &&
                       sizeof(kRaysShineMany) > 64 && sizeof(kRaysLight) > 64 &&
                       sizeof(kRaysLightMany) > 64;
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options,
                                           sizeof(options))))
      options = {};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))))
      model.HighestShaderModel = D3D_SHADER_MODEL_5_1;
    possible_ = built && options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1 &&
                model.HighestShaderModel >= D3D_SHADER_MODEL_6_5 &&
                SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&device_)));
    view_step_ =
        device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    log_ << "{\"kind\":\"support\",\"shaders_built\":" << built << ",\"tier\":"
         << int(options.RaytracingTier) << ",\"shader_model\":" << int(model.HighestShaderModel)
         << ",\"possible\":" << possible_ << "}\n"
         << std::flush;
  }

  // With nothing in flight. `samples` are those of the picture.
  void Set(bool occlusion, bool sun, bool shine, bool light, uint32_t samples) {
    const bool before = on_, on = occlusion || sun || shine || light;
    shine_ = shine;
    light_ = light;
    occlusion_ = occlusion;
    sun_ = sun;
    on_ = false;
    if (on && possible_) {
      try {
        MakePipelines(samples);
        on_ = true;
      } catch (const std::exception &e) {
        Fail(e.what());
      }
    }
    if (!on_)
      ReleaseMemory();
    if (on_ || before)
      log_ << "{\"kind\":\"set\",\"on\":" << on_ << ",\"occlusion\":" << occlusion
           << ",\"sun\":" << sun << ",\"shine\":" << shine << ",\"light\":" << light << ",\"samples\":" << samples << "}\n"
           << std::flush;
  }
  void Release() {
    ReleaseMemory();
    places_.Reset();
    for (auto &pipeline : rays_)
      pipeline.Reset();
    for (auto &pipeline : smooth_)
      pipeline.Reset();
    apply_.Reset();
    rays_sun_.Reset();
    smooth_sun_.Reset();
    shine_settle_.Reset();
    rays_sun_painted_.Reset();
    more_sun_painted_.Reset();
    rays_depth_.Reset();
    apply_sun_.Reset();
    apply_light_.Reset();
    for (auto &pipeline : shine_rays_)
      pipeline.Reset();
    for (auto *pipelines : {&learn_, &light_rays_, &light_smooth_})
      for (auto &pipeline : *pipelines)
        pipeline.Reset();
    apply_shine_.Reset();
    aim_root_.Reset();
    shine_root_.Reset();
    for (auto &shader : aim_ps_)
      shader.Reset();
    model_root_.Reset();
    root_.Reset();
    queries_.Reset();
    device_.Reset();
    possible_ = on_ = false;
  }

  // What a frame needs in memory is made here, before anything is recorded, so that an error
  // leaves the frame as it is without rays. Returns whether to go on.
  // A model was built of a draw that the picture was still without.
  void CountLate() { ++totals_.late; }
  void CountShiny(size_t count) { totals_.shiny += count; }
  void CountCutouts(size_t count) { totals_.cutouts += count; }
  void Count(const View &view) {
    totals_.others += view.others;
    totals_.left_out += view.left_out;
    for (size_t i = 0; i < view.shine_kinds.size(); ++i)
      totals_.shine_kinds[i] += view.shine_kinds[i];
    for (size_t i = 0; i < view.shine_seen.size(); ++i)
      totals_.shine_seen[i] += view.shine_seen[i];
    totals_.camera = view.camera;
    totals_.sun = view.sun;
    totals_.light = {view.ground[1], view.sky[1], view.sunlight[1]};
    if (Sun() && view.sun_state != sun_state_ && sun_states_ < 40) {
      ++sun_states_;
      sun_state_ = view.sun_state;
      log_ << "{\"kind\":\"sun\",\"state\":\"" << sun_state_ << "\",\"place\":[" << view.sun[0]
           << "," << view.sun[1] << "," << view.sun[2] << "]}\n"
           << std::flush;
    }
    totals_.lost += view.lost;
  }
  bool Prepare(const std::vector<Model> &models, uint32_t slot, uint64_t frame, Frame &f,
               uint32_t width, uint32_t height, Plan &plan) {
    if (!on_ || models.empty() || slot >= kSlots)
      return false;
    try {
      ReadTime(slots_[slot]);
      MakeImages(width, height, f);
      PlanBuilds(models, slot, frame, f, plan);
      if (++totals_.frames == 600)
        Report();
      return plan.instances != 0;
    } catch (const std::exception &e) {
      // Some of these may never be filled. Frames before this one can still use the others.
      for (auto &entry : kept_)
        if (entry.second.structure)
          f.uploads.push_back(std::move(entry.second.structure));
      kept_.clear();
      free_normals_ = ironman::d3d12::Ranges(kKeptNormals);
      kept_bytes_ = 0;
      Fail(e.what());
      return false;
    }
  }

  // Builds what the rays need, once in a frame. `bind` sets what a draw of the title needs for
  // its vertex shader, for `stream_root`. At `zeros` in `zero_buffer` are 256 bytes of 0.
  template <class Bind>
  void BuildScene(ID3D12GraphicsCommandList *plain, Plan &plan, ID3D12RootSignature *stream_root,
                  ID3D12Resource *zero_buffer, uint64_t zeros, Bind &&bind) {
    ComPtr<ID3D12GraphicsCommandList4> list;
    Check(plain->QueryInterface(IID_PPV_ARGS(&list)), "Ray tracing list");
    Slot &slot = slots_[plan.slot];
    plan.built = true;
    Barrier(list.Get(), slot.counts.Get(), D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyBufferRegion(slot.counts.Get(), 0, zero_buffer, zeros, kCounts * 4);
    Barrier(list.Get(), slot.counts.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (!plan.builds.empty()) {
      RecordPlaces(list.Get(), slot, plan, stream_root, zero_buffer, zeros, bind);
      RecordBuilds(list.Get(), slot, plan);
    }
    RecordScene(list.Get(), slot, plan);
  }
  // Where a pass starts in the time of the GPU. 0 is that of the sun, 1 that of the occlusion
  // and 2 that of the reflections. 3 is that of the light between surfaces.
  void StartTime(ID3D12GraphicsCommandList *list, const Plan &plan, uint32_t pass) {
    list->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, plan.slot * 8 + pass * 2);
  }
  void EndTime(ID3D12GraphicsCommandList *list, const Plan &plan, uint32_t pass) {
    if (pass == 3)
      slots_[plan.slot].light_timed = true;
    const uint32_t first = plan.slot * 8 + pass * 2;
    list->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, first + 1);
    list->ResolveQueryData(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, first, 2,
                           slots_[plan.slot].times.Get(), pass * 16);
  }
  // Around the draws of cutouts, which set all but the target. It is empty at first.
  void StartCutouts(ID3D12GraphicsCommandList *list) {
    const auto view = cutouts_view_->GetCPUDescriptorHandleForHeapStart();
    Barrier(list, cutouts_.Get(), kRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    list->ClearDepthStencilView(view, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
    list->OMSetRenderTargets(0, nullptr, FALSE, &view);
  }
  // The same target for another list, between the two.
  void BindCutouts(ID3D12GraphicsCommandList *list) const {
    const auto view = cutouts_view_->GetCPUDescriptorHandleForHeapStart();
    list->OMSetRenderTargets(0, nullptr, FALSE, &view);
  }
  void EndCutouts(ID3D12GraphicsCommandList *list) {
    list->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    Barrier(list, cutouts_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, kRead);
  }
  // The shadows of the sun, into the alpha of `mask`, a render target of the size of the
  // picture. `depth` is a texture with the depths of the scene.
  // Puts what moves into a copy of the depth that the title has for its shadows, and returns that.
  ID3D12Resource *RecordDepth(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
                              const Plan &plan, const View &view, ID3D12Resource *depth) {
    const Constants constants = ConstantsOf(view);
    auto *to = whole_depth_.Get();
    list->SetComputeRootSignature(root_.Get());
    list->SetComputeRootShaderResourceView(1, plan.scene);
    list->SetComputeRootUnorderedAccessView(3, slots_[plan.slot].counts->GetGPUVirtualAddress());
    Barrier(list, to, kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    list->SetPipelineState(rays_depth_.Get());
    list->SetComputeRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
    list->SetComputeRootDescriptorTable(
        2, Table(f, view_index, depth, DXGI_FORMAT_R32_FLOAT, 1, nullptr, to,
                 DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT));
    list->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
    Barrier(list, to, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kRead);
    return to;
  }
  void RecordSun(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
                 const Plan &plan, const View &view, ID3D12Resource *depth,
                 D3D12_CPU_DESCRIPTOR_HANDLE mask, const Painted *painted) {
    Slot &slot = slots_[plan.slot];
    Constants constants = ConstantsOf(view);
    constants.half_size[0] = width_;
    constants.half_size[1] = height_;
    constants.apart = 1;
    constants.reach = kSunReach;
    std::ranges::copy(view.sun, constants.sun);
    constants.softness = 0.01f;
    constants.rays = std::array{1u, 2u, 4u, 8u}[quality_];
    constants.strength = view.cutouts ? 1.0f : 0.0f;
    std::ranges::copy(view.cutouts_from, constants.cutouts_from);
    list->SetComputeRootSignature(root_.Get());
    list->SetComputeRootShaderResourceView(1, plan.scene);
    list->SetComputeRootUnorderedAccessView(3, slot.counts->GetGPUVirtualAddress());
    // One ray for each pixel, all others where that is not enough, and twice the mean. The last
    // one is where all others look for these shadows.
    const bool more = painted && constants.rays > 1;
    constants.shift = -2;
    for (uint32_t pass = more ? 0 : 1; pass < 4; ++pass) {
      const bool first = pass == (more ? 0 : 1), traced = pass < 2;
      auto *to = sun_images_[pass & 1].Get(), *from = sun_images_[~pass & 1].Get();
      Barrier(list, to, kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
      list->SetPipelineState(pass == 3   ? smooth_sun_.Get()
                             : pass == 2 ? smooth_[0].Get()
                             : !first    ? more_sun_painted_.Get()
                             : painted   ? rays_sun_painted_.Get()
                                         : rays_sun_.Get());
      list->SetComputeRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
      if (painted) {
        list->SetComputeRootShaderResourceView(4, Looks(plan));
        list->SetComputeRootDescriptorTable(5, painted->colors);
      }
      list->SetComputeRootDescriptorTable(
          2, Table(f, view_index, depth, DXGI_FORMAT_R32_FLOAT, 1,
                   traced ? cutouts_.Get() : from, to,
                   traced ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R16G16_FLOAT,
                   DXGI_FORMAT_R16G16_FLOAT, first ? nullptr : from));
      list->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
      Barrier(list, to, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kRead);
    }
    Cover(list, apply_sun_.Get(), mask, constants, plan,
          Table(f, view_index, depth, DXGI_FORMAT_R32_FLOAT, 1, sun_images_[1].Get(), nullptr));
    slot.sun_timed = true;
  }
  // The occlusion. `picture` is a render target and `depth` a depth buffer that can be written,
  // before and after.
  void RecordOcclusion(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
                       const Plan &plan, const View &view, ID3D12Resource *depth,
                       uint32_t depth_samples, D3D12_CPU_DESCRIPTOR_HANDLE picture) {
    Slot &slot = slots_[plan.slot];
    constexpr auto kDepthRead =
        D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_DEPTH_READ | kRead);
    constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    Barrier(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, kDepthRead);
    Constants constants = ConstantsOf(view);
    constants.half_size[0] = HalfWidth();
    constants.half_size[1] = HalfHeight();
    constants.apart = 2;
    constants.reach = 1.6f;
    constants.fade_start = 60;
    constants.fade_end = 110;
    constants.strength = 1.5f;
    constants.rays = std::array{4u, 8u, 12u, 16u}[quality_];
    list->SetComputeRootSignature(root_.Get());
    list->SetComputeRootUnorderedAccessView(3, slot.counts->GetGPUVirtualAddress());
    const auto pass = [&](ID3D12PipelineState *pipeline, uint32_t from, uint32_t to,
                          int32_t shift) {
      constants.shift = shift;
      Barrier(list, images_[to].Get(), kRead, kWrite);
      list->SetPipelineState(pipeline);
      list->SetComputeRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
      list->SetComputeRootShaderResourceView(1, plan.scene);
      list->SetComputeRootDescriptorTable(
          2, Table(f, view_index, depth, kDepthFormat, depth_samples, images_[from].Get(),
                   images_[to].Get()));
      list->Dispatch((HalfWidth() + 7) / 8, (HalfHeight() + 7) / 8, 1);
      Barrier(list, images_[to].Get(), kWrite, kRead);
    };
    pass(rays_[depth_samples > 1].Get(), 1, 0, 0);
    pass(smooth_[depth_samples > 1].Get(), 0, 1, -2);
    pass(smooth_[depth_samples > 1].Get(), 1, 0, -1);

    Cover(list, apply_.Get(), picture, constants, plan,
          Table(f, view_index, depth, kDepthFormat, depth_samples, images_[0].Get(), nullptr));
    Barrier(list, depth, kDepthRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    Barrier(list, slot.counts.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->CopyBufferRegion(slot.times.Get(), 64, slot.counts.Get(), 0, kCounts * 4);
    Barrier(list, slot.counts.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
            D3D12_RESOURCE_STATE_COMMON);
    slot.timed = true;
  }
  // Draws a shiny model once more to find which way it reflects. It takes the title's own
  // vertex shader, and the parameters of its root signature but for the textures: 7, 8 and 10
  // are one each, see ShineKind. 2 has a ShineObject.
  ID3D12RootSignature *AimRoot() const { return aim_root_.Get(); }
  D3D12_GRAPHICS_PIPELINE_STATE_DESC AimPipeline(const std::vector<uint8_t> &vertex,
                                                 ShineKind kind, D3D12_CULL_MODE cull, bool turned) const {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = aim_root_.Get();
    p.VS = {vertex.data(), vertex.size()};
    const auto &pixel = aim_ps_[size_t(kind) - 1];
    p.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
    p.SampleMask = UINT_MAX;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.NumRenderTargets = 3;
    p.RTVFormats[0] = kAimFormat;
    p.RTVFormats[1] = kOwnFormat;
    p.RTVFormats[2] = kTintFormat;
    p.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    p.SampleDesc.Count = 1;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = cull;
    p.RasterizerState.FrontCounterClockwise = turned;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.DepthStencilState.DepthEnable = TRUE;
    p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
    for (size_t i = 0; i < 3; ++i) {
      p.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      p.BlendState.RenderTarget[i].LogicOp = D3D12_LOGIC_OP_NOOP;
    }
    return p;
  }
  // Draws an impostor into the map of cutouts. Of the textures only 7 counts, its outline.
  D3D12_GRAPHICS_PIPELINE_STATE_DESC ImpostorPipeline(const std::vector<uint8_t> &vertex) const {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = aim_root_.Get();
    p.VS = {vertex.data(), vertex.size()};
    p.PS = {impostor_ps_->GetBufferPointer(), impostor_ps_->GetBufferSize()};
    return p;
  }
  // Around the draws of what moves for water, which set all but the target.
  void StartMirror(ID3D12GraphicsCommandList *list) {
    Barrier(list, mirror_.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(list, mirror_depth_.Get(), kRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    auto target = aim_targets_->GetCPUDescriptorHandleForHeapStart();
    target.ptr += SIZE_T(3) * target_step_;
    auto depth = aim_depth_->GetCPUDescriptorHandleForHeapStart();
    depth.ptr += depth_step_;
    constexpr float kNothing[4] = {};
    list->ClearRenderTargetView(target, kNothing, 0, nullptr);
    list->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
    list->OMSetRenderTargets(1, &target, FALSE, &depth);
  }
  void EndMirror(ID3D12GraphicsCommandList *list) {
    list->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    Barrier(list, mirror_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
    Barrier(list, mirror_depth_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, kRead);
  }
  void StartAim(ID3D12GraphicsCommandList *list) {
    Barrier(list, aim_.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(list, own_.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(list, tint_.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(list, shiny_depth_.Get(), kRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    const auto targets = aim_targets_->GetCPUDescriptorHandleForHeapStart();
    const auto depth = aim_depth_->GetCPUDescriptorHandleForHeapStart();
    constexpr float kNothing[4] = {};
    for (uint32_t i = 0; i < 3; ++i)
      list->ClearRenderTargetView({targets.ptr + SIZE_T(i) * target_step_}, kNothing, 0,
                                  nullptr);
    list->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
    list->OMSetRenderTargets(3, &targets, TRUE, &depth);
    list->SetGraphicsRootSignature(aim_root_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  }
  void EndAim(ID3D12GraphicsCommandList *list) {
    list->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    Barrier(list, aim_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
    Barrier(list, own_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
    Barrier(list, tint_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead);
    Barrier(list, shiny_depth_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, kRead);
  }
  void CopyPicture(ID3D12GraphicsCommandList *list, ID3D12Resource *single) {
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
  // The light between surfaces. Nearer than the occlusion goes is left to that. The arguments
  // are as for the reflections.
  void RecordLight(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
                   const Plan &plan, const View &view, const std::array<float, 3> &exposure,
                   bool sun_known, ID3D12Resource *depth, uint32_t depth_samples,
                   ID3D12Resource *single, D3D12_CPU_DESCRIPTOR_HANDLE picture) {
    constexpr auto kDepthRead = D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_DEPTH_READ | kRead);
    constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    CopyPicture(list, single);
    Barrier(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, kDepthRead);
    Barrier(list, memory_.Get(), D3D12_RESOURCE_STATE_COMMON, kWrite);
    LightConstants constants{};
    std::ranges::copy(view.to_place, constants.to_place);
    constants.full_size[0] = width_;
    constants.full_size[1] = height_;
    constants.half_size[0] = HalfWidth();
    constants.half_size[1] = HalfHeight();
    for (size_t i = 0; i < 3; ++i)
      constants.eye[i] = view.camera[i];
    constants.epoch = epoch_;
    std::ranges::copy(exposure, constants.exposure);
    std::ranges::copy(view.ground, constants.ground);
    std::ranges::copy(view.sky, constants.sky);
    std::ranges::copy(view.sun, constants.sun);
    std::ranges::copy(view.sunlight, constants.sunlight);
    constants.reach = 60;
    constants.from = Occlusion() ? 1.2f : 0.0f;
    constants.fade_end = 400;
    constants.sun_known = sun_known;
    constants.ray_count = std::array{3u, 6u, 10u, 16u}[quality_];
    list->SetComputeRootSignature(shine_root_.Get());
    list->SetComputeRootShaderResourceView(1, plan.scene);
    list->SetComputeRootUnorderedAccessView(3, memory_->GetGPUVirtualAddress());
    ID3D12Resource *const sun = sun_known ? sun_images_[1].Get() : nullptr;
    const auto pass = [&](ID3D12PipelineState *pipeline, uint32_t to, int32_t shift,
                          uint32_t apart) {
      constants.shift = shift;
      constants.apart = apart;
      Barrier(list, light_images_[to].Get(), kRead, kWrite);
      list->SetPipelineState(pipeline);
      list->SetComputeRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
      list->SetComputeRootDescriptorTable(
          2, LightTable(f, view_index, depth, depth_samples, light_images_[1 - to].Get(), sun,
                        light_images_[to].Get()));
      list->Dispatch((HalfWidth() + 7) / 8, (HalfHeight() + 7) / 8, 1);
      Barrier(list, light_images_[to].Get(), kWrite, kRead);
    };
    const bool many = depth_samples > 1;
    pass(light_rays_[many].Get(), 0, 0, 1);
    pass(light_smooth_[many].Get(), 1, -2, 1);
    pass(light_smooth_[many].Get(), 0, -2, 4);
    pass(light_smooth_[many].Get(), 1, -1, 1);
    pass(light_smooth_[many].Get(), 0, -1, 2);
    Barrier(list, memory_.Get(), kWrite, D3D12_RESOURCE_STATE_COMMON);

    const D3D12_VIEWPORT viewport{0, 0, float(width_), float(height_), 0, 1};
    const D3D12_RECT area{0, 0, LONG(width_), LONG(height_)};
    list->SetGraphicsRootSignature(shine_root_.Get());
    list->SetPipelineState(apply_light_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &area);
    list->OMSetRenderTargets(1, &picture, FALSE, nullptr);
    list->SetGraphicsRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
    list->SetGraphicsRootShaderResourceView(1, plan.scene);
    list->SetGraphicsRootUnorderedAccessView(3, memory_->GetGPUVirtualAddress());
    list->SetGraphicsRootDescriptorTable(
        2, LightTable(f, view_index, depth, depth_samples, light_images_[0].Get(), sun, nullptr));
    list->DrawInstanced(3, 1, 0, 0);
    Barrier(list, depth, kDepthRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    slots_[plan.slot].light_timed = true;
  }
  // With `learn` learns the light of the picture, and with `any` puts in the reflections. The
  // light between surfaces has to come after the first, or it would add to itself in each frame.
  // `depth` is as for the occlusion. `picture` is a render target, `single` its image with one sample.
  void RecordShine(ID3D12GraphicsCommandList *list, Frame &f, uint32_t &view_index,
                   const Plan &plan, const View &view, const std::array<float, 3> &exposure,
                   uint64_t frame, bool learn, bool any, const Mirror &mirror, ID3D12Resource *depth,
                   uint32_t depth_samples, ID3D12Resource *single, D3D12_CPU_DESCRIPTOR_HANDLE picture,
                   D3D12_GPU_VIRTUAL_ADDRESS lights, const Painted *painted) {
    Slot &slot = slots_[plan.slot];
    constexpr auto kDepthRead = D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_DEPTH_READ | kRead);
    constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    // At once somewhere else: another level can have the same places.
    float moved = 0;
    for (size_t i = 0; i < 3; ++i)
      moved += std::abs(view.camera[i] - last_eye_[i]);
    if (!(moved < 60))
      ++epoch_;
    last_eye_ = {view.camera[0], view.camera[1], view.camera[2]};

    CopyPicture(list, single);
    Barrier(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, kDepthRead);
    Barrier(list, memory_.Get(), D3D12_RESOURCE_STATE_COMMON, kWrite);
    Barrier(list, found_.Get(), kRead, kWrite);

    ShineConstants constants{};
    std::ranges::copy(view.to_place, constants.to_place);
    std::ranges::copy(view.to_pixel, constants.to_pixel);
    constants.full_size[0] = width_;
    constants.full_size[1] = height_;
    constants.learn_size[0] = std::min(width_, 480u);
    constants.learn_size[1] = std::min(height_, 270u);
    std::ranges::copy(last_eye_, constants.eye);
    constants.frame = uint32_t(frame);
    std::ranges::copy(exposure, constants.exposure);
    constants.epoch = epoch_;
    constants.less = mirror.less;
    constants.water_at = mirror.height - view.camera[1];
    constants.mirrored = mirror.drawn;
    constants.sky_taken = painted != nullptr;
    const auto table = ShineTable(f, view_index, depth, depth_samples, shiny_depth_.Get(),
                                  DXGI_FORMAT_R32_FLOAT, found_.Get());
    list->SetComputeRootSignature(shine_root_.Get());
    list->SetComputeRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
    list->SetComputeRootShaderResourceView(1, plan.scene);
    list->SetComputeRootDescriptorTable(2, table);
    list->SetComputeRootUnorderedAccessView(3, memory_->GetGPUVirtualAddress());
    if (learn) {
      list->SetPipelineState(learn_[depth_samples > 1].Get());
      list->Dispatch((constants.learn_size[0] + 7) / 8, (constants.learn_size[1] + 7) / 8, 1);
    }
    if (any) {
      list->SetComputeRootConstantBufferView(4, lights);
      D3D12_RESOURCE_BARRIER wait{};
      wait.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
      list->ResourceBarrier(1, &wait);
      if (painted) {
        list->SetComputeRootShaderResourceView(5, Looks(plan));
        list->SetComputeRootShaderResourceView(6, Normals());
        list->SetComputeRootDescriptorTable(7, painted->colors);
        list->SetComputeRootUnorderedAccessView(8, painted->stored->GetGPUVirtualAddress());
        Barrier(list, painted->stored, D3D12_RESOURCE_STATE_COMMON, kWrite);
      }
      list->SetPipelineState(shine_rays_[(painted ? 2 : 0) + (depth_samples > 1)].Get());
      list->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
      if (painted)
        Barrier(list, painted->stored, kWrite, D3D12_RESOURCE_STATE_COMMON);
    }
    Barrier(list, found_.Get(), kWrite, kRead);
    if (!painted && any)
      for (auto &image : settled_)
        if (image)
          f.uploads.push_back(std::move(image));
    if (painted && any) {
      for (auto &image : settled_)
        if (!image) {
          MakeSettled(image);
          settled_frame_ = 0;
        }
      auto &before = settled_[settled_at_], &after = settled_[settled_at_ ^= 1];
      ShineConstants settle = constants;
      settle.learn_size[0] = settled_size_[0];
      settle.learn_size[1] = settled_size_[1];
      settle.mirrored = settled_frame_ && settled_frame_ + 1 == frame && settled_epoch_ == epoch_;
      Barrier(list, after.Get(), kRead, kWrite);
      list->SetComputeRoot32BitConstants(0, sizeof(settle) / 4, &settle, 0);
      list->SetComputeRootDescriptorTable(
          2, ShineTable(f, view_index, depth, depth_samples, found_.Get(), kAimFormat, after.Get(),
                        before.Get(), kSettledFormat));
      list->SetPipelineState(shine_settle_.Get());
      list->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
      Barrier(list, after.Get(), kWrite, kRead);
      settled_size_[0] = width_;
      settled_size_[1] = height_;
      settled_epoch_ = epoch_;
      settled_frame_ = frame;
    }
    Barrier(list, memory_.Get(), kWrite, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->CopyBufferRegion(slot.times.Get(), 64 + kCounts * 4, memory_.Get(),
                           uint64_t(kMemoryEntries) * 8, kWaterCounts * 4);
    Barrier(list, memory_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (any) {
      const D3D12_VIEWPORT viewport{0, 0, float(width_), float(height_), 0, 1};
      const D3D12_RECT area{0, 0, LONG(width_), LONG(height_)};
      list->SetGraphicsRootSignature(shine_root_.Get());
      list->SetPipelineState(apply_shine_.Get());
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      list->RSSetViewports(1, &viewport);
      list->RSSetScissorRects(1, &area);
      list->OMSetRenderTargets(1, &picture, FALSE, nullptr);
      list->SetGraphicsRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
      list->SetGraphicsRootShaderResourceView(1, plan.scene);
      list->SetGraphicsRootDescriptorTable(
          2, ShineTable(f, view_index, depth, depth_samples, found_.Get(), kAimFormat, nullptr,
                        painted ? settled_[settled_at_].Get() : nullptr, kSettledFormat));
      list->SetGraphicsRootUnorderedAccessView(3, memory_->GetGPUVirtualAddress());
      list->DrawInstanced(3, 1, 0, 0);
    }
    Barrier(list, depth, kDepthRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    slot.shine_timed |= any || learn;
  }
  // Direct3D refused the frame, so nothing that it built is there.
  void LoseFrame(uint64_t frame) {
    std::erase_if(kept_, [&](const auto &entry) {
      if (entry.second.built_frame != frame)
        return false;
      kept_bytes_ -= entry.second.bytes;
      free_normals_.Give(entry.second.normals, entry.second.triangles);
      return true;
    });
    for (auto &slot : slots_)
      slot.timed = slot.sun_timed = slot.shine_timed = slot.light_timed = false;
  }

private:
  static constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
  static constexpr DXGI_FORMAT kAimFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
  static constexpr DXGI_FORMAT kOwnFormat = DXGI_FORMAT_R11G11B10_FLOAT;
  static constexpr DXGI_FORMAT kTintFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

  Constants ConstantsOf(const View &view) const {
    Constants constants{};
    std::ranges::copy(view.to_place, constants.to_place);
    std::ranges::copy(view.to_pixel, constants.to_pixel);
    constants.full_size[0] = width_;
    constants.full_size[1] = height_;
    return constants;
  }
  // Draws over all of a target.
  void Cover(ID3D12GraphicsCommandList *list, ID3D12PipelineState *pipeline,
             D3D12_CPU_DESCRIPTOR_HANDLE target, const Constants &constants, const Plan &plan,
             D3D12_GPU_DESCRIPTOR_HANDLE table) {
    const D3D12_VIEWPORT viewport{0, 0, float(width_), float(height_), 0, 1};
    const D3D12_RECT all{0, 0, LONG(width_), LONG(height_)};
    list->SetGraphicsRootSignature(root_.Get());
    list->SetPipelineState(pipeline);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &all);
    list->OMSetRenderTargets(1, &target, FALSE, nullptr);
    list->SetGraphicsRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
    list->SetGraphicsRootShaderResourceView(1, plan.scene);
    list->SetGraphicsRootUnorderedAccessView(3,
                                             slots_[plan.slot].counts->GetGPUVirtualAddress());
    list->SetGraphicsRootDescriptorTable(2, table);
    list->DrawInstanced(3, 1, 0, 0);
  }
  uint32_t HalfWidth() const { return (width_ + 1) / 2; }
  uint32_t HalfHeight() const { return (height_ + 1) / 2; }

  void Fail(const char *what) {
    on_ = false;
    std::string text = what;
    std::ranges::replace_if(text, [](char c) { return c == '"' || c == '\\' || c < ' '; }, ' ');
    log_ << "{\"kind\":\"failed\",\"what\":\"" << text << "\"}\n" << std::flush;
    std::fprintf(stderr, "NATIVE_RAY_TRACING %s\n", text.c_str());
  }
  void Report() {
    log_ << "{\"kind\":\"cost\",\"gpu_ms\":"
         << (totals_.timed ? totals_.milliseconds / totals_.timed : 0) << ",\"sun_ms\":"
         << (totals_.sun_timed ? totals_.sun_milliseconds / totals_.sun_timed : 0)
         << ",\"shine_ms\":"
         << (totals_.shine_timed ? totals_.shine_milliseconds / totals_.shine_timed : 0)
         << ",\"light_ms\":"
         << (totals_.light_timed ? totals_.light_milliseconds / totals_.light_timed : 0)
         << ",\"light\":[" << totals_.light[0] << "," << totals_.light[1] << "," << totals_.light[2]
         << "],\"shiny\":" << double(totals_.shiny) / totals_.frames << ",\"epoch\":" << epoch_
         << ",\"water\":[" << totals_.water[0] << "," << totals_.water[1] << ","
         << totals_.water[2] << "],\"water_height\":" << (std::isfinite(water_height_) ? water_height_ : 0)
         << ",\"water_age\":" << water_age_
         << ",\"moving\":" << double(totals_.moving) / totals_.frames
         << ",\"shine_kinds\":[" << totals_.shine_kinds[0] << "," << totals_.shine_kinds[1]
         << "," << totals_.shine_kinds[2] << "]"
         << ",\"shine_seen\":[" << totals_.shine_seen[0] << "," << totals_.shine_seen[1] << ","
         << totals_.shine_seen[2] << "," << totals_.shine_seen[3] << "," << totals_.shine_seen[4]
         << "," << totals_.shine_seen[5] << "]"
         << ",\"cutouts\":" << double(totals_.cutouts) / totals_.frames
         << ",\"left_out\":" << double(totals_.left_out) / totals_.frames
         << ",\"sun_frames\":" << totals_.sun_timed << ",\"sun\":[" << totals_.sun[0] << ","
         << totals_.sun[1] << "," << totals_.sun[2] << "]"
         << ",\"put_in\":" << double(totals_.put_in) / totals_.frames
         << ",\"models\":" << totals_.models / totals_.frames
         << ",\"missing\":" << double(totals_.missing) / totals_.frames
         << ",\"others\":" << double(totals_.others) / totals_.frames
         << ",\"lost_frames\":" << totals_.lost << ",\"late\":" << totals_.late << ",\"built\":" << totals_.built
         << ",\"bent\":" << double(totals_.bent) / totals_.frames
         << ",\"kept\":" << kept_.size() << ",\"kept_mb\":" << kept_bytes_ / 1048576 << "}\n"
         << "{\"kind\":\"check\",\"pixels\":" << totals_.seen[0] << ",\"agree\":"
         << totals_.seen[1] << ",\"closely\":" << totals_.seen[5]
         << ",\"camera\":[" << totals_.camera[0] << "," << totals_.camera[1] << ","
         << totals_.camera[2] << "],\"near\":" << totals_.camera[3] << ",\"in_front\":" << totals_.seen[2] << ",\"behind\":"
         << totals_.seen[3] << ",\"nothing\":" << totals_.seen[4]
         << ",\"ground\":[" << totals_.seen[6] << "," << totals_.seen[7] << "," << other_side_ << "]" << ",\"wrong\":[";
    std::vector<std::pair<uint32_t, std::pair<uint64_t, bool>>> most;
    for (const auto &[model, count] : totals_.wrong)
      most.push_back({count, model});
    std::ranges::sort(most, std::greater{});
    for (size_t i = 0; i < most.size() && i < 12; ++i)
      log_ << (i ? "," : "") << "{\"vs\":\"" << most[i].second.first << "\",\"bends\":"
           << most[i].second.second << ",\"pixels\":" << most[i].first << "}";
    log_ << "]}\n" << std::flush;
    totals_ = {};
  }
  void ReadTime(Slot &slot) {
    if (slot.sun_timed && slot.ticks[1] > slot.ticks[0]) {
      totals_.sun_milliseconds += double(slot.ticks[1] - slot.ticks[0]) / frequency_ * 1000;
      ++totals_.sun_timed;
    }
    slot.sun_timed = false;
    if (slot.shine_timed && slot.ticks[5] > slot.ticks[4]) {
      totals_.shine_milliseconds += double(slot.ticks[5] - slot.ticks[4]) / frequency_ * 1000;
      ++totals_.shine_timed;
      std::array<uint32_t, kWaterCounts> water;
      std::memcpy(water.data(), reinterpret_cast<const uint8_t *>(slot.ticks) + 64 + kCounts * 4,
                  sizeof(water));
      for (size_t i = 0; i < totals_.water.size(); ++i)
        totals_.water[i] += water[i] - water_before_[i];
      if (water[0] != water_before_[0]) {
        water_height_ = std::bit_cast<float>(water[3]);
        water_age_ = 0;
      } else if (water_age_ != UINT32_MAX) {
        ++water_age_;
      }
      water_before_ = water;
    }
    slot.shine_timed = false;
    if (slot.light_timed && slot.ticks[7] > slot.ticks[6]) {
      totals_.light_milliseconds += double(slot.ticks[7] - slot.ticks[6]) / frequency_ * 1000;
      ++totals_.light_timed;
    }
    slot.light_timed = false;
    if (!slot.timed)
      return;
    slot.timed = false;
    const uint64_t first = slot.ticks[2], last = slot.ticks[3];
    if (last > first) {
      totals_.milliseconds += double(last - first) / frequency_ * 1000;
      ++totals_.timed;
    }
    std::array<uint32_t, kCounts> counts;
    std::memcpy(counts.data(), slot.ticks + 8, sizeof(counts));
    for (size_t i = 0; i < totals_.seen.size(); ++i)
      totals_.seen[i] += counts[i];
    totals_.put_in += counts[kPutIn];
    // The camera only ever sees the ground from above.
    if (totals_.seen[7] > 2000 && totals_.seen[7] > totals_.seen[6] * 4) {
      other_side_ = !other_side_;
      totals_.seen[6] = totals_.seen[7] = 0;
    }
    for (uint32_t i = 0; i < std::min(counts[2], kMostWrong); ++i)
      if (const uint32_t model = counts[kFirstWrong + i]; model < slot.models.size())
        ++totals_.wrong[slot.models[model]];
  }
  void ReleaseMemory() {
    for (auto &slot : slots_)
      slot = {};
    kept_.clear();
    free_normals_ = ironman::d3d12::Ranges(kKeptNormals);
    kept_bytes_ = 0;
    for (auto *images : {&images_, &sun_images_, &light_images_})
      for (auto &image : *images)
        image.Reset();
    whole_depth_.Reset();
    cutouts_.Reset();
    cutouts_view_.Reset();
    for (auto *resource : ShineImages())
      resource->Reset();
    memory_.Reset();
    normals_.Reset();
    width_ = height_ = 0;
  }

  static ComPtr<ID3DBlob> Compile(const std::string &code, const char *profile, bool many) {
    const D3D_SHADER_MACRO defines[] = {{many ? "MANY_SAMPLES" : "ONE_SAMPLE", "1"}, {}};
    ComPtr<ID3DBlob> shader, error;
    const HRESULT hr = D3DCompile(code.data(), code.size(), nullptr, defines, nullptr, "main",
                                  profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &shader, &error);
    if (FAILED(hr))
      throw std::runtime_error(
          std::string("Ray tracing shader: ") +
          (error ? static_cast<const char *>(error->GetBufferPointer()) : "not compiled"));
    return shader;
  }
  ComPtr<ID3D12RootSignature> Root(const D3D12_ROOT_SIGNATURE_DESC &desc) {
    ComPtr<ID3DBlob> blob, error;
    ComPtr<ID3D12RootSignature> result;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error),
          "Serialize ray tracing root");
    Check(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                       IID_PPV_ARGS(&result)),
          "Ray tracing root signature");
    return result;
  }
  ComPtr<ID3D12PipelineState> Compute(ID3D12RootSignature *root, const void *code, size_t size) {
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = root;
    desc.CS = {code, size};
    ComPtr<ID3D12PipelineState> result;
    Check(device_->CreateComputePipelineState(&desc, IID_PPV_ARGS(&result)),
          "Ray tracing pipeline");
    return result;
  }
  void MakePipelines(uint32_t samples) {
    if (!root_) {
      D3D12_ROOT_PARAMETER parameters[9]{};
      parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
      parameters[0].Constants = {0, 0, sizeof(ModelConstants) / 4};
      parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      parameters[3].Descriptor.ShaderRegister = 1;
      D3D12_ROOT_SIGNATURE_DESC desc{};
      desc.NumParameters = 4;
      desc.pParameters = parameters;
      auto model_root = Root(desc);
      const D3D12_DESCRIPTOR_RANGE ranges[3] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 1, 0, 0},
                                                {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 3},
                                                {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 5, 0, 4}};
      parameters[0].Constants = {0, 0, sizeof(Constants) / 4};
      parameters[2] = {};
      parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      parameters[2].DescriptorTable = {3, ranges};
      parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      parameters[3].Descriptor.ShaderRegister = 1;
      // For the sun of path tracing, Looks and the colors. This is all that there is room for.
      const D3D12_DESCRIPTOR_RANGE sun_paint{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 4, 0, 0};
      parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      parameters[4].Descriptor = {0, 1};
      parameters[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      parameters[5].DescriptorTable = {1, &sun_paint};
      desc.NumParameters = 6;
      auto root = Root(desc);

      const D3D12_DESCRIPTOR_RANGE shine_ranges[2] = {
          {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 8, 1, 0, 0},
          {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 8}};
      parameters[0].Constants = {0, 0, sizeof(ShineConstants) / 4};
      parameters[2].DescriptorTable = {2, shine_ranges};
      parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;  // The lights of lamps.h.
      parameters[4].Descriptor = {1, 0};
      // For path tracing: Looks, Normals and the colors, see ray_hits.hlsli, and the light by
      // place of ray_store.hlsli.
      for (UINT i = 0; i < 2; ++i) {
        parameters[5 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        parameters[5 + i].Descriptor = {i, 1};
      }
      const D3D12_DESCRIPTOR_RANGE paint{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 9, 0, 0};
      parameters[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      parameters[7].DescriptorTable = {1, &paint};
      parameters[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      parameters[8].Descriptor.ShaderRegister = 4;
      desc.NumParameters = 9;
      auto shine_root = Root(desc);
      auto aim_parameters = title_parameters_;
      if (aim_parameters.size() != 10)
        throw std::runtime_error("Unexpected parameters of the title's shaders");
      const D3D12_DESCRIPTOR_RANGE single[3] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 0},
                                                {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2, 0, 0},
                                                {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 3, 0, 0}};
      aim_parameters.push_back(aim_parameters[7]);
      constexpr size_t kTextures[3] = {7, 8, 10};
      for (size_t i = 0; i < 3; ++i)
        aim_parameters[kTextures[i]].DescriptorTable = {1, &single[i]};
      D3D12_STATIC_SAMPLER_DESC samplers[2]{};
      for (UINT i = 0; i < 2; ++i) {
        auto &sampler = samplers[i];
        sampler.Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_ANISOTROPIC;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        sampler.MaxAnisotropy = i ? 1 : 8;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ShaderRegister = i;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      }
      D3D12_ROOT_SIGNATURE_DESC aim_desc{};
      aim_desc.NumParameters = UINT(aim_parameters.size());
      aim_desc.pParameters = aim_parameters.data();
      aim_desc.NumStaticSamplers = 2;
      aim_desc.pStaticSamplers = samplers;
      auto aim_root = Root(aim_desc);
      const char *const kinds[3] = {ironman::d3d12::kShineSuitPS, ironman::d3d12::kShineMetalPS,
                                    ironman::d3d12::kShineWaterPS};
      for (size_t i = 0; i < 3; ++i)
        aim_ps_[i] =
            Compile(std::string(ironman::d3d12::kShineCommon) + kinds[i], "ps_5_0", false);
      impostor_ps_ = Compile(ironman::d3d12::kImpostorPS, "ps_5_0", false);
      const auto settle = Compile(ironman::d3d12::kShineSettleCS, "cs_5_0", false);
      shine_settle_ =
          Compute(shine_root.Get(), settle->GetBufferPointer(), settle->GetBufferSize());
      learn_[0] = Compute(shine_root.Get(), kRaysLearn, sizeof(kRaysLearn));
      learn_[1] = Compute(shine_root.Get(), kRaysLearnMany, sizeof(kRaysLearnMany));
      shine_rays_[0] = Compute(shine_root.Get(), kRaysShine, sizeof(kRaysShine));
      shine_rays_[1] = Compute(shine_root.Get(), kRaysShineMany, sizeof(kRaysShineMany));
      shine_rays_[2] = Compute(shine_root.Get(), kRaysShinePaint, sizeof(kRaysShinePaint));
      shine_rays_[3] =
          Compute(shine_root.Get(), kRaysShinePaintMany, sizeof(kRaysShinePaintMany));

      light_rays_[0] = Compute(shine_root.Get(), kRaysLight, sizeof(kRaysLight));
      light_rays_[1] = Compute(shine_root.Get(), kRaysLightMany, sizeof(kRaysLightMany));
      for (const bool many : {false, true}) {
        const auto smooth =
            Compile(std::string(ironman::d3d12::kLightCommon) + kSurfaceRead + ironman::d3d12::kRaySurface +
                        ironman::d3d12::kLightSmoothCS,
                    "cs_5_0", many);
        light_smooth_[many] =
            Compute(shine_root.Get(), smooth->GetBufferPointer(), smooth->GetBufferSize());
      }

      const auto places = Compile(ironman::d3d12::kModelPlacesCS, "cs_5_0", false);
      places_ = Compute(model_root.Get(), places->GetBufferPointer(), places->GetBufferSize());
      for (const bool many : {false, true}) {
        const auto smooth =
            Compile(std::string(ironman::d3d12::kRayCommon) + kSurfaceRead + ironman::d3d12::kRaySurface +
                        ironman::d3d12::kRaySmoothCS,
                    "cs_5_0", many);
        smooth_[many] = Compute(root.Get(), smooth->GetBufferPointer(), smooth->GetBufferSize());
      }
      const auto smooth_sun =
          Compile(std::string(ironman::d3d12::kRayCommon) + kSurfaceRead + ironman::d3d12::kRaySurface +
                      ironman::d3d12::kSunSmoothCS,
                  "cs_5_0", false);
      smooth_sun_ = Compute(root.Get(), smooth_sun->GetBufferPointer(), smooth_sun->GetBufferSize());
      rays_[0] = Compute(root.Get(), kRaysPlain, sizeof(kRaysPlain));
      rays_[1] = Compute(root.Get(), kRaysMany, sizeof(kRaysMany));
      rays_sun_ = Compute(root.Get(), kRaysSun, sizeof(kRaysSun));
      rays_sun_painted_ = Compute(root.Get(), kRaysSunPaint, sizeof(kRaysSunPaint));
      more_sun_painted_ = Compute(root.Get(), kRaysSunPaintMore, sizeof(kRaysSunPaintMore));
      rays_depth_ = Compute(root.Get(), kRaysDepth, sizeof(kRaysDepth));
      const D3D12_QUERY_HEAP_DESC queries{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kSlots * 8, 0};
      Check(device_->CreateQueryHeap(&queries, IID_PPV_ARGS(&queries_)), "Ray tracing queries");
      aim_root_ = std::move(aim_root);
      shine_root_ = std::move(shine_root);
      model_root_ = std::move(model_root);
      root_ = std::move(root);
    }
    if (apply_ && samples_ == samples && format_ == SceneFormat())
      return;
    const auto vs = Compile(ironman::d3d12::kFullScreenVS, "vs_5_0", false);
    const auto ps = Compile(std::string(ironman::d3d12::kRayCommon) + kSurfaceRead + ironman::d3d12::kRaySurface +
                                ironman::d3d12::kRayApplyPS,
                            "ps_5_0", samples > 1);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = root_.Get();
    p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    p.SampleMask = UINT_MAX;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable = TRUE;
    // The color that is there, times that of the shader. Alpha has the title's glow.
    auto &blend = p.BlendState.RenderTarget[0];
    blend.BlendEnable = TRUE;
    blend.SrcBlend = D3D12_BLEND_ZERO;
    blend.DestBlend = D3D12_BLEND_SRC_COLOR;
    blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
    blend.DestBlendAlpha = D3D12_BLEND_ONE;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask = 7;
    p.NumRenderTargets = 1;
    p.RTVFormats[0] = SceneFormat();
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.SampleDesc.Count = samples;
    ComPtr<ID3D12PipelineState> apply;
    Check(device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&apply)), "Ray tracing apply");
    const auto sun = Compile(
        std::string(ironman::d3d12::kRayCommon) + kSurfaceRead + ironman::d3d12::kSunApplyPS, "ps_5_0", false);
    p.PS = {sun->GetBufferPointer(), sun->GetBufferSize()};
    blend.BlendEnable = FALSE;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALPHA;
    ComPtr<ID3D12PipelineState> apply_sun;
    Check(device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&apply_sun)),
          "Ray tracing apply sun");
    const auto shine = Compile(ironman::d3d12::kShineApplyPS, "ps_5_0", false);
    p.pRootSignature = shine_root_.Get();
    p.PS = {shine->GetBufferPointer(), shine->GetBufferSize()};
    blend.RenderTargetWriteMask = 7;  // Alpha has the title's glow.
    ComPtr<ID3D12PipelineState> apply_shine;
    Check(device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&apply_shine)),
          "Ray tracing apply reflections");
    const auto light = Compile(std::string(ironman::d3d12::kLightCommon) + kSurfaceRead +
                                   ironman::d3d12::kRaySurface + ironman::d3d12::kLightApplyPS,
                               "ps_5_0", samples > 1);
    p.PS = {light->GetBufferPointer(), light->GetBufferSize()};
    ComPtr<ID3D12PipelineState> apply_light;
    Check(device_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&apply_light)),
          "Ray tracing apply light");
    apply_light_ = std::move(apply_light);
    apply_shine_ = std::move(apply_shine);
    apply_ = std::move(apply);
    apply_sun_ = std::move(apply_sun);
    samples_ = samples;
    format_ = SceneFormat();
  }

  ComPtr<ID3D12Resource> WritableBuffer(uint64_t size, D3D12_RESOURCE_STATES state) {
    auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
    auto desc = BufferDesc(size);
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> result;
    Check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                           IID_PPV_ARGS(&result)),
          "Ray tracing buffer");
    return result;
  }
  void Grow(Arena &arena, uint64_t size, D3D12_RESOURCE_STATES state, Frame &f) {
    if (size <= arena.size)
      return;
    const uint64_t bytes = Align(size + size / 2, 1 << 20);
    auto buffer = WritableBuffer(bytes, state);
    if (arena.buffer)
      f.uploads.push_back(std::move(arena.buffer));
    arena.buffer = std::move(buffer);
    arena.size = bytes;
  }
  void MakeImages(uint32_t width, uint32_t height, Frame &f) {
    const bool other = room_width_ != RoomWidth() || room_height_ != RoomHeight();
    if (other)
      for (auto *images : {&images_, &sun_images_, &light_images_})
        for (auto &image : *images)
          if (image)
            f.uploads.push_back(std::move(image));
    if (other && whole_depth_)
      f.uploads.push_back(std::move(whole_depth_));
    if (other)
      for (auto *image : ShineImages())
        if (*image)
          f.uploads.push_back(std::move(*image));
    room_width_ = RoomWidth();
    room_height_ = RoomHeight();
    width_ = width;
    height_ = height;
    const uint32_t half_wide = (room_width_ + 1) / 2, half_high = (room_height_ + 1) / 2;
    if (occlusion_)
      MakePair(images_, half_wide, half_high);
    if (sun_) {
      MakePair(sun_images_, room_width_, room_height_);
      std::array<ComPtr<ID3D12Resource>, 1> whole{whole_depth_};
      MakePair(whole, room_width_, room_height_, DXGI_FORMAT_R32_FLOAT);
      whole_depth_ = whole[0];
      MakeCutouts();
    }
    if (shine_ || light_)
      MakeShine();
    if (light_)
      MakePair(light_images_, half_wide, half_high, kAimFormat);
  }
  std::array<ComPtr<ID3D12Resource> *, 10> ShineImages() {
    return {&mirror_, &mirror_depth_, &aim_, &own_, &tint_, &shiny_depth_, &picture_, &found_,
            &settled_[0], &settled_[1]};
  }
  void MakeSettled(ComPtr<ID3D12Resource> &image) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = room_width_;
    desc.Height = room_height_;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = kSettledFormat;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    Check(MakeTarget(device_.Get(), desc, kRead, nullptr, IID_PPV_ARGS(&image)),
          "Ray tracing image of steady reflections");
  }
  void MakeShine() {
    if (!memory_) {
      memory_ = WritableBuffer(uint64_t(kMemoryEntries) * 8 + kWaterCounts * 4 +
                                   16,  // The mean of the sky, see MeanSky.
                               D3D12_RESOURCE_STATE_COMMON);
      water_before_ = {};
      ++epoch_;
    }
    if (found_)
      return;
    const auto make = [&](DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                          const D3D12_CLEAR_VALUE *clear, ComPtr<ID3D12Resource> &image,
                          uint32_t part = 1) {
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = (room_width_ + part - 1) / part;
      desc.Height = (room_height_ + part - 1) / part;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.SampleDesc.Count = 1;
      desc.Format = format;
      desc.Flags = flags;
      Check(MakeTarget(device_.Get(), desc, kRead, clear, IID_PPV_ARGS(&image)),
            "Ray tracing reflection image");
    };
    D3D12_CLEAR_VALUE clear{};
    clear.Format = kAimFormat;
    make(kAimFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, &clear, aim_);
    clear.Format = kOwnFormat;
    make(kOwnFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, &clear, own_);
    clear.Format = kTintFormat;
    make(kTintFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, &clear, tint_);
    clear.Format = DXGI_FORMAT_D32_FLOAT;
    make(DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, &clear,
         shiny_depth_);
    make(DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, &clear,
         mirror_depth_, 2);
    clear.Format = kMirrorFormat;
    make(kMirrorFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, &clear, mirror_, 2);
    picture_ = SharedPicture(device_.Get(), room_width_, room_height_);
    if (!aim_targets_) {
      D3D12_DESCRIPTOR_HEAP_DESC views{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
      Check(device_->CreateDescriptorHeap(&views, IID_PPV_ARGS(&aim_targets_)),
            "Ray tracing reflection targets");
      views.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
      views.NumDescriptors = 2;
      Check(device_->CreateDescriptorHeap(&views, IID_PPV_ARGS(&aim_depth_)),
            "Ray tracing reflection depth");
    }
    auto target = aim_targets_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(aim_.Get(), nullptr, target);
    target.ptr += target_step_;
    device_->CreateRenderTargetView(own_.Get(), nullptr, target);
    target.ptr += target_step_;
    device_->CreateRenderTargetView(tint_.Get(), nullptr, target);
    target.ptr += target_step_;
    device_->CreateRenderTargetView(mirror_.Get(), nullptr, target);
    D3D12_DEPTH_STENCIL_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_D32_FLOAT;
    view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    auto depth_view = aim_depth_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateDepthStencilView(shiny_depth_.Get(), &view, depth_view);
    depth_view.ptr += depth_step_;
    device_->CreateDepthStencilView(mirror_depth_.Get(), &view, depth_view);
    // The last one, so that all are made again when any of these fail.
    make(kAimFormat, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, nullptr, found_);
  }
  void MakeCutouts() {
    if (cutouts_)
      return;
    const D3D12_DESCRIPTOR_HEAP_DESC views{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1,
                                           D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    Check(device_->CreateDescriptorHeap(&views, IID_PPV_ARGS(&cutouts_view_)),
          "Ray tracing cutout view");
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = kCutoutSize * kCutoutMaps;
    desc.Height = kCutoutSize;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R16_TYPELESS;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = kCutoutFormat;
    const auto heap = Heap(D3D12_HEAP_TYPE_DEFAULT);
    ComPtr<ID3D12Resource> map;
    Check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kRead, &clear,
                                           IID_PPV_ARGS(&map)),
          "Ray tracing cutouts");
    D3D12_DEPTH_STENCIL_VIEW_DESC view{};
    view.Format = kCutoutFormat;
    view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(map.Get(), &view,
                                    cutouts_view_->GetCPUDescriptorHandleForHeapStart());
    cutouts_ = std::move(map);
  }
  template <size_t Count>
  void MakePair(std::array<ComPtr<ID3D12Resource>, Count> &images, uint32_t width, uint32_t height,
                DXGI_FORMAT format = DXGI_FORMAT_R16G16_FLOAT) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    for (auto &image : images)
      if (!image)
        Check(MakeTarget(device_.Get(), desc, kRead, nullptr, IID_PPV_ARGS(&image)),
              "Ray tracing image");
  }
  void MakeSlot(Slot &slot) {
    if (slot.instances)
      return;
    slot.counter =
        Buffer(device_.Get(), 64, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
    slot.times =
        Buffer(device_.Get(), 64 + (kCounts + kWaterCounts) * 4, D3D12_HEAP_TYPE_READBACK,
               D3D12_RESOURCE_STATE_COPY_DEST);
    slot.counts = WritableBuffer(kCounts * 4, D3D12_RESOURCE_STATE_COMMON);
    auto instances =
        Buffer(device_.Get(), kMostModels * sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
               D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    const D3D12_RANGE read{0, 64 + (kCounts + kWaterCounts) * 4}, none{0, 0};
    void *ticks = nullptr, *mapped = nullptr;
    Check(slot.times->Map(0, &read, &ticks), "Ray tracing times");
    Check(instances->Map(0, &none, &mapped), "Ray tracing instances");
    slot.ticks = static_cast<const uint64_t *>(ticks);
    slot.mapped = static_cast<D3D12_RAYTRACING_INSTANCE_DESC *>(mapped);
    auto looks = Buffer(device_.Get(), kMostModels * sizeof(Look), D3D12_HEAP_TYPE_UPLOAD,
                        D3D12_RESOURCE_STATE_GENERIC_READ);
    Check(looks->Map(0, &none, &mapped), "Looks for ray tracing");
    slot.mapped_looks = static_cast<Look *>(mapped);
    slot.looks = std::move(looks);
    slot.instances = std::move(instances);
  }

  static D3D12_RAYTRACING_GEOMETRY_DESC Geometry(D3D12_GPU_VIRTUAL_ADDRESS places,
                                                 uint32_t vertices) {
    D3D12_RAYTRACING_GEOMETRY_DESC geometry{};
    geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geometry.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    geometry.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    geometry.Triangles.VertexCount = vertices;
    geometry.Triangles.VertexBuffer = {places, 12};
    return geometry;
  }
  static Inputs ModelInputs(const D3D12_RAYTRACING_GEOMETRY_DESC &geometry, bool bends) {
    Inputs inputs{};
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    inputs.Flags = bends ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD
                         : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    inputs.NumDescs = 1;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    inputs.pGeometryDescs = &geometry;
    return inputs;
  }
  static Inputs SceneInputs(D3D12_GPU_VIRTUAL_ADDRESS instances, uint32_t count) {
    Inputs inputs{};
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    inputs.NumDescs = count;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    inputs.InstanceDescs = instances;
    return inputs;
  }

  void PlanBuilds(const std::vector<Model> &models, uint32_t slot_index, uint64_t frame, Frame &f,
                  Plan &plan) {
    Slot &slot = slots_[slot_index];
    MakeSlot(slot);
    if (!normals_)
      normals_ = WritableBuffer((uint64_t(kKeptNormals) + kMostVertices / 3) * 4,
                                D3D12_RESOURCE_STATE_COMMON);
    plan.slot = slot_index;
    // What was not in view for a while. `f` ends after all frames that used it.
    if (frame % 64 == 0)
      std::erase_if(kept_, [&](auto &entry) {
        if (entry.second.last_frame + kKeptFrames > frame)
          return false;
        kept_bytes_ -= entry.second.bytes;
        free_normals_.Give(entry.second.normals, entry.second.triangles);
        f.uploads.push_back(std::move(entry.second.structure));
        return true;
      });

    // Where the structure of each shape is. The bent ones get their place after the loop,
    // when it is known how much memory they need.
    struct Place {
      D3D12_GPU_VIRTUAL_ADDRESS structure = 0;
      uint32_t normals = UINT32_MAX;
    };
    std::unordered_map<uint64_t, Place> now;
    std::vector<std::pair<size_t, uint64_t>> bent;
    uint64_t scratch = 0, structures = 0;
    uint32_t made = 0;
    for (const Model &model : models) {
      if (now.contains(model.shape))
        continue;
      if (const auto found = kept_.find(model.shape); found != kept_.end()) {
        found->second.last_frame = frame;
        now[model.shape] = {found->second.structure->GetGPUVirtualAddress(),
                            found->second.normals};
        continue;
      }
      if (!model.stream || plan.vertices + model.vertices > kMostVertices ||
          (!model.bends && made >= kMostNewModels))
        continue;
      const auto geometry = Geometry(0, model.vertices);
      const auto inputs = ModelInputs(geometry, model.bends);
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
      device_->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
      if (!info.ResultDataMaxSizeInBytes)
        continue;
      // What has holes is only of use with these.
      if (model.holed && model.look.at == UINT32_MAX)
        continue;
      Build build{&model, scratch, 0, plan.vertices, kKeptNormals + plan.vertices / 3};
      scratch += Align(info.ScratchDataSizeInBytes, kStructureAlign);
      plan.vertices += model.vertices;
      if (model.bends) {
        bent.emplace_back(plan.builds.size(), structures);
        structures += Align(info.ResultDataMaxSizeInBytes, kStructureAlign);
      } else {
        Kept kept;
        kept.structure = WritableBuffer(info.ResultDataMaxSizeInBytes, kStructure);
        kept.bytes = info.ResultDataMaxSizeInBytes;
        kept.last_frame = kept.built_frame = frame;
        build.structure = kept.structure->GetGPUVirtualAddress();
        kept.triangles = model.vertices / 3;
        build.normals = kept.normals = free_normals_.Take(kept.triangles);
        kept_bytes_ += kept.bytes;
        kept_.emplace(model.shape, std::move(kept));
        ++made;
      }
      now[model.shape] = {build.structure, build.normals};
      plan.builds.push_back(build);
    }
    totals_.built += made;
    totals_.bent += uint32_t(bent.size());
    Grow(slot.structures, structures, kStructure, f);
    for (const auto &[index, offset] : bent) {
      Build &build = plan.builds[index];
      build.structure = slot.structures.buffer->GetGPUVirtualAddress() + offset;
      now[build.model->shape].structure = build.structure;
    }

    slot.models.clear();
    for (const Model &model : models) {
      const auto found = now.find(model.shape);
      if (found == now.end() || plan.instances == kMostModels ||
          (model.holed && model.look.at == UINT32_MAX)) {
        totals_.missing += !model.holed;
        continue;
      }
      D3D12_RAYTRACING_INSTANCE_DESC instance{};
      std::memcpy(instance.Transform, model.place.data(), sizeof(instance.Transform));
      instance.InstanceMask = model.grass   ? kGrassMask
                              : model.holed ? kHoledMask
                              : model.moves ? kMovingMask
                                            : kStillMask;
      instance.InstanceID = plan.instances;
      slot.models.emplace_back(model.vs, model.bends);
      // For the shaders: 1 is for the ground, 2 for what moves.
      instance.InstanceContributionToHitGroupIndex = UINT(model.ground) | UINT(model.moves) << 1;
      instance.Flags = !model.ground ? D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE
                       : model.turned != other_side_
                           ? D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_FRONT_COUNTERCLOCKWISE
                           : D3D12_RAYTRACING_INSTANCE_FLAG_NONE;
      if (model.holed)
        instance.Flags |= D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE;
      instance.AccelerationStructure = found->second.structure;
      Look look = model.look;
      look.normals = found->second.normals;
      slot.mapped_looks[plan.instances] = look;
      totals_.moving += model.moves;
      slot.mapped[plan.instances++] = instance;
    }
    totals_.models += plan.instances;

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
    const auto inputs = SceneInputs(slot.instances->GetGPUVirtualAddress(), plan.instances);
    device_->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
    plan.scene_scratch = scratch;
    scratch += info.ScratchDataSizeInBytes;
    Grow(slot.scene, info.ResultDataMaxSizeInBytes, kStructure, f);
    plan.scene = slot.scene.buffer->GetGPUVirtualAddress();
    Grow(slot.scratch, scratch, D3D12_RESOURCE_STATE_COMMON, f);
    Grow(slot.stream, uint64_t(plan.vertices) * 16, D3D12_RESOURCE_STATE_COMMON, f);
    Grow(slot.places, uint64_t(plan.vertices) * 12, D3D12_RESOURCE_STATE_COMMON, f);
  }

  template <class Bind>
  void RecordPlaces(ID3D12GraphicsCommandList4 *list, Slot &slot, const Plan &plan,
                    ID3D12RootSignature *stream_root, ID3D12Resource *zero_buffer, uint64_t zeros,
                    Bind &&bind) {
    auto *counter = slot.counter.Get(), *stream = slot.stream.buffer.Get(),
         *places = slot.places.buffer.Get();
    // How much the stream has is counted by the GPU, from zero.
    Barrier(list, counter, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyBufferRegion(counter, 0, zero_buffer, zeros, 64);
    Barrier(list, counter, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT);
    Barrier(list, stream, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_STREAM_OUT);
    list->SetGraphicsRootSignature(stream_root);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D12_STREAM_OUTPUT_BUFFER_VIEW view{stream->GetGPUVirtualAddress(),
                                               uint64_t(plan.vertices) * 16,
                                               counter->GetGPUVirtualAddress()};
    list->SOSetTargets(0, 1, &view);
    for (const Build &build : plan.builds) {
      list->SetPipelineState(build.model->stream);
      bind(*build.model);
      list->DrawIndexedInstanced(build.model->vertices, 1, 0, 0, 0);
    }
    list->SOSetTargets(0, 1, nullptr);
    Barrier(list, counter, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COMMON);
    Barrier(list, stream, D3D12_RESOURCE_STATE_STREAM_OUT,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Barrier(list, places, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    Barrier(list, normals_.Get(), D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    list->SetComputeRootSignature(model_root_.Get());
    list->SetPipelineState(places_.Get());
    list->SetComputeRootShaderResourceView(1, stream->GetGPUVirtualAddress());
    list->SetComputeRootUnorderedAccessView(2, places->GetGPUVirtualAddress());
    list->SetComputeRootUnorderedAccessView(3, normals_->GetGPUVirtualAddress());
    for (const Build &build : plan.builds) {
      ModelConstants constants{};
      std::ranges::copy(build.model->to_model, constants.to_model);
      constants.first = build.first;
      constants.count = build.model->vertices;
      constants.normals = build.normals;
      list->SetComputeRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
      list->Dispatch((build.model->vertices + 63) / 64, 1, 1);
    }
    Barrier(list, stream, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_COMMON);
    Barrier(list, places, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Barrier(list, normals_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_COMMON);
  }
  static void WaitForWrites(ID3D12GraphicsCommandList4 *list) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    list->ResourceBarrier(1, &barrier);
  }
  void RecordBuilds(ID3D12GraphicsCommandList4 *list, Slot &slot, const Plan &plan) {
    const auto places = slot.places.buffer->GetGPUVirtualAddress(),
               scratch = slot.scratch.buffer->GetGPUVirtualAddress();
    for (const Build &build : plan.builds) {
      const auto geometry = Geometry(places + uint64_t(build.first) * 12, build.model->vertices);
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
      desc.Inputs = ModelInputs(geometry, build.model->bends);
      desc.DestAccelerationStructureData = build.structure;
      desc.ScratchAccelerationStructureData = scratch + build.scratch;
      list->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
    }
    WaitForWrites(list);
    Barrier(list, slot.places.buffer.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_COMMON);
  }
  void RecordScene(ID3D12GraphicsCommandList4 *list, Slot &slot, const Plan &plan) {
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
    desc.Inputs = SceneInputs(slot.instances->GetGPUVirtualAddress(), plan.instances);
    desc.DestAccelerationStructureData = plan.scene;
    desc.ScratchAccelerationStructureData =
        slot.scratch.buffer->GetGPUVirtualAddress() + plan.scene_scratch;
    list->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
    WaitForWrites(list);
  }

  // For shine_root_: t1 to t8 and u0.
  using Images = std::array<std::pair<ID3D12Resource *, DXGI_FORMAT>, 8>;
  D3D12_GPU_DESCRIPTOR_HANDLE EightTable(Frame &f, uint32_t &view_index, const Images &images,
                                         uint32_t depth_samples, ID3D12Resource *written,
                                         DXGI_FORMAT written_format = kAimFormat) {
    if (view_index + 9 > FrameDescriptorCount)
      throw std::runtime_error("Ray tracing descriptor capacity");
    auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
    auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(view_index) * view_step_;
    gpu.ptr += UINT64(view_index) * view_step_;
    view_index += 9;
    for (size_t i = 0; i < images.size(); ++i) {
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
    view.Format = written_format;
    view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    device_->CreateUnorderedAccessView(written, nullptr, &view, cpu);
    return gpu;
  }
  // `last` is t5. `settled`, if any, takes the place of the mirror image in t7.
  D3D12_GPU_DESCRIPTOR_HANDLE ShineTable(Frame &f, uint32_t &view_index, ID3D12Resource *depth,
                                         uint32_t depth_samples, ID3D12Resource *last,
                                         DXGI_FORMAT last_format, ID3D12Resource *written,
                                         ID3D12Resource *settled = nullptr,
                                         DXGI_FORMAT written_format = kAimFormat) {
    return EightTable(f, view_index,
                      {{{depth, kDepthFormat},
                        {picture_.Get(), SceneFormat()},
                        {aim_.Get(), kAimFormat},
                        {own_.Get(), kOwnFormat},
                        {last, last_format},
                        {tint_.Get(), kTintFormat},
                        {settled ? settled : mirror_.Get(), settled ? kSettledFormat : kMirrorFormat},
                        {mirror_depth_.Get(), DXGI_FORMAT_R32_FLOAT}}},
                      depth_samples, written, written_format);
  }
  D3D12_GPU_DESCRIPTOR_HANDLE LightTable(Frame &f, uint32_t &view_index, ID3D12Resource *depth,
                                         uint32_t depth_samples, ID3D12Resource *change,
                                         ID3D12Resource *sun, ID3D12Resource *written) {
    constexpr std::pair<ID3D12Resource *, DXGI_FORMAT> kNone{nullptr, kAimFormat};
    return EightTable(f, view_index,
                      {{{depth, kDepthFormat},
                        {picture_.Get(), SceneFormat()},
                        {change, kAimFormat},
                        {sun, DXGI_FORMAT_R16G16_FLOAT},
                        {surfaces_, Surfaces::kFormat},
                        kNone, kNone, kNone}},
                      depth_samples, written);
  }
  D3D12_GPU_DESCRIPTOR_HANDLE Table(Frame &f, uint32_t &view_index, ID3D12Resource *depth,
                                    DXGI_FORMAT depth_format, uint32_t depth_samples,
                                    ID3D12Resource *from, ID3D12Resource *to,
                                    DXGI_FORMAT from_format = DXGI_FORMAT_R16G16_FLOAT,
                                    DXGI_FORMAT to_format = DXGI_FORMAT_R16G16_FLOAT,
                                    ID3D12Resource *first_ray = nullptr) {
    if (view_index + 5 > FrameDescriptorCount)
      throw std::runtime_error("Ray tracing descriptor capacity");
    auto cpu = f.views->GetCPUDescriptorHandleForHeapStart();
    auto gpu = f.views->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(view_index) * view_step_;
    gpu.ptr += UINT64(view_index) * view_step_;
    view_index += 5;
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
    view.Format = from_format;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D = {};
    view.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(from, &view, cpu);
    cpu.ptr += view_step_;
    view.Format = Surfaces::kFormat;
    device_->CreateShaderResourceView(surfaces_, &view, cpu);
    cpu.ptr += view_step_;
    D3D12_UNORDERED_ACCESS_VIEW_DESC written{};
    written.Format = to_format;
    written.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    device_->CreateUnorderedAccessView(to, nullptr, &written, cpu);
    cpu.ptr += view_step_;
    view.Format = DXGI_FORMAT_R16G16_FLOAT;
    device_->CreateShaderResourceView(first_ray, &view, cpu);
    return gpu;
  }
};
