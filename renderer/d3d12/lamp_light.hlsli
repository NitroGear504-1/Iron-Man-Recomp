// SPDX-License-Identifier: GPL-3.0-only
// Which way a place faces that gets the lights of lamp_list.hlsli. For shaders with
// surface_read.hlsli.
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
