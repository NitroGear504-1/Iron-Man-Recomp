// SPDX-License-Identifier: GPL-3.0-only
// After kRayCommon and kLightCommon comes kSurfaceRead, which is surface_read.hlsli.
// The passes of ray_tracing.h without rays, for the compiler of the other shaders. Those with
// rays are in ray_tracing.hlsl. kRayCommon is the same as ray_tracing_common.hlsli.
#pragma once

namespace ironman::d3d12 {

// The places of a model's vertices, from where its vertex shader puts them on the screen. Only
// x, y and w have them exactly: far from the middle of a level, depth is mostly rounding.
inline constexpr char kModelPlacesCS[] = R"hlsl(
cbuffer ModelSettings : register(b0) {
  row_major float4x4 to_model;
  uint first;    // Vertex of the model in both buffers.
  uint count;
  uint facing;   // Where the first of its triangles is in normals, or 0xffffffff.
  uint unused;
};
ByteAddressBuffer on_screen : register(t0);
RWByteAddressBuffer places : register(u0);
RWByteAddressBuffer normals : register(u1);  // As OutOf in ray_hits.hlsli has it.
float3 PlaceAt(uint index) {
  float4 seen = asfloat(on_screen.Load4(index * 16));
  return mul(float4(seen.xy, 1, seen.w), to_model).xyz;
}
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (id.x >= count)
    return;
  uint index = first + id.x;
  float3 place = PlaceAt(index);
  places.Store3(index * 12, asuint(place));
  if (id.x % 3 != 0 || facing == 0xffffffff)
    return;
  float3 way = cross(PlaceAt(index + 1) - place, PlaceAt(index + 2) - place);
  float size = abs(way.x) + abs(way.y) + abs(way.z);
  way = size > 1e-20 ? way / size : float3(0, 1, 0);
  float2 at = way.xy;
  if (way.z < 0)
    at = (1 - abs(way.yx)) * float2(way.x >= 0 ? 1 : -1, way.y >= 0 ? 1 : -1);
  uint2 packed = uint2(saturate(at * 0.5 + 0.5) * 65535 + 0.5);
  normals.Store((facing + id.x / 3) * 4, packed.x | packed.y << 16);
}
)hlsl";

inline constexpr char kRayCommon[] = R"hlsl(
cbuffer RaySettings : register(b0) {
  row_major float4x4 to_place;
  row_major float4x4 to_pixel;
  uint2 full_size;
  uint2 half_size;
  float reach;
  float fade_start;
  float fade_end;
  float strength;
  uint rays;
  float turned;
  int shift;
  uint apart;
  float3 sun;
  float softness;
  float4 cutouts_from;
  float4 cutouts_far;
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
Texture2D<float2> open : register(t2);
#define SURFACE_AT t3
)hlsl";

// Depth goes evenly over a flat surface on the screen, however steep it is, and distance does
// not. So this tells from the depths which of the pixels nearby are on the same surface.
inline constexpr char kRaySurface[] = R"hlsl(
float SlopeOf(float middle, float behind, float ahead) {
  float back = middle - behind, forward = ahead - middle;
  return abs(back) < abs(forward) ? back : forward;
}
// How much the depth changes for each pixel, to the side and down.
float2 SlopesOf(int2 pixel, float middle, int apart) {
  int2 side = int2(apart, 0), down = int2(0, apart);
  return float2(SlopeOf(middle, DepthAt(pixel - side), DepthAt(pixel + side)),
                SlopeOf(middle, DepthAt(pixel - down), DepthAt(pixel + down))) / float(apart);
}
float SameSurface(float expected, float found, float middle) {
  return saturate(1 - abs(found - expected) / (0.03 * middle));
}
)hlsl";

// The mean of the sixteen pixels that shared the directions, where they are on one surface.
inline constexpr char kRaySmoothCS[] = R"hlsl(
RWTexture2D<float2> result : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  int2 pixel = int2(id.xy);
  float2 middle = open.Load(int3(pixel, 0));
  int far_off = int(apart);
  float z = DepthAt(pixel * far_off);
  if (z <= 0) {
    result[id.xy] = middle;
    return;
  }
  float2 slopes = SlopesOf(pixel * far_off, z, far_off) * float(apart);
  float sum = middle.x * 0.001, weights = 0.001;
  // Only the occlusion is of half size, as what is known of the surfaces. The shadows of the sun
  // also have how far away what stops the light is.
  bool half_sized = apart == 2;
  float near_sum = 0, stopped = 0;
  Surface own = ReadSurface(pixel);
  float3 place = PlaceOf(FullPixel(pixel), z);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      int2 away = int2(x, y) + shift;
      int2 other = clamp(pixel + away, int2(0, 0), int2(half_size) - 1);
      float other_z = DepthAt(other * far_off), weight;
      if (half_sized)
        weight = other_z > 0 ? SamePart(own, place, ReadSurface(other),
                                        PlaceOf(FullPixel(other), other_z)) : 0;
      else
        weight = SameSurface(z + dot(slopes, float2(other - pixel)), other_z, z);
      float2 found = open.Load(int3(other, 0));
      sum += found.x * weight;
      weights += weight;
      if (found.y < 50000) {
        near_sum += weight / max(found.y, 0.01);
        stopped += weight;
      }
    }
  float off = stopped > 0.001 ? min(stopped / near_sum, 50000) : 60000;
  result[id.xy] = float2(sum / weights, half_sized ? middle.y : off);
}
)hlsl";

// The shadows of the sun, a second time. What is further away has a shadow with a wider edge, and
// over that the sixteen points of the sun that each 4 by 4 pixels look at are still to be seen.
// So where it is wide on the screen, this takes the mean of more of these squares: of 2 by 2,
// where all 64 points of them count the same, or of 4 by 4 with all 256. The weights get less to
// the sides, and so have no edges of their own. What is narrow stays as sharp as it is.
inline constexpr char kSunSmoothCS[] = R"hlsl(
RWTexture2D<float2> result : register(u0);
float2 OpenAt(int2 pixel) {
  return open.Load(int3(clamp(pixel, int2(0, 0), int2(half_size) - 1), 0));
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  int2 pixel = int2(id.xy);
  float2 middle = open.Load(int3(pixel, 0));
  result[id.xy] = middle;
  // Most of the picture is all in the sun or all in a shadow.
  float least = middle.x, most = middle.x, near_sum = 0, stopped = 0;
  for (int i = 0; i < 9; ++i) {
    float2 found = OpenAt(pixel + (int2(i % 3, i / 3) - 1) * 9);
    least = min(least, found.x);
    most = max(most, found.x);
    if (found.y < 55000) {
      near_sum += 1 / max(found.y, 0.01);
      stopped += 1;
    }
  }
  float z = DepthAt(pixel);
  if (most - least < 0.002 || stopped < 0.5 || z <= 0)
    return;
  // How many pixels wide the edge is. On a surface that is seen from the side, it is less.
  float3 place = PlaceOf(pixel, z);
  float away = length(place), wide = length(PlaceOf(pixel + int2(1, 0), z) - place);
  float facing = max(abs(dot(ReadSurface(pixel / 2).flat_normal, place / away)), 0.05);
  float edge = 2 * softness * stopped / near_sum * facing / max(wide, 1e-6);
  float more = saturate((edge - 12) / 12), most_of_all = saturate((edge - 36) / 28);
  if (more <= 0)
    return;
  // For 0 to 3 squares to the side.
  float4 share = lerp(lerp(float4(1, 0, 0, 0), float4(0.5, 0.25, 0, 0), more),
                      float4(0.25, 0.1875, 0.125, 0.0625), most_of_all);
  float shares[4] = {share.x, share.y, share.z, share.w};
  int reach_to = most_of_all > 0 ? 3 : 1;
  float2 slopes = SlopesOf(pixel, z, 1);
  float sum = 0, weights = 0;
  for (int y = -reach_to; y <= reach_to; ++y)
    for (int x = -reach_to; x <= reach_to; ++x) {
      int2 other = clamp(pixel + int2(x, y) * 4, int2(0, 0), int2(half_size) - 1);
      float weight = shares[abs(x)] * shares[abs(y)];
      weight *= SameSurface(z + dot(slopes, float2(other - pixel)), DepthAt(other), z);
      sum += open.Load(int3(other, 0)).x * weight;
      weights += weight;
    }
  if (weights > 0.01)
    result[id.xy] = float2(sum / weights, middle.y);
}
)hlsl";

// Puts the shadows of the sun where the title has its own: in the alpha of the picture that
// all of its materials read, and take the light of the sun times.
inline constexpr char kSunApplyPS[] = R"hlsl(
float4 main(float4 position : SV_Position) : SV_Target {
  return float4(0, 0, 0, open.Load(int3(int2(position.xy), 0)).x);
}
)hlsl";

// Darkens the scene. The title keeps the square roots of its colors, so this does too.
inline constexpr char kRayApplyPS[] = R"hlsl(
float4 main(float4 position : SV_Position) : SV_Target {
  int2 pixel = int2(position.xy);
  float z = DepthAt(pixel);
  if (z <= 0)
    discard;
  float4 place = mul(float4(position.xy, z, 1), to_place);
  float away = length(place.xyz / place.w);
  if (away >= fade_end)
    discard;
  int2 corner;
  float sure;
  float4 corners = CornersOf(pixel, place.xyz / place.w, corner, sure);
  float sum = 1e-6, weights = 1e-6;
  for (int i = 0; i < 4; ++i) {
    int2 other = clamp(corner + int2(i & 1, i >> 1), int2(0, 0), int2(half_size) - 1);
    sum += open.Load(int3(other, 0)).x * corners[i];
    weights += corners[i];
  }
  float light = lerp(sum / weights, 1, saturate((away - fade_start) / (fade_end - fade_start)));
  light = sqrt(saturate(light));
  return float4(light, light, light, 1);
}
)hlsl";

// For reflections: which way something shiny reflects, how strong, and what its own shader has
// made of that. The title computes the way too, but then only takes the color of the sky or of
// the ground for it. This does the same once more. The vertices come from the title's own
// shader, with normal, tangent and place of the model. One of the three below comes after this.
inline constexpr char kShineCommon[] = R"hlsl(
cbuffer ShineObject : register(b1) {
  float4 to_world[3];  // The axes of the model in the world.
  float4 eye;          // In the space of the model. w is how much can be seen of it.
  float4 ground;       // Light from below,
  float4 sky;          // and from above.
  float4 fresnel;      // Its power, least and most. w is how much of its color a metal gives.
  float4 look;         // How sharp its highlights are, and the color that it is times.
  float4 waves[6];     // Of water: c70 and c73 to c76, and the time.
};
Texture2DArray<float4> first : register(t1);
Texture2DArray<float4> second : register(t2);
Texture2DArray<float4> third : register(t3);
SamplerState detailed : register(s0);
SamplerState smooth_one : register(s1);
struct Out {
  float4 aim : SV_Target0;   // The way, and how strong it is.
  float4 own : SV_Target1;   // What the title has added.
  // The color that the reflection is times, and how blurred it is. 1 is for water, which is
  // not blurred, and not among what rays hit.
  float4 tint : SV_Target2;
};
float3 Bent(float3 normal, float3 tangent, float2 bump) {
  float3 n = normalize(normal), t = normalize(tangent);
  float3 b = normalize(cross(n, t));
  bump = bump * 2 - 1;
  return normalize(t * bump.x + b * bump.y + n * sqrt(abs(1 - dot(bump, bump))));
}
Out Finish(float3 way, float strength, float3 tint, float3 own_light, float blur) {
  float most = max(max(tint.r, tint.g), max(tint.b, 1e-4));
  strength *= most;
  tint /= most;
  if (strength < 0.008)
    discard;
  Out result;
  result.aim = float4(way.x * to_world[0].xyz + way.y * to_world[1].xyz + way.z * to_world[2].xyz,
                      strength);
  result.own = float4(own_light * tint * strength, 1);
  result.tint = float4(tint, blur);
  return result;
}
)hlsl";

// The suits, which look their reflection up in a gray picture that turns with them.
inline constexpr char kShineSuitPS[] = R"hlsl(
Out main(float4 uv : TEXCOORD0, float4 normal : TEXCOORD1, float4 tangent : TEXCOORD2,
         float4 place : TEXCOORD3) {
  float3 seen = normalize(place.xyz - eye.xyz);
  float3 bent = Bent(normal.xyz, tangent.xyz, first.Sample(detailed, float3(uv.xy, 0)).xy);
  float mask = abs(second.Sample(detailed, float3(uv.xy, 0)).y);
  float facing = dot(seen, bent);
  float3 way = normalize(seen - 2 * facing * bent);
  float2 at = float2(0.5 - atan2(way.x, way.z) * 0.15915507,
                     0.5 - asin(clamp(way.y, -1, 1)) * 0.31831014);
  float gray = abs(third.SampleLevel(smooth_one, float3(at, 0), 0).y);
  float3 light = lerp(ground.rgb, sky.rgb, saturate(way.y * 20 + 0.5));
  float flat_part = 1 - abs(facing);
  float strength = 2 * flat_part * flat_part * flat_part + 0.9975;
  strength *= mask * mask * mask * mask * mask * saturate(1 - place.w) * saturate(eye.w);
  return Finish(way, strength, float3(1, 1, 1), light * (gray * gray * gray), 0);
}
)hlsl";

// Metal and other materials of the level and of vehicles. Their gloss is in the alpha of the
// base texture.
inline constexpr char kShineMetalPS[] = R"hlsl(
Out main(float4 uv : TEXCOORD0, float4 unused : TEXCOORD1, float4 normal : TEXCOORD2,
         float4 tangent : TEXCOORD3, float4 place : TEXCOORD4) {
  float3 seen = normalize(place.xyz - eye.xyz);
  float3 bent = Bent(normal.xyz, tangent.xyz, first.Sample(detailed, float3(uv.xy, 0)).xy);
  float4 base = abs(second.Sample(detailed, float3(uv.xy, 0)));
  float facing = dot(seen, bent);
  float3 way = normalize(seen - 2 * facing * bent);
  float gloss = base.a * base.a;
  float strength = (fresnel.z - fresnel.y) *
                       pow(max(1 - saturate(-facing), 1e-4), max(fresnel.x, 0.01)) + fresnel.y;
  strength *= gloss * gloss * saturate(1 - place.w);
  float3 light = lerp(ground.rgb, sky.rgb, saturate(way.y * 0.5 * look.x + 0.5));
  float3 tint = lerp(float3(1, 1, 1), base.rgb * base.rgb, saturate(fresnel.w)) * look.yzw;
  return Finish(way, strength, max(tint, 0), light,
                min(sqrt(2 / (max(look.x, 0) + 2)), 0.95));
}
)hlsl";

// Water. Its waves are the sum of four that move on their own.
inline constexpr char kShineWaterPS[] = R"hlsl(
float2 Wave(float2 uv, uint i, bool upper) {
  float4 wave = waves[i];
  float4 found = first.Sample(detailed, float3(uv * wave.w * waves[0].x +
                                               waves[5].x * 0.0002 * wave.xy * waves[0].y, 0));
  return ((upper ? found.zw : found.xy) - 0.5) * wave.z;
}
Out main(float4 uv : TEXCOORD0, float4 open : TEXCOORD1, float4 normal : TEXCOORD2,
         float4 tangent : TEXCOORD3, float4 place : TEXCOORD4) {
  float3 seen = normalize(place.xyz - eye.xyz);
  float2 slope = Wave(uv.xy, 1, false) + Wave(uv.xy, 2, true) + Wave(uv.xy, 3, true) +
                 Wave(uv.xy, 4, true);
  slope *= 0.5 * waves[0].z;
  float3 bent = normalize(float3(slope.x, 1, slope.y));
  float facing = dot(seen, bent);
  float up = abs(normalize(seen - 2 * facing * bent).y);
  float strength = saturate((fresnel.z - fresnel.y) *
                                pow(max(1 - saturate(-facing), 1e-4), max(fresnel.x, 0.01)) +
                            fresnel.y);
  float clear = saturate(1 - place.w);
  float3 light = lerp(ground.rgb, sky.rgb, saturate(up * 0.5 * look.x + 0.5)) * open.x;
  // From above, water shows next to nothing of what is over it, and these waves would scatter
  // that. So there it reflects more than the title has it, with waves that are less steep.
  float above = saturate(-seen.y);
  slope *= lerp(1, 0.04, smoothstep(0.25, 0.7, above));
  bent = normalize(float3(slope.x, 1, slope.y));
  float3 way = seen - 2 * dot(seen, bent) * bent;
  way.y = max(abs(way.y), 0.01);
  way = normalize(way.x * to_world[0].xyz + way.y * to_world[1].xyz + way.z * to_world[2].xyz);
  float wanted = max(max(strength, 0.4 * smoothstep(0.1, 0.5, above)), 0.02);
  Out result;
  // The length of the way tells how much of that the title has.
  result.aim = float4(way * (1 + strength / wanted), wanted * clear);
  result.own = float4(light * strength * clear, 1);
  result.tint = float4(1, 1, 1, 1);
  return result;
}
)hlsl";

// Draws a flat picture of something far away, from where the sun is. See NativeIronManDraw.
inline constexpr char kImpostorPS[] = R"hlsl(
Texture2DArray<float4> outline : register(t1);
SamplerState smooth_one : register(s1);
void main(float4 uv : TEXCOORD0) {
  clip(outline.Sample(smooth_one, float3(uv.xy, 0)).w - 0.5);
}
)hlsl";

// Puts the reflections that rays have found in place of those that the title has made. t5 is
// what the rays have found, and how far that can be used.
// What suits reflect with path tracing, as a mean of this frame and the ones before. They are
// like mirrors with bent normals, and have one ray for each pixel. So each small move of them
// shows another point there, and all that changes what is around them, as fires and the light that
// is still being learned, would flicker. The suit mostly stays where it is on the screen, and its
// reflection is never clear enough to show where it does not. What was there before only counts as
// far as it is close to what is around the pixel now, so nothing stays behind.
inline constexpr char kShineSettleCS[] = R"hlsl(
cbuffer ShineSettings : register(b0) {
  row_major float4x4 to_place;
  row_major float4x4 to_pixel;
  uint2 full_size;
  uint2 past_size;
  float3 eye;
  uint frame;
  float3 exposure;
  uint epoch;
  float less;
  float water_at;
  uint past_known;
  uint unused;
};
Texture2D<float4> aim : register(t3);
Texture2D<float4> found : register(t5);
Texture2D<float4> tint : register(t6);
Texture2D<float4> past : register(t7);
RWTexture2D<unorm float4> result : register(u0);
uint Stir(uint h) {
  h ^= h >> 16;
  h *= 0x7feb352d;
  h ^= h >> 15;
  h *= 0x846ca68b;
  return h ^ h >> 16;
}
// As kShineApplyPS reads it. The roots keep a short flash from counting more than it looks like.
float3 Kept(float4 light) { return sqrt(saturate(light.rgb * light.w / 9)); }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  int2 pixel = int2(id.xy);
  result[id.xy] = float4(0, 0, 0, 0);
  // Only suits have no blur.
  if (aim.Load(int3(pixel, 0)).w <= 0.002 || tint.Load(int3(pixel, 0)).a > 0.002)
    return;
  float4 now = found.Load(int3(pixel, 0));
  if (now.w <= 0)
    return;
  float3 own = Kept(now), sum = float3(0, 0, 0), squares = float3(0, 0, 0);
  float count = 0;
  for (int y = -2; y <= 2; ++y)
    for (int x = -2; x <= 2; ++x) {
      float4 other = found.Load(int3(clamp(pixel + int2(x, y), int2(0, 0), int2(full_size) - 1), 0));
      if (other.w <= 0)
        continue;
      float3 value = Kept(other);
      sum += value;
      squares += value * value;
      count += 1;
    }
  float3 mean = sum / max(count, 1);
  float3 range = 1.5 * sqrt(max(squares / max(count, 1) - mean * mean, 0)) + 0.1 * mean + 0.01;
  own = clamp(own, mean - range, mean + range);
  if (past_known) {
    int2 then = int2((float2(pixel) + 0.5) * float2(past_size) / float2(full_size));
    float4 before = past.Load(int3(clamp(then, int2(0, 0), int2(past_size) - 1), 0));
    if (before.a > 0.5)
      own = lerp(clamp(before.rgb, mean - range, mean + range), own, 0.12);
  }
  // There are not many steps to keep it in, and it would not get past one otherwise.
  uint chance = Stir(id.x + Stir(id.y + Stir(frame)));
  float3 part = float3(uint3(chance, chance >> 10, chance >> 20) & 1023) / 1023 - 0.5;
  result[id.xy] = float4(saturate(own + part / 1023), 1);
}
)hlsl";

inline constexpr char kShineApplyPS[] = R"hlsl(
cbuffer ShineSettings : register(b0) {
  row_major float4x4 to_place;
  row_major float4x4 to_pixel;
  uint2 full_size;
  uint2 learn_size;
  float3 eye;
  uint frame;
  float3 exposure;
  uint epoch;
  float less;
  float water_at;
  uint mirrored;
  uint sky_taken;
};
Texture2D<float4> picture : register(t2);
Texture2D<float4> aim : register(t3);
Texture2D<float4> own : register(t4);
Texture2D<float4> found : register(t5);
Texture2D<float4> tint : register(t6);
Texture2D<float4> settled : register(t7);  // Of kShineSettleCS, with path tracing.
float4 main(float4 position : SV_Position) : SV_Target {
  int3 pixel = int3(int2(position.xy), 0);
  float4 light = found.Load(pixel);
  if (light.w <= 0)
    discard;
  float3 scale = max(exposure, 0.001);
  float3 color = picture.Load(pixel).rgb / scale;
  float4 look = tint.Load(pixel);
  if (sky_taken && look.a <= 0.002) {
    float4 steady = settled.Load(pixel);
    if (steady.a > 0.5)
      light = float4(steady.rgb * steady.rgb * 9, 1);
  }
  // With path tracing the title has not drawn its own, but for water.
  float3 before = sky_taken && look.a <= 0.98 ? float3(0, 0, 0) : own.Load(pixel).rgb;
  color = color * color + (light.rgb * look.rgb * aim.Load(pixel).w - before) * light.w;
  return float4(clamp(sqrt(max(color, 0)) * scale, 0, 4), 1);
}
)hlsl";

// Global illumination, after ray_light.hlsl: smooths it, and then changes the picture by it.
inline constexpr char kLightCommon[] = R"hlsl(
cbuffer LightSettings : register(b0) {
  row_major float4x4 to_place;
  uint2 full_size;
  uint2 half_size;
  float3 eye;
  uint epoch;
  float3 exposure;
  int shift;
  float3 ground;
  float reach;
  float3 sky;
  float from;
  float3 sun;
  float fade_end;
  float3 sunlight;
  uint apart;
  uint4 unused;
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
Texture2D<float4> picture : register(t2);
Texture2D<float4> change : register(t3);    // The light that is more or less, see ray_light.hlsl.
Texture2D<float2> sun_open : register(t4);  // Whether the sun shines on a pixel, with unused.x.
#define SURFACE_AT t5
)hlsl";
inline constexpr char kLightSmoothCS[] = R"hlsl(
RWTexture2D<float4> result : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  int2 pixel = int2(id.xy);
  float4 middle = change.Load(int3(pixel, 0));
  float z = DepthAt(pixel * 2);
  if (z <= 0 || middle.a <= 0) {
    result[id.xy] = middle;
    return;
  }
  Surface own = ReadSurface(pixel);
  float3 place = PlaceOf(FullPixel(pixel), z);
  float4 sum = float4(middle.rgb, 1) * 0.001;
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      int2 other = clamp(pixel + (int2(x, y) + shift) * int(apart), int2(0, 0),
                         int2(half_size) - 1);
      float4 value = change.Load(int3(other, 0));
      float other_z = DepthAt(FullPixel(other));
      float weight = value.a > 0 && other_z > 0
                         ? SamePart(own, place, ReadSurface(other), PlaceOf(FullPixel(other), other_z))
                         : 0;
      sum += float4(value.rgb, 1) * weight;
    }
  result[id.xy] = float4(sum.rgb / sum.w, middle.a);
}
)hlsl";
inline constexpr char kLightApplyPS[] = R"hlsl(
float4 main(float4 position : SV_Position) : SV_Target {
  int2 pixel = int2(position.xy);
  float z = DepthAt(pixel);
  if (z <= 0)
    discard;
  int2 corner;
  float sure;
  float4 corners = CornersOf(pixel, PlaceOf(pixel, z), corner, sure);
  float4 sum = float4(0, 0, 0, 0);
  for (int i = 0; i < 4; ++i) {
    int2 other = clamp(corner + int2(i & 1, i >> 1), int2(0, 0), int2(half_size) - 1);
    float4 value = change.Load(int3(other, 0));
    if (value.a > 0)
      sum += float4(value.rgb, 1) * corners[i];
  }
  if (sum.w <= 0)
    discard;
  float3 normal = SurfaceOf(corner, corners).normal;
  // How much light the title has on it tells what color it is, and that how much of the change
  // comes from it.
  float open = unused.x ? sun_open.Load(int3(pixel, 0)).x : 0.6;
  float3 lit = lerp(ground, sky, saturate(normal.y * 0.5 + 0.5)) +
               sunlight * (saturate(dot(normal, sun)) * open);
  float3 scale = max(exposure, 0.001);
  float3 color = picture.Load(int3(pixel, 0)).rgb / scale;
  color *= color;
  float3 own = min(color / max(lit, 0.02), 0.85);
  float3 changed = clamp(color + own * sum.rgb / sum.w, color * 0.15, color * 4 + 0.02);
  return float4(clamp(sqrt(max(changed, 0)) * scale, 0, 4), 1);
}
)hlsl";

}  // namespace ironman::d3d12
