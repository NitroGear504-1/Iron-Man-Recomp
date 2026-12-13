# GFX-CORE-01 — ordered native RTV alias clears

Development baseline: clean `alpha.2-development` at `f7cf08de`. Build
uses ReXGlue `64cf64ec7db94f1c0aa8b42944bd7565a4756c26` without rebuilding
the SDK. See [GFX-00](GFX-00.md) for the audit and [the performance
protocol](PERFORMANCE.md) for matched capture conditions.

## Architecture assessment

| Contract | Reused | Limit of this change |
| --- | --- | --- |
| Guest EDRAM identity and ownership | Guest base, pitch, format and sample mode from draw/copy packets; host color/depth target caches. | Physical ownership is checked within the producer–clear–resolve window using half-open tile rows, not inferred from RTV state or from an enclosing interval. There is no persistent EDRAM owner map across frames; arbitrary overlapping draws still require a separate transfer implementation. |
| Color/depth layout and MSAA | Separate native RTV/DSV images and existing clear recognition, including guest D24/stencil packing. | 1x/2x/4x here describe guest tile layouts, not new host MSAA resources or sample-select support. Only uniform 32-bit depth-to-color tile projection is executed by this fix. The reverse direction is covered by the layout model, not a new D3D12 transfer. |
| Resolve and preserve | Existing native copy/conversion, copy-before-clear order and rectangular clear commands. | Resolve checks compare the actual producer target and guest source descriptor; the alias clear only touches the whole tiles it can project inside the verified copy. No global discard, new full clear or CPU/GPU transfer is introduced. Existing resource initialization and partial resolve behavior are unchanged. |
| Ordering and lifetime | Ordered worker job packets, retained shared resources, current resolve backing and pool management, fence retirement. | Each guest copy publishes a new generation. A sampled resolve is matched by its retained resource and generation, after its command and before any rewrite of the same backing. Ambiguity is rejected rather than resolved by address heuristics. Derived crop/atlas views are not claimed as exact copies for this path. |
| Texture coherency | Existing descriptor cache reset on resolve, overlapping resolved-view invalidation, physical write watch, and resolved-texture fetch path. | No parallel texture cache. Existing CPU-write and partial/derived-view limitations were not changed. |

The pinned SDK render-target cache (which retains Xenia attribution) and its
D3D12 transfer/resolve paths were used as semantic references for tile
pitch, half-open ownership ranges, preserving nonwritten spans, and keeping
depth and stencil aspects distinct. No SDK/Xenia implementation or shaders
were ported. Existing notices and [third-party terms](THIRD-PARTY.md) apply.

## Evidence and scope

The first focused First Flight trace reproduced the missing gate without
changing correction behavior. At frame 1297, producer/candidate/copy
commands 1549/1550/1557 were followed by commands 1558/1559/1561 for the
second sequence. Both full 352×352 copies came from the same pitch-400
RGBA8 1x layout (EDRAM tile base 1440) into the relocated guest
destination 197943296. The intermediate draw at command 1560 bound
generation 29833; the final draw at command 1562 bound generation 29834.
The old detector rejected both operations before resolving the producer
relationship. The payload was packed zero and the guest 160×176 clear
projects to 320×352 in the 1x color layout: 88 of 125 tiles.

The existing producer/consumer shader roles and pitch-200 clear recognizer
still limit where the new checks can execute. Neither a fixed EDRAM base nor
a fixed guest texture address is needed for the new association. The
pitch-80 path remains independent. Archived Escape HUD-03 evidence verifies
two ordered generations for its old path, not that the current Escape
report has the same cause.

Automated layout tests cover arbitrary relocation, row gaps, pitch-80 and
pitch-200 mappings, full-tile vs. sub-tile coverage, both reinterpretation
directions in the uniform-bit model, untouched tile sentinels, and resolve
order/generation/ambiguity. Raw captures and telemetry stay in the ignored
private evidence directory, not in Git.

The traced candidate boot executed 316 corrections over 158 First Flight
frames (two per frame, no execution rejections). The candidate capture at
frame 3000 shows an isolated disc with no rectangular radar background;
the negative capture shows the bright rectangle. These are representative
captures, not pixel-identical camera checkpoints. The ordinary center
reticle is visible in both; this does not exercise active target lock.

The independent 75-second Escape direct boot ended normally after 4,146
frames. The opening pitch-80 path logged 11,696 matches and no rejections;
the ground scene showed the center reticle and HUD. The run did not reach
the later radar checkpoint and logged no pitch-200 candidate. It is a
pitch-80 and startup smoke test, not a pass for Escape HUD-03B.

## Performance sample

Three accepted-baseline and three candidate First Flight direct boots on
the GTX 950 at 1280×720, alternating pair order, with warmed per-build PSO
caches and captures/probes off. Selected one 180-interval playable window per
run by draw and resolve counts, not by speed. The table uses the median of
the three per-run summaries. GPU timestamps were aligned by their source
frame; VRAM is DXGI process-local usage, not measured resource allocation.

| Metric | Baseline | Candidate |
| --- | ---: | ---: |
| Frame interval p50 / p95 / p99 (ms) | 17.06 / 21.37 / 26.99 | 16.64 / 20.67 / 29.05 |
| Mean command-processor / worker CPU (ms) | 15.10 / 9.11 | 14.93 / 7.81 |
| GPU execution p50 / p95 (ms) | 5.33 / 5.73 | 5.90 / 6.30 |
| Guest draws / color resolves per frame | 1436 / 18.18 | 1427 / 18.94 |
| Depth resolves / buffer upload MiB per frame | 2.06 / 1.01 | 2.06 / 1.77 |
| Median process-local VRAM (MiB) | 780 | 874 |

Work-count overlap does not guarantee the same camera or streaming
workload. The higher candidate uploads, GPU time and VRAM are measured
differences, not attributed to the fix. The last pair, with closer upload
volume, measured 0.96→0.94 MiB/frame, 4.47→4.68 ms median GPU and
802→861 MiB median VRAM. The correction records two existing-RTV rect
clears per verified chain; it introduces no resolve, texture allocation,
upload, readback or extra fence. A repeatable driven-camera comparison is
still needed before claiming performance parity.

### Physical acceptance

1. First Flight: enter from Campaign or Mission Archive; hover, turn, and
   transition into flight. Verify a clean radar surround, a moving sweep,
   and correctly composited markers after the camera and HUD change.
2. Escape: reach the comparable ground scene with radar visible; verify
   the radar and markers independently, including after a checkpoint reload.
3. At the same targets, check unlocked, active lock and release; verify
   no black targeting polygon and no new pitch-80 HUD artifacts.
4. Repeat an affected transition with warm caches and normal controls.
   Save failures and matching reference frames privately with the scene
   and build recorded.

## R1 — failed physical acceptance and recovery

**First Flight root cause.** The matched First Flight campaign snapshots
(2390 and 2473) show the rectangular smear. The diagnostic run accepted
8,880 pitch-200 coverage candidates and rejected all 8,878 completed clear
attempts at `target_guest_msaa_conflict`; none executed. At frame 2390 the
intermediate and final draws actually bound generations 43747 and 43748
respectively, so this was a missing clear, not evidence of a corrected
surface being overwritten. The F10 inputs at packets 1584 and 1585 already
show the smeared radar outside the disc, before final composition. Both
F10 captures are of First Flight. The
maintainer also observed Escape before and after reload, but these F10
captures do not establish the failed Escape command chain.

The early direct-boot capture used the accepted host (`FA781479E114…`),
development backend (`B330F7811440…`), and modified guest driver
(`C09A5D08E570…`) with the accepted host's dependencies. The failed physical
runtime used the final host (`5C3196C528F5…`) and backend
(`F3B1E6179F81…`) with that same guest driver and the final build's
dependencies. Testing that exact failed runtime with a fresh-cache direct
First Flight boot produced an isolated disc and 2,890 executed clears.
No additional mixed-runtime test was necessary to distinguish the host or
backend revision from the startup path. The build used the same local
Release/Ninja/Clang configuration and SDK pin. The post-capture backend
source change was command-order diagnostic formatting; the staged host and
dependency binaries really were different, so the exact-runtime direct
control matters. The previous timing series used probe-free developer
boots with warm caches and did not capture gameplay visuals; it was not a
normal-startup check.

In the failed campaign trace the shared host allocation was created
during startup with guest 4x state. The same allocation was first created
with 1x state in both successful direct boots. The previous cache did not
key host RTVs by guest MSAA (they are single-sample), but latched the first
guest sample layout and marked any later disagreement as a permanent
conflict. The campaign's later 1x producer and resolve matched each other
and still failed the allocation-history gate.

**Recovery.** The allocation no longer stores a first-use MSAA identity.
The matcher compares the writing producer and resolve's command-local guest
layouts. During that command interval it still rejects overlapping writes
from incompatible views, including a different sample layout on the very
same RTV; write-disabled bindings are not owners. Clear-only copy packets
use their own sample layout, not the cached target's history. The layout
test covers these cases and the pitch-80 path remains independent. No new
copy, full clear, resource allocation, fence or SDK change is needed.

The complete recovery runtime passed the native build and CTest. A
probe-free First Flight direct boot showed an isolated, translucent disc
and a visible marker during flight (frame 3000). A separate fresh-cache
diagnostic run recorded 4,774 executions with no execution rejections and
confirmed both published generations at the intermediate/final consumers.
HUD logging can change CPU timing; the successful probe-free capture shows
that the clear does not require probe logging, F10, or GPU readbacks.
A probe-free replay with a copied warm PSO cache (74 pipelines loaded)
also showed an isolated radar at the rooftop view in frame 3000. This
checks on-disk shader/pipeline cache reuse, not persistent in-process
texture or render-target history across campaign transitions.
The normal campaign path reached the menu with a copied profile, but the
Windows input helper could not connect to the native pipe. Campaign
gameplay and Escape radar acceptance are still open. Original images,
runtime stages, profiles, and logs were kept intact.

Escape's separate direct boots reached the ground tutorial, not the
reported radar checkpoint. The diagnostic boot found no pitch-200
candidates and logged 10,192 matched pitch-80 clears. This verifies that
the legacy path still matches; it cannot distinguish a missing clear from
later corruption at the Escape radar checkpoint. An extended rendering-
probe-free boot driving the existing combat fixture still showed the
primary-weapon tutorial and no radar at frame 6600.

The local playtest runner's `Candidate -Recovery` option verifies SHA-256
for the complete R1 stage and starts normally from a copy of the previous
physical test profile, with separate caches and logs. `-Diagnostic` remains
opt-in. The original `Candidate` and `Baseline` remain unchanged. Do not
finalize the milestone until both campaign radar checks pass without probes.

## R2 — residual strip and vertical controls (investigation)

The maintainer's probe-free R1 campaign screenshots show a clean radar disc
with a narrow white strip immediately beside it, including the rooftop and
hover views. The associated session used the verified R1 runtime and did not
record target inputs. The earlier F10 session captured the pre-R1 rejection,
not the residual strip.

An opt-in scheduled snapshot using the R2 backend captured both
pitch-400 RGBA8 producer targets and both 352×352 consumer textures. At frame
3000 the 320×352 mapped clear executed twice; the intermediate and final
draws bound generations 64544 and 64545. In the resolved rightmost 32×352
region, the same 26 nonzero-alpha pixels (8 with nonzero RGB) survived from
before the producer into both consumer inputs (identical byte hashes).
The white band spans approximately x=1195–1225 when the maintainer's
screenshots are normalized to 1280 pixels, consistent with this copy tail
being drawn just beyond the disc. The direct boot did **not**
reproduce the white strip. This narrows the suspect to preserved source
contents but does not identify a campaign writer, prove clipping/UV/blend
behavior, or justify extending the clear into an untouched tile.

Alpha 2 and R1 use the same PC input code, launch profile, pinned SDK HID
configuration, and default `hid.mnk_invert_y=false`. The physical runner
isolates guest saves, and the accepted and R1 saves differ. That alone does
not prove an inversion setting changed. The guest applies separate flags
for body steering and relative look; the existing native flight adapter
affects only relative look. R2 adds the body steering input, its resolved
guest inversion setting and body-forward Y to the bounded flight probe, so
keyboard/mouse and controller tests can distinguish steering from camera
look without changing either sign in production. Isolated direct boots
using copies of both saves logged the same SDK/native mouse option and
did not enter the qualified forward-flight steering sink, so they did not
resolve the guest-setting versus device-mapping question.

For the R1 physical run, the roughly 65–100 second window surrounding the
screenshots showed frame p50/p95 of 17.8–18.1/24.9–28.1 ms, GPU p50 of
5.7–6.1 ms, median submission recording time of 8.5–9.3 ms, and median
process-local usage of 902–1,009 MiB. Process-local peak was 1,369 MiB.
The resolve pool's p95 over the final 300 frames was 415 MiB (481 MiB
maximum); the pre-recovery First Flight direct control also exceeded the
target, at 650 MiB maximum over its last 300 frames. The 128 MiB budget is an eviction
target for unreferenced allocations, not a hard limit on live resources.
The texture heaps reported 320 MiB peak, no committed fallbacks and zero
live texture heap bytes after shutdown. The overlay's system-wide RAM and
utilization cannot be attributed to the process. Existing staging,
resolve-cache and streaming behavior can account for variation, but the
trace is not a matched retention comparison and does not establish an R1
leak or rule one out. No resource-retention policy was changed.

R2 is a diagnostic stage, not a completed HUD or control fix. The local
runner's `Candidate -R2` option verifies the complete runtime and uses a
copy of the R1 test profile. In `-Diagnostic` mode, F10 on the strip
captures the resolved textures as well as the output; the separate flight
probe records steering and relative-look state. Run with probes off for
visual acceptance after the remaining cause is verified.

The affected native targets and CTest passed, and all 23 staged runtime
files matched the final build. Probe-free captures of the complete stage
show the corrected First Flight disc and ordinary reticle; the separate
Escape boot reached the ground tutorial with the ordinary reticle but did
not reach the radar checkpoint. Active lock and directed flight/camera
input still require physical evidence.
