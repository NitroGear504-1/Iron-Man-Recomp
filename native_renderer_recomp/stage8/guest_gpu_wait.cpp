#include <rex/ppc/hook.h>
extern "C" REX_FUNC(__imp__sub_823206D8);
extern "C" REX_FUNC(Stage8PacedGpuWait);
REX_HOOK_RAW(sub_823206D8) {
  static const bool enabled =
      rex::platform::GetEnvironmentValue("IRONMAN_COOPERATIVE_GPU_WAIT")
          .value_or("1") != "0";
  if (enabled)
    Stage8PacedGpuWait(ctx, base);
  else
    __imp__sub_823206D8(ctx, base);
}
