// SPDX-License-Identifier: GPL-3.0-only
// Path tracing: the light of the sky, of all that the sun shines on and of what glows, by way
// of several surfaces. What comes straight from the sun is in the title's own picture, and
// that of lamps.h is added at the end. In five passes, each with a define of its own:
// SPREAD: which way each pixel faces, where each of them has a path.
// LEARN: keeps the colors of the level by place, for what rays hit that is not painted yet.
// PATHS: the light that comes to a pixel, by a few paths.
// PAST: the mean of that and of the frames before, and how far it can be off.
// SMOOTH: the mean of it on the same surface, over more of it where it can be further off.
#ifdef SPREAD
#define SURFACE_STEP 2
#endif
#include "path_read.hlsli"
cbuffer PassSettings : register(b1) {
  int shift;
  uint apart;
  uint first;  // Of the passes with SMOOTH.
};
RaytracingAccelerationStructure world : register(t0);
Texture2D<float4> found : register(t6);      // Of the pass before.
// Of the last frame: how far away each pixel was, less than 0 for what moves, and the mean of
// how bright it was, squared. For SMOOTH that of this one. Then the mean itself.
Texture2D<float2> past_away : register(t7);
Texture2D<float4> past_light : register(t8);
RWTexture2D<float4> result : register(u0);
RWTexture2D<float2> result_away : register(u3);
RWTexture2D<uint2> result_surface : register(u5);
#define PAINT_AT t10
#include "surface_read.hlsli"
#include "ray_places.hlsli"
#include "ray_memory.hlsli"

#include "ray_store.hlsli"
#include "ray_hits.hlsli"

// The colors without light of the level, by place too. The name, the color and what it gives off.
RWStructuredBuffer<uint4> materials : register(u2);
bool MaterialAt(float3 place, float3 normal, out float3 own, out float3 light) {
  own = float3(0.3, 0.3, 0.3);
  light = float3(0, 0, 0);
  for (uint kind = 0; kind < 3; ++kind) {
    uint spot = PlaceSpot(place, normal, kind), name = NameOf(spot);
    for (uint i = 0; i < 4; ++i) {
      uint4 entry = materials[(spot + i) & (kPlaces - 1)];
      if (entry.x == name) {
        own = min(Unpack(entry.y), 0.9);
        light = Unpack(entry.z) * 4;
        return true;
      }
    }
  }
  return false;
}
float2 Chances(uint seed) {
  uint chance = Stir(seed);
  return float2(chance & 0xffff, chance >> 16) / 65536;
}
float Bright(float3 light) { return dot(light, float3(0.3, 0.55, 0.15)); }

#if defined(SPREAD)
#include "lamp_light.hlsli"
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  int2 pixel = int2(id.xy);
  float z = DepthAt(pixel);
  Surface own = (Surface)0;
  if (z > 0) {
    own = SurfaceAt(pixel, PlaceOf(pixel, z));
    if (own.kind == 0)
      own.kind = 3;
  }
  result_surface[id.xy] = z > 0 ? PackSurface(own) : uint2(0, 0);
}

#elif defined(LEARN)
void LearnMaterial(float3 place, float3 normal, uint kind, float3 own, float3 light, uint chance) {
  static const float kShare[4] = {0.5, 0.2, 0.07, 0.025};
  static const uint kNext[4] = {2, 5, 16, 1};
  uint spot = PlaceSpot(place, normal, kind), name = NameOf(spot), stage = 0;
  uint at = (spot + (frame & 3)) & (kPlaces - 1);
  for (uint i = 0; i < 4; ++i) {
    uint here = (spot + i) & (kPlaces - 1);
    uint4 entry = materials[here];
    if (entry.x == name) {
      stage = entry.y >> 30;
      own = lerp(Unpack(entry.y), own, kShare[stage]);
      light = lerp(Unpack(entry.z), light, kShare[stage]);
      if (stage < 3 && (chance >> 8) % kNext[stage] == 0)
        ++stage;
      at = here;
      break;
    }
    if (entry.x == 0) {
      at = here;
      break;
    }
  }
  float part = float(chance & 0xff) / 256;
  materials[at] = uint4(name, Pack(own, part, stage), Pack(light, part, 0), 0);
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= learn_size))
    return;
  uint chance = Stir(id.x + Stir(id.y + Stir(frame)));
  float2 part = float2(chance & 0xffff, chance >> 16) / 65536;
  int2 pixel = min(int2((float2(id.xy) + part) * float2(full_size) / float2(learn_size)),
                   int2(full_size) - 1);
  float z = DepthAt(pixel);
  if (z <= 0 || color_depth.Load(int3(pixel, 0)) < z * 0.98)
    return;
  Surface own_surface = ReadSurface(pixel / SURFACE_STEP);
  float3 place = PlaceOf(pixel, z);
  float away = length(place);
  if (own_surface.kind != 1 || away > 1200)
    return;
  float3 own = color.Load(int3(pixel, 0)).rgb, light = glow.Load(int3(pixel, 0)).rgb * 4;
  own *= own;
  light *= light / 4;  // As it is kept, for MaterialAt.
  if (away < 120)
    LearnMaterial(eye + place, own_surface.flat_normal, 0, own, light, Stir(chance));
  if (away < 500)
    LearnMaterial(eye + place, own_surface.flat_normal, 1, own, light, Stir(chance + 1));
  LearnMaterial(eye + place, own_surface.flat_normal, 2, own, light, Stir(chance + 2));
}

#elif defined(PATHS)
static const float kReach = 500;
float3 Around(float3 normal, float2 chances) {
  float3 side = normalize(abs(normal.z) < 0.9 ? cross(normal, float3(0, 0, 1))
                                              : cross(normal, float3(1, 0, 0)));
  float flat_part = sqrt(chances.x), angle = 6.2831853 * chances.y;
  return side * (flat_part * cos(angle)) + cross(normal, side) * (flat_part * sin(angle)) +
         normal * sqrt(max(1 - chances.x, 0));
}
// Hundreds of paths can come to one place at once, so each may only change it a little.
void Store(float3 place, float3 normal, uint kind, float3 light, uint chance) {
  static const float kShare[4] = {0.5, 0.2, 0.07, 0.02};
  static const uint kNext[4] = {2, 5, 16, 1};
  uint spot = PlaceSpot(place, normal, kind), name = NameOf(spot), stage = 0;
  uint at = (spot + (frame & 3)) & (kPlaces - 1);
  for (uint i = 0; i < 4; ++i) {
    uint here = (spot + i) & (kPlaces - 1);
    uint2 entry = stored[here];
    if (entry.x == name) {
      stage = entry.y >> 30;
      light = lerp(Unpack(entry.y), light, kShare[stage]);
      if (stage < 3 && (chance >> 8) % kNext[stage] == 0)
        ++stage;
      at = here;
      break;
    }
    if (entry.x == 0) {
      at = here;
      break;
    }
  }
  stored[at] = uint2(name, Pack(light, float(chance & 0xff) / 256, stage));
}
void StoreAll(float3 place, float3 normal, float3 light, uint chance) {
  float away = length(place - eye);
  if (away < 200)
    Store(place, normal, 0, light, Stir(chance));
  Store(place, normal, 1, light, Stir(chance + 1));
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  result[id.xy] = float4(0, 0, 0, 0);
  int2 pixel = FullPixel(int2(id.xy));
  float z = DepthAt(pixel);
  if (z <= 0)
    return;
  float3 place = ExactPlaceOf(pixel, z);
  float away = length(place);
  Surface own = ReadSurface(int2(id.xy));
  static const uint kOrder[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  uint order = kOrder[(id.y & 3) * 4 + (id.x & 3)];
  float brightest = 4 * (max(sky.r, max(sky.g, sky.b)) +
                         max(sunlight.r, max(sunlight.g, sunlight.b))) + 1;
  float3 sum = float3(0, 0, 0);
  for (uint path = 0; path < paths; ++path) {
    // The first turn fills all ways evenly, over the square of pixels and over the frames.
    uint index = order + 16 * ((frame * paths + path) & 1023);
    float2 chances = frac(0.5 + float(index) * float2(0.7548776662, 0.5698402910));
    float3 from = place + own.flat_normal * (0.02 + 0.002 * away), normal = own.normal;
    float3 through = float3(1, 1, 1), light = float3(0, 0, 0);
    // The same as it comes to the first place that the path gets to, for what is stored there.
    float3 first_place = float3(0, 0, 0), first_normal = float3(0, 0, 1);
    float3 first_through = float3(1, 1, 1), first_light = float3(0, 0, 0);
    bool store = false;
    for (uint turn = 0; turn < bounces; ++turn) {
      float3 way = Around(normal, chances);
      if (turn == 0)  // Not into its own triangle.
        way -= 2 * min(dot(way, own.flat_normal), 0) * own.flat_normal;
      way = normalize(way);
      Hit hit = Cast(from, way, 0, kReach, 3 | kHoled);
      store = store || turn == 1;
      if (!hit.any) {
        float3 open = lerp(ground, sky, smoothstep(-0.05, 0.05, way.y));
        light += through * open;
        first_light += first_through * open;
        break;
      }
      float3 at = from + way * hit.at, its_color, its_light;
      bool painted = PaintedAt(hit, its_color, its_light);
      if (!painted && !hit.moves)
        MaterialAt(eye + at, hit.normal, its_color, its_light);
      normal = hit.normal;
      from = at + normal * (0.01 + 0.002 * hit.at);
      float facing = dot(normal, sun);
      float3 here = its_light;
      if (facing > 0) {
        if (Open(from, sun, 0, kReach))
          here += its_color * sunlight * facing;
      }
      chances = Chances(id.x + Stir(id.y + Stir(frame * 64 + path * 8 + turn)));
      light += through * here;
      through *= its_color;
      if (turn == 0) {
        first_place = eye + at;
        first_normal = normal;
      } else {
        first_light += first_through * here;
        first_through *= its_color;
      }
      // At the last turn, all that came there before by way of any number of others. Places of
      // the larger kind can have both sides of a wall in them.
      if (turn + 1 == bounces) {
        float3 kept, side = float3(chances, frac(chances.x * 7.3 + chances.y * 3.1)) - 0.5;
        side -= normal * dot(side, normal);
        // Some compilers look at both sides of an or, and the second would take the first away.
        bool known = StoredAt(eye + at + side * kCells[0], normal, 0, kept);
        if (!known)
          known = StoredAt(eye + at, normal, 0, kept);
        if (known) {
          kept = min(kept, brightest);
          light += through * kept;
          first_light += first_through * kept;
        }
      }
    }
    light = min(light, brightest);
    if (store)
      StoreAll(first_place, first_normal, min(first_light, brightest),
               Stir(id.x + Stir(id.y + Stir(frame * 64 + path + 32))));
    sum += light;
  }
  sum /= float(max(paths, 1));
  if (own.kind == 1)
    StoreAll(eye + place, own.flat_normal, sum, Stir(id.y + Stir(id.x + Stir(frame))));
  result[id.xy] = float4(sum, 1);
}

#elif defined(PAST)
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  float4 now = found.Load(int3(id.xy, 0));
  int2 pixel = FullPixel(int2(id.xy));
  float z = DepthAt(pixel);
  if (z <= 0 || now.a <= 0) {
    result[id.xy] = float4(0, 0, 0, 0);
    result_away[id.xy] = float2(0, 0);
    return;
  }
  float3 place = PlaceOf(pixel, z);
  bool moves = ReadSurface(int2(id.xy)).kind == 2;
  float4 sum = float4(0, 0, 0, 0);
  float whole = 0, squares = 0;
  // Where the same place was on the screen. The suit mostly stays where it is there, so what
  // moves is looked for at the same pixel too.
  for (uint attempt = 0; attempt < (moves ? 2u : 1u) && past_known && whole < 0.05; ++attempt) {
    float2 at = float2(id.xy);
    float expected = length(place);
    if (attempt == 0) {
      float3 then = place + moved;
      float4 on_screen = mul(float4(then, 1), to_past);
      if (on_screen.w <= 0)
        continue;
      at = (on_screen.xy / on_screen.w - 0.5) / float(SURFACE_STEP);
      expected = length(then);
    }
    int2 low = int2(floor(at));
    float2 part = at - float2(low);
    for (int i = 0; i < 4; ++i) {
      int2 beside = int2(i & 1, i >> 1), other = low + beside;
      if (any(other < 0) || any(other >= int2(half_size)))
        continue;
      float2 there_all = past_away.Load(int3(other, 0));
      float there = there_all.x;
      if (there == 0 || (there < 0) != moves || abs(abs(there) - expected) > 0.03 * expected + 0.03)
        continue;
      float weight = (beside.x ? part.x : 1 - part.x) * (beside.y ? part.y : 1 - part.y);
      sum += past_light.Load(int3(other, 0)) * weight;
      squares += there_all.y * weight;
      whole += weight;
    }
  }
  float count = 0;
  float3 before = float3(0, 0, 0);
  if (whole >= 0.05) {
    before = sum.rgb / whole;
    count = sum.a / whole;
  }
  count = min(count + 1, float(moves ? min(most_past, 12) : most_past));
  result[id.xy] = float4(lerp(before, now.rgb, 1 / count), count);
  float square = Bright(now.rgb) * Bright(now.rgb);
  result_away[id.xy] = float2(moves ? -length(place) : length(place),
                              lerp(whole >= 0.05 ? squares / whole : square, square, 1 / count));
}

#else
// How far the mean of a pixel can be from what it will be with more frames, squared.
float OffBy(int2 pixel) {
  float sum = 0, all = 0, mean = 0, squares = 0, least = 64;
  for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x) {
      int2 other = clamp(pixel + int2(x, y), int2(0, 0), int2(half_size) - 1);
      float4 value = found.Load(int3(other, 0));
      if (value.a <= 0)
        continue;
      float bright = Bright(value.rgb);
      sum += max(past_away.Load(int3(other, 0)).y - bright * bright, 0) / value.a;
      mean += bright;
      squares += bright * bright;
      least = min(least, value.a);
      all += 1;
    }
  if (all <= 0)
    return 0;
  mean /= all;
  // A few frames do not tell it yet, but the pixels around this one do.
  return max(sum, least < 4 ? max(squares - mean * mean * all, 0) : 0) / all;
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  int2 pixel = int2(id.xy);
  float4 middle = found.Load(int3(pixel, 0));
  float z = DepthAt(FullPixel(pixel));
  Surface own = ReadSurface(pixel);
  if (z <= 0 || own.kind == 0 || middle.a <= 0) {
    result[id.xy] = middle;
    return;
  }
  // After the first of these passes that is in alpha, where the number of frames was.
  float off_by = first != 0 ? OffBy(pixel) : middle.a;
  float bright = Bright(middle.rgb), most = 3 * sqrt(off_by) + 0.08 * bright + 0.002;
  float3 place = PlaceOf(FullPixel(pixel), z);
  float4 sum = float4(middle.rgb, 1) * 0.01;
  float squares = 0.0001;
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      int2 other = clamp(pixel + (int2(x, y) + shift) * int(apart), int2(0, 0),
                         int2(half_size) - 1);
      float other_z = DepthAt(FullPixel(other));
      float4 value = found.Load(int3(other, 0));
      if (other_z <= 0 || value.a <= 0)
        continue;
      float weight = SamePart(own, place, ReadSurface(other), PlaceOf(FullPixel(other), other_z));
      weight *= exp(-abs(Bright(value.rgb) - bright) / most);
      if (first != 0)  // What has a mean of more frames counts for more.
        weight *= min(value.a, 8) / 8;
      sum += float4(value.rgb, 1) * weight;
      squares += weight * weight;
    }
  result[id.xy] = float4(sum.rgb / sum.w, max(off_by * squares / (sum.w * sum.w), 1e-4));
}
#endif
