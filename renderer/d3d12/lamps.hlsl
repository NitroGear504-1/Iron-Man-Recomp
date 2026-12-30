// SPDX-License-Identifier: GPL-3.0-only
// Settings > Graphics > Enhanced Lighting: how much light comes to each pixel from what glows.
// With RAYS what is in the way makes a shadow. See lamps.h.
struct Lamp {
  float3 from;    // A line between two places, as seen from the camera, which can be the same.
  float radius;
  float3 to;
  float narrow;   // Of a light that goes one way: how much it has to face a pixel. Or below -1.
  float3 color;
  float inside;   // Nothing this close to the light is in its way.
  float3 way;
  float unused;
};
cbuffer LampSettings : register(b0) {
  row_major float4x4 to_place;
  uint2 full_size;
  uint count;
  uint unused;
  float4 surfaces[4];  // For the last pass.
  Lamp lamps[24];
};
#ifdef RAYS
RaytracingAccelerationStructure world : register(t0);
#endif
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
float3 PlaceOf(int2 pixel, float z) {
  float4 place = mul(float4(float2(pixel) + 0.5, z, 1), to_place);
  return place.xyz / place.w;
}
// The step to the neighbor that is on the same surface: the one with the smaller change.
float3 StepOf(int2 pixel, int2 way, float3 middle) {
  float ahead = DepthAt(pixel + way), behind = DepthAt(pixel - way);
  float3 forward = PlaceOf(pixel + way, max(ahead, 1e-9)) - middle;
  float3 back = middle - PlaceOf(pixel - way, max(behind, 1e-9));
  if (behind <= 0 || (ahead > 0 && dot(forward, forward) < dot(back, back)))
    return forward;
  return back;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  int2 pixel = int2(id.xy);
  float z = DepthAt(pixel);
  float3 sum = float3(0, 0, 0);
  if (z > 0) {
    float3 place = PlaceOf(pixel, z);
    float away = length(place);
    float3 normal = float3(0, 0, 0);
    bool known = false;
    for (uint i = 0; i < count; ++i) {
      Lamp lamp = lamps[i];
      float3 along = lamp.to - lamp.from;
      float part = saturate(dot(place - lamp.from, along) / max(dot(along, along), 1e-6));
      float3 way = lamp.from + along * part - place;
      float off = length(way);
      if (off >= lamp.radius)
        continue;
      way /= max(off, 1e-4);
      float strength = 1 - off / lamp.radius;
      strength *= strength;
      if (lamp.narrow > -1)
        strength *= smoothstep(lamp.narrow, 1, dot(-way, lamp.way));
      if (strength <= 0.001)
        continue;
      if (!known) {
        normal = cross(StepOf(pixel, int2(1, 0), place), StepOf(pixel, int2(0, 1), place));
        float size = length(normal);
        normal = size > 1e-12 ? normal / size : -place / max(away, 1e-6);
        if (dot(normal, place) > 0)
          normal = -normal;
        known = true;
      }
      // What is right at the light is lit from all sides, as by the glow around it.
      float facing = saturate(lerp(dot(normal, way), 1, 0.15 + 0.35 * saturate(1 - off * 2)));
      strength *= facing;
      if (strength <= 0.001)
        continue;
#ifdef RAYS
      RayDesc ray;
      ray.Origin = place + normal * (0.03 + 0.006 * away);
      ray.Direction = lamp.from + along * part - ray.Origin;
      float far_end = length(ray.Direction);
      ray.Direction /= max(far_end, 1e-4);
      ray.TMin = 0;
      ray.TMax = far_end - lamp.inside;
      if (ray.TMax > 0.05) {
        RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
                 RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
        query.TraceRayInline(world, RAY_FLAG_NONE, 0xff, ray);
        query.Proceed();
        if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
          continue;
      }
#endif
      sum += lamp.color * strength;
    }
  }
  result[id.xy] = sum;
}
