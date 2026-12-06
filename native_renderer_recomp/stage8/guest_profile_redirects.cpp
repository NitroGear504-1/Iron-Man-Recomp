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
PROFILE_FACTORY(sub_8224F0E0, Stage8ProfiledResourceFactory)
PROFILE_FACTORY(sub_8220E460, Stage8ProfiledEntityFactory)
PROFILE_FACTORY(sub_8224DB40, Stage8ProfiledResourceLoad)
PROFILE_FACTORY(sub_8220AFE8, Stage8ProfiledPhysicsLoad)
PROFILE_FACTORY(sub_822DDF98, Stage8ProfiledCommandDrain)
PROFILE_FACTORY(sub_822EE040, Stage8ProfiledTimedCallbacks)
