// SPDX-License-Identifier: GPL-3.0-only
// The lights of lamps.h with rays, in four passes, each with a define of its own:
// DIRECT: what comes to a pixel straight from the lights. Each has a size, so its shadows are
// sharp close to what makes them and soft further away. Where more lights reach a pixel than it
// has rays, it picks some by chance, the strong ones more often, so that the mean is right.
// BOUNCE: what comes from the lights by way of something else, for each second pixel.
// SMOOTH: the mean of what BOUNCE found on the same surface, further and closer in turn.
// Without any: the mean of what DIRECT found, and the other light on top.
// Sixteen pixels in a square share the directions, the same ones in each frame. So the mean of
// them has little grain, and nothing has to be kept from the frame before.
#define LAMPS_AT b0
#include "lamp_list.hlsli"
#define to_place lamp_frame.its_to_place
#define full_size lamp_frame.its_full_size
#define half_size lamp_frame.its_half_size
#define eye lamp_frame.its_eye
#define epoch lamp_frame.its_epoch
cbuffer PassSettings : register(b1) {
  int shift;
  uint apart;
};
RaytracingAccelerationStructure world : register(t0);
RWTexture2D<float3> result : register(u0);
Texture2D<float3> found : register(t4);   // Of the pass before,
Texture2D<float3> bounce : register(t6);  // and the other light for the last one.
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
#define SURFACE_AT t5
#include "surface_read.hlsli"
#include "lamp_light.hlsli"
#include "ray_places.hlsli"
#include "ray_memory.hlsli"

static const uint kOrder[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
float Most(float3 color) { return max(color.r, max(color.g, color.b)); }
// Whether nothing is between a place and a light. `spot` is from 0 to 15: where on the light.
bool Reaches(float3 from, float3 to_light, Lamp lamp, uint spot, float least) {
  float off = length(to_light);
  float3 way = to_light / max(off, 1e-4);
  float3 side = normalize(abs(way.z) < 0.9 ? cross(way, float3(0, 0, 1))
                                           : cross(way, float3(1, 0, 0)));
  float turn = 2.3999632 * float(spot), out_by = lamp.size * sqrt((float(spot) + 0.5) / 16);
  float3 aim = to_light + side * (cos(turn) * out_by) + cross(way, side) * (sin(turn) * out_by);
  RayDesc ray;
  ray.Origin = from;
  float far_end = length(aim);
  ray.Direction = aim / max(far_end, 1e-4);
  ray.TMin = least;
  ray.TMax = far_end - lamp.inside;
  if (ray.TMax <= ray.TMin + 0.05)
    return true;
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
           RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, kStill | kMoving, ray);
  query.Proceed();
  return query.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

#if defined(DIRECT)
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  result[id.xy] = float3(0, 0, 0);
  int2 pixel = int2(id.xy);
  float z = DepthAt(pixel);
  if (z <= 0)
    return;
  float3 place = PlaceOf(pixel, z);
  static const uint kNear = 24;
  uint which[kNear];
  float3 lights[kNear];
  uint close = 0;
  Surface own = (Surface)0;
  float total = 0;
  float3 sum = float3(0, 0, 0);
  for (uint i = 0; i < lamp_frame.count; ++i) {
    float3 to_light;
    float3 light = LightFrom(lamps[i], place, to_light);
    if (Most(light) <= 0.001)
      continue;
    if (own.kind == 0) {
      own = SurfaceAt(pixel, place);
      own.kind = max(own.kind, 1);
    }
    light *= Facing(own.normal, to_light);
    if (Most(light) <= 0.001)
      continue;
    if (close == kNear) {  // The weakest of a crowd. Half of these count as in the shade.
      sum += light * 0.5;
      continue;
    }
    which[close] = i;
    lights[close] = light;
    total += Most(light);
    ++close;
  }
  if (close == 0) {
    result[id.xy] = sum;
    return;
  }
  uint order = kOrder[(id.y & 3) * 4 + (id.x & 3)];
  float3 from = place + own.flat_normal * (0.03 + 0.006 * length(place));
  bool all_of_them = close <= lamp_frame.shadow_rays;
  uint rays = all_of_them ? close : lamp_frame.shadow_rays;
  for (uint r = 0; r < rays; ++r) {
    uint pick = r;
    float3 light;
    if (all_of_them) {
      light = lights[r];
    } else {
      float left = (float(r) + (float(order) + 0.5) / 16) / float(rays) * total;
      pick = 0;
      while (pick + 1 < close && left >= Most(lights[pick])) {
        left -= Most(lights[pick]);
        ++pick;
      }
      light = lights[pick] * (total / (Most(lights[pick]) * float(rays)));
    }
    Lamp lamp = lamps[which[pick]];
    float3 to_light;
    LightFrom(lamp, place, to_light);
    to_light += place - from;
    float least = StepOver(own, to_light / max(length(to_light), 1e-4), pixel, z);
    if (Reaches(from, to_light, lamp, (order * 7 + r * 5) & 15, least))
      sum += light;
  }
  result[id.xy] = sum;
}

#elif defined(BOUNCE)
static const float kReach = 14;
// The part of the light that something gives back, as kApplyPS in lamps.h has it.
float3 ColorOf(float3 light) {
  float3 open = (lamp_frame.ground.rgb + lamp_frame.sky.rgb) * 0.5;
  const float little = 0.03;
  float3 shaded = (light + 0.25 * little) / (open + little);
  float3 sunny = (light + 0.25 * little) / (open + lamp_frame.sunlight.rgb * 0.5 + little);
  return min(lerp(shaded, sunny, smoothstep(0.45, 1.1, Most(shaded))), 0.85);
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  result[id.xy] = float3(0, 0, 0);
  int2 pixel = FullPixel(int2(id.xy));
  float z = DepthAt(pixel);
  if (z <= 0)
    return;
  float3 place = PlaceOf(pixel, z);
  static const uint kNear = 16;
  uint which[kNear];
  uint close = 0;
  for (uint i = 0; i < lamp_frame.count && close < kNear; ++i) {
    float3 along = lamps[i].to - lamps[i].from;
    float part = saturate(dot(place - lamps[i].from, along) / max(dot(along, along), 1e-6));
    if (length(lamps[i].from + along * part - place) < lamps[i].radius + kReach)
      which[close++] = i;
  }
  if (close == 0)
    return;
  place = ExactPlaceOf(pixel, z);
  float away = length(place);
  Surface own = ReadSurface(int2(id.xy));
  float3 side = normalize(abs(own.normal.z) < 0.9 ? cross(own.normal, float3(0, 0, 1))
                                                  : cross(own.normal, float3(1, 0, 0)));
  float3 up = cross(own.normal, side);
  uint order = kOrder[(id.y & 3) * 4 + (id.x & 3)];
  RayDesc ray;
  ray.Origin = place + own.flat_normal * (0.02 + 0.002 * away);
  ray.TMin = 0;
  ray.TMax = kReach;
  float3 sum = float3(0, 0, 0);
  uint rays = max(lamp_frame.bounce_rays, 1);
  for (uint r = 0; r < rays; ++r) {
    uint index = r * 16 + order;
    float part = (float(index) + 0.5) / float(rays * 16);
    float angle = 6.2831853 * frac(float(index) * 0.61803399);
    float flat_part = sqrt(part);
    ray.Direction = side * (flat_part * cos(angle)) + up * (flat_part * sin(angle)) +
                    own.normal * sqrt(1 - part);
    // Not into its own triangle.
    ray.Direction -= 2 * min(dot(ray.Direction, own.flat_normal), 0) * own.flat_normal;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(world, RAY_FLAG_NONE, kStill | kMoving, ray);
    query.Proceed();
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      continue;
    float at = query.CommittedRayT();
    // A little before it. A light on its other side does not reach that.
    float3 hit = ray.Origin + ray.Direction * max(at - 0.02 - 0.004 * away, 0);
    float total = 0;
    for (uint n = 0; n < close; ++n) {
      float3 to_light;
      total += Most(LightFrom(lamps[which[n]], hit, to_light));
    }
    if (total <= 0.002)
      continue;
    float left = frac(float(index) * 0.75487767 + 0.5) * total;
    float3 light = float3(0, 0, 0), to_light = float3(0, 0, 1);
    uint pick = 0;
    for (uint m = 0; m < close; ++m) {
      float3 to_this;
      float3 this_one = LightFrom(lamps[which[m]], hit, to_this);
      if (Most(this_one) <= 0)
        continue;
      light = this_one;
      to_light = to_this;
      pick = which[m];
      left -= Most(this_one);
      if (left < 0)
        break;
    }
    if (!Reaches(hit, to_light, lamps[pick], (order * 7 + r * 5) & 15, 0))
      continue;
    float3 color = float3(0.3, 0.3, 0.3);  // What moves is not in the memory.
    if (lamp_frame.known && !(query.CommittedInstanceContributionToHitGroupIndex() & 2)) {
      float3 there = eye + ray.Origin + ray.Direction * at, kept;
      if (Recall(int3(floor(there / kSmall)), 0, kept) ||
          Recall(int3(floor(there / kLarge)), 1, kept))
        color = ColorOf(kept);
    }
    // Which way it faces is not known, so this is the mean of all ways. It goes softly out.
    sum += color * light * (0.5 * total / Most(light)) * saturate((1 - at / kReach) * 3);
  }
  result[id.xy] = min(sum / float(rays), 8);
}

#elif defined(SMOOTH)
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  int2 pixel = int2(id.xy);
  float3 middle = found.Load(int3(pixel, 0));
  float z = DepthAt(FullPixel(pixel));
  Surface own = ReadSurface(pixel);
  if (z <= 0 || own.kind == 0) {
    result[id.xy] = middle;
    return;
  }
  float3 place = PlaceOf(FullPixel(pixel), z);
  float4 sum = float4(middle, 1) * 0.001;
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      int2 other = clamp(pixel + (int2(x, y) + shift) * int(apart), int2(0, 0),
                         int2(half_size) - 1);
      float other_z = DepthAt(FullPixel(other));
      if (other_z <= 0)
        continue;
      float weight =
          SamePart(own, place, ReadSurface(other), PlaceOf(FullPixel(other), other_z));
      sum += float4(found.Load(int3(other, 0)), 1) * weight;
    }
  result[id.xy] = sum.rgb / sum.w;
}

#else
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  int2 pixel = int2(id.xy);
  float z = DepthAt(pixel);
  result[id.xy] = float3(0, 0, 0);
  if (z <= 0)
    return;
  float3 place = PlaceOf(pixel, z);
  int2 corner;
  float sure;
  float4 corners = CornersOf(pixel, place, corner, sure);
  Surface own = SurfaceOf(corner, corners);
  float4 more = float4(0, 0, 0, 1e-6);
  for (int i = 0; i < 4; ++i) {
    int2 other = clamp(corner + int2(i & 1, i >> 1), int2(0, 0), int2(half_size) - 1);
    more += float4(bounce.Load(int3(other, 0)), 1) * corners[i];
  }
  float3 middle = found.Load(int3(pixel, 0));
  float4 sum = float4(middle, 1) * 0.001;
  float away = length(place);
  if (sure >= 0.2) {
    for (int y = -2; y < 2; ++y)
      for (int x = -2; x < 2; ++x) {
        int2 other = clamp(pixel + int2(x, y), int2(0, 0), int2(full_size) - 1);
        float other_z = DepthAt(other);
        if (other_z <= 0 || Apart(own.kind, ReadSurface(other >> 1).kind))
          continue;
        float weight = Fits(dot(own.flat_normal, PlaceOf(other, other_z) - place), away);
        sum += float4(found.Load(int3(other, 0)), 1) * weight;
      }
  }
  result[id.xy] = sum.rgb / sum.w + more.rgb / more.w * saturate(sure * 5);
}
#endif
