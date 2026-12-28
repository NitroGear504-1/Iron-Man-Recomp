#include "even_frames.h"
#include "guest_probe.h"
#include "vehicle_limit.h"
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <array>
#include <unordered_map>
#define PROFILE_FACTORY(symbol, body)                                          \
  extern "C" REX_FUNC(__imp__##symbol);                                        \
  extern "C" REX_FUNC(body);                                                   \
  REX_HOOK_RAW(symbol) {                                                       \
    if (ironman_probe::Enabled())                                              \
      body(ctx, base);                                                         \
    else                                                                       \
      __imp__##symbol(ctx, base);                                              \
  }
PROFILE_FACTORY(sub_8224F0E0, IronManProfiledResourceFactory)
PROFILE_FACTORY(sub_8220E460, IronManProfiledEntityFactory)
PROFILE_FACTORY(sub_8224DB40, IronManProfiledResourceLoad)
PROFILE_FACTORY(sub_8220AFE8, IronManProfiledPhysicsLoad)
PROFILE_FACTORY(sub_822DDF98, IronManProfiledCommandDrain)

// The scripts' timers, see even_frames.h.
extern "C" REX_FUNC(IronManEven_sub_822EE040);
extern "C" REX_FUNC(IronManProfiledTimedCallbacks);
REX_HOOK_RAW(sub_822EE040) {
  if (ironman_probe::Enabled())
    IronManProfiledTimedCallbacks(ctx, base);
  else
    IronManEven_sub_822EE040(ctx, base);
}

namespace ironman { void FlightStep(); }  // In pose_smoothing.cpp.

// Shakes the camera in every fifth or sixth frame while the hero flies or hovers. Each way to
// be in the air ends with this, once a frame.
extern "C" REX_FUNC(__imp__sub_822C2610);
REX_HOOK_RAW(sub_822C2610) {
  ctx.r5.s64 = ironman_even::Every(base, ctx.r5.s32);
  __imp__sub_822C2610(ctx, base);
  ironman::FlightStep();
}

extern "C" REX_FUNC(sub_8221BA38);
extern "C" REX_FUNC(sub_82203D58);

// What drives. Only the game's main thread uses this. See vehicle_limit.h.
namespace {
using ironman_even::GuestFloat;
using Vector = std::array<float, 3>;

uint32_t GuestWord(const uint8_t* base, uint32_t address) {
  uint32_t word;
  std::memcpy(&word, base + address, 4);
  return std::byteswap(word);
}

Vector ReadVector(const uint8_t* base, uint32_t address) {
  return {float(GuestFloat(base, address)), float(GuestFloat(base, address + 4)),
          float(GuestFloat(base, address + 8))};
}

void WriteVector(uint8_t* base, uint32_t address, const Vector& v) {
  for (uint32_t k = 0; k < 3; ++k) {
    const uint32_t bits = std::byteswap(std::bit_cast<uint32_t>(v[k]));
    std::memcpy(base + address + 4 * k, &bits, 4);
  }
}

// The Speed that the unit has now. Scripts can change it.
float UnitSpeed(PPCContext& ctx, uint8_t* base, uint32_t unit) {
  const uint32_t owner = GuestWord(base, unit + 16);
  if (GuestWord(base, unit + 12) || !owner) return 0;
  PPCFunc* const get = rex::ppc::ResolveFunction(GuestWord(base, GuestWord(base, owner) + 48));
  if (!get) return 0;
  const PPCContext saved = ctx;
  ctx.r3.u64 = owner;
  get(ctx, base);
  const uint32_t properties = ctx.r3.u32;
  ctx = saved;
  return properties ? float(GuestFloat(base, properties + 32)) : 0;
}

// Writes down every two seconds how fast each one was, to compare the frame rates.
struct Driven {
  double seconds = 0, way = 0, most = 0, up = 0, tilt = 0;
  float x = 0, z = 0;
  int limited = 0, frames = 0;
};
void NoteDriven(const uint8_t* base, uint32_t body, float speed, double scale, const Vector& v,
                const Vector& turn, bool limited) {
  static std::unordered_map<uint32_t, Driven> all;
  static int lines = 0;
  if (lines >= 400) return;
  if (all.size() > 256) all.clear();
  Driven& d = all[body];
  const Vector at = ReadVector(base, body + 240);
  const double step = GuestFloat(base, 0x8282BBF8);
  if (d.frames) {
    d.way += std::hypot(at[0] - d.x, at[2] - d.z);
    d.seconds += step;
  }
  d.x = at[0];
  d.z = at[2];
  d.most = std::max<double>(d.most, std::hypot(v[0], v[2]));
  d.up = std::max<double>(d.up, v[1]);
  d.tilt = std::max<double>(d.tilt, std::hypot(turn[0], turn[2]));
  d.limited += limited;
  ++d.frames;
  if (d.seconds < 2) return;
  if (d.way > 4) {
    ++lines;
    REXLOG_INFO("IronMan: vehicle {:08X} at {:.0f} {:.0f} {:.0f}, speed {:.1f} x {:.2f}, drove "
                "{:.1f}, most {:.1f} along {:.1f} up {:.1f} tilt, held in {} of {}, step {:.2f} ms",
                body, at[0], at[1], at[2], speed, scale, d.way / d.seconds, d.most, d.up, d.tilt,
                d.limited, d.frames, step * 1000);
  }
  d = {};
}

void HoldVehicle(PPCContext& ctx, uint8_t* base, uint32_t ai, double scale) {
  const uint32_t unit = GuestWord(base, ai + 4);
  const uint32_t body = unit ? GuestWord(base, unit + 28) : 0;
  // Only what has the wheels and the suspension of a vehicle.
  if (!body || GuestWord(base, body) != 0x820AB540) return;
  const uint32_t instance = GuestWord(base, body + 516);
  const uint32_t entity = instance ? GuestWord(base, instance + 24) : 0;
  const float speed = UnitSpeed(ctx, base, unit);
  if (!entity || !(speed > 0)) return;

  Vector v = ReadVector(base, body + 256), turn = ReadVector(base, entity + 432);
  const Vector v_before = v, turn_before = turn;
  const bool along = ironman::LimitAlong(v, speed), up = ironman::LimitUp(v, speed);
  const bool tilt = ironman::LimitTilt(turn);
  NoteDriven(base, body, speed, scale, v_before, turn_before, along || up || tilt);

  const PPCContext saved = ctx;
  if (along || up) {
    WriteVector(base, body + 256, v);
    ctx.r3.u64 = body;
    ctx.r4.u64 = body + 256;
    sub_8221BA38(ctx, base);  // Sets the velocity.
    ctx = saved;
  }
  if (tilt) {
    WriteVector(base, entity + 432, turn);
    ctx.r3.u64 = entity;
    ctx.r4.u64 = entity + 432;
    sub_82203D58(ctx, base);  // Sets how it turns.
    ctx = saved;
  }
}
}  // namespace

// The two ways that the title drives a vehicle: (AI, x, y, z, part of its speed, step).
extern "C" REX_FUNC(__imp__sub_822C3F90);
REX_HOOK_RAW(sub_822C3F90) {
  const uint32_t ai = ctx.r3.u32;
  const double scale = ctx.f1.f64;
  __imp__sub_822C3F90(ctx, base);
  HoldVehicle(ctx, base, ai, scale);
}

extern "C" REX_FUNC(IronManEven_sub_822C43C0);
REX_HOOK_RAW(sub_822C43C0) {
  const uint32_t ai = ctx.r3.u32;
  const double scale = ctx.f1.f64;
  IronManEven_sub_822C43C0(ctx, base);
  HoldVehicle(ctx, base, ai, scale);
}
