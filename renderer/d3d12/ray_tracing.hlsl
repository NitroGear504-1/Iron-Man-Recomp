// SPDX-License-Identifier: GPL-3.0-only
// How open each second pixel is: short rays from its place into the half of space above its
// surface. What they hit makes it darker, the more the closer it is.
// With SUN, whether the sun shines on each pixel instead: one ray to a point of it.
#include "ray_tracing_common.hlsli"
RaytracingAccelerationStructure world : register(t0);
RWTexture2D<float2> result : register(u0);
RWByteAddressBuffer counts : register(u1);  // See kCounts in ray_tracing.h.
#ifdef SUN
// What has holes in its texture, as fences and trees, drawn from where the sun is into three
// maps beside each other, each wider and less sharp. The rays do not have these. `strength` says
// if there are any.
Texture2D<float> cutouts : register(t2);
float CutoutLight(float3 place, float3 side, float3 up, float2 spread) {
  if (strength <= 0)
    return 1;
  // As kCutoutSize, kCutoutWide and kCutoutDeep.
  static const float kSize = 4096;
  static const float kWide[3] = {40, 200, 800}, kDeep[3] = {1200, 1200, 6000};
  float2 at = float2(dot(place, side), dot(place, up));
  float high = dot(place, sun);
  for (uint i = 0; i < 3; ++i) {
    float2 middle = i == 0 ? cutouts_from.xy : i == 1 ? cutouts_from.zw : cutouts_far.xy;
    float2 from = (at - middle) / kWide[i];
    float edge = max(abs(from.x), abs(from.y));
    if (edge > 0.99)
      continue;
    float texel = 2 * kWide[i] / kSize;
    // A little nearer to the sun, so that nothing has a shadow on itself.
    float own = 0.5 + (high + 0.05 + 1.5 * texel) / kDeep[i];
    // Too far below for this map, as from high up. Where it is empty it has 0, which would be
    // above.
    if (own <= 0 || own >= 1)
      continue;
    float2 spot = float2(from.x * 0.5 + 0.5, 0.5 - from.y * 0.5) * kSize + spread * 1.25 - 0.5;
    int2 corner = int2(floor(spot));
    float2 part = spot - floor(spot);
    float light = 0;
    for (int y = 0; y < 2; ++y)
      for (int x = 0; x < 2; ++x) {
        int2 pixel = clamp(corner + int2(x, y), int2(0, 0), int2(kSize - 1, kSize - 1));
        float nearest = cutouts.Load(int3(pixel.x + int(i * kSize), pixel.y, 0));
        light += (nearest > own ? 0 : 1) * (x ? part.x : 1 - part.x) * (y ? part.y : 1 - part.y);
      }
    // The last one ends softly.
    return i == 2 ? lerp(light, 1, saturate((edge - 0.85) / 0.14)) : light;
  }
  return 1;
}
#endif

float3 PlaceOf(int2 pixel, float z) {
  float4 place = mul(float4(float2(pixel) + 0.5, z, 1), to_place);
  return place.xyz / place.w;
}
// The same without the rounding that depth has: where a ray through the pixel meets a surface
// at about that distance. Of two that are closer together than the rounding, as a tile and the
// ground below it, the first is the one that is seen. What has holes is not among them, and
// keeps the place that its depth has.
float3 ExactPlaceOf(int2 pixel, float z) {
  float3 place = PlaceOf(pixel, z);
  float away = length(place);
  RayDesc ray;
  ray.Origin = float3(0, 0, 0);
  ray.Direction = place / away;
  ray.TMin = max(away * 0.94 - 0.02, 0);
  ray.TMax = away * 1.06 + 0.02;
  RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, 0xff, ray);
  float rounding = 0.003 * away + 0.01;
  float least = 0.015 * away + 0.05, found = away;
  while (query.Proceed()) {
    if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
      float at = query.CandidateTriangleRayT();
      float off = abs(at - away);
      bool both = off < rounding && least < rounding;
      if (both ? at < found : off < least) {
        least = both ? least : off;
        found = at;
      }
    }
  }
  return ray.Direction * found;
}
// The step to the neighbor that is on the same surface: the one with the smaller change.
float3 StepOf(int2 pixel, int2 way, float3 middle) {
  float ahead = DepthAt(pixel + way), behind = DepthAt(pixel - way);
  if (ahead <= 0 && behind <= 0)
    return float3(0, 0, 0);
  if (ahead <= 0)
    return middle - ExactPlaceOf(pixel - way, behind);
  if (behind <= 0)
    return ExactPlaceOf(pixel + way, ahead) - middle;
  float3 forward = ExactPlaceOf(pixel + way, ahead) - middle;
  float3 back = middle - ExactPlaceOf(pixel - way, behind);
  return dot(forward, forward) < dot(back, back) ? forward : back;
}

// Whether the picture agrees that there is something at a place. The title also draws what does
// not come to be seen: the backs of surfaces, and cutouts. Such a thing would be in front of
// what the picture has there. What is out of the picture or behind something can not be told.
bool IsThere(float3 place) {
  float4 on_screen = mul(float4(place, 1), to_pixel);
  if (on_screen.w <= 0)
    return true;
  float3 at = on_screen.xyz / on_screen.w;
  if (any(at.xy < 0) || any(at.xy >= float2(full_size)))
    return true;
  int2 pixel = int2(at.xy);
  float nearest = 0;
  for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x)
      nearest = max(nearest, DepthAt(pixel + int2(x, y)));
  return at.z <= nearest * 1.02;
}

// Counts whether a ray from the camera to a pixel ends where the picture has its surface.
void Compare(float3 place, float away) {
  uint old;
  counts.InterlockedAdd(0, 1, old);
  RayDesc ray;
  ray.Origin = float3(0, 0, 0);
  ray.Direction = place / away;
  ray.TMin = 0.01;
  ray.TMax = away * 2 + 1;
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, 0xff, ray);
  query.Proceed();
  if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
    counts.InterlockedAdd(16, 1, old);
    return;
  }
  float off = query.CommittedRayT() - away;
  if (abs(off) < 0.05 * away + 0.02 && (query.CommittedInstanceContributionToHitGroupIndex() & 1))
    counts.InterlockedAdd(query.CommittedTriangleFrontFace() ? 24 : 28, 1, old);
  float allowed = 0.05 * away + 0.02;
  if (off > allowed) {
    counts.InterlockedAdd(12, 1, old);
  } else if (off < -allowed) {
    counts.InterlockedAdd(8, 1, old);
    if (old < 16)
      counts.Store(32 + old * 4, query.CommittedInstanceID());
  } else {
    counts.InterlockedAdd(4, 1, old);
    if (abs(off) < 0.01 * away + 0.02)
      counts.InterlockedAdd(20, 1, old);
  }
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  int2 pixel = min(int2(id.xy) * int(apart), int2(full_size) - 1);
  float z = DepthAt(pixel);
  if (z <= 0) {
    result[id.xy] = float2(1, 60000);
    return;
  }
  float3 place = PlaceOf(pixel, z);
  float away = length(place);
#ifndef SUN
  if (away >= fade_end) {
    result[id.xy] = float2(1, min(away, 60000));
    return;
  }
#endif
#ifndef SUN
  if (all((id.xy & 7) == 4))
    Compare(place, away);
#endif
  place = ExactPlaceOf(pixel, z);
  away = length(place);
  float3 normal = cross(StepOf(pixel, int2(1, 0), place), StepOf(pixel, int2(0, 1), place));
  float size = length(normal);
  normal = size > 1e-12 ? normal / size : -place / max(away, 1e-6);
  if (dot(normal, place) > 0)
    normal = -normal;
#ifndef SUN
  float3 side = normalize(abs(normal.z) < 0.9 ? cross(normal, float3(0, 0, 1))
                                              : cross(normal, float3(1, 0, 0)));
  float3 up = cross(normal, side);
#endif

  // Sixteen pixels in a square have different directions, which are smoothed afterwards.
  static const uint kOrder[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  uint own = kOrder[(id.y & 3) * 4 + (id.x & 3)];
  RayDesc ray;
#ifdef SUN
  float3 side = normalize(abs(sun.z) < 0.9 ? cross(sun, float3(0, 0, 1))
                                           : cross(sun, float3(1, 0, 0)));
  float turn = 2.3999632 * float(own), out_by = softness * sqrt((float(own) + 0.5) / 16);
  ray.Origin = place + normal * (0.02 + 0.002 * away);
  ray.Direction = normalize(sun + side * (cos(turn) * out_by) +
                            cross(sun, side) * (sin(turn) * out_by));
  ray.TMin = 0;
  ray.TMax = reach;
  // The ground does not stop light from below: that is a part of it whose neighbors the title
  // has left out, or the place itself, a little too low. All else counts from both sides.
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
           RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, 0xff, ray);
  query.Proceed();
  float light = 0;
  if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    light = CutoutLight(ray.Origin, side, cross(sun, side),
                        float2(cos(turn), sin(turn)) * sqrt((float(own) + 0.5) / 16));
  result[id.xy] = float2(light, min(away, 60000));
#else
  uint count = rays * 16;
  ray.Origin = place + normal * (0.01 + 0.002 * away);
  ray.TMin = 0;
  ray.TMax = reach;
  float closed = 0;
  for (uint i = 0; i < rays; ++i) {
    // More of them where more light comes from, so that each counts the same.
    uint index = i * 16 + own;
    float part = (float(index) + 0.5) / float(count);
    float angle = 6.2831853 * frac(float(index) * 0.61803399 + turned);
    float flat_part = sqrt(part);
    ray.Direction = side * (flat_part * cos(angle)) + up * (flat_part * sin(angle)) +
                    normal * sqrt(1 - part);
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(world, RAY_FLAG_NONE, 0xff, ray);
    while (query.Proceed()) {
      if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
          IsThere(ray.Origin + ray.Direction * query.CandidateTriangleRayT()))
        query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
      closed += 1 - query.CommittedRayT() / reach;
  }
  result[id.xy] = float2(clamp(1 - strength * closed / float(rays), 0.15, 1), away);
#endif
}
