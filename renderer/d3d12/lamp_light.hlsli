// SPDX-License-Identifier: GPL-3.0-only
// How a light of lamp_list.hlsli gets to a place, and which way that faces. For shaders with
// surface_read.hlsli.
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
// The step to the neighbor that is on the same surface: the one with the smaller change.
float3 StepOf(int2 pixel, int2 way, float3 middle) {
  float ahead = DepthAt(pixel + way), behind = DepthAt(pixel - way);
  float3 forward = PlaceOf(pixel + way, max(ahead, 1e-9)) - middle;
  float3 back = middle - PlaceOf(pixel - way, max(behind, 1e-9));
  if (behind <= 0 || (ahead > 0 && dot(forward, forward) < dot(back, back)))
    return forward;
  return back;
}
Surface SurfaceAt(int2 pixel, float3 place) {
  int2 corner;
  float sure;
  float4 corners = CornersOf(pixel, place, corner, sure);
  Surface own = SurfaceOf(corner, corners);
  if (sure < 0.2) {  // Something thin, which none of the four is on.
    float3 normal = cross(StepOf(pixel, int2(1, 0), place), StepOf(pixel, int2(0, 1), place));
    float size = length(normal);
    normal = size > 1e-12 ? normal / size : -place / max(length(place), 1e-6);
    own.normal = own.flat_normal = dot(normal, place) > 0 ? -normal : normal;
  }
  return own;
}
