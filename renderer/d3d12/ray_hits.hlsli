// SPDX-License-Identifier: GPL-3.0-only
// What a ray finds where it hits something: the color of that place, what it gives off and which
// way it faces. paint.h has the colors, which the title's own shaders have painted, and
// ray_tracing.h the rest. After a define of PAINT_AT. For shaders with the scene in world.
struct Look {
  uint at;       // Where the colors start, x and y * 65536, or kNone.
  uint size;     // Of the square that two triangles share, and after how many triangles they look
                 // the same again, times 256, or 0.
  uint glow;     // As `at`, for what it gives off.
  uint normals;  // The number of the first triangle in normals, or kNone.
};
StructuredBuffer<Look> looks : register(t0, space1);
StructuredBuffer<uint> normals : register(t1, space1);
Texture2D<float4> paint : register(PAINT_AT);
static const uint kNone = 0xffffffff;
static const uint kGrass = 8, kHoled = 4 | kGrass;  // As RayTracing::kGrassMask and kHoledMask.
static const int kPaintWide = 128;  // As Paint::kBlock.

// Two triangles have the two halves of a square, see kPaintGS in paint.h. `way` is where between
// its corners the place is. The nearest four are mixed, but never those of another triangle.
int2 TexelOf(int2 spot, int size, uint number) {
  bool other = (number & 1) != 0;
  int most = size - (other ? 2 : 1);
  spot = clamp(spot, int2(0, 0), int2(most, most));
  int over = spot.x + spot.y - most;
  if (over > 0) {
    int part = min((over + 1) >> 1, spot.x);
    spot.x -= part;
    spot.y -= over - part;
  }
  if (other)
    spot = int2(size - 1, size - 1) - spot;
  int square = int(number >> 1), wide = kPaintWide / size;
  return spot + int2(square % wide, square / wide) * size;
}
float2 SpotOf(float2 corners, int size, uint number) {
  return corners * ((number & 1) != 0 ? float(size) - 0.5 : float(size) + 0.5);
}
float3 PaintOf(uint at, int size, uint number, float2 corners) {
  float2 spot = SpotOf(corners, size, number) - 0.5;
  int2 low = int2(floor(spot)), first = int2(at & 0xffff, at >> 16);
  float2 part = spot - float2(low);
  float4 sum = float4(0, 0, 0, 0);
  for (int i = 0; i < 4; ++i) {
    int2 beside = int2(i & 1, i >> 1);
    float weight = (beside.x != 0 ? part.x : 1 - part.x) * (beside.y != 0 ? part.y : 1 - part.y);
    float4 color = paint.Load(int3(first + TexelOf(low + beside, size, number), 0));
    // A hole has no color.
    sum += float4(color.rgb, 1) * (weight * (1.01 - color.a));
  }
  return sum.rgb / max(sum.a, 1e-5);
}
uint NumberOf(Look look, uint number) {
  uint repeats = look.size >> 8;
  return repeats != 0 ? number % repeats : number;
}
bool HoleAt(uint instance, uint number, float2 corners) {
  Look look = looks[instance];
  if (look.at == kNone)
    return true;
  // Mixed too, so that its edge is a smooth line, and not one of squares.
  int size = int(look.size & 0xff);
  number = NumberOf(look, number);
  float2 spot = SpotOf(corners, size, number) - 0.5;
  int2 low = int2(floor(spot)), first = int2(look.at & 0xffff, look.at >> 16);
  float2 part = spot - float2(low);
  float hole = 0;
  for (int i = 0; i < 4; ++i) {
    int2 beside = int2(i & 1, i >> 1);
    float weight = (beside.x != 0 ? part.x : 1 - part.x) * (beside.y != 0 ? part.y : 1 - part.y);
    hole += paint.Load(int3(first + TexelOf(low + beside, size, number), 0)).a * weight;
  }
  return hole > 0.52;
}

struct Hit {
  bool any;
  bool moves;
  float at;
  uint instance;
  uint number;     // Of the triangle.
  float2 corners;
  float3 normal;   // Towards where the ray came from.
};
float3 OutOf(uint packed) {
  float2 at = float2(packed & 0xffff, packed >> 16) / 65535 * 2 - 1;
  float3 way = float3(at, 1 - abs(at.x) - abs(at.y));
  if (way.z < 0)
    way.xy = (1 - abs(at.yx)) * float2(at.x >= 0 ? 1 : -1, at.y >= 0 ? 1 : -1);
  return way;
}
Hit Cast(float3 from, float3 way, float least, float most, uint what) {
  RayDesc ray;
  ray.Origin = from;
  ray.Direction = way;
  ray.TMin = least;
  ray.TMax = most;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, what, ray);
  while (query.Proceed()) {
    if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
      if (!HoleAt(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(),
                  query.CandidateTriangleBarycentrics()))
        query.CommitNonOpaqueTriangleHit();
    }
  }
  Hit hit = (Hit)0;
  hit.any = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
  hit.at = most;
  hit.normal = -way;
  if (!hit.any)
    return hit;
  hit.at = query.CommittedRayT();
  hit.moves = (query.CommittedInstanceContributionToHitGroupIndex() & 2) != 0;
  hit.instance = query.CommittedInstanceID();
  hit.number = query.CommittedPrimitiveIndex();
  hit.corners = query.CommittedTriangleBarycentrics();
  uint first = looks[hit.instance].normals;
  if (first != kNone) {
    float3 normal = mul(OutOf(normals[first + hit.number]),
                        (float3x3)query.CommittedWorldToObject3x4());
    float size = length(normal);
    if (size > 1e-12) {
      normal /= size;
      hit.normal = dot(normal, way) > 0 ? -normal : normal;
    }
  }
  return hit;
}
// Whether nothing is in the way, as far as `most`. The ground does not stop light from below, as
// in ray_tracing.hlsl.
static float stopped_at;  // How far away what is in the way is, where there is something.
bool Open(float3 from, float3 way, float least, float most, uint what) {
  RayDesc ray;
  ray.Origin = from;
  ray.Direction = way;
  ray.TMin = least;
  ray.TMax = most;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH |
           RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
  query.TraceRayInline(world, RAY_FLAG_NONE, what, ray);
  while (query.Proceed()) {
    if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
      if (!HoleAt(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(),
                  query.CandidateTriangleBarycentrics()))
        query.CommitNonOpaqueTriangleHit();
    }
  }
  stopped_at = most;
  if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    return true;
  stopped_at = query.CommittedRayT();
  return false;
}
bool Open(float3 from, float3 way, float least, float most) {
  return Open(from, way, least, most, 3 | kHoled);
}
// The part of the light that it gives back, and its own. False where that is not painted yet.
bool PaintedAt(Hit hit, out float3 own, out float3 light) {
  own = float3(0.3, 0.3, 0.3);
  light = float3(0, 0, 0);
  Look look = looks[hit.instance];
  if (look.at == kNone)
    return false;
  int size = int(look.size & 0xff);
  uint number = NumberOf(look, hit.number);
  own = PaintOf(look.at, size, number, hit.corners);
  own = min(own * own, 0.9);
  if (look.glow != kNone) {
    light = PaintOf(look.glow, size, number, hit.corners) * 4;
    light *= light;
  }
  return true;
}
