// SPDX-License-Identifier: GPL-3.0-only
// What suits, metal and water reflect, in two passes, see ray_tracing.h.
// With LEARN: keeps the light of what the picture shows in a memory that goes by place, so that
// it is still known when it is out of view. Without: a ray from each shiny pixel to what it
// reflects. The light of that is taken from the picture, or else from the memory.
cbuffer ShineSettings : register(b0) {
  row_major float4x4 to_place;  // From a pixel and its depth to the world, from the camera.
  row_major float4x4 to_pixel;  // And back.
  uint2 full_size;
  uint2 learn_size;
  float3 eye;       // Where the camera is in the world.
  uint frame;
  float3 exposure;  // The picture has the square roots of light times this.
  uint epoch;       // Another one has nothing to do with what was learned before.
  float less;       // Water has things only this part as far below it as they are above it.
  float water_at;   // How high the water is, from the camera.
  uint mirrored;    // Whether there is a picture of what moves, as water has it.
  uint unused;
};
RaytracingAccelerationStructure world : register(t0);
Texture2D<float4> picture : register(t2);
Texture2D<float4> aim : register(t3);     // The way of the reflection, and how strong it is.
Texture2D<float4> own : register(t4);     // What the title has made of it.
Texture2D<float> shiny_depth : register(t5);
Texture2D<float4> tint : register(t6);    // Its alpha is how blurred the reflection is.
Texture2D<float4> mirror : register(t7);  // That picture, of half size, and its depths.
Texture2D<float> mirror_depth : register(t8);
RWTexture2D<float4> result : register(u0);
RWStructuredBuffer<uint2> memory : register(u1);
#ifdef MANY_SAMPLES
Texture2DMS<float> depth : register(t1);
float DepthAt(int2 pixel) {
  return depth.Load(clamp(pixel, int2(0, 0), int2(full_size) - 1), 0);
}
#else
Texture2D<float> depth : register(t1);
float DepthAt(int2 pixel) {
  return depth.Load(int3(clamp(pixel, int2(0, 0), int2(full_size) - 1), 0));
}
#endif

static const uint kEntries = 1u << 20;  // As kMemoryEntries. Two more count what water finds.
static const float kSmall = 0.5, kLarge = 4, kSky = 12;
static const float kHuge = 32;  // Only for what is not known better.
static const float kFar = 300, kWaterFar = 1200;
static const uint kStill = 1, kMoving = 2;  // As kStillMask and kMovingMask.

float3 PlaceOf(int2 pixel, float z) {
  float4 place = mul(float4(float2(pixel) + 0.5, z, 1), to_place);
  return place.xyz / place.w;
}
float3 LightOf(int2 pixel) {
  float3 color = picture.Load(int3(pixel, 0)).rgb / max(exposure, 0.001);
  return color * color;
}
uint Stir(uint h) {
  h ^= h >> 16;
  h *= 0x7feb352d;
  h ^= h >> 15;
  h *= 0x846ca68b;
  return h ^ h >> 16;
}
uint Spot(int3 cell, uint kind) {
  return Stir(uint(cell.x) + Stir(uint(cell.y) + Stir(uint(cell.z) + Stir(epoch * 4 + kind))));
}
uint NameOf(uint spot) { return max(Stir(spot ^ 0x9e3779b9), 1); }
// `chance` is from 0 to 1, so that the mean is right in spite of the rounding. The two bits that
// are left tell how much has gone into it.
uint Pack(float3 light, float chance, uint stage) {
  uint3 part = uint3(min(saturate(sqrt(light) * 0.5) * 1023 + chance, 1023));
  return part.x | part.y << 10 | part.z << 20 | stage << 30;
}
float3 Unpack(uint packed) {
  float3 root = float3(uint3(packed, packed >> 10, packed >> 20) & 1023) * (2.0 / 1023);
  return root * root;
}

bool Recall(int3 cell, uint kind, out float3 light) {
  uint spot = Spot(cell, kind), name = NameOf(spot);
  light = float3(0, 0, 0);
  for (uint i = 0; i < 4; ++i) {
    uint2 entry = memory[(spot + i) & (kEntries - 1)];
    if (entry.x == name) {
      light = Unpack(entry.y);
      return true;
    }
  }
  return false;
}
// The mean of the sky, and 1 if it is known. It is the same wherever the camera looks, so that
// large parts of water, which show next to no detail of it, do not change with that.
float4 MeanSky() {
  uint2 first = memory[kEntries + 2], second = memory[kEntries + 3];
  return asfloat(uint4(first, second));
}

#ifdef LEARN
// Hundreds of pixels can go into one cell at once, so each may only change it a little. It would
// be another color in each frame otherwise.
void Learn(int3 cell, uint kind, float3 light, uint chance) {
  static const float kShare[4] = {0.5, 0.2, 0.07, 0.025};
  static const uint kNext[4] = {2, 5, 16, 1};  // How many it takes, in the mean.
  uint stage = 0;
  uint spot = Spot(cell, kind), name = NameOf(spot);
  uint at = (spot + (frame & 3)) & (kEntries - 1);  // Where none is free.
  for (uint i = 0; i < 4; ++i) {
    uint here = (spot + i) & (kEntries - 1);
    uint2 entry = memory[here];
    if (entry.x == name) {
      stage = entry.y >> 30;
      light = lerp(Unpack(entry.y), light, kShare[stage]);
      if (stage < 3 && (chance >> 8) % kNext[stage] == 0)
        ++stage;
      at = here;
      break;
    }
    if (entry.x == 0) {
      at = here;
      break;
    }
  }
  memory[at] = uint2(name, Pack(light, float(chance & 0xff) / 256, stage));
}

// Of the same places in the sky each time, those that are known.
void LearnMeanSky() {
  float4 sum = float4(0, 0, 0, 0);
  [loop] for (uint i = 0; i < 48; ++i) {
    float up = 0.15 + 0.7 * (float(i) + 0.5) / 48, turn = 2.3999632 * float(i);
    float flat_part = sqrt(1 - up * up);
    float3 light;
    if (Recall(int3(floor(float3(flat_part * cos(turn), up, flat_part * sin(turn)) * kSky)), 2,
               light))
      sum += float4(light, 1);
  }
  if (sum.w < 1)
    return;
  float4 before = MeanSky();
  float3 mean = before.w > 0 ? lerp(before.rgb, sum.rgb / sum.w, 0.01) : sum.rgb / sum.w;
  memory[kEntries + 2] = asuint(mean.rg);
  memory[kEntries + 3] = uint2(asuint(mean.b), asuint(1.0));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= learn_size))
    return;
  if (all(id.xy == 0))
    LearnMeanSky();
  uint chance = Stir(id.x + Stir(id.y + Stir(frame)));
  float2 part = float2(chance & 0xffff, chance >> 16) / 65536;
  int2 pixel = min(int2((float2(id.xy) + part) * float2(full_size) / float2(learn_size)),
                   int2(full_size) - 1);
  float3 light = LightOf(pixel);
  float z = DepthAt(pixel);
  if (z <= 0) {
    float3 along = normalize(PlaceOf(pixel, 0.5));
    Learn(int3(floor(along * kSky)), 2, light, Stir(chance));
    return;
  }
  float3 place = PlaceOf(pixel, z);
  float away = length(place);
  if (away > kWaterFar)
    return;
  // Not what moves: it will be somewhere else.
  RayDesc ray;
  ray.Origin = float3(0, 0, 0);
  ray.Direction = place / away;
  ray.TMin = max(away * 0.97 - 0.05, 0);
  ray.TMax = away * 1.03 + 0.05;
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
           RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, kMoving, ray);
  query.Proceed();
  if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    return;
  // From further away, each pixel would be in another small cell, and there is no memory for all.
  if (away < 120)
    Learn(int3(floor((eye + place) / kSmall)), 0, light, Stir(chance));
  if (away < 500)
    Learn(int3(floor((eye + place) / kLarge)), 1, light, Stir(chance + 1));
  Learn(int3(floor((eye + place) / kHuge)), 3, light, Stir(chance + 2));
}
#else
// The mean of the eight cells around a place, of those that are known, and how much that is.
float4 Around(float3 place, uint kind) {
  float3 low = floor(place - 0.5), part = place - 0.5 - low;
  float4 sum = float4(0, 0, 0, 0);
  for (uint i = 0; i < 8; ++i) {
    uint3 corner = uint3(i & 1, i >> 1 & 1, i >> 2);
    float3 share = lerp(1 - part, part, float3(corner));
    float weight = share.x * share.y * share.z;
    float3 light;
    if (Recall(int3(low) + int3(corner), kind, light))
      sum += float4(light, 1) * weight;
  }
  return float4(sum.rgb / max(sum.w, 1e-4), sum.w);
}
// The light that the picture has for a place, and how far that can be used: not where something
// else is in front of it, and less at the edges.
float4 InPicture(float3 place, bool sky) {
  float4 on_screen = mul(float4(place, 1), to_pixel);
  if (on_screen.w <= 0)
    return float4(0, 0, 0, 0);
  float3 at = on_screen.xyz / on_screen.w;
  float2 edge = min(at.xy, float2(full_size) - at.xy) / (0.06 * float(full_size.y));
  float inside = saturate(min(edge.x, edge.y));
  if (inside <= 0)
    return float4(0, 0, 0, 0);
  int2 pixel = int2(at.xy);
  float z = DepthAt(pixel);
  if (sky ? z > 0 : abs(z - at.z) > 0.03 * at.z)
    return float4(0, 0, 0, 0);
  return float4(LightOf(pixel), inside);
}

// The light of something where a ray hits a side of it that the picture does not have, as what
// water has of a helicopter above it. What the picture has of the same thing at that spot is
// close to it. Otherwise it is only a dark shape.
float3 HiddenLight(float3 place, bool moves) {
  float4 on_screen = mul(float4(place, 1), to_pixel);
  if (on_screen.w > 0) {
    float3 at = on_screen.xyz / on_screen.w;
    int2 pixel = int2(floor(at.xy));
    if (all(pixel >= 0) && all(pixel < int2(full_size))) {
      float z = DepthAt(pixel);
      if (z > 0) {
        float3 there = PlaceOf(pixel, z);
        float apart = length(there - place), away = length(there);
        if (apart < 4 + 0.03 * away)
          return LightOf(pixel);
        if (moves && apart < 40) {
          // Vehicles are larger. Whether it is one that is there, and not what is behind it.
          RayDesc ray;
          ray.Origin = float3(0, 0, 0);
          ray.Direction = there / away;
          ray.TMin = max(away * 0.97 - 0.3, 0);
          ray.TMax = away * 1.03 + 0.3;
          RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
                   RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> same;
          same.TraceRayInline(world, RAY_FLAG_NONE, kMoving, ray);
          same.Proceed();
          if (same.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
            return LightOf(pixel);
        }
      }
    }
  }
  float3 dim = MeanSky().rgb * 0.2;
  if (moves)
    return dim;
  float4 near_it = Around((eye + place) / kHuge, 3);
  return lerp(dim, near_it.rgb, saturate(near_it.w * 4));
}

// What moves, from the side that water has of it, see ray_tracing.h. Gives 1 in w if it is there.
float4 MirrorLight(float3 place) {
  if (!mirrored)
    return float4(0, 0, 0, 0);
  place.y = water_at - less * (place.y - water_at);
  float4 on_screen = mul(float4(place, 1), to_pixel);
  if (on_screen.w <= 0)
    return float4(0, 0, 0, 0);
  int2 middle = int2(floor(on_screen.xy / on_screen.w * 0.5));
  int2 size = int2(full_size + 1) / 2;
  // At its edge the ray can be just beside it.
  static const int2 kBeside[5] = {int2(0, 0), int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
  for (uint i = 0; i < 5; ++i) {
    int2 pixel = middle + kBeside[i];
    if (all(pixel >= 0) && all(pixel < size) && mirror_depth.Load(int3(pixel, 0)) > 0) {
      float3 color = mirror.Load(int3(pixel, 0)).rgb / max(exposure, 0.001);
      return float4(color * color, 1);
    }
  }
  return float4(0, 0, 0, 0);
}

// How far the reflections of the pixels beside this one go apart, for each unit of distance.
float SpreadOf(int2 pixel, float3 along) {
  float most = 0;
  static const int2 kBeside[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
  for (uint i = 0; i < 4; ++i) {
    float4 other = aim.Load(int3(clamp(pixel + kBeside[i], int2(0, 0), int2(full_size) - 1), 0));
    if (other.w > 0)
      most += 0.25 * length(normalize(other.xyz) - along);
  }
  return most;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  int2 pixel = int2(id.xy);
  float4 way = aim.Load(int3(pixel, 0));
  float z = shiny_depth.Load(int3(pixel, 0));
  // What is in front of it hides it.
  if (way.w <= 0.002 || z <= 0 || z < DepthAt(pixel) * 0.98) {
    result[id.xy] = float4(0, 0, 0, 0);
    return;
  }
  float blur = tint.Load(int3(pixel, 0)).a;
  bool water = blur > 0.98;
  if (water)
    blur = 0;
  float3 place = PlaceOf(pixel, z);
  float away = length(place);
  RayDesc ray;
  ray.Origin = float3(0, 0, 0);
  ray.Direction = place / away;
  // Without the rounding that depth has, as in ray_tracing.hlsl.
  ray.TMin = max(away * 0.98 - 0.05, 0);
  ray.TMax = away * 1.02 + 0.05;
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> exact;
  exact.TraceRayInline(world, RAY_FLAG_NONE, kStill | kMoving, ray);
  exact.Proceed();
  if (!water && exact.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    away = exact.CommittedRayT();
  float3 seen = ray.Direction, along = normalize(way.xyz);
  float3 between = along - seen;
  ray.Origin = seen * away + between / max(length(between), 1e-3) * (0.03 + 0.002 * away);
  ray.Direction = along;
  ray.TMin = 0.02;
  ray.TMax = water ? kWaterFar : kFar;
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, kStill, ray);
  query.Proceed();
  bool solid = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
  float distance = solid ? query.CommittedRayT() : ray.TMax;
  // A suit does not reflect itself: its triangles are too coarse for its bent normals. What is
  // on water or beside it is never a part of it.
  ray.TMin = water ? 0.02 : 3;
  ray.TMax = max(distance, ray.TMin);
  if (water) {
    // A true mirror image is as far below the water as the thing is above it, so from above, one
    // of a figure would be tiny. There it is as if all were less high: a steeper ray does that.
    // What stands in the way of this other ray counts too.
    ray.Direction = normalize(float3(along.x, along.y / less, along.z));
    ray.TMax = kWaterFar;
  }
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> moving;
  moving.TraceRayInline(world, RAY_FLAG_NONE, water ? kStill | kMoving : kMoving, ray);
  moving.Proceed();
  bool moves = moving.CommittedStatus() == COMMITTED_TRIANGLE_HIT &&
               (moving.CommittedInstanceContributionToHitGroupIndex() & 2);
  float4 figure = float4(0, 0, 0, 0);
  // For the log, see kWaterCounts.
  if (water && all((id.xy & 7) == 0)) {
    uint old;
    InterlockedAdd(memory[kEntries].x, 1, old);
    if (solid)
      InterlockedAdd(memory[kEntries].y, 1, old);
    if (moves)
      InterlockedAdd(memory[kEntries + 1].x, 1, old);
    memory[kEntries + 1].y = asuint(eye.y + seen.y * away);  // How high the water is.
  }
  if (moves) {
    float3 hit = ray.Origin + ray.Direction * moving.CommittedRayT();
    if (water)
      figure = MirrorLight(hit);
    if (figure.w <= 0)
      figure = float4(HiddenLight(hit, true), 1);
  }

  float4 known, now;
  // Bent normals can send a ray into the surface that it comes from.
  if (solid && !water && distance < 0.1 + 0.004 * away) {
    result[id.xy] = float4(0, 0, 0, 0);
    return;
  }
  if (solid) {
    float3 hit = ray.Origin + along * distance;
    // A suit is round, so one pixel of it can show a lot of what is around it. A single point
    // of that would be another one with each small move, so it takes the mean of a cell then.
    float wide_by = (SpreadOf(pixel, along) + blur * 0.5) * distance;
    now = InPicture(hit, false);
    known = Around((eye + hit) / kSmall, 0);
    float4 wide = Around((eye + hit) / kLarge, 1);
    float sure = saturate(known.w * 4);
    if (wide.w > 0.1)
      sure *= saturate(1.5 - wide_by / 2);
    known = float4(lerp(wide.rgb, known.rgb, sure), max(sure, saturate(wide.w * 4)));
    now.w *= max(saturate(1.5 - wide_by / 0.2), 1 - known.w);
    // The sky would show through what is not known otherwise.
    if (water && known.w < 1)
      known = float4(lerp(HiddenLight(hit, false), known.rgb, known.w), 1);
  } else {
    now = InPicture(ray.Origin + along * 5000, true);
    // Below, something is missing. Only the title's own reflection is left for that.
    known = Around(along * kSky, 2);
    known.w = saturate(known.w * (water ? 1 : 4)) * (water ? 1 : saturate(along.y * 8));
    // The camera seldom looks up, so the sky above is mostly not known, and what is known would
    // be patches of other colors in the water. So for that it is the mean everywhere.
    float4 mean = MeanSky();
    if (water && mean.w > 0) {
      float high = smoothstep(0.15, 0.5, along.y);
      known = float4(lerp(mean.rgb, known.rgb, smoothstep(0, 1, known.w) * (1 - high)), 1);
      now.w *= 1 - high;
    }
  }
  now = lerp(now, float4(figure.rgb, 1), figure.w);
  float sure = now.w + known.w * (1 - now.w);
  float3 light = (now.rgb * now.w + known.rgb * known.w * (1 - now.w)) / max(sure, 1e-4);
  if (water) {
    // It is stronger than that of the title, so all of it has to be new. Where nothing is known,
    // that is the color that the title has for the sky.
    float share = max((length(way.xyz) - 1) * way.w, 0.005);
    light = lerp(own.Load(int3(pixel, 0)).rgb / share, light, sure);
    sure = 1;
  }
  result[id.xy] = float4(min(light, 4), sure);
}
#endif
