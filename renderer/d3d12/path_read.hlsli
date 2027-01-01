// SPDX-License-Identifier: GPL-3.0-only
// What the passes of path_tracing.hlsl and kPathShowPS in path_tracing.h share. See
// PathTracing::Constants.
cbuffer PathSettings : register(b0) {
  row_major float4x4 to_place;  // From a pixel and its depth to the world, from the camera.
  row_major float4x4 to_pixel;  // And back,
  row_major float4x4 to_past;   // and to the pixels of the last frame, from its camera.
  uint2 full_size;
  uint2 half_size;
  float3 eye;         // Where the camera is in the world.
  uint epoch;         // See ray_memory.hlsli.
  float3 moved;       // How far the camera went since the last frame.
  uint past_known;
  float3 exposure;    // The picture has the square roots of light times this.
  uint frame;
  float3 ground;      // The light from below where nothing is,
  uint paths;         // How many paths a pixel has in each frame, and with how many turns.
  float3 sky;         // and from above.
  uint bounces;
  float3 sun;         // Where it is, or 0.
  uint most_past;     // How many frames go into the mean.
  float3 sunlight;
  uint lamps_known;
  uint2 learn_size;
  uint spacing;       // 1 for a path at each pixel, or 2 for each second one.
  uint unused;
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
Texture2D<float4> color : register(t2);        // Without light, as square roots. See unlit.h.
Texture2D<float> color_depth : register(t3);
Texture2D<float4> glow : register(t4);         // What gives off light: square roots, a quarter.
#define SURFACE_AT t5
#ifndef SURFACE_STEP
#define SURFACE_STEP int(spacing)
#endif
