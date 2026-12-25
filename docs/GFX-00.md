# GFX-00 — native D3D12 audit and correction order

Baseline: `bc24cbac0bcaea41447d867be2d12784bb0664e2`, ReXGlue
`0.13.0.6-dev.g64cf64ec`, accepted RL-01B.2 runtime, NVIDIA GeForce GTX 950.
No renderer, SDK, controls, launcher, or historical receipt changes. Keep
images, guest shader dumps, logs and test profiles private. See
[launcher acceptance](RL-01B.2.md) and the [original backlog](ALPHA-BACKLOG.md).

## Findings and confidence

**First Flight HUD-03B is visually reproduced.** In the new direct
First Flight capture, frame 1800 shows the radar as a bright rectangular
surface rather than an isolated disc. The pitch-200 probe logged 742
candidates, 742 coverage accepts and 742 producer records. 740 completed
operation attempts ended with `radar_resolve_not_after_candidate`; no
operation executed. Candidate and operation counts are different counters;
do not count the two unmatched records as success. Frame 1606, packet 1208
is a concrete anchor: base 1440, depth pitch 200, 4x MSAA (encoded 2),
D24 tolerance acceptance, packed zero; guest rect 160×176 becomes
320×352. Its preceding 400×400 pitch-400 RGBA8 1x producer matched. The
failure occurred at pairing, before the resolve layout/resource checks.

**Follow-up resolve-only metadata pass:** the first matching rejection was at
frame 1646, packet 1163. That frame contained two queued 352×352 color
copies at destination 197943296, origin (0,0), 352×352 copy extent and
guest format 6; neither used the literal expected destination. This
narrows the missing tag to a concrete alternate-destination candidate.
The generic metadata does not carry the source EDRAM identity, copy packet
index, or consuming resource version; it cannot yet establish that these
two copies are the same producer/consumer chain. [Resolve classification](../renderer/d3d12/native_d3d12.cpp#L4281)
marks the radar command only for a color copy of base 1440, pitch 400 to
the literal destination `205541376`. The [worker matcher](../renderer/d3d12/native_d3d12.cpp#L5049)
then searches forward until the next producer/candidate, and validates
target identity, samples, extents and resolved-resource version. A moved
destination, altered command order, unsupported/unemitted copy or genuinely
different path can all miss this matcher. A generic copy/bind trace must
distinguish those cases before any change.

**Historical controls, not transferable proof.** The archived Stage 8
README and GRAPHICS_TRIAGE record two separate base-1440 fixes:

- Pitch **80**, 4x MSAA: correct the former 2x predicate/layout. Intersect
  geometry with viewport/scissor, require pixel/sample and 40×8 guest tile
  alignment, map 2× in each axis to 80×16 color tiles, and pack the guest
  depth/stencil value. The archived `b3fd5f3` result reported 12,648 matched
  clears with zero rejections. New mission probes again found the strict
  pitch-80 shape during the opening sequence; that is not visual parity for
  targeting or the reticle.
- Pitch **200**, 4x MSAA: an archived **Escape** run after `3d87a14`
  reported 8,066 coverage accepts and 8,064 executed clears, no execution
  rejection; the matched 352×352 radar copy and consumers used two distinct
  resolve versions. The clear touched 88 of 125 tiles, preserving 37.
  First Flight was explicitly not covered. Do not treat current Escape
  corruption as proof that First Flight and Escape miss the same gate.

**GFX-03 main-menu symptom is visually reproduced.** Normal boot reached the
main menu. Frames 3000, 3600 and 4200 show several secondary-menu labels
overprinted in the same rows while the animated background changes; the
left list (including Mission Archive) remains readable. That establishes
a persistent UI symptom, not whether it is stale composition, multiple
draws, bad glyph/UV selection or clipping. The menu was not navigated in
this run.

**Other defects are still independently scoped.** The maintainer accepted
cutscene playback, not frame correctness. The older first-frame flicker and
color cast report needs a matched Escape ending capture. Loading residuals
may be a persistence/clear/resolve problem or a newly drawn stale texture.
Briefing, archive and menu issues may involve composition, scissor, mapping
or content rather than shared tiles. Reticle probes have data on small BC
textures and alpha but do not by themselves certify target-lock appearance.

## Relevant paths and what to measure

| Subsystem | Native path and distinguishing test |
| --- | --- |
| EDRAM ownership, target/depth lifetime | [Target selection and creation](../renderer/d3d12/native_d3d12.cpp#L2915), [depth allocation](../renderer/d3d12/native_d3d12.cpp#L4045), and [HUD aliases](../renderer/d3d12/native_d3d12.cpp#L3321). Native color/depth are cached host resources, not a unified guest EDRAM image. Record overlapping physical tile intervals, target descriptors, owners, versions and retained lifetimes across submits; compare touched and untouched tiles. A D3D12 resource-state barrier alone is not ownership transfer. |
| MSAA, clear and preserve | [Copy packet decoding](../renderer/d3d12/guest_driver.cpp#L103), [Resolve](../renderer/d3d12/native_d3d12.cpp#L4281) and [ExecuteResolve](../renderer/d3d12/native_d3d12.cpp#L4618) separate source samples, rectangle, copy, initialization, and subsequent clear. Check 1x/2x/4x tile width/height, sample selection, D24 quantization, source/destination pitch, partial clears and untouched color/depth/stencil. Capture before copy, after copy and before next consumer. Never use a full clear to hide stale pixels. |
| Texture data and ordering | [Physical-write watch](../renderer/d3d12/native_d3d12.cpp#L372), [texture lookup](../renderer/d3d12/native_d3d12.cpp#L1915), [upload](../renderer/d3d12/native_d3d12.cpp#L4834) and [decode/untile](../renderer/d3d12/gpu_texture_upload.h). Check watched byte ranges, write epoch versus descriptor/frame-cache entry, resolve-derived alias invalidation (which has no CPU write), resource version kept by the draw and fence retirement. Compare descriptors and hashes before escalating to bounded readback. |
| Color, alpha and composition | [Pipeline blending and masks](../renderer/d3d12/native_d3d12.cpp#L3096), [draw bindings](../renderer/d3d12/native_d3d12.cpp#L5781), and [presentation selection](../renderer/d3d12/native_d3d12.cpp#L6594). Compare raw color/alpha, signed/unsigned SRV choice, fetch swizzle, BC1/BC2 and guest alpha, RGB/alpha blend factors and target write masks, then viewport/scissor/window offset, UV half-texel/range and frontbuffer composition. Match the draw before testing gamma or global presentation. |
| Video lifetime vs color | No dedicated native movie upload branch was found in the host renderer. `video_memory.h` is DXGI memory telemetry, not a decoder; the located FFmpeg driver path serves XMA audio. First identify the actual movie surface/fetch at the affected transition. Correlate selected media frame and guest memory writes with range/epoch, upload identity, resource+fence and presented frame in order. Advancing content with a stale bind implicates lifetime/invalidation; a current frame with wrong color implicates format, channel order, range/matrix or presentation. Do not assume YUV, a decoder bug, or a shared HUD cause before capture. |

Reference comparison was read-only: archived accepted Stage 8 notes and
the pinned SDK's `gpu/xenos/pipeline/render_target/cache.cpp` transfer
ranges plus its D3D12 render-target/texture cache and resolve paths. The
SDK has explicit tile ownership/range handling, useful as a semantic
reference for what the native RTV path must preserve, not a drop-in
implementation or proof of parity. Keep existing SDK/Xenia notices,
review provenance before porting any code, and use a locally held matched
console or reference-runtime frame for pixel comparison.

## Reproducible scene matrix

Use normal PC controls at 1280×720, the same driver/adapter and title
revision, with the accepted runtime, a disposable user/cache/log root and
a copy of a local checkpoint only when needed. Do not use the accepted
profile for audit play. First record the screenshots and marker times,
then make separate probe and no-probe timing passes. Keep camera,
checkpoint, overlay state and cache warm-up the same in comparisons.

| Checkpoint | Baseline or next matched checkpoint |
| --- | --- |
| Normal title and menu | Normal boot captured startup logos and the main menu at frames 3000, 3600 and 4200. Overprinted secondary labels persisted; DEV-01 separately verified Press Start. Still capture matched before/after navigation frames. |
| Navigation/submenus | In normal boot, open each first-level submenu and return along the same route. Mark first incorrect text, texture, clipping or blend pass. Needs a driven current capture. |
| Mission Archive | Select the same Escape then First Flight entries; capture highlight, details and confirmation before starting. The menu entry is visible, but entering the Archive and selecting missions still needs a driven capture. Do not substitute a direct boot. |
| Briefing and loading | In a real Archive/campaign transition, mark outgoing frame, first briefing panel, loading overlay, last loading frame and first playable frame. Direct boots provide startup/load samples, not a complete matched UI path. |
| Escape radar | Direct boot reached the ground tutorial (frame 3600), with crosshair and weapon prompt but no comparable radar disc; the extended run recorded 4,177 frames without a pitch-200 candidate. Match the archived playable ground segment with radar visible before diagnosing Escape. |
| First Flight radar | Direct `FirstFlight` boot reproduces the rectangular radar at frame 1800; pair with frame-1606 probe and an equivalent console frame. Follow with a real campaign transition and matched flight view. |
| Cutscenes | Record the same Escape ending from just before transition through several advancing frames; log first-frame recurrence independently of color. Early Escape opening and attract/logo frames and maintainer playback acceptance are not an ending reproduction. |
| Reticle/HUD | Mark no-lock, active-lock and release with the same target, including previously corrected HUD clear and reticle alpha. Compare Alpha 1/archived accepted state and locally held reference. Needs matched visuals; texture probes alone are not acceptance. |

Automation here used the existing [launch harness](../scripts/Launch.ps1):
set `-RuntimeRoot` to the receipt-selected slot's runtime, `-GameRoot` to the
matching player-local snapshot, `-ControlProfile PC -Wait -Capture`, and
pass **separate existing** `-UserRoot -CacheRoot -CaptureRoot`. Use
`-TestSeconds 73` for unassisted title, `-DeveloperMission Escape` or
`-DeveloperMission FirstFlight` for isolated direct boots. Set
`IRONMAN_NATIVE_HUD03_PROBE=1` and `IRONMAN_NATIVE_HUD_ALIAS_PROBE=1` only on
probe runs. Optional `-VisualSnapshot` / F10 and
`IRONMAN_NATIVE_HUD03_RADAR_READBACK=1` give bounded checkpoint readbacks.
Clear overrides for controls, texture decode and alias fixes between
runs. Set `IRONMAN_NATIVE_HUD03_ALIAS_CLEAR=0` only for a matched negative
control, not for acceptance or performance. These focus probes are off by
default; pre-existing log/telemetry costs still apply. New diagnostic
instrumentation, if needed, should filter by selected frame/tile/texture,
keep a fixed-size event buffer, and do no allocation, hashing, logging or
readback when unarmed beyond a cheap gate.

## Lightweight performance baseline

Existing accepted, unsegmented sessions, first 120 frames excluded.
Nearest-rank percentiles of positive `timeline.csv` intervals, throughput =
sample count divided by interval sum. Not a matched scene comparison;
do not attribute stalls or infer 60 FPS. Use [performance protocol](PERFORMANCE.md)
for marked windows with captures and probes disabled.

| Local session | Intervals | Mean FPS | p50 / p95 / p99 (ms) | >33.333 ms |
| --- | ---: | ---: | ---: | ---: |
| 19:28:20 | 30,911 | 56.1 | 16.85 / 23.39 / 30.71 | 175 |
| 19:37:53 | 2,545 | 58.6 | 16.63 / 17.52 / 18.01 | 11 |

## Correction sequence

1. **HUD-03B first.** Trace nonmatching base-1440 color copies before
   filtering, aligned with actual command index, source owner, physical
   tile interval, extents, destination byte range and consumer draw's
   captured SRV/version. Then replace the Escape-literal identity gate with
   narrowly validated ownership/version correlation for proven layouts.
   Keep pitch-80 independent, decline ambiguous transfers, preserve
   uncovered tiles and verify old Escape, First Flight and unaffected
   reticle states. If no matching copy exists, fix the missing/unsupported
   copy upstream rather than changing removal predicates blindly.
2. **GFX-01 in its own lane.** At the exact Escape ending, find the first
   disagreement in advance/write/upload/bind/present order. Correct proven
   publication/lifetime or frame selection first; investigate color
   independently with the same advancing frame. Validate both transition
   directions, with no shader hash or scene-specific tint workaround.
3. **GFX-02.** Classify each residual by comparing pre/post resolve and
   clear rectangles and the next consumer's texture version. Share the
   ownership/preservation fix with HUD-03B only if the same failing invariant
   is demonstrated; otherwise repair stale binding or the specific clear
   contract. Check cold/warm transitions and depth/stencil preservation.
4. **GFX-03.** Use the reproduced stacked menu labels as the first
   capture anchor. Count glyph/composite draws per row before testing
   history retention; then match Archive and briefing. Locate the
   divergent UI pass; verify scissor and viewport, texture decode/alpha,
   blend/write masks, then presentation. Join GFX-02 only on evidence of
   the same transition or texture bug. Retest all named scene checkpoints
   and sample a short matched timing window; no broad optimization here.
