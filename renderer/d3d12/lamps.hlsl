// SPDX-License-Identifier: GPL-3.0-only
// Settings > Graphics > Enhanced Lighting: how much light comes to each pixel from what glows.
// This is without shadows. With rays there is lamp_rays.hlsl for it. See lamps.h.
#define LAMPS_AT b0
#include "lamp_list.hlsli"
#define to_place lamp_frame.its_to_place
#define full_size lamp_frame.its_full_size
RWTexture2D<float3> result : register(u0);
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

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  int2 pixel = int2(id.xy);
  float z = DepthAt(pixel);
  float3 sum = float3(0, 0, 0);
  if (z > 0) {
    float3 place = PlaceOf(pixel, z);
    Surface own = SurfaceAt(pixel, place);
    for (uint i = 0; i < lamp_frame.count; ++i) {
      float3 to_light;
      float3 light = LightFrom(lamps[i], place, to_light);
      sum += light * Facing(own.normal, to_light);
    }
  }
  result[id.xy] = sum;
}
