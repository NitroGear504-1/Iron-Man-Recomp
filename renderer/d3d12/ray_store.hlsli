// SPDX-License-Identifier: GPL-3.0-only
// The light that comes to the surfaces of the level by way of others and from the sky, by place
// and by which way they face, so that the two sides of a wall do not mix. The paths of
// path_tracing.hlsl fill it. Where the last turn of a path ends, it has all the turns that would
// come after. After ray_memory.hlsli.
RWStructuredBuffer<uint2> stored : register(u4);
static const uint kPlaces = 1u << 20;  // As PathTracing::kPlaces.
static const float kCells[3] = {0.5, 4, 32};
uint PlaceSpot(float3 place, float3 normal, uint kind) {
  float3 size = abs(normal);
  uint face = size.x > size.y && size.x > size.z ? 0 : size.y > size.z ? 1 : 2;
  face = face * 2 + (normal[face] < 0 ? 1 : 0);
  // A flat surface can be right between two cells.
  int3 cell = int3(floor((place + normal * 0.07) / kCells[kind]));
  return Stir(uint(cell.x) +
              Stir(uint(cell.y) + Stir(uint(cell.z) + Stir(epoch * 32 + kind * 8 + face + 77))));
}
bool StoredAt(float3 place, float3 normal, uint kind, out float3 light) {
  uint spot = PlaceSpot(place, normal, kind), name = NameOf(spot);
  light = float3(0, 0, 0);
  for (uint i = 0; i < 4; ++i) {
    uint2 entry = stored[(spot + i) & (kPlaces - 1)];
    if (entry.x == name) {
      light = Unpack(entry.y);
      return true;
    }
  }
  return false;
}
