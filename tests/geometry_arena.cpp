#include "renderer/d3d12/geometry_arena.h"
#include <memory>

static_assert(!ironman::CanRetireGeometry(4, 4, 0, 1));
static_assert(!ironman::CanRetireGeometry(8, 4, 4, 1));
static_assert(ironman::CanRetireGeometry(9, 4, 4, 1));

int main() {
  constexpr uint64_t a = ironman::GeometryArena::kAlignment;
  ironman::GeometryArena arena(16 * a);
  if (arena.Allocate(7 * a) != 0 || arena.Allocate(5 * a) != 7 * a)
    return 1;

  // The old allocator saw a retired 5-slot span and a separate 4-slot
  // bump tail, and incorrectly rejected this 9-slot allocation.
  arena.Retire(7 * a, 5 * a);
  arena.Reclaim();
  if (arena.Cursor() != 7 * a || arena.LargestFree() != 9 * a ||
      arena.Allocate(9 * a) != 7 * a)
    return 2;
  if (arena.Allocate(a) || arena.TotalFree() != 0)
    return 3;

  for (unsigned i = 0; i < 200; ++i) {
    arena.Retire(7 * a, 4 * a);
    arena.Retire(11 * a, 5 * a);
    arena.Reclaim();
    // The first seven slots represent a live frame: never reclaimed.
    if (arena.Allocate(4 * a) != 7 * a || arena.Allocate(5 * a) != 11 * a)
      return 4;
  }

  ironman::GeometryArena fragmented(16 * a);
  if (fragmented.Allocate(6 * a) != 0 ||
      fragmented.Allocate(2 * a) != 6 * a ||
      fragmented.Allocate(3 * a) != 8 * a ||
      fragmented.Allocate(5 * a) != 11 * a)
    return 5;
  fragmented.Retire(0, 6 * a);
  fragmented.Retire(8 * a, 3 * a);
  fragmented.Reclaim();
  if (fragmented.TotalFree() != 9 * a || fragmented.LargestFree() != 6 * a ||
      fragmented.Allocate(7 * a) || fragmented.Allocate(3 * a) != 8 * a ||
      fragmented.Allocate(6 * a) != 0)
    return 6;

  ironman::GeometryArena frames(8 * a);
  if (frames.Allocate(2 * a + 1) || frames.Allocate(0) ||
      frames.Allocate(4 * a) != 0 || frames.Allocate(4 * a) != 4 * a)
    return 7;
  auto cached = std::make_shared<int>(0);
  auto slot_a = cached;
  auto slot_b = cached;
  // Completion of just one slot can't release the shared upload span.
  slot_a.reset();
  if (ironman::CanRetireGeometry(12, 1, 4, cached.use_count()) || frames.Allocate(a))
    return 8;
  slot_b.reset();
  if (!ironman::CanRetireGeometry(12, 1, 4, cached.use_count()))
    return 9;
  frames.Retire(0, 4 * a);
  frames.Reclaim();
  if (frames.LiveBytes() != 4 * a || frames.Allocate(4 * a) != 0 ||
      frames.ReusedTotal() != 4 * a || frames.RetiredTotal() != 4 * a)
    return 10;
  // Retire the tail first, then the neighboring wrapped head.
  frames.Retire(4 * a, 4 * a);
  frames.Retire(0, 4 * a);
  frames.Reclaim();
  if (frames.LiveBytes() || frames.Cursor() || frames.Allocate(8 * a) != 0)
    return 11;
}
