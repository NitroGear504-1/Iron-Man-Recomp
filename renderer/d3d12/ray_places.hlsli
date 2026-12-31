// SPDX-License-Identifier: GPL-3.0-only
// Where pixels are in the world. For shaders with surface_read.hlsli and the scene in world.
static uint exact_kind;  // What the last one is a part of, see surface_read.hlsli.
// Without the rounding that depth has: where a ray through the pixel meets a surface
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
  exact_kind = 3;
  while (query.Proceed()) {
    if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
      float at = query.CandidateTriangleRayT();
      float off = abs(at - away);
      bool both = off < rounding && least < rounding;
      if (both ? at < found : off < least) {
        least = both ? least : off;
        found = at;
        exact_kind = query.CandidateInstanceContributionToHitGroupIndex() & 2 ? 2 : 1;
      }
    }
  }
  return ray.Direction * found;
}
