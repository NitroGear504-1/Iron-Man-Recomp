// SPDX-License-Identifier: GPL-3.0-only
// Which way the surface of each second pixel faces. The title does not keep that, so it comes
// from the places of the pixels beside it, and is that of a flat triangle. SMOOTH then takes the
// mean with what is around it on the same thing, further and closer in turn, so that what is
// round looks round. Real edges stay. All that comes after uses this, see surface_read.hlsli.
// With RAYS it knows what the pixel is a part of, and has its place without rounding.
cbuffer SurfaceSettings : register(b0) {
  row_major float4x4 to_place;
  uint2 full_size;
  int apart;  // For SMOOTH, how many pixels of half size the others are away.
  uint unused;
};
#ifdef RAYS
RaytracingAccelerationStructure world : register(t0);
#endif
RWTexture2D<uint2> result : register(u0);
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
#define SURFACE_AT t2
#include "surface_read.hlsli"
#ifdef SMOOTH
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= (full_size + 1) / 2))
    return;
  int2 here = int2(id.xy), pixel = FullPixel(here);
  Surface middle = ReadSurface(here);
  float z = DepthAt(pixel);
  if (middle.kind == 0 || z <= 0) {
    result[id.xy] = uint2(0, 0);
    return;
  }
  float3 place = PlaceOf(pixel, z);
  // One pixel of half size on a surface that is seen from its side can be this far away.
  float reach = 10 * length(PlaceOf(pixel + int2(1, 0), z) - place) * float(apart) + 0.02;
  float3 sum = middle.normal * 4;
  for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x) {
      if (x == 0 && y == 0)
        continue;
      int2 beside = here + int2(x, y) * apart;
      if (any(beside < 0) || any(beside >= int2(full_size + 1) / 2))
        continue;
      Surface other = ReadSurface(beside);
      float other_z = DepthAt(FullPixel(beside));
      if (other.kind == 0 || other_z <= 0 || Apart(middle.kind, other.kind))
        continue;
      float off = length(PlaceOf(FullPixel(beside), other_z) - place);
      float weight = (x == 0 || y == 0 ? 2 : 1) * saturate(2 - 2 * off / reach) *
                     smoothstep(0.45, 0.8, dot(middle.normal, other.normal));
      sum += other.normal * weight;
    }
  middle.normal = normalize(sum);
  // It still has to face the camera, or light would come to it from behind.
  float behind = dot(middle.normal, normalize(place));
  if (behind > -0.02)
    middle.normal = normalize(middle.normal - (behind + 0.02) * normalize(place));
  result[id.xy] = PackSurface(middle);
}
#else
#ifdef RAYS
#include "ray_places.hlsli"
#else
static const uint exact_kind = 3;
float3 ExactPlaceOf(int2 pixel, float z) { return PlaceOf(pixel, z); }
#endif
// The step to the neighbor that is on the same surface: the one with the smaller change.
float3 StepOf(int2 pixel, int2 way, float3 middle) {
  float ahead = DepthAt(pixel + way), behind = DepthAt(pixel - way);
  if (ahead <= 0 && behind <= 0)
    return float3(0, 0, 0);
  bool forward = ahead > 0;
  if (ahead > 0 && behind > 0) {
    // Which of them it is shows without rays, so only that one needs its exact place.
    float3 first = PlaceOf(pixel + way, ahead) - middle, second = middle - PlaceOf(pixel - way, behind);
    forward = dot(first, first) < dot(second, second);
  }
  if (forward)
    return ExactPlaceOf(pixel + way, ahead) - middle;
  return middle - ExactPlaceOf(pixel - way, behind);
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= (full_size + 1) / 2))
    return;
  int2 pixel = FullPixel(int2(id.xy));
  float z = DepthAt(pixel);
  if (z <= 0) {
    result[id.xy] = uint2(0, 0);
    return;
  }
  float3 place = ExactPlaceOf(pixel, z);
  Surface found;
  found.kind = exact_kind;
  float3 normal = cross(StepOf(pixel, int2(1, 0), place), StepOf(pixel, int2(0, 1), place));
  float size = length(normal);
  normal = size > 1e-12 ? normal / size : -normalize(place);
  if (dot(normal, place) > 0)
    normal = -normal;
  found.normal = found.flat_normal = normal;
  result[id.xy] = PackSurface(found);
}
#endif
