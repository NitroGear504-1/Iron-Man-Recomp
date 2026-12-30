// SPDX-License-Identifier: GPL-3.0-only
// The passes that smooth the finished scene, before the HUD is drawn on it.
#pragma once

namespace ironman::d3d12 {

// In front of each of them. Pixels are host pixels, with y down.
inline constexpr char kAntialiasingCommon[] = R"hlsl(
cbuffer SmoothingSettings : register(b0) {
  row_major float4x4 motion;  // A pixel and depth of this frame to those of the last one.
  float4 size;                // Of the picture, and one over it.
  float2 jitter;              // The shift of this frame.
  float first;                // The first vertex of an object, or 1 without a last picture.
  float unused;
};
SamplerState linear_clamp : register(s0);
SamplerState point_clamp : register(s1);
)hlsl";

inline constexpr char kFullScreenVS[] = R"hlsl(
float4 main(uint vertex : SV_VertexID) : SV_Position {
  uint2 corner = uint2(vertex >> 1, vertex) & 1u;
  return float4(float2(-1, 1) + float2(corner) * float2(4, -4), 0, 1);
}
)hlsl";

// ---- Motion vectors ----
// Each pixel gets how far its surface came since the last frame, in pixels, and its depth.
// First as if the whole world stood still:
inline constexpr char kCameraMotionPS[] = R"hlsl(
Texture2D<float> depth : register(t0);
float4 main(float4 position : SV_Position) : SV_Target {
  float z = depth.Load(int3(position.xy, 0));
  float4 before = mul(float4(position.xy, z, 1), motion);
  float2 moved = before.w > 0 ? position.xy - jitter - before.xy / before.w : float2(0, 0);
  return float4(clamp(moved, -16000, 16000), z, 0);
}
)hlsl";
// and then for the things that moved, from their vertices in both frames.
inline constexpr char kObjectMotionVS[] = R"hlsl(
StructuredBuffer<float4> vertices_now : register(t8);
StructuredBuffer<float4> vertices_before : register(t9);
struct Vertex {
  float4 now : NOW;
  float4 before : BEFORE;
  float4 position : SV_Position;
};
Vertex main(uint vertex : SV_VertexID) {
  Vertex result;
  uint index = asuint(first) + vertex;
  result.now = vertices_now[index];
  result.before = vertices_before[index];
  result.position = result.now;
  return result;
}
)hlsl";
inline constexpr char kObjectMotionPS[] = R"hlsl(
struct Vertex {
  float4 now : NOW;
  float4 before : BEFORE;
  float4 position : SV_Position;
};
float4 main(Vertex v) : SV_Target {
  float2 moved = float2(0, 0);
  if (v.before.w > 0)
    moved = (v.now.xy / v.now.w - v.before.xy / v.before.w) * float2(0.5, -0.5) * size.xy;
  return float4(clamp(moved, -16000, 16000), v.position.z, 1);
}
)hlsl";

// ---- TAA ----
inline constexpr char kTemporalPS[] = R"hlsl(
Texture2D<float4> scene : register(t0);
Texture2D<float4> velocity : register(t1);
Texture2D<float4> last : register(t2);

struct Result {
  float4 picture : SV_Target0;
  float4 kept : SV_Target1;
};

float3 ToLumaChroma(float3 c) {
  return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0, -0.5)),
                dot(c, float3(-0.25, 0.5, -0.25)));
}
float3 FromLumaChroma(float3 c) {
  return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// Catmull-Rom in five bilinear reads. It keeps the picture sharp when it is read again and
// again between its pixels. The corners that it leaves out have next to no weight.
float3 SampleLast(float2 position) {
  float2 center = floor(position - 0.5) + 0.5;
  float2 f = position - center;
  float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
  float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
  float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
  float2 w3 = f * f * (-0.5 + 0.5 * f);
  float2 w12 = w1 + w2;
  float2 p0 = (center - 1) * size.zw, p3 = (center + 2) * size.zw;
  float2 p12 = (center + w2 / w12) * size.zw;
  float4 sum = float4(last.SampleLevel(linear_clamp, float2(p12.x, p0.y), 0).rgb, 1) * (w12.x * w0.y);
  sum += float4(last.SampleLevel(linear_clamp, float2(p0.x, p12.y), 0).rgb, 1) * (w0.x * w12.y);
  sum += float4(last.SampleLevel(linear_clamp, p12, 0).rgb, 1) * (w12.x * w12.y);
  sum += float4(last.SampleLevel(linear_clamp, float2(p3.x, p12.y), 0).rgb, 1) * (w3.x * w12.y);
  sum += float4(last.SampleLevel(linear_clamp, float2(p12.x, p3.y), 0).rgb, 1) * (w12.x * w3.y);
  return saturate(sum.rgb / sum.a);
}

Result main(float4 position : SV_Position) {
  int2 pixel = int2(position.xy), limit = int2(size.xy) - 1;
  float3 total = 0, squares = 0, low = 1e9, high = -1e9, now = 0;
  float weights = 0, nearest = -1;
  float2 moved = 0;
  [unroll] for (int y = -1; y <= 1; ++y)
    [unroll] for (int x = -1; x <= 1; ++x) {
      int2 at = clamp(pixel + int2(x, y), 0, limit);
      float3 color = ToLumaChroma(scene.Load(int3(at, 0)).rgb);
      total += color;
      squares += color * color;
      low = min(low, color);
      high = max(high, color);
      // What was drawn at a pixel belongs a part of a pixel beside it.
      float2 away = float2(x, y) - jitter;
      float weight = exp(-3.5 * dot(away, away));
      now += color * weight;
      weights += weight;
      // The outline of a thing moves with the thing, so the nearest surface counts. The
      // depth is reversed.
      float3 surface = velocity.Load(int3(at, 0)).xyz;
      if (surface.z > nearest) {
        nearest = surface.z;
        moved = surface.xy;
      }
    }
  now /= weights;
  float2 before = position.xy - moved;
  bool usable = first < 0.5 && all(before > 0) && all(before < size.xy);
  float3 result = now;
  if (usable) {
    // What the last picture has must be possible among the colors here. Else it shows
    // something that is gone.
    float3 mean = total / 9;
    float3 spread = sqrt(max(squares / 9 - mean * mean, 0));
    float speed = saturate(length(moved) / 24);
    float3 room = spread * lerp(1.25, 0.9, speed) + 1.0 / 1023;
    float3 floor_color = max(low, mean - room), ceiling = min(high, mean + room);
    floor_color = min(floor_color, now);
    ceiling = max(ceiling, now);
    float3 kept = ToLumaChroma(SampleLast(before));
    float3 middle = (floor_color + ceiling) * 0.5, extent = (ceiling - floor_color) * 0.5 + 1e-5;
    float3 off = abs((kept - middle) / extent);
    kept = middle + (kept - middle) / max(1, max(off.x, max(off.y, off.z)));
    float part = lerp(0.08, 0.16, speed);
    // Small bright spots would flicker, so the darker one of the two counts for more.
    float a = part / (1 + now.x), b = (1 - part) / (1 + kept.x);
    result = (now * a + kept * b) / (a + b);
  }
  Result output;
  output.picture = output.kept = float4(saturate(FromLumaChroma(result)), 1);
  return output;
}
)hlsl";

// ---- Sharpening ----
// Moves each pixel away from the mean of those around it, by `first` times as much. A pixel of
// a texture is wider at a higher resolution, and so is what is compared. Large changes are held
// back, so that edges get no bright or dark line beside them.
inline constexpr char kSharpenPS[] = R"hlsl(
Texture2D<float4> scene : register(t0);
float3 ColorAt(float2 place) {
  return scene.SampleLevel(linear_clamp, place * size.zw, 0).rgb;
}
float4 main(float4 position : SV_Position) : SV_Target {
  float2 at = position.xy;
  float3 middle = scene.Load(int3(int2(at), 0)).rgb;
  float reach = max(1.0, size.y / 1080);
  float a = reach * 0.75, b = reach * 2, c = reach * 1.4;
  float3 inner = ColorAt(at + float2(a, 0)) + ColorAt(at - float2(a, 0)) +
                 ColorAt(at + float2(0, a)) + ColorAt(at - float2(0, a));
  float3 outer = ColorAt(at + float2(b, 0)) + ColorAt(at - float2(b, 0)) +
                 ColorAt(at + float2(0, b)) + ColorAt(at - float2(0, b)) +
                 ColorAt(at + float2(c, c)) + ColorAt(at - float2(c, c)) +
                 ColorAt(at + float2(c, -c)) + ColorAt(at - float2(c, -c));
  float3 change = (middle - inner / 8 - outer / 16) * first;
  change /= 1 + abs(change) * 6;
  return float4(saturate(middle + change), 1);
}
)hlsl";

// ---- FXAA ----
// The method of Timothy Lottes' FXAA: find the direction of an edge from the brightness
// around a pixel, look for both ends of it, and read the picture beside the pixel by how far
// the nearer end is.
inline constexpr char kFastPS[] = R"hlsl(
Texture2D<float4> scene : register(t0);
float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float LumaAt(float2 uv) { return Luma(scene.SampleLevel(linear_clamp, uv, 0).rgb); }
float LumaOf(int2 pixel, int x, int y) {
  return Luma(scene.Load(int3(clamp(pixel + int2(x, y), 0, int2(size.xy) - 1), 0)).rgb);
}
float4 main(float4 position : SV_Position) : SV_Target {
  int2 pixel = int2(position.xy);
  float2 uv = position.xy * size.zw;
  float4 color = scene.Load(int3(pixel, 0));
  float m = Luma(color.rgb);
  float n = LumaOf(pixel, 0, -1), s = LumaOf(pixel, 0, 1);
  float w = LumaOf(pixel, -1, 0), e = LumaOf(pixel, 1, 0);
  float high = max(m, max(max(n, s), max(w, e)));
  float low = min(m, min(min(n, s), min(w, e)));
  float range = high - low;
  if (range < max(0.0312, high * 0.125))
    return color;
  float nw = LumaOf(pixel, -1, -1), ne = LumaOf(pixel, 1, -1);
  float sw = LumaOf(pixel, -1, 1), se = LumaOf(pixel, 1, 1);
  float vertical_change = abs(nw + sw - 2 * w) + 2 * abs(n + s - 2 * m) + abs(ne + se - 2 * e);
  float horizontal_change = abs(nw + ne - 2 * n) + 2 * abs(w + e - 2 * m) + abs(sw + se - 2 * s);
  bool horizontal = vertical_change >= horizontal_change;

  // The side of the pixel that the edge is on.
  float side_a = horizontal ? n : w, side_b = horizontal ? s : e;
  float change_a = abs(side_a - m), change_b = abs(side_b - m);
  float across = horizontal ? size.w : size.z;
  float beside = side_b;
  if (change_a >= change_b) {
    across = -across;
    beside = side_a;
  }
  float middle = (beside + m) * 0.5;
  float enough = max(change_a, change_b) * 0.25;
  float2 start = uv, along;
  if (horizontal) {
    start.y += across * 0.5;
    along = float2(size.z, 0);
  } else {
    start.x += across * 0.5;
    along = float2(0, size.w);
  }

  // Both ways to where the brightness between the two rows changes.
  static const float steps[10] = {1, 1, 1, 1.5, 2, 2, 2, 2, 4, 8};
  float2 back = start, ahead = start;
  float luma_back = 0, luma_ahead = 0;
  bool done_back = false, done_ahead = false;
  [loop] for (int i = 0; i < 10 && !(done_back && done_ahead); ++i) {
    if (!done_back) {
      back -= along * steps[i];
      luma_back = LumaAt(back) - middle;
      done_back = abs(luma_back) >= enough;
    }
    if (!done_ahead) {
      ahead += along * steps[i];
      luma_ahead = LumaAt(ahead) - middle;
      done_ahead = abs(luma_ahead) >= enough;
    }
  }
  float to_back = horizontal ? uv.x - back.x : uv.y - back.y;
  float to_ahead = horizontal ? ahead.x - uv.x : ahead.y - uv.y;
  float luma_end = to_back < to_ahead ? luma_back : luma_ahead;
  float shift = 0;
  if ((luma_end < 0) != (m - middle < 0))
    shift = 0.5 - min(to_back, to_ahead) / (to_back + to_ahead);

  // Spots of one pixel have no edge to follow.
  float average = (2 * (n + s + w + e) + nw + ne + sw + se) / 12;
  float spot = smoothstep(0, 1, saturate(abs(average - m) / range));
  shift = max(shift, spot * spot * 0.75);
  if (horizontal)
    uv.y += shift * across;
  else
    uv.x += shift * across;
  return float4(scene.SampleLevel(linear_clamp, uv, 0).rgb, color.a);
}
)hlsl";

// ---- SMAA ----
// Three passes with the authors' own code between these two parts.
inline constexpr char kSmaaBefore[] = R"hlsl(
#define SMAA_RT_METRICS size.zwxy
#define SMAA_CUSTOM_SL
#define SMAA_PRESET_ULTRA
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(linear_clamp, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(point_clamp, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(linear_clamp, coord, 0, offset)
#define SMAASample(tex, coord) tex.SampleLevel(linear_clamp, coord, 0)
#define SMAASamplePoint(tex, coord) tex.SampleLevel(point_clamp, coord, 0)
#define SMAASampleOffset(tex, coord, offset) tex.SampleLevel(linear_clamp, coord, 0, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
#define SMAAGather(tex, coord) tex.Gather(linear_clamp, coord, 0)
)hlsl";
inline constexpr char kSmaaPasses[] = R"hlsl(
Texture2D scene : register(t0);
Texture2D edges : register(t1);
Texture2D areas : register(t2);
Texture2D searches : register(t3);
Texture2D blends : register(t4);

float2 EdgesPS(float4 position : SV_Position) : SV_Target {
  float2 uv = position.xy * size.zw;
  float4 offset[3];
  SMAAEdgeDetectionVS(uv, offset);
  return SMAAColorEdgeDetectionPS(uv, offset, scene);
}
float4 WeightsPS(float4 position : SV_Position) : SV_Target {
  float2 uv = position.xy * size.zw, pixel;
  float4 offset[3];
  SMAABlendingWeightCalculationVS(uv, pixel, offset);
  return SMAABlendingWeightCalculationPS(uv, pixel, offset, edges, areas, searches, float4(0, 0, 0, 0));
}
float4 BlendPS(float4 position : SV_Position) : SV_Target {
  float2 uv = position.xy * size.zw;
  float4 offset;
  SMAANeighborhoodBlendingVS(uv, offset);
  return SMAANeighborhoodBlendingPS(uv, offset, scene, blends);
}
)hlsl";

}  // namespace ironman::d3d12
