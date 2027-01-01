// SPDX-License-Identifier: GPL-3.0-only
// The title plays its films with the CRI library. It starts the library for the first film
// and stops it after the last one, each time: three threads, the file system and the decoder.
// In a mission that is a long frame at both ends of every film. Here the library stays as it
// is once it runs, which only leaves its threads waiting. The films themselves, and what they
// need, still come and go.
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstring>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>

namespace {

uint32_t LoadU32(const uint8_t* base, uint32_t address) {
  uint32_t bits;
  std::memcpy(&bits, base + address, 4);
  return std::byteswap(bits);
}

class Timer {
 public:
  double Ms() const {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin_).count();
  }

 private:
  std::chrono::steady_clock::time_point begin_ = std::chrono::steady_clock::now();
};

}  // namespace

// One more user of the library: (films). Their count is at 4. The first one starts it.
extern "C" REX_FUNC(__imp__sub_822CE750);
REX_HOOK_RAW(sub_822CE750) {
  const bool first = LoadU32(base, ctx.r3.u32 + 4) == 0;
  const Timer timer;
  __imp__sub_822CE750(ctx, base);
  if (first) REXLOG_INFO("IronMan: film library started in {:.1f} ms", timer.Ms());
}

// One user less: (films). The last one would stop it, so that one stays counted.
extern "C" REX_FUNC(__imp__sub_822CE848);
REX_HOOK_RAW(sub_822CE848) {
  if (LoadU32(base, ctx.r3.u32 + 4) <= 1) return;
  __imp__sub_822CE848(ctx, base);
}

// For the log, the parts of starting a film: the film as a whole, its decoder, and the
// sound of the game, which pauses. The rest of the whole is its pictures.
extern "C" REX_FUNC(__imp__sub_822CD4F8);
REX_HOOK_RAW(sub_822CD4F8) {
  const Timer timer;
  __imp__sub_822CD4F8(ctx, base);
  REXLOG_INFO("IronMan: film started in {:.1f} ms", timer.Ms());
}

extern "C" REX_FUNC(__imp__sub_822CEB48);
REX_HOOK_RAW(sub_822CEB48) {
  const Timer timer;
  __imp__sub_822CEB48(ctx, base);
  REXLOG_INFO("IronMan: film decoder made in {:.1f} ms", timer.Ms());
}

extern "C" REX_FUNC(__imp__sub_822935A0);
REX_HOOK_RAW(sub_822935A0) {
  const bool pause = ctx.r4.u32 != 0;
  const Timer timer;
  __imp__sub_822935A0(ctx, base);
  REXLOG_INFO("IronMan: sound {} for a film in {:.1f} ms", pause ? "paused" : "resumed", timer.Ms());
}
