// SPDX-License-Identifier: GPL-3.0-only
// The light of what the picture has shown, kept by place, so that it is known when it is out of
// view. See ray_shine.hlsl, which fills it. For shaders with an epoch.
RWStructuredBuffer<uint2> memory : register(u1);
static const uint kEntries = 1u << 20;  // As kMemoryEntries. Two more count what water finds.
static const float kSmall = 0.5, kLarge = 4, kSky = 12;
static const float kHuge = 32;  // Only for what is not known better.
static const float kFar = 300, kWaterFar = 1200;
static const uint kStill = 1, kMoving = 2;  // As kStillMask and kMovingMask.

uint Stir(uint h) {
  h ^= h >> 16;
  h *= 0x7feb352d;
  h ^= h >> 15;
  h *= 0x846ca68b;
  return h ^ h >> 16;
}
uint Spot(int3 cell, uint kind) {
  return Stir(uint(cell.x) + Stir(uint(cell.y) + Stir(uint(cell.z) + Stir(epoch * 4 + kind))));
}
uint NameOf(uint spot) { return max(Stir(spot ^ 0x9e3779b9), 1); }
// `chance` is from 0 to 1, so that the mean is right in spite of the rounding. The two bits that
// are left tell how much has gone into it.
uint Pack(float3 light, float chance, uint stage) {
  uint3 part = uint3(min(saturate(sqrt(light) * 0.5) * 1023 + chance, 1023));
  return part.x | part.y << 10 | part.z << 20 | stage << 30;
}
float3 Unpack(uint packed) {
  float3 root = float3(uint3(packed, packed >> 10, packed >> 20) & 1023) * (2.0 / 1023);
  return root * root;
}

bool Recall(int3 cell, uint kind, out float3 light) {
  uint spot = Spot(cell, kind), name = NameOf(spot);
  light = float3(0, 0, 0);
  for (uint i = 0; i < 4; ++i) {
    uint2 entry = memory[(spot + i) & (kEntries - 1)];
    if (entry.x == name) {
      light = Unpack(entry.y);
      return true;
    }
  }
  return false;
}
// The mean of the sky, and 1 if it is known. It is the same wherever the camera looks, so that
// large parts of water, which show next to no detail of it, do not change with that.
float4 MeanSky() {
  uint2 first = memory[kEntries + 2], second = memory[kEntries + 3];
  return asfloat(uint4(first, second));
}
