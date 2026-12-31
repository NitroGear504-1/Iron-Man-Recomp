// SPDX-License-Identifier: GPL-3.0-only
// The title makes its shadow mask, and the depth for that, before it draws some of what moves,
// as the suit. There, the shadow of what is behind it would be on it. This puts all that moves
// into a copy of that depth: a ray for each pixel, which only that can stop.
#include "ray_tracing_common.hlsli"
RaytracingAccelerationStructure world : register(t0);
RWTexture2D<float> result : register(u0);
RWByteAddressBuffer counts : register(u1);  // See kCounts in ray_tracing.h.
float3 At(int2 pixel, float z) {
  float4 place = mul(float4(float2(pixel) + 0.5, z, 1), to_place);
  return place.xyz / place.w;
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  int2 pixel = int2(id.xy);
  float z = DepthAt(pixel);
  RayDesc ray;
  ray.Origin = float3(0, 0, 0);
  ray.Direction = normalize(At(pixel, 0.5));
  ray.TMin = 0.01;
  ray.TMax = z > 0 ? length(At(pixel, z)) : 10000;
  RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, 2, ray);  // As kMovingMask.
  float nearest = z;
  while (query.Proceed()) {
    if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
      float4 seen = mul(float4(ray.Direction * query.CandidateTriangleRayT(), 1), to_pixel);
      float depth_there = seen.w > 0 ? seen.z / seen.w : 0;
      // Not what is too close to the camera to be seen, nor what the depth has already.
      if (depth_there <= 1 && depth_there > z * 1.01) {
        nearest = max(nearest, depth_there);
        query.CommitNonOpaqueTriangleHit();
      }
    }
  }
  result[id.xy] = nearest;
  if (nearest > z && all((id.xy & 7) == 4)) {
    uint old;
    counts.InterlockedAdd(96, 1, old);
  }
}
