// SPDX-License-Identifier: GPL-3.0-only
// The lights of lamps.h, after a define of LAMPS_AT. See Lamps::Constants.
struct Lamp {
  float3 from;    // A line between two places, as seen from the camera, which can be the same.
  float radius;
  float3 to;
  float narrow;   // Of a light that goes one way: how much it has to face a pixel. Or below -1.
  float3 color;
  float inside;   // Nothing this close to the light is in its way.
  float3 way;
  float size;     // How far it is from its middle to its edge, for soft shadows.
};
struct LampFrame {
  row_major float4x4 its_to_place;
  uint2 its_full_size;
  uint count;
  uint known;     // Whether there is a memory of the light of the level, see ray_memory.hlsli.
  float4 exposure, ground, sky, sunlight;
  float3 its_eye;
  uint its_epoch;
  uint2 its_half_size;
  uint shadow_rays;
  uint bounce_rays;
};
cbuffer LampSettings : register(LAMPS_AT) {
  LampFrame lamp_frame;
  Lamp lamps[96];  // The strongest first. As kMost.
};
