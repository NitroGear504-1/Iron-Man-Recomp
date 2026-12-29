// SPDX-License-Identifier: GPL-3.0-only
// Where pixels are in the world. For shaders with DepthAt, to_place and the scene in world.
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

