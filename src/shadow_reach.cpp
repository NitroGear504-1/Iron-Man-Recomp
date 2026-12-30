// SPDX-License-Identifier: GPL-3.0-only
// The title only draws what the camera has in view. Shadows that are made with rays, see
// ray_tracing.h, also need what is out of view and has its shadow in it. So while they are on,
// something counts as in view when it would be, if it was moved anywhere along its shadow.
// Suits also reflect what is behind the camera. With that on, all that is near is in view. And
// water reflects what is above the view: that is in view if its mirror image is.
#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

#include "renderer/d3d12/bridge.h"

namespace ironman {
namespace {

// How long a shadow can be, as in RayTracing::kSunReach.
constexpr float kReach = 500.0f;
constexpr uint32_t kPlanes = 5;
// How near the camera something has to be for suits to reflect it out of view.
constexpr float kNear = 80.0f;

struct Vector {
  float x = 0, y = 0, z = 0;
};
float Dot(const Vector& a, const Vector& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

float LoadFloat(uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(uint32_t(REX_LOAD_U32(address)));
}
Vector LoadVector(uint8_t* base, uint32_t address) {
  return {LoadFloat(base, address), LoadFloat(base, address + 4), LoadFloat(base, address + 8)};
}

// What is in view has five planes around it that point away from it, each with a normal and
// a distance. radius(normal) is how far something goes along that way from its center. The
// title answers with bit 0 for anything in view, and bit 1 for what is at an edge of it.
template <typename Radius>
bool ShadowInView(uint8_t* base, uint32_t planes, const Vector& center, Radius radius) {
  float eye[3];
  if (IronManRayEye(eye)) {
    Vector way{eye[0] - center.x, eye[1] - center.y, eye[2] - center.z};
    const float away = std::sqrt(Dot(way, way));
    if (away < kNear) return true;
    way = {way.x / away, way.y / away, way.z / away};
    if (away - radius(way) < kNear) return true;
    float height;
    if (IronManRayWater(&height)) {
      // From above, the image is closer to the water, see RayTracing::Mirror.
      for (const float less : {1.0f, 0.12f}) {
        const Vector image{center.x, height - less * (center.y - height), center.z};
        const Vector to_image{image.x - eye[0], image.y - eye[1], image.z - eye[2]};
        // Waves spread it.
        const float spread = 5 + 0.1f * std::sqrt(Dot(to_image, to_image));
        bool seen = true;
        for (uint32_t i = 0; i < kPlanes && seen; ++i) {
          const Vector normal = LoadVector(base, planes + 16 * i);
          seen = Dot(normal, image) + LoadFloat(base, planes + 16 * i + 12) <=
                 radius(Vector{normal.x, -less * normal.y, normal.z}) + spread;
        }
        if (seen) return true;
      }
    }
  }
  float sun[3];
  if (!IronManRaySun(sun)) return false;
  for (uint32_t i = 0; i < kPlanes; ++i) {
    const Vector normal = LoadVector(base, planes + 16 * i);
    const float out = Dot(normal, center) + LoadFloat(base, planes + 16 * i + 12);
    const float along = -(normal.x * sun[0] + normal.y * sun[1] + normal.z * sun[2]) * kReach;
    if (!(out + std::min(along, 0.0f) <= radius(normal))) return false;
  }
  return true;
}

}  // namespace
}  // namespace ironman

// A character or a vehicle: (planes, center, radius).
extern "C" REX_FUNC(__imp__sub_8223B1B0);
REX_HOOK_RAW(sub_8223B1B0) {
  const uint32_t planes = ctx.r3.u32, center = ctx.r4.u32;
  const float radius = float(ctx.f1.f64);
  __imp__sub_8223B1B0(ctx, base);
  if (!(ctx.r3.u32 & 1) &&
      ironman::ShadowInView(base, planes, ironman::LoadVector(base, center),
                            [&](const ironman::Vector&) { return radius; }))
    ctx.r3.u64 = 3;
}

// A part of the level or a patch of the ground: (planes, center, size to each side).
extern "C" REX_FUNC(__imp__sub_8223B238);
REX_HOOK_RAW(sub_8223B238) {
  const uint32_t planes = ctx.r3.u32, center = ctx.r4.u32, size = ctx.r5.u32;
  __imp__sub_8223B238(ctx, base);
  if (ctx.r3.u32 & 1) return;
  const ironman::Vector sides = ironman::LoadVector(base, size);
  if (ironman::ShadowInView(base, planes, ironman::LoadVector(base, center),
                            [&](const ironman::Vector& n) {
                              return std::fabs(n.x * sides.x) + std::fabs(n.y * sides.y) +
                                     std::fabs(n.z * sides.z);
                            }))
    ctx.r3.u64 = 3;
}

// A piece of scenery: (planes, center, and its three half sides, which can be turned).
extern "C" REX_FUNC(__imp__sub_8223B2E8);
REX_HOOK_RAW(sub_8223B2E8) {
  const uint32_t planes = ctx.r3.u32, center = ctx.r4.u32;
  const uint32_t sides[3] = {ctx.r5.u32, ctx.r6.u32, ctx.r7.u32};
  // Its caller goes on with r8, which this does not change.
  __imp__sub_8223B2E8(ctx, base);
  if (ctx.r3.u32 & 1) return;
  const ironman::Vector side[3] = {ironman::LoadVector(base, sides[0]),
                                   ironman::LoadVector(base, sides[1]),
                                   ironman::LoadVector(base, sides[2])};
  if (ironman::ShadowInView(base, planes, ironman::LoadVector(base, center),
                            [&](const ironman::Vector& n) {
                              return std::fabs(ironman::Dot(n, side[0])) +
                                     std::fabs(ironman::Dot(n, side[1])) +
                                     std::fabs(ironman::Dot(n, side[2]));
                            }))
    ctx.r3.u64 = 3;
}
