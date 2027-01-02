// SPDX-License-Identifier: GPL-3.0-only
// The lights of lamps.h with rays, in four passes, each with a define of its own:
// DIRECT: what comes to a pixel straight from the lights. Each has a size, so its shadows are
// sharp close to what makes them and soft further away. Where more lights reach a pixel than it
// has rays, it picks some by chance, the strong ones more often, so that the mean is right.
// BOUNCE: what comes from the lights by way of something else, for each second pixel. With
// PAINTED, for path tracing, by way of several things, which all have their own color.
// PAINTED also has DIRECT find leaves, fences and grass, see ray_hits.hlsli.
// SMOOTH: the mean of what BOUNCE found on the same surface, further and closer in turn.
// Without any: the mean of what DIRECT found, and the other light on top.
// Sixteen pixels in a square share the directions, the same ones in each frame. So the mean of
// them has little grain, and nothing has to be kept from the frame before.
#define LAMPS_AT b0
#include "lamp_list.hlsli"
#define to_place lamp_frame.its_to_place
#define full_size lamp_frame.its_full_size
#define half_size lamp_frame.its_half_size
#define eye lamp_frame.its_eye
#define epoch lamp_frame.its_epoch
cbuffer PassSettings : register(b1) {
  int shift;
  uint apart;
};
RaytracingAccelerationStructure world : register(t0);
RWTexture2D<float3> result : register(u0);
Texture2D<float3> found : register(t4);   // Of the pass before,
Texture2D<float3> bounce : register(t6);  // and the other light for the last one.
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
#define SURFACE_AT t5
#include "surface_read.hlsli"
#include "lamp_light.hlsli"
#include "ray_places.hlsli"
#include "ray_memory.hlsli"
#ifdef PAINTED
#define PAINT_AT t7
#include "ray_hits.hlsli"
#endif

static const uint kOrder[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
float Most(float3 color) { return max(color.r, max(color.g, color.b)); }
// Whether nothing is between a place and a light. `spot` is from 0 to 15: where on the light.
bool Reaches(float3 from, float3 to_light, Lamp lamp, uint spot, float least) {
  float off = length(to_light);
  float3 way = to_light / max(off, 1e-4);
  float3 side = normalize(abs(way.z) < 0.9 ? cross(way, float3(0, 0, 1))
                                           : cross(way, float3(1, 0, 0)));
  float turn = 2.3999632 * float(spot), out_by = lamp.size * sqrt((float(spot) + 0.5) / 16);
  float3 aim = to_light + side * (cos(turn) * out_by) + cross(way, side) * (sin(turn) * out_by);
  RayDesc ray;
  ray.Origin = from;
  float far_end = length(aim);
  ray.Direction = aim / max(far_end, 1e-4);
  ray.TMin = least;
  ray.TMax = far_end - lamp.inside;
  if (ray.TMax <= ray.TMin + 0.05)
    return true;
#ifdef PAINTED
  return Open(from, ray.Direction, least, ray.TMax);
#else
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
           RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, kStill | kMoving, ray);
  query.Proceed();
  return query.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
#endif
}

// About the most that can come to a place by way of something that a light shines on, which is
// all within its radius. Where that is next to nothing, no ray is needed, and where it is little
// a few are enough.
float MostBounce(float3 place) {
  float sum = 0;
  for (uint i = 0; i < lamp_frame.count; ++i) {
    float3 along = lamps[i].to - lamps[i].from;
    float part = saturate(dot(place - lamps[i].from, along) / max(dot(along, along), 1e-6));
    float3 apart = lamps[i].from + along * part - place;
    float radius = lamps[i].radius + 0.5 * length(along);
    float wide = lamps[i].narrow > -1 ? 0.5 * (1 - lamps[i].narrow) : 1;
    sum += Most(lamps[i].color) * wide * min(radius * radius / max(dot(apart, apart), 1e-4), 1);
  }
  return sum * 0.06;
}
static const float kLeastBounce = 0.0025;  // The light of the sky is a hundred times that.
uint RaysFor(float most, uint rays) {
  // By day it is a small part of all the light there is, and so is its grain.
  float3 open = (lamp_frame.ground.rgb + lamp_frame.sky.rgb) * 0.5;
  float enough = 0.04 + 2 * max(Most(open) - 0.1, 0);
  return clamp(uint(ceil(float(rays) * sqrt(most / enough))), min(rays, 2), rays);
}

#if defined(DIRECT)
// The lights that can reach any pixel of a square of eight by eight.
groupshared uint square_low, square_high, square_count;
groupshared uint square_lamps[96];
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint number : SV_GroupIndex) {
  if (number == 0) {
    square_low = 0xffffffff;
    square_high = 0;
    square_count = 0;
  }
  GroupMemoryBarrierWithGroupSync();
  int2 pixel = int2(id.xy);
  bool inside = all(id.xy < full_size);
  float z = inside ? DepthAt(pixel) : 0;
  if (z > 0) {
    InterlockedMin(square_low, asuint(z));
    InterlockedMax(square_high, asuint(z));
  }
  GroupMemoryBarrierWithGroupSync();
  if (number == 0 && square_high > 0) {
    // A box around all that the square can show.
    float3 low = float3(1e9, 1e9, 1e9), high = -low;
    for (uint c = 0; c < 8; ++c) {
      int2 corner = int2(group.xy * 8) + int2(c & 1, c >> 1 & 1) * 9 - 1;
      float3 place = PlaceOf(corner, asfloat((c & 4) != 0 ? square_low : square_high));
      low = min(low, place);
      high = max(high, place);
    }
    uint count = 0;
    for (uint n = 0; n < lamp_frame.count; ++n) {
      float3 middle = (lamps[n].from + lamps[n].to) * 0.5;
      float3 off = middle - clamp(middle, low, high);
      float reach = lamps[n].radius + 0.5 * length(lamps[n].to - lamps[n].from);
      if (dot(off, off) < reach * reach)
        square_lamps[count++] = n;
    }
    square_count = count;
  }
  GroupMemoryBarrierWithGroupSync();
  if (!inside)
    return;
  result[id.xy] = float3(0, 0, 0);
  if (z <= 0 || square_count == 0)
    return;
  float3 place = PlaceOf(pixel, z);
#ifdef PAINTED
  static const uint kNear = 64;
#else
  static const uint kNear = 24;
#endif
  uint which[kNear];
  float3 lights[kNear];
  uint close = 0;
  Surface own = (Surface)0;
  float total = 0;
  float3 sum = float3(0, 0, 0);
  for (uint n = 0; n < square_count; ++n) {
    uint i = square_lamps[n];
    float3 to_light;
    float3 light = LightFrom(lamps[i], place, to_light);
    if (Most(light) <= 0.001)
      continue;
    if (own.kind == 0) {
      own = SurfaceAt(pixel, place);
      own.kind = max(own.kind, 1);
    }
    light *= Facing(own.normal, to_light);
    if (Most(light) <= 0.001)
      continue;
    if (close == kNear) {  // The weakest of a crowd. Half of these count as in the shade.
      sum += light * 0.5;
      continue;
    }
    which[close] = i;
    lights[close] = light;
    total += Most(light);
    ++close;
  }
  if (close == 0) {
    result[id.xy] = sum;
    return;
  }
  uint order = kOrder[(id.y & 3) * 4 + (id.x & 3)];
  float3 from = place + own.flat_normal * (0.03 + 0.006 * length(place));
  bool all_of_them = close <= lamp_frame.shadow_rays;
  uint rays = all_of_them ? close : lamp_frame.shadow_rays;
  for (uint r = 0; r < rays; ++r) {
    uint pick = r;
    float3 light;
    if (all_of_them) {
      light = lights[r];
    } else {
      float left = (float(r) + (float(order) + 0.5) / 16) / float(rays) * total;
      pick = 0;
      while (pick + 1 < close && left >= Most(lights[pick])) {
        left -= Most(lights[pick]);
        ++pick;
      }
      light = lights[pick] * (total / (Most(lights[pick]) * float(rays)));
    }
    Lamp lamp = lamps[which[pick]];
#ifdef PAINTED
    // Right at a suit, its parts would be in the light of a flame and out of it all the time.
    if (own.kind == 2)
      lamp.size = max(lamp.size, 0.25);
#endif
    float3 to_light;
    LightFrom(lamp, place, to_light);
    to_light += place - from;
    float least = StepOver(own, to_light / max(length(to_light), 1e-4), pixel, z);
    if (Reaches(from, to_light, lamp, (order * 7 + r * 5) & 15, least))
      sum += light;
  }
  result[id.xy] = sum;
}

#elif defined(BOUNCE) && defined(PAINTED)
static const float kReach = 24;
float3 Around(float3 normal, float2 chances) {
  float3 side = normalize(abs(normal.z) < 0.9 ? cross(normal, float3(0, 0, 1))
                                              : cross(normal, float3(1, 0, 0)));
  float flat_part = sqrt(chances.x), angle = 6.2831853 * chances.y;
  return side * (flat_part * cos(angle)) + cross(normal, side) * (flat_part * sin(angle)) +
         normal * sqrt(max(1 - chances.x, 0));
}
// Paths, as those of path_tracing.hlsl, but all of them anew in each frame. A flash is gone in
// a few frames, and a mean with the past would go on with it.
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  result[id.xy] = float3(0, 0, 0);
  int2 pixel = FullPixel(int2(id.xy));
  float z = DepthAt(pixel);
  if (z <= 0)
    return;
  float3 place = PlaceOf(pixel, z);
  float most = MostBounce(place);
  if (most < kLeastBounce)
    return;
  place = ExactPlaceOf(pixel, z);
  Surface own = ReadSurface(int2(id.xy));
  uint order = kOrder[(id.y & 3) * 4 + (id.x & 3)];
  uint rays = RaysFor(most, max(lamp_frame.bounce_rays & 0xff, 1)), turns = max(lamp_frame.bounce_rays >> 8, 1);
  float3 sum = float3(0, 0, 0);
  for (uint r = 0; r < rays; ++r) {
    uint index = r * 16 + order;
    float2 chances = float2((float(index) + 0.5) / float(rays * 16),
                            frac(float(index) * 0.61803399));
    float3 normal = own.normal, through = float3(1, 1, 1);
    float3 from = place + own.flat_normal * (0.02 + 0.002 * length(place));
    for (uint turn = 0; turn < turns; ++turn) {
      float3 way = Around(normal, chances);
      if (turn == 0)  // Not into its own triangle.
        way -= 2 * min(dot(way, own.flat_normal), 0) * own.flat_normal;
      Hit hit = Cast(from, normalize(way), 0, kReach, kStill | kMoving | kHoled);
      if (!hit.any)
        break;
      float3 color, own_light;
      PaintedAt(hit, color, own_light);
      // Softly out at the end, so that nothing comes in at once.
      through *= color * saturate((1 - hit.at / kReach) * 3);
      // The parts of a suit that fires are right at the light, and a small move of one would show
      // in all others. They have that light themselves.
      if (turn == 0 && own.kind == 2 && hit.moves)
        through *= smoothstep(1, 3, hit.at);
      if (Most(through) < 0.01)
        break;
      normal = hit.normal;
      from += normalize(way) * hit.at + normal * (0.01 + 0.002 * hit.at);
      // One light, the strong ones more often, so that the mean is right. Each takes the place of
      // those before it as often as its part of all until then is.
      float total = 0, chance = frac(float(index) * 0.75487767 + float(turn) * 0.38196601 + 0.5);
      float3 picked = float3(0, 0, 0), to_light = float3(0, 0, 1);
      uint pick = 0;
      for (uint m = 0; m < lamp_frame.count; ++m) {
        float3 middle = (lamps[m].from + lamps[m].to) * 0.5 - from;
        float reach = lamps[m].radius + 0.5 * length(lamps[m].to - lamps[m].from);
        if (dot(middle, middle) > reach * reach)
          continue;
        float3 to_this;
        float3 light = LightFrom(lamps[m], from, to_this);
        float much = Most(light) * Facing(normal, to_this);
        if (much <= 0)
          continue;
        total += much;
        float share = much / total;
        if (chance < share) {
          chance /= share;
          picked = light / Most(light);
          to_light = to_this;
          pick = m;
        } else {
          chance = (chance - share) / max(1 - share, 1e-5);
        }
      }
      if (total > 0.001) {
        if (Reaches(from, to_light, lamps[pick], (order * 7 + r * 5 + turn * 3) & 15, 0))
          sum += through * picked * total;
      }
      float2 step_by = float2(0.7548776662, 0.5698402910);
      chances = frac(0.5 + float(index * 7 + turn * 131) * step_by);
    }
  }
  // Softly in, so that no edge shows where the rays start.
  result[id.xy] = min(sum / float(rays), 8) * saturate(most / kLeastBounce - 1);
}

#elif defined(BOUNCE)
static const float kReach = 14;
// The part of the light that something gives back, as kApplyPS in lamps.h has it.
float3 ColorOf(float3 light) {
  float3 open = (lamp_frame.ground.rgb + lamp_frame.sky.rgb) * 0.5;
  const float little = 0.03;
  float3 shaded = (light + 0.25 * little) / (open + little);
  float3 sunny = (light + 0.25 * little) / (open + lamp_frame.sunlight.rgb * 0.5 + little);
  return min(lerp(shaded, sunny, smoothstep(0.45, 1.1, Most(shaded))), 0.85);
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  result[id.xy] = float3(0, 0, 0);
  int2 pixel = FullPixel(int2(id.xy));
  float z = DepthAt(pixel);
  if (z <= 0)
    return;
  float3 place = PlaceOf(pixel, z);
  static const uint kNear = 16;
  uint which[kNear];
  uint close = 0;
  for (uint i = 0; i < lamp_frame.count && close < kNear; ++i) {
    float3 along = lamps[i].to - lamps[i].from;
    float part = saturate(dot(place - lamps[i].from, along) / max(dot(along, along), 1e-6));
    if (length(lamps[i].from + along * part - place) < lamps[i].radius + kReach)
      which[close++] = i;
  }
  if (close == 0)
    return;
  float most = MostBounce(place);
  if (most < kLeastBounce)
    return;
  place = ExactPlaceOf(pixel, z);
  float away = length(place);
  Surface own = ReadSurface(int2(id.xy));
  float3 side = normalize(abs(own.normal.z) < 0.9 ? cross(own.normal, float3(0, 0, 1))
                                                  : cross(own.normal, float3(1, 0, 0)));
  float3 up = cross(own.normal, side);
  uint order = kOrder[(id.y & 3) * 4 + (id.x & 3)];
  RayDesc ray;
  ray.Origin = place + own.flat_normal * (0.02 + 0.002 * away);
  ray.TMin = 0;
  ray.TMax = kReach;
  float3 sum = float3(0, 0, 0);
  uint rays = RaysFor(most, max(lamp_frame.bounce_rays, 1));
  for (uint r = 0; r < rays; ++r) {
    uint index = r * 16 + order;
    float part = (float(index) + 0.5) / float(rays * 16);
    float angle = 6.2831853 * frac(float(index) * 0.61803399);
    float flat_part = sqrt(part);
    ray.Direction = side * (flat_part * cos(angle)) + up * (flat_part * sin(angle)) +
                    own.normal * sqrt(1 - part);
    // Not into its own triangle.
    ray.Direction -= 2 * min(dot(ray.Direction, own.flat_normal), 0) * own.flat_normal;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(world, RAY_FLAG_NONE, kStill | kMoving, ray);
    query.Proceed();
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      continue;
    float at = query.CommittedRayT();
    // A little before it. A light on its other side does not reach that.
    float3 hit = ray.Origin + ray.Direction * max(at - 0.02 - 0.004 * away, 0);
    float total = 0;
    for (uint n = 0; n < close; ++n) {
      float3 to_light;
      total += Most(LightFrom(lamps[which[n]], hit, to_light));
    }
    if (total <= 0.002)
      continue;
    float left = frac(float(index) * 0.75487767 + 0.5) * total;
    float3 light = float3(0, 0, 0), to_light = float3(0, 0, 1);
    uint pick = 0;
    for (uint m = 0; m < close; ++m) {
      float3 to_this;
      float3 this_one = LightFrom(lamps[which[m]], hit, to_this);
      if (Most(this_one) <= 0)
        continue;
      light = this_one;
      to_light = to_this;
      pick = which[m];
      left -= Most(this_one);
      if (left < 0)
        break;
    }
    if (!Reaches(hit, to_light, lamps[pick], (order * 7 + r * 5) & 15, 0))
      continue;
    float fade = saturate((1 - at / kReach) * 3);
    float3 color = float3(0.3, 0.3, 0.3);  // What moves is not in the memory.
    if (lamp_frame.known && !(query.CommittedInstanceContributionToHitGroupIndex() & 2)) {
      float3 there = eye + ray.Origin + ray.Direction * at, kept;
      bool is_known = Recall(int3(floor(there / kSmall)), 0, kept);
      if (!is_known)
        is_known = Recall(int3(floor(there / kLarge)), 1, kept);
      if (is_known)
        color = ColorOf(kept);
    }
    // Which way it faces is not known, so this is the mean of all ways. It goes softly out.
    sum += color * light * (0.5 * total / Most(light)) * fade;
  }
  // Softly in, so that no edge shows where the rays start.
  result[id.xy] = min(sum / float(rays), 8) * saturate(most / kLeastBounce - 1);
}

#elif defined(SMOOTH)
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= half_size))
    return;
  int2 pixel = int2(id.xy);
  float3 middle = found.Load(int3(pixel, 0));
  // Where no light gets to, all of this is 0.
  float3 any_light = middle;
  for (int c = 0; c < 4; ++c)
    any_light += found.Load(int3(clamp(pixel + (int2(c & 1, c >> 1) * 3 + shift) * int(apart),
                                       int2(0, 0), int2(half_size) - 1), 0));
  if (all(any_light <= 0)) {
    result[id.xy] = float3(0, 0, 0);
    return;
  }
  float z = DepthAt(FullPixel(pixel));
  Surface own = ReadSurface(pixel);
  if (z <= 0 || own.kind == 0) {
    result[id.xy] = middle;
    return;
  }
  float3 place = PlaceOf(FullPixel(pixel), z);
  float4 sum = float4(middle, 1) * 0.001;
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      int2 other = clamp(pixel + (int2(x, y) + shift) * int(apart), int2(0, 0),
                         int2(half_size) - 1);
      float other_z = DepthAt(FullPixel(other));
      if (other_z <= 0)
        continue;
      float weight =
          SamePart(own, place, ReadSurface(other), PlaceOf(FullPixel(other), other_z));
      sum += float4(found.Load(int3(other, 0)), 1) * weight;
    }
  result[id.xy] = sum.rgb / sum.w;
}

#else
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= full_size))
    return;
  int2 pixel = int2(id.xy);
  float z = DepthAt(pixel);
  result[id.xy] = float3(0, 0, 0);
  if (z <= 0)
    return;
  float3 any_light = found.Load(int3(pixel, 0));
  for (int c = 0; c < 4; ++c) {
    int2 beside = int2(c & 1, c >> 1);
    any_light += found.Load(int3(clamp(pixel + beside * 3 - 2, int2(0, 0), int2(full_size) - 1), 0));
    any_light += bounce.Load(int3(clamp(pixel / 2 + beside, int2(0, 0), int2(half_size) - 1), 0));
  }
  if (all(any_light <= 0))
    return;
  float3 place = PlaceOf(pixel, z);
  int2 corner;
  float sure;
  float4 corners = CornersOf(pixel, place, corner, sure);
  Surface own = SurfaceOf(corner, corners);
  float4 more = float4(0, 0, 0, 1e-6);
  for (int i = 0; i < 4; ++i) {
    int2 other = clamp(corner + int2(i & 1, i >> 1), int2(0, 0), int2(half_size) - 1);
    more += float4(bounce.Load(int3(other, 0)), 1) * corners[i];
  }
  float3 middle = found.Load(int3(pixel, 0));
  float4 sum = float4(middle, 1) * 0.001;
  float away = length(place);
  if (sure >= 0.2) {
    for (int y = -2; y < 2; ++y)
      for (int x = -2; x < 2; ++x) {
        int2 other = clamp(pixel + int2(x, y), int2(0, 0), int2(full_size) - 1);
        float other_z = DepthAt(other);
        if (other_z <= 0 || Apart(own.kind, ReadSurface(other >> 1).kind))
          continue;
        float weight = Fits(dot(own.flat_normal, PlaceOf(other, other_z) - place), away);
        sum += float4(found.Load(int3(other, 0)), 1) * weight;
      }
  }
  result[id.xy] = sum.rgb / sum.w + more.rgb / more.w * saturate(sure * 5);
}
#endif
