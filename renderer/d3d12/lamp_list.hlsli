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
  float4 exposure, ground, sky, sunlight;  // The first three have where the sun is in w.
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

// How a light gets to a place.
float3 LightFrom(Lamp lamp, float3 place, out float3 to_light) {
  float3 along = lamp.to - lamp.from;
  float part = saturate(dot(place - lamp.from, along) / max(dot(along, along), 1e-6));
  to_light = lamp.from + along * part - place;
  float off = length(to_light);
  float strength = saturate(1 - off / lamp.radius);
  strength *= strength;
  if (lamp.narrow > -1)
    strength *= smoothstep(lamp.narrow, 1, dot(-to_light / max(off, 1e-4), lamp.way));
  return lamp.color * strength;
}
// What is right at the light is lit from all sides, as by the glow around it.
float Facing(float3 normal, float3 to_light) {
  float off = length(to_light);
  return saturate(lerp(dot(normal, to_light / max(off, 1e-4)), 1,
                       0.15 + 0.35 * saturate(1 - off * 2)));
}
