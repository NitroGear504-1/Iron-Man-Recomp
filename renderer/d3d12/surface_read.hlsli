// SPDX-License-Identifier: GPL-3.0-only
// What surface.hlsl has found for each second pixel: which way its surface faces, and what it is
// a part of. For shaders with DepthAt, to_place and full_size, after a define of SURFACE_AT.
// kSurfaceRead in the program is this file.
// path_tracing.hlsl can have them for each pixel, and says so in SURFACE_STEP.
#ifndef SURFACE_STEP
#define SURFACE_STEP 2
#endif
Texture2D<uint2> surfaces : register(SURFACE_AT);

struct Surface {
  float3 normal;       // Smooth, as if what is round had no edges.
  float3 flat_normal;  // That of the triangle.
  uint kind;           // 0 is the sky, 1 the level, 2 what moves. 3 is for not known.
};
// Where a pixel is in the world, from the camera.
float3 PlaceOf(int2 pixel, float z) {
  float4 place = mul(float4(float2(pixel) + 0.5, z, 1), to_place);
  return place.xyz / place.w;
}
uint2 FlatOf(float3 way, float most) {
  float2 at = way.xy / (abs(way.x) + abs(way.y) + abs(way.z));
  if (way.z < 0)
    at = (1 - abs(at.yx)) * float2(at.x >= 0 ? 1 : -1, at.y >= 0 ? 1 : -1);
  return uint2(saturate(at * 0.5 + 0.5) * most + 0.5);
}
float3 WayOf(uint2 packed, float most) {
  float2 at = float2(packed) / most * 2 - 1;
  float3 way = float3(at, 1 - abs(at.x) - abs(at.y));
  if (way.z < 0)
    way.xy = (1 - abs(at.yx)) * float2(at.x >= 0 ? 1 : -1, at.y >= 0 ? 1 : -1);
  return normalize(way);
}
uint2 PackSurface(Surface found) {
  uint2 smooth_one = FlatOf(found.normal, 65535), flat_one = FlatOf(found.flat_normal, 32767);
  return uint2(smooth_one.x | smooth_one.y << 16,
               flat_one.x | flat_one.y << 15 | found.kind << 30);
}
Surface ReadSurface(int2 half_pixel) {
  int2 last = (int2(full_size) + SURFACE_STEP - 1) / SURFACE_STEP - 1;
  uint2 packed = surfaces.Load(int3(clamp(half_pixel, int2(0, 0), last), 0));
  Surface found;
  found.normal = WayOf(uint2(packed.x & 65535, packed.x >> 16), 65535);
  found.flat_normal = WayOf(uint2(packed.y & 32767, packed.y >> 15 & 32767), 32767);
  found.kind = packed.y >> 30;
  return found;
}
int2 FullPixel(int2 half_pixel) {
  return clamp(half_pixel * SURFACE_STEP, int2(0, 0), int2(full_size) - 1);
}
// Close to 1 for something in the plane of a surface, and next to nothing a little beside it.
float Fits(float off, float away) {
  off /= 0.02 + 0.01 * away;
  off *= off;
  return 1 / (1 + 20 * off * off);
}
// What moves is never a part of the level, however close it is.
bool Apart(uint a, uint b) { return (a == 1 && b == 2) || (a == 2 && b == 1); }
// How far another place, with its own surface, is a part of the same one.
float SamePart(Surface middle, float3 place, Surface other, float3 other_place) {
  if (other.kind == 0 || Apart(middle.kind, other.kind))
    return 0;
  return Fits(dot(middle.flat_normal, other_place - place), length(place)) *
         smoothstep(0.4, 0.8, dot(middle.normal, other.normal));
}
// How much each of the four pixels of half size around a pixel counts for it. `corner` is the
// first of them. `sure` is how well the best one fits.
float4 CornersOf(int2 pixel, float3 place, out int2 corner, out float sure) {
  corner = pixel / SURFACE_STEP;
  float2 part = float2(pixel - corner * SURFACE_STEP) / float(SURFACE_STEP);
  float away = length(place);
  float4 weights = float4(0, 0, 0, 0);
  sure = 0;
  for (int i = 0; i < 4; ++i) {
    int2 beside = int2(i & 1, i >> 1), other = FullPixel(corner + beside);
    Surface found = ReadSurface(corner + beside);
    float z = DepthAt(other);
    if (found.kind == 0 || z <= 0)
      continue;
    float fits = Fits(dot(found.flat_normal, place - PlaceOf(other, z)), away);
    sure = max(sure, fits);
    // Two compilers read this. One does not take `weights[i] =` in such a loop, and the other
    // no choice between vectors.
    weights += float4(i == 0 ? 1.0 : 0.0, i == 1 ? 1.0 : 0.0, i == 2 ? 1.0 : 0.0, i == 3 ? 1.0 : 0.0) * fits *
               ((beside.x ? part.x : 1 - part.x) * (beside.y ? part.y : 1 - part.y) + 0.01);
  }
  return weights;
}
// The surface of a pixel of the picture. Its kind is 0 where none of the four is there.
Surface SurfaceOf(int2 corner, float4 weights) {
  Surface result;
  result.normal = float3(0, 0, 0);
  result.flat_normal = float3(0, 0, 1);
  result.kind = 0;
  float best = 0;
  for (int i = 0; i < 4; ++i) {
    if (weights[i] <= 0)
      continue;
    Surface found = ReadSurface(corner + int2(i & 1, i >> 1));
    result.normal += found.normal * weights[i];
    if (weights[i] > best) {
      best = weights[i];
      result.flat_normal = found.flat_normal;
      result.kind = found.kind;
    }
  }
  result.normal = dot(result.normal, result.normal) > 1e-20 ? normalize(result.normal)
                                                            : result.flat_normal;
  return result;
}
// Something round is made of flat triangles. Where light just gets past it, one of these is in
// the way of the next, and the edge of its shadow would show them. This is how far a ray that
// goes `way` has to be from there before something counts.
float StepOver(Surface from, float3 way, int2 pixel, float z) {
  float bent = saturate((1 - dot(from.normal, from.flat_normal)) * 200);
  float low = saturate(1 - 3 * dot(from.flat_normal, way));
  float wide = length(PlaceOf(pixel + int2(1, 0), z) - PlaceOf(pixel, z));
  return bent * low * min(wide * 0.04 * float(full_size.y), 3);
}
