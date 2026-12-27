// SPDX-License-Identifier: GPL-3.0-only
// The title's automatic exposure. sub_8225E980 averages a 20x11 image of the
// scene that the GPU left in guest memory, and stores the brightness that the
// next frames are exposed for. Resolves stay on the host GPU in this renderer,
// so the title read an empty image, stored its lower limit of 0.05 and
// overexposed every scene. This stores the brightness of the real image.
#include "generated/default/IronMan_funcs.h"
#include <rex/ppc/hook.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>

#include <rex/logging/log_category.h>
#include <rex/platform/process.h>

#include "renderer/d3d12/bridge.h"

extern "C" REX_FUNC(__imp__sub_8225E980);
REX_HOOK_RAW(sub_8225E980) {
  const uint32_t meter = ctx.r3.u32;
  __imp__sub_8225E980(ctx, base);
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_AUTO_EXPOSURE").value_or("1") != "0";
  float mean[4];
  if (!enabled || !IronManSceneMeter(mean)) return;

  // The range of the glow that the scene's alpha channel holds, found the way
  // the title finds it: a float in the shared shader constants.
  uint32_t constants = REX_LOAD_U32(0x8282B924u);
  if (!constants) return;
  constants = REX_LOAD_U32(constants + 776);
  if (!constants) return;
  constants = REX_LOAD_U32(constants + 4);
  if (!constants) return;
  const uint32_t index = REX_LOAD_U32(constants + 4) + constants;
  const uint32_t values = REX_LOAD_U32(constants + 8);
  const uint32_t range_address = REX_LOAD_U32(index + 20) + values + constants;
  const float range = std::bit_cast<float>(uint32_t(REX_LOAD_U32(range_address + 20)));

  const float glow = mean[3] * range * 2.0f;
  const float measured = std::max({mean[0], mean[1], mean[2]}) + glow;
  if (!std::isfinite(measured)) return;
  const float brightness = std::max(measured, 0.05f);
  REX_STORE_U32(meter + 236, std::bit_cast<uint32_t>(brightness));

  static thread_local auto logged = std::chrono::steady_clock::time_point{};
  if (const auto now = std::chrono::steady_clock::now();
      now - logged > std::chrono::seconds(5)) {
    logged = now;
    REXLOG_INFO("IronMan: scene brightness {:.3f} (color {:.3f} {:.3f} {:.3f}, glow {:.3f} x {:.3f})",
                brightness, mean[0], mean[1], mean[2], mean[3], range);
  }
}
