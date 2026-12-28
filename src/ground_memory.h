// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <rex/ppc/hook.h>

namespace ironman {

// The ground of a level has two memory pools, made with the title's
// XPhysicalAlloc and pool functions. While it loads, these give the pools more
// room for the longer detail range. Both leave every other call as it is.
// Returns true when it did the allocation itself.
bool AllocateGround(PPCContext& ctx, uint8_t* base);
void SizeGroundPool(PPCContext& ctx);

}  // namespace ironman
