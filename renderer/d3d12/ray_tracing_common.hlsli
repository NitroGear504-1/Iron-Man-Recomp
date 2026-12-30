// SPDX-License-Identifier: GPL-3.0-only
// What the ray tracing shaders share. kRayCommon in ray_tracing_shaders.h is the same.
cbuffer RaySettings : register(b0) {
  row_major float4x4 to_place;  // From a pixel and its depth to the world, from the camera.
  row_major float4x4 to_pixel;  // And back.
  uint2 full_size;
  uint2 half_size;
  float reach;
  float fade_start;
  float fade_end;
  float strength;
  uint rays;
  float turned;
  int shift;
  uint apart;      // Pixels of the picture for each pixel that is traced.
  float3 sun;      // Where it is.
  float softness;  // How wide it is.
  float4 cutouts_from;  // The middle of the first two maps of cutouts, see ray_tracing.h,
  float4 cutouts_far;   // and of the third.
};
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
