// SPDX-License-Identifier: GPL-3.0-only
// What suits, metal and water reflect, in two passes, see ray_tracing.h.
// With LEARN: keeps the light of what the picture shows in a memory that goes by place, so that
// it is still known when it is out of view. Without: a ray from each shiny pixel to what it
// reflects. The light of that is taken from the picture, or else from the memory.
// With PAINTED, for path tracing: what the picture does not have gets the sun, the lights and
// what paths have found there, with its own color, see ray_hits.hlsli and ray_store.hlsli.
cbuffer ShineSettings : register(b0) {
  row_major float4x4 to_place;  // From a pixel and its depth to the world, from the camera.
  row_major float4x4 to_pixel;  // And back.
  uint2 full_size;
  uint2 learn_size;
  float3 eye;       // Where the camera is in the world.
  uint frame;
  float3 exposure;  // The picture has the square roots of light times this.
  uint epoch;       // Another one has nothing to do with what was learned before.
  float less;       // Water has things only this part as far below it as they are above it.
  float water_at;   // How high the water is, from the camera.
  uint mirrored;    // Whether there is a picture of what moves, as water has it.
  uint unused;
};
RaytracingAccelerationStructure world : register(t0);
Texture2D<float4> picture : register(t2);
Texture2D<float4> aim : register(t3);     // The way of the reflection, and how strong it is.
Texture2D<float4> own : register(t4);     // What the title has made of it.
Texture2D<float> shiny_depth : register(t5);
Texture2D<float4> tint : register(t6);    // Its alpha is how blurred the reflection is.
Texture2D<float4> mirror : register(t7);  // That picture, of half size, and its depths.
Texture2D<float> mirror_depth : register(t8);
RWTexture2D<float4> result : register(u0);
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

#ifndef LEARN
#define LAMPS_AT b1
#include "lamp_list.hlsli"
#endif
#include "ray_memory.hlsli"
#ifdef PAINTED
#define PAINT_AT t9
#include "ray_store.hlsli"
#include "ray_hits.hlsli"
#endif
float3 PlaceOf(int2 pixel, float z) {
  float4 place = mul(float4(float2(pixel) + 0.5, z, 1), to_place);
  return place.xyz / place.w;
}
float3 LightOf(int2 pixel) {
  // With HDR the picture goes on above white. The memory has light that comes back from things,
  // and a glint in it would light up what is around it.
#ifdef LEARN
  const float most = 1;
#else
  const float most = 2;
#endif
  float3 color = min(picture.Load(int3(pixel, 0)).rgb, most) / max(exposure, 0.001);
  return color * color;
}
#ifdef LEARN
// Hundreds of pixels can go into one cell at once, so each may only change it a little. It would
// be another color in each frame otherwise.
void Learn(int3 cell, uint kind, float3 light, uint chance) {
  static const float kShare[4] = {0.5, 0.2, 0.07, 0.025};
  static const uint kNext[4] = {2, 5, 16, 1};  // How many it takes, in the mean.
  uint stage = 0;
  uint spot = Spot(cell, kind), name = NameOf(spot);
  uint at = (spot + (frame & 3)) & (kEntries - 1);  // Where none is free.
  for (uint i = 0; i < 4; ++i) {
    uint here = (spot + i) & (kEntries - 1);
    uint2 entry = memory[here];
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
  memory[at] = uint2(name, Pack(light, float(chance & 0xff) / 256, stage));
}

// Of the same places in the sky each time, those that are known.
void LearnMeanSky() {
  float4 sum = float4(0, 0, 0, 0);
  [loop] for (uint i = 0; i < 48; ++i) {
    float up = 0.15 + 0.7 * (float(i) + 0.5) / 48, turn = 2.3999632 * float(i);
    float flat_part = sqrt(1 - up * up);
    float3 light;
    if (Recall(int3(floor(float3(flat_part * cos(turn), up, flat_part * sin(turn)) * kSky)), 2,
               light))
      sum += float4(light, 1);
  }
  if (sum.w < 1)
    return;
  float4 before = MeanSky();
  float3 mean = before.w > 0 ? lerp(before.rgb, sum.rgb / sum.w, 0.01) : sum.rgb / sum.w;
  memory[kEntries + 2] = asuint(mean.rg);
  memory[kEntries + 3] = uint2(asuint(mean.b), asuint(1.0));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= learn_size))
    return;
  if (all(id.xy == 0))
    LearnMeanSky();
  uint chance = Stir(id.x + Stir(id.y + Stir(frame)));
  float2 part = float2(chance & 0xffff, chance >> 16) / 65536;
  int2 pixel = min(int2((float2(id.xy) + part) * float2(full_size) / float2(learn_size)),
                   int2(full_size) - 1);
  float3 light = LightOf(pixel);
  float z = DepthAt(pixel);
  if (z <= 0) {
    float3 along = normalize(PlaceOf(pixel, 0.5));
    Learn(int3(floor(along * kSky)), 2, light, Stir(chance));
    return;
  }
  float3 place = PlaceOf(pixel, z);
  float away = length(place);
  if (away > kWaterFar)
    return;
  // Not what moves: it will be somewhere else.
  RayDesc ray;
  ray.Origin = float3(0, 0, 0);
  ray.Direction = place / away;
  ray.TMin = max(away * 0.97 - 0.05, 0);
  ray.TMax = away * 1.03 + 0.05;
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
           RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, kMoving, ray);
  query.Proceed();
  if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    return;
  // From further away, each pixel would be in another small cell, and there is no memory for all.
  if (away < 120)
    Learn(int3(floor((eye + place) / kSmall)), 0, light, Stir(chance));
  if (away < 500)
    Learn(int3(floor((eye + place) / kLarge)), 1, light, Stir(chance + 1));
  Learn(int3(floor((eye + place) / kHuge)), 3, light, Stir(chance + 2));
}
#else
// The mean of the eight cells around a place, of those that are known, and how much that is.
float4 Around(float3 place, uint kind) {
  float3 low = floor(place - 0.5), part = place - 0.5 - low;
  float4 sum = float4(0, 0, 0, 0);
  for (uint i = 0; i < 8; ++i) {
    uint3 corner = uint3(i & 1, i >> 1 & 1, i >> 2);
    float3 share = lerp(1 - part, part, float3(corner));
    float weight = share.x * share.y * share.z;
    float3 light;
    if (Recall(int3(low) + int3(corner), kind, light))
      sum += float4(light, 1) * weight;
  }
  return float4(sum.rgb / max(sum.w, 1e-4), sum.w);
}
// The light that the picture has for a place, and how far that can be used: not where something
// else is in front of it, and less at the edges.
float4 InPicture(float3 place, bool sky) {
  float4 on_screen = mul(float4(place, 1), to_pixel);
  if (on_screen.w <= 0)
    return float4(0, 0, 0, 0);
  float3 at = on_screen.xyz / on_screen.w;
  float2 edge = min(at.xy, float2(full_size) - at.xy) / (0.06 * float(full_size.y));
  float inside = saturate(min(edge.x, edge.y));
  if (inside <= 0)
    return float4(0, 0, 0, 0);
  int2 pixel = int2(at.xy);
  float z = DepthAt(pixel);
  if (sky ? z > 0 : abs(z - at.z) > 0.03 * at.z)
    return float4(0, 0, 0, 0);
  return float4(LightOf(pixel), inside);
}

// The light of something where a ray hits a side of it that the picture does not have, as what
// water has of a helicopter above it. What the picture has of the same thing at that spot is
// close to it. Otherwise it is only a dark shape.
float3 HiddenLight(float3 place, bool moves) {
  float4 on_screen = mul(float4(place, 1), to_pixel);
  if (on_screen.w > 0) {
    float3 at = on_screen.xyz / on_screen.w;
    int2 pixel = int2(floor(at.xy));
    if (all(pixel >= 0) && all(pixel < int2(full_size))) {
      float z = DepthAt(pixel);
      if (z > 0) {
        float3 there = PlaceOf(pixel, z);
        float apart = length(there - place), away = length(there);
        if (apart < 4 + 0.03 * away)
          return LightOf(pixel);
        if (moves && apart < 40) {
          // Vehicles are larger. Whether it is one that is there, and not what is behind it.
          RayDesc ray;
          ray.Origin = float3(0, 0, 0);
          ray.Direction = there / away;
          ray.TMin = max(away * 0.97 - 0.3, 0);
          ray.TMax = away * 1.03 + 0.3;
          RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
                   RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> same;
          same.TraceRayInline(world, RAY_FLAG_NONE, kMoving, ray);
          same.Proceed();
          if (same.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
            return LightOf(pixel);
        }
      }
    }
  }
  float3 dim = MeanSky().rgb * 0.2;
  if (moves)
    return dim;
  float4 near_it = Around((eye + place) / kHuge, 3);
  return lerp(dim, near_it.rgb, saturate(near_it.w * 4));
}

// What moves, from the side that water has of it, see ray_tracing.h. Gives 1 in w if it is there.
float4 MirrorLight(float3 place) {
  if (!mirrored)
    return float4(0, 0, 0, 0);
  place.y = water_at - less * (place.y - water_at);
  float4 on_screen = mul(float4(place, 1), to_pixel);
  if (on_screen.w <= 0)
    return float4(0, 0, 0, 0);
  int2 middle = int2(floor(on_screen.xy / on_screen.w * 0.5));
  int2 size = int2(full_size + 1) / 2;
  // At its edge the ray can be just beside it.
  static const int2 kBeside[5] = {int2(0, 0), int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
  for (uint i = 0; i < 5; ++i) {
    int2 pixel = middle + kBeside[i];
    if (all(pixel >= 0) && all(pixel < size) && mirror_depth.Load(int3(pixel, 0)) > 0) {
      float3 color = mirror.Load(int3(pixel, 0)).rgb / max(exposure, 0.001);
      return float4(color * color, 1);
    }
  }
  return float4(0, 0, 0, 0);
}

// How far the reflections of the pixels beside this one go apart, for each unit of distance.
float SpreadOf(int2 pixel, float3 along) {
  float most = 0;
  static const int2 kBeside[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
  for (uint i = 0; i < 4; ++i) {
    float4 other = aim.Load(int3(clamp(pixel + kBeside[i], int2(0, 0), int2(full_size) - 1), 0));
    if (other.w > 0)
      most += 0.25 * length(normalize(other.xyz) - along);
  }
  return most;
}

// What glows, as something shiny shows it: a spot that is as wide as the surface is dull. The
// lights are not in the picture that the reflections are taken from. Eyes and the chest are a
// part of the suit itself.
float3 Highlights(float3 from, float3 along, float blur) {
#ifdef PAINTED
  // Not as small and bright as it could be: the lights of flames move all the time, and on a suit
  // that is like a mirror each of them would flash.
  const float sharpest = 70, brightest = 10;
#else
  const float sharpest = 500, brightest = 40;
#endif
  float power = clamp(2 / max(blur * blur, 1e-4) - 2, 6, sharpest);
  float3 sum = float3(0, 0, 0), strongest_at = float3(0, 0, 0);
  float strongest = 0, whole = 0, inside = 0;
  for (uint i = 0; i < lamp_frame.count; ++i) {
    Lamp lamp = lamps[i];
    if (lamp.narrow > -1)
      continue;
    // The place on the line of the light that is the closest to the ray.
    float3 line_way = lamp.to - lamp.from, start = lamp.from - from;
    float slant = dot(line_way, along), size = dot(line_way, line_way);
    float part = saturate((dot(start, along) * slant - dot(start, line_way)) /
                          max(size - slant * slant, 1e-6));
    float3 to_light = start + line_way * part;
    float off = length(to_light);
    // It shows from further away than it lights.
    float light = saturate(1 - off / (2 * lamp.radius));
    // A light with a size shows as a larger spot, which is as bright.
    float wide = lamp.size / max(off, 0.1);
    float bend = max(1 - saturate(dot(to_light, along) / max(off, 1e-4)) - wide * wide * 0.5, 0);
    float spot = min((power + 2) * 0.5, brightest) * exp(-power * bend);
    float3 more = lamp.color * (light * light * spot);
    float much = max(more.r, max(more.g, more.b));
#ifdef PAINTED
    // One ray for all would be for another one from frame to frame.
    float least = off - lamp.inside;
    if (much > 0.05 && least > 0.1) {
      if (!Open(from, to_light / off, 0.05, least, kStill | kHoled))
        continue;
    }
#endif
    sum += more;
    whole += much;
    if (much > strongest) {
      strongest = much;
      strongest_at = to_light;
      inside = lamp.inside;
    }
  }
  if (strongest < 0.01)
    return float3(0, 0, 0);
#ifdef PAINTED
  // Many at once do not get brighter without end.
  return sum / (1 + max(sum.r, max(sum.g, sum.b)) / 2.5);
#else
  // One ray, to the one that counts the most.
  RayDesc ray;
  ray.Origin = from;
  float off = length(strongest_at);
  ray.Direction = strongest_at / max(off, 1e-4);
  ray.TMin = 0.05;
  ray.TMax = max(off - inside, 0.06);
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
           RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, kStill, ray);
  query.Proceed();
  if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    sum *= 1 - strongest / whole;
  return min(sum, 12);
#endif
}

#ifdef PAINTED
// What paths have found to come to a place: the mean of the eight cells around it, and how much
// of that is known.
float4 StoredAround(float3 place, float3 normal, uint kind) {
  float3 scaled = place / kCells[kind], low = floor(scaled - 0.5), part = scaled - 0.5 - low;
  float4 sum = float4(0, 0, 0, 0);
  for (uint i = 0; i < 8; ++i) {
    uint3 corner = uint3(i & 1, i >> 1 & 1, i >> 2);
    float3 share = lerp(1 - part, part, float3(corner)), light;
    // The step that PlaceSpot takes along the normal is a part of `place` here.
    if (StoredAt((low + float3(corner) + 0.5) * kCells[kind] - normal * 0.07, normal, kind, light))
      sum += float4(light, 1) * (share.x * share.y * share.z);
  }
  return float4(sum.rgb / max(sum.w, 1e-4), sum.w);
}
// What is where a ray hits nothing. The title has no reflection of its own with path tracing, so
// there always is something: the sky that was seen, or the light that it gives.
float3 OpenLight(float3 way) {
  float4 mean = MeanSky();
  float3 above = mean.w > 0 ? mean.rgb : lamp_frame.sky.rgb;
  return lerp(lamp_frame.ground.rgb, above, smoothstep(-0.05, 0.05, way.y));
}
// The light that something gives back where a ray hits it. False where it has no color yet.
// `near_suit` is for a part of a suit that another part shows. Its own lights are right there, and
// Highlights has them.
bool HitLight(Hit hit, float3 place, bool near_suit, out float3 light) {
  float3 own;
  if (!PaintedAt(hit, own, light))
    return false;
  float3 normal = hit.normal, lit = (lamp_frame.ground.rgb + lamp_frame.sky.rgb) * 0.15;
  float3 from = place + normal * (0.01 + 0.002 * hit.at);
  float4 wide = StoredAround(eye + place + normal * 0.07, normal, 1);
  lit = lerp(lit, wide.rgb, saturate(wide.w * 2));
  float4 near_it = StoredAround(eye + place + normal * 0.07, normal, 0);
  lit = lerp(lit, near_it.rgb, saturate(near_it.w * 2));
  float3 sun = float3(lamp_frame.exposure.w, lamp_frame.ground.w, lamp_frame.sky.w);
  float facing = dot(normal, sun);
  if (facing > 0) {
    if (Open(from, sun, 0, 500))
      lit += lamp_frame.sunlight.rgb * facing;
  }
  // All that count are looked for. With only some of them it would flicker, as it is not always
  // the same ones.
  for (uint i = 0; i < lamp_frame.count && !near_suit; ++i) {
    float3 to_light;
    float3 more = LightFrom(lamps[i], place, to_light);
    more *= Facing(normal, to_light);
    float much = max(more.r, max(more.g, more.b));
    if (much < 0.004)
      continue;
    float off = length(to_light), most = off - lamps[i].inside;
    if (much > 0.03 && most > 0.05) {
      if (!Open(from, to_light / off, 0, most))
        continue;
    }
    lit += more;
  }
  light += own * lit;
  return true;
}
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  int2 pixel = int2(id.xy);
  float4 way = aim.Load(int3(pixel, 0));
  float z = shiny_depth.Load(int3(pixel, 0));
  // What is in front of it hides it.
  if (way.w <= 0.002 || z <= 0 || z < DepthAt(pixel) * 0.98) {
    result[id.xy] = float4(0, 0, 0, 0);
    return;
  }
  float blur = tint.Load(int3(pixel, 0)).a;
  bool water = blur > 0.98;
  if (water)
    blur = 0;
  float3 place = PlaceOf(pixel, z);
  float away = length(place);
  RayDesc ray;
  ray.Origin = float3(0, 0, 0);
  ray.Direction = place / away;
  // Without the rounding that depth has, as in ray_tracing.hlsl.
  ray.TMin = max(away * 0.98 - 0.05, 0);
  ray.TMax = away * 1.02 + 0.05;
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> exact;
  exact.TraceRayInline(world, RAY_FLAG_NONE, kStill | kMoving, ray);
  exact.Proceed();
  if (!water && exact.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    away = exact.CommittedRayT();
  float3 seen = ray.Direction, along = normalize(way.xyz);
#ifdef PAINTED
  // Its bent normals can send a ray into the surface that it comes from.
  Hit base = Cast(float3(0, 0, 0), seen, ray.TMin, ray.TMax, kStill | kMoving);
  if (!water && base.any) {
    float off = dot(along, base.normal);
    if (off < 0.05)
      along = normalize(along + base.normal * (0.05 - off));
  }
#endif
  float3 between = along - seen;
  ray.Origin = seen * away + between / max(length(between), 1e-3) * (0.03 + 0.002 * away);
  ray.Direction = along;
  ray.TMin = 0.02;
  ray.TMax = water ? kWaterFar : kFar;
#ifdef PAINTED
  Hit still = Cast(ray.Origin, along, ray.TMin, ray.TMax, kStill | kHoled);
  bool solid = still.any;
  float distance = still.at;
#else
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, kStill, ray);
  query.Proceed();
  bool solid = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
  float distance = solid ? query.CommittedRayT() : ray.TMax;
#endif
  // A suit does not reflect itself: its triangles are too coarse for its bent normals. What is
  // on water or beside it is never a part of it. With path tracing an arm can be in the chest.
#ifdef PAINTED
  ray.TMin = water ? 0.02 : 0.2;
#else
  ray.TMin = water ? 0.02 : 3;
#endif
  ray.TMax = max(distance, ray.TMin);
  if (water) {
    // A true mirror image is as far below the water as the thing is above it, so from above, one
    // of a figure would be tiny. There it is as if all were less high: a steeper ray does that.
    // What stands in the way of this other ray counts too.
    ray.Direction = normalize(float3(along.x, along.y / less, along.z));
    ray.TMax = kWaterFar;
  }
#ifdef PAINTED
  Hit figure_hit = Cast(ray.Origin, ray.Direction, ray.TMin, ray.TMax,
                        water ? kStill | kMoving : kMoving);
  bool moves = figure_hit.any && figure_hit.moves;
  float figure_at = figure_hit.at;
#else
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> moving;
  moving.TraceRayInline(world, RAY_FLAG_NONE, water ? kStill | kMoving : kMoving, ray);
  moving.Proceed();
  bool moves = moving.CommittedStatus() == COMMITTED_TRIANGLE_HIT &&
               (moving.CommittedInstanceContributionToHitGroupIndex() & 2);
  float figure_at = moves ? moving.CommittedRayT() : 0;
#endif
  float4 figure = float4(0, 0, 0, 0);
  // For the log, see kWaterCounts.
  if (water && all((id.xy & 7) == 0)) {
    uint old;
    InterlockedAdd(memory[kEntries].x, 1, old);
    if (solid)
      InterlockedAdd(memory[kEntries].y, 1, old);
    if (moves)
      InterlockedAdd(memory[kEntries + 1].x, 1, old);
    memory[kEntries + 1].y = asuint(eye.y + seen.y * away);  // How high the water is.
  }
  if (moves) {
    float3 hit = ray.Origin + ray.Direction * figure_at;
    if (water)
      figure = MirrorLight(hit);
#ifdef PAINTED
    float3 painted;
    if (figure.w <= 0) {
      if (HitLight(figure_hit, hit, !water && figure_at < 3, painted)) {
        // Next to a suit is mostly the suit, which shines there too.
        if (!water && figure_at < 3)
          painted += 0.4 * OpenLight(reflect(ray.Direction, figure_hit.normal));
        figure = float4(painted, 1);
      }
    }
#endif
    if (figure.w <= 0)
      figure = float4(HiddenLight(hit, true), 1);
  }

  float4 known, now;
  // Bent normals can send a ray into the surface that it comes from.
  if (solid && !water && distance < 0.1 + 0.004 * away) {
    result[id.xy] = float4(0, 0, 0, 0.002);  // Next to none, but it is there, for kShineSettleCS.
    return;
  }
  if (solid) {
    float3 hit = ray.Origin + along * distance;
    // A suit is round, so one pixel of it can show a lot of what is around it. A single point
    // of that would be another one with each small move, so it takes the mean of a cell then.
    float wide_by = (SpreadOf(pixel, along) + blur * 0.5) * distance;
    now = InPicture(hit, false);
    known = Around((eye + hit) / kSmall, 0);
    float4 wide = Around((eye + hit) / kLarge, 1);
    float sure = saturate(known.w * 4);
    if (wide.w > 0.1)
      sure *= saturate(1.5 - wide_by / 2);
    known = float4(lerp(wide.rgb, known.rgb, sure), max(sure, saturate(wide.w * 4)));
    now.w *= max(saturate(1.5 - wide_by / 0.2), 1 - known.w);
#ifdef PAINTED
    // Where one pixel has a lot of it, a single place would be another color with each small move.
    float3 painted;
    if (HitLight(still, hit, false, painted))
      known = float4(lerp(painted, known.rgb, (1 - saturate(1.5 - wide_by / 0.4)) * known.w), 1);
#endif
    // The sky would show through what is not known otherwise.
    if (water && known.w < 1)
      known = float4(lerp(HiddenLight(hit, false), known.rgb, known.w), 1);
  } else {
    now = InPicture(ray.Origin + along * 5000, true);
    // Below, something is missing. Only the title's own reflection is left for that.
    known = Around(along * kSky, 2);
    known.w = saturate(known.w * (water ? 1 : 4)) * (water ? 1 : saturate(along.y * 8));
    // The camera seldom looks up, so the sky above is mostly not known, and what is known would
    // be patches of other colors in the water. So for that it is the mean everywhere.
    float4 mean = MeanSky();
    if (water && mean.w > 0) {
      float high = smoothstep(0.15, 0.5, along.y);
      known = float4(lerp(mean.rgb, known.rgb, smoothstep(0, 1, known.w) * (1 - high)), 1);
      now.w *= 1 - high;
    }
#ifdef PAINTED
    if (!water) {
      known.w *= 1 - smoothstep(0.15, 0.5, along.y);  // As for water, or there are patches.
      known = float4(lerp(OpenLight(along), known.rgb, known.w), 1);
    }
#endif
  }
  now = lerp(now, float4(figure.rgb, 1), figure.w);
  float sure = now.w + known.w * (1 - now.w);
  float3 light = (now.rgb * now.w + known.rgb * known.w * (1 - now.w)) / max(sure, 1e-4);
  if (water) {
    // It is stronger than that of the title, so all of it has to be new. Where nothing is known,
    // that is the color that the title has for the sky.
    float share = max((length(way.xyz) - 1) * way.w, 0.005);
    light = lerp(own.Load(int3(pixel, 0)).rgb / share, light, sure);
    sure = 1;
  }
  light = min(light, 4);
  // It counts in full, however little is known of the rest.
  float3 spots = Highlights(seen * away + between / max(length(between), 1e-3) *
                                              (0.03 + 0.002 * away),
                            along, blur);
  if (any(spots > 0)) {
    float least = max(sure, 0.2);
    light = (light * sure + spots) / least;
    sure = least;
  }
  result[id.xy] = float4(light, sure);
}
#endif
