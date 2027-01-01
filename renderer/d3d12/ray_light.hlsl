// SPDX-License-Identifier: GPL-3.0-only
// Global illumination: the light that comes to each second pixel from what is around it. The
// title only has the color of the sky for what faces up and that of the ground for what faces
// down, everywhere. This finds how much more or less light it is where something is in the way,
// with the light that this gives off: that is in the memory of ray_shine.hlsl.
cbuffer LightSettings : register(b0) {
  row_major float4x4 to_place;
  uint2 full_size;
  uint2 half_size;
  float3 eye;
  uint epoch;
  float3 exposure;
  int shift;
  float3 ground;   // What the title has from below,
  float reach;
  float3 sky;      // and from above.
  float from;      // Nearer than this is left to the ambient occlusion.
  float3 sun;      // Where it is.
  float fade_end;
  float3 sunlight;
  uint apart;
  uint sun_known;
  uint ray_count;
  uint2 unused;
};
RaytracingAccelerationStructure world : register(t0);
RWTexture2D<float4> result : register(u0);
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
#include "ray_places.hlsli"
#include "ray_memory.hlsli"

float3 Flat(float up) { return lerp(ground, sky, saturate(up * 0.5 + 0.5)); }

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  int2 pixel = min(int2(id.xy) * 2, int2(full_size) - 1);
  float z = DepthAt(pixel);
  result[id.xy] = float4(0, 0, 0, 0);
  if (z <= 0 || length(PlaceOf(pixel, z)) >= fade_end)
    return;
  float3 place = ExactPlaceOf(pixel, z);
  float away = length(place);
  Surface own_surface = ReadSurface(int2(id.xy));
  float3 normal = own_surface.normal, flat_normal = own_surface.flat_normal;
  float3 side = normalize(abs(normal.z) < 0.9 ? cross(normal, float3(0, 0, 1))
                                              : cross(normal, float3(1, 0, 0)));
  float3 up = cross(normal, side);
  // As for the occlusion: sixteen pixels in a square have different directions, the same ones in
  // each frame, and are smoothed afterwards.
  static const uint kOrder[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  uint own = kOrder[(id.y & 3) * 4 + (id.x & 3)];
  RayDesc ray;
  ray.Origin = place + flat_normal * (0.02 + 0.002 * away);
  ray.TMin = from;
  ray.TMax = reach;
  float3 sum = float3(0, 0, 0);
  for (uint i = 0; i < ray_count; ++i) {
    uint index = i * 16 + own;
    float part = (float(index) + 0.5) / float(ray_count * 16);
    float angle = 6.2831853 * frac(float(index) * 0.61803399);
    float flat_part = sqrt(part);
    ray.Direction = side * (flat_part * cos(angle)) + up * (flat_part * sin(angle)) +
                    normal * sqrt(1 - part);
    // Not into its own triangle.
    ray.Direction -= 2 * min(dot(ray.Direction, flat_normal), 0) * flat_normal;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(world, RAY_FLAG_NONE, kStill | kMoving, ray);
    query.Proceed();
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      continue;
    float at = query.CommittedRayT();
    float3 hit = eye + ray.Origin + ray.Direction * at;
    float3 before = Flat(ray.Direction.y), light = before;
    if (query.CommittedInstanceContributionToHitGroupIndex() & 2) {
      light = before * 0.3;  // What moves is not in the memory.
    } else {
      // Where nothing is known, all stays as the title has it.
      float3 found;
      // Some compilers look at all parts of an or, and the last would take the others away.
      bool is_known = false;
      if (at < 8)
        is_known = Recall(int3(floor(hit / kSmall)), 0, found);
      if (!is_known)
        is_known = Recall(int3(floor(hit / kLarge)), 1, found);
      if (!is_known)
        is_known = Recall(int3(floor(hit / kHuge)), 3, found);
      if (is_known)
        light = min(found, 2);
    }
    // Softly out at the end, so that nothing comes in at once.
    sum += (light - before) * saturate((1 - at / reach) * 4);
  }
  sum *= saturate((fade_end - away) / (0.3 * fade_end)) / float(ray_count);
  result[id.xy] = float4(sum, 1);
}
