// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#include "guest_probe.h"
#include <rex/ppc/hook.h>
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
PROFILE_FACTORY(sub_822EE040, IronManProfiledTimedCallbacks)
