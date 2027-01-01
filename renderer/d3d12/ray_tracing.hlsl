// SPDX-License-Identifier: GPL-3.0-only
// How open each second pixel is: short rays from its place into the half of space above its
// surface. What they hit makes it darker, the more the closer it is.
// With SUN, whether the sun shines on each pixel instead: one ray to a point of it. With PAINTED
// too, for path tracing, some rays, which also find grass. Fences and leaves are in the maps as
// without it: the wire of a fence is thinner than what paint.h has of it.
// With MORE after that, all of these rays. Without, only the first of them, which tells where
// that is needed: most of the picture is all in the sun or all in a shadow.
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

#ifdef SUN
// Which of 256 points of the sun a pixel looks at, in a square of 16 by 16 of them. The points are
// numbered from its middle out. Any 4 by 4 pixels have some from all parts of the sun, and 8 by
// 8 and all of them fill it more and more evenly. With only 16 points for all, the edge of the
// shadow of something far away had 16 steps. Four numbers are in each of these.
static const uint kPoints[64] = {
    0x1a2a0137, 0x120b2208, 0x03051d10, 0x15000d02, 0x38134d06, 0x452b0e1e,
    0x30092304, 0x111b5a16, 0x0c0f411c, 0x460a141f, 0x2c310739, 0x5b174e24,
    0x185c2520, 0x32547e3a, 0x474f6971, 0xa0422d3f, 0x5d48263b, 0x19506a72,
    0x407f3343, 0x552e21a1, 0xa26b3cb7, 0x44493495, 0x80665e2f, 0x27595173,
    0xc55274da, 0x574aa33d, 0x816c9635, 0x5fb88e28, 0x978f75fd, 0x363e5882,
    0x60b953db, 0x29a44b6d, 0xcf6ee476, 0xadc2baf9, 0x984c83dc, 0x61f18bd7,
    0xd0a6d862, 0x77e5f2bb, 0xfa6fc399, 0x84ae8cdd, 0x70ded963, 0xafc4f378,
    0xbc5685fb, 0x8d9ae6d1, 0xa8ecbd93, 0xd2e764b0, 0xcadff4fc, 0x9bb58679,
    0x7acbd3ed, 0xe0c6e8b1, 0x659ca9b6, 0xf594be87, 0x90aac7bf, 0xe1d49da5,
    0x88fecc7b, 0xf6eeb2e9, 0xabefea9e, 0xc8f767e2, 0xc0ffb391, 0xd57c89cd,
    0xa78a7d68, 0xe3b49feb, 0xacc9c192, 0xcef8f0d6};
uint PointOf(uint2 pixel) {
  static const uint kOrder[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  uint2 square = pixel >> 2 & 3;
  uint at = kOrder[(pixel.y & 3) * 4 + (pixel.x & 3)] * 16 + square.y * 4 + square.x;
  return kPoints[at >> 2] >> (at & 3) * 8 & 255;
}
static const float kNoneThere = 60000;
#ifdef MORE
Texture2D<float2> first_ray : register(t5);
// Whether only some of the pixels around this one have something in the way. Each of them looks at
// another part of the sun.
bool AtAnEdge(int2 pixel) {
  uint some = 0, all_of_them = 0;
  [unroll] for (int i = 0; i < 25; i += 2) {
    int2 other = clamp(pixel + int2(i % 5, i / 5) - 2, int2(0, 0), int2(half_size) - 1);
    some += first_ray.Load(int3(other, 0)).y < 55000 ? 1 : 0;
    ++all_of_them;
  }
  return some != 0 && some != all_of_them;
}
#endif
#endif

#define SURFACE_AT t3
#include "surface_read.hlsli"
#include "ray_places.hlsli"
#ifdef PAINTED
#define PAINT_AT t4
#include "ray_hits.hlsli"
#endif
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
  query.TraceRayInline(world, RAY_FLAG_NONE, 3, ray);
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
#ifdef MORE
  if (!AtAnEdge(pixel)) {
    result[id.xy] = first_ray.Load(int3(pixel, 0));
    return;
  }
#endif
  // With SUN the second number is how far away what stops the light is, for kSunSmoothCS.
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
#ifdef SUN
  int2 corner;
  float sure;
  float4 corners = CornersOf(pixel, place, corner, sure);
  Surface own_surface = SurfaceOf(corner, corners);
  if (sure < 0.2) {  // Something thin, which none of the four is on.
    own_surface.normal = own_surface.flat_normal = -place / max(away, 1e-6);
  }
#else
  Surface own_surface = ReadSurface(int2(id.xy));
#endif
  float3 normal = own_surface.normal, flat_normal = own_surface.flat_normal;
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
  float turn = 2.3999632 * float(own);
  // What faces away from the sun is in its own way. No ray has to find that.
  if (sure >= 0.2 && (own_surface.kind == 1 || own_surface.kind == 2) &&
      dot(flat_normal, sun) < -0.05 && dot(normal, sun) < -0.05) {
    result[id.xy] = float2(0, kNoneThere);
    return;
  }
  uint point_of_sun = PointOf(id.xy);
#ifdef PAINTED
#ifdef MORE
  uint count = rays;
#else
  uint count = 1;
#endif
  float open = 0, near_sum = 0;
  for (uint i = 0; i < count; ++i) {
    float around = 2.3999632 * float(point_of_sun + 256 * i);
    float wide = softness * sqrt((float(point_of_sun) + (float(i) + 0.5) / float(rays)) / 256);
    float3 to_sun = normalize(sun + side * (cos(around) * wide) +
                              cross(sun, side) * (sin(around) * wide));
    if (Open(place + flat_normal * (0.02 + 0.002 * away), to_sun,
             StepOver(own_surface, to_sun, pixel, z), reach, 3 | kGrass))
      open += 1;
    else
      near_sum += 1 / max(stopped_at, 0.01);
  }
  float stopped = float(count) - open;
  open /= float(count);
  if (open > 0)
    open *= CutoutLight(place, side, cross(sun, side),
                        float2(cos(turn), sin(turn)) * sqrt((float(own) + 0.5) / 16));
  result[id.xy] = float2(open, stopped > 0 ? min(stopped / near_sum, kNoneThere) : kNoneThere);
#else
  float around = 2.3999632 * float(point_of_sun);
  float out_by = softness * sqrt((float(point_of_sun) + 0.5) / 256);
  ray.Origin = place + flat_normal * (0.02 + 0.002 * away);
  ray.Direction = normalize(sun + side * (cos(around) * out_by) +
                            cross(sun, side) * (sin(around) * out_by));
  ray.TMin = StepOver(own_surface, ray.Direction, pixel, z);
  ray.TMax = reach;
  // The ground does not stop light from below: that is a part of it whose neighbors the title
  // has left out, or the place itself, a little too low. All else counts from both sides.
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
           RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, 3, ray);
  query.Proceed();
  float light = 0, stopped_by = kNoneThere;
  if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    stopped_by = max(query.CommittedRayT(), 0.01);
  else
    light = CutoutLight(ray.Origin, side, cross(sun, side),
                        float2(cos(turn), sin(turn)) * sqrt((float(own) + 0.5) / 16));
  result[id.xy] = float2(light, stopped_by);
#endif
#else
  uint count = rays * 16;
  ray.Origin = place + flat_normal * (0.01 + 0.002 * away);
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
    // Not into its own triangle.
    ray.Direction -= 2 * min(dot(ray.Direction, flat_normal), 0) * flat_normal;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(world, RAY_FLAG_NONE, 3, ray);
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
