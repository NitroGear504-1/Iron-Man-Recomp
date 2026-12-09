# Matched performance review

The user accepted normal gameplay and native PC controls in the independent
original-function validation runtime. Some FPS drops during combat and at
certain flight views were observed. Record both as future PERF investigation
targets; the drops were not quantified or attributed to a subsystem.
Performance optimization is deferred and is not part of the workspace move.

Compare the standard original-function build against the optimized private
baseline. Keep the same machine, driver, resolution, settings, SDK pin,
input profile, and game revision. Use isolated saves, matching gameplay
routes and equally warmed caches. Keep heavy diagnostics off for timing
runs. Repeat at least three times per configuration and alternate run
order. Record loading separately from in-game frame intervals.

- Use a fixed traversal and a collision-heavy combat route. Include a
  repeatable asset-loading transition with a cold-cache and warm-cache
  series. Record loading duration and note streaming hitches.
- Include separate ordinary movement, Unibeam buildup and full-charge
  holds; mark visible boundaries. Verify accepted camera behavior
  before interpreting performance.
- Use Compare-FrameWindows.ps1 on the two timeline CSVs, passing the
  first/last frame for each comparable phase. It reports average FPS
  from elapsed frame time, nearest-rank median/P95/P99, and slow-frame
  counts. Use equal-duration marked windows of at least 100 intervals.
- Compare slow frame IDs to the matching guest update, render, Havok,
  GPU and submission samples; overlap and queue lag mean these costs
  cannot simply be added or subtracted to assign a CPU cause.
  Compare steady-state and peak working set/private bytes using the
  process memory samples. Save raw results locally, outside Git.
- To isolate replacements, use only the private engineering build.
  Compare all optimizations on against one disabled at a time
  (CRT, asset decode, sorted map, AABB, broadphase, endpoints, node
  indices, overlap bits). The private launcher sets those flags
  explicitly, so use a private harness/launcher copy that changes
  the child environment, then verify the applied flags and actual
  workload. Disable verification instrumentation during timing.
  Where isolated effects are small or interacting, report no
  measurable individual gain instead of assigning the combined delta.

Timed startup smoke tests establish no gameplay or performance parity.
