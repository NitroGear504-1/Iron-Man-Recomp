# GFX-CORE-03 — renderer timing and texture coherency

Baseline: `09c6cb8`. All runs used isolated profile copies and cache roots.
The original 85,550-event campaign stream and prior 23-file stages were
preserved. There are no game assets or frame captures in this checkpoint.

## Performance isolation

Compared GRD-02R1 and GFX-CORE-02 on the GTX 950 at 1280×720 with the
recorded starting profile, raw input and Guest flight pitch. The fresh
pair used fresh pipeline caches, with marker capture, readbacks and
explicit probes disabled. For the table, frame pairs come from the same
menu/transition windows and match guest/native draw counts, submitted
index count, offscreen draws and color resolves. GPU timestamps are
joined by source frame, not by the frame on which the query was read.
This matching is a workload check, not proof that two images are identical.

| Window | Pairs | Frame P50/P95/P99, GRD → GFX-02 (ms) | GPU P50/P95/P99, GRD → GFX-02 (ms) |
|---|---:|---|---|
| Branding | 400 | 16.696/17.491/17.903 → 16.631/17.532/17.822 | 1.840/2.074/2.214 → 1.838/2.095/2.214 |
| Main menu | 598 | 16.663/17.494/17.679 → 16.685/17.482/17.796 | 2.411/2.609/2.620 → 2.421/2.618/2.629 |
| Settings | 378 | 16.705/17.443/17.767 → 16.656/17.389/17.714 | 2.565/2.814/2.823 → 2.576/2.823/2.835 |
| Briefing | 198 | 16.639/17.407/17.719 → 16.612/17.460/17.705 | 3.034/3.339/3.380 → 3.089/3.327/3.378 |

Settings reported 88 alias clears per frame vs. 66 in GRD-02R1, consistent
with the 22 matches traced in GFX-CORE-02. The old counter itself was
racy: the command processor snapshotted and reset it while the recorder
also incremented it. The candidate counts clears where they execute on
the worker and emits that count with the matching frame and its geometry
snapshot. Settings median prepare
was 3.434 → 3.470 ms, record/submit 3.389 → 3.213 ms, queue wait
1.742 → 0.634 ms, with no paired frame over 33.333 ms. Median fence waits
were about 0.001 ms. Reported per-frame thread CPU samples were quantized
in 15.625 ms steps here; they cannot attribute sub-millisecond overhead.
The native wall-clock timers are more useful for that comparison. Both
fresh runs stopped at marker 9 (cursor 31046, player expected ready but
observed still loading). They did **not** produce a matched gameplay leg.

The archived complete campaigns do show a gameplay slowdown signal in
broad First Flight windows (frames 6300–6950: frame P50/P95
16.843/21.701 → 17.811/23.581 ms; submit median 6.90 → 8.05 ms), but
geometry, draw streams and memory budgets varied between archived runs.
This is not an attribution to GFX-CORE-02 or to its clears. The
unpaired freeplay trace had 30,755 heavy frames (over 1,000 draws),
17.180/25.776/33.121 ms frame times, 301 over 33.333 ms, and
7.216/9.661/11.480 ms GPU times. Median prepare was 9.339 ms, of which
texture CPU was 2.134 ms; worker record/submit was 7.216 ms. Peak live
geometry was 246.33 MiB (255.70 MiB cursor), texture pool 414.06 MiB and
DXGI process-local usage 1,517.73 MiB. That run had no replay or recorder
input activity, but still performed legacy renderer tracing. It is not
a paired estimate of either the recording overhead or a regression.

The shader instruction-shape check already memoized positive **and**
negative results on the loaded shader. The new uniform-depth classifier
was not disassembling every draw. The worker did traverse every command
again to locate qualified uniform-depth candidates. It now receives only
their ordered indices with the frame job; layout and consumer checks
are unchanged. No synchronization, clear suppression or quality change
was added.

The legacy resolve and reticle traces also ran in nominally probe-free
sessions. Freeplay wrote 80.9 MB of target logs and 25.0 MB of texture
logs, in addition to debug texture exports. Those probes are now opt-in
(`IRONMAN_NATIVE_TEXTURE_PROBE=1`, the existing PTC tracer, or replay
`-Diagnostic`). No reticle decode/content correction was gated. For
the same eight-marker replay prefix, async payload dropped from 21.0 MB
to 3.0 MB. This directly measures removed work, not an FPS claim.

An additional First Flight fixture reused its existing guest-input
recording and isolated starting profile on all three stages. In the
same 1,251-frame range, GRD / GFX-02 / texture-coherency-stage frame
P95 was **19.392 / 21.235 / 17.659 ms**, GPU P95 **6.314 / 6.335 /
6.281 ms**, and record/submit P95 **8.110 / 8.548 / 7.827 ms**.
No frame in the range exceeded 33.333 ms. Median draw counts were
1,095 / 1,171 / 1,156; the draw/index streams did not match exactly
and minimum DXGI budgets varied (1,696 / 1,444 / 1,696 MiB). These
are a comparable fixture workload, not evidence of a universal GPU
or FPS speedup. The GFX-02 → texture-coherency run reduced background
log payload from 16.5 to 2.5 MB. No renderer rejection occurred.

The final stage's probe-free fixture produced frame P50/P95/P99
**16.608/19.834/21.642 ms**, versus **16.507/21.235/23.679 ms**
on GFX-02. GPU P95 was **6.263 vs. 6.335 ms**, record/submit P95
**7.899 vs. 8.548 ms**, and prepare P95 **8.588 vs. 9.593 ms**.
One final-stage frame exceeded 33.333 ms, versus none on GFX-02.
Queue wait P95 was 6.223 vs. 5.869 ms (fence waits about 0.001 ms).
Final/GFX-02 peak fixture geometry was 24.07/23.97 MiB live,
texture pool was 226.62/226.06 MiB, and DXGI local usage was
984/1,121 MiB. This is not exact parity: median draws were 1,114 vs.
1,171, and budgets varied. In a separately sampled cold campaign prefix
(not the fixture), available system memory fell to around 936 MiB
and paging was observed. Do not assign the historical variation or
readiness mismatch to one renderer change.

In the matched branding prefix, making the plane contents current
increased prepare P95 (1.594 → 1.921 ms) and GPU P95 (2.053 → 2.402 ms)
versus the performance-only stage. It replaced stale cache hits with
real uploads. Frame P95 stayed at about 17.49 ms. This cost is tied to
correct content, not a quality reduction elsewhere. On the same pair,
matched Settings P95 prepare improved from 4.558 to 4.215 ms; queue wait
and capture overhead are tracked separately from GPU timestamps.

## Confirmed movie-plane cache defect

The branding clip is rendered by a guest draw, not a native movie
presenter. In a bounded 27-frame capture around marker 2, packet 259
rendered a full-screen draw with three uploaded R8 textures (one
1280×720 plane and two 640×360 planes). The bindings were not native
EDRAM resolve generations. This draw writes RGBA and replaces the
destination; ordinary UI alpha was not the first suspect.

The two movie backing sets alternated. Versions advanced but the old
content key hashed only the first 64 KiB, allowing the second-level
cache to resurrect an upload after write-watch invalidation. The old
27 presented frames contained just two RGB images, both containing the
CRI artwork over FMOD/Havok. On the corrected capture one backing's
three planes had 12 watched versions each, **one** old prefix key per
plane, and **9 / 5 / 9** distinct complete-range keys. The 27 outputs
contained ten RGB images. The FMOD/Havok frame at the end of the window
no longer contained the earlier CRI artwork.

Texture content identity now covers the whole validated source extent
while the existing write-watch lock is held. Equal content can still
reuse an upload; queued draws still keep their existing resource owners
through the fence.

The full-range change alone still alternated the advancing image with
uniform grey (RGB 37). Grey correlated with the other binding set.
The follow-up live-content probe measured **39 version-cache hits with
different live bytes** on that set (13 on each plane) despite unchanged
page versions. The pinned SDK write watch protects virtual mappings,
not writes directly through the physical mapping. Whatever guest
instruction produced those particular stores, the old epoch/version
was not sufficient proof that the upload was current.

Linear 8-bit textures, the affected upload class, now verify their live
content at use rather than treating descriptor epoch or page version
as authoritative. Other texture classes retain both fast paths. There
is no movie-specific address, shader exception, mask, gamma offset or
extra GPU wait. Regression coverage checks identical and mutated
contents beyond the old prefix and the case where the page version
does not change. The observed window was CRI→FMOD/Havok, not a verified
capture of the earlier stair→CRI event.

In the final 27-frame burst, the 13 uniform grey frames from the
previous stage (RGB 38 in that capture) fell to **zero**. Both backing
sets were checked as live content and the sampled FMOD/Havok frames
showed neither the old CRI artwork nor the grey flash. This establishes
the fix for the captured transition, not every movie or loading screen.

For investigation (not timing), `-CaptureWindow 1195:27` records
consecutive presented frames, the presentation source and guest ramp,
command-ordered bindings, and full vs. legacy-prefix keys on texture
fallback. On write-watch version hits it compares the source's live
content key against the retained upload without changing which upload
renders. The window is capped at 32 frames; it neither enables broad
readback probes nor alters input.

## Remaining visual acceptance

- Native color and depth allocations still represent guest views, not
  a global physical EDRAM store. The layout model checks physical tile
  rows for the qualified uniform transfer. Resolve publication keeps
  its ordered generation, retains previous contents for partial updates
  where supported, and invalidates overlapping resolved views. The
  bounded planner still rejects incompatible coverage, intervening
  writers, or a replacement of the same backing before its proven
  consumer. The candidate changes how that planner is fed, not those
  conditions.
- Settings and First Flight briefing readbacks show distinct text from
  the previous correction, but do not classify the orange bar graphics
  or layered panels. Repeated artwork alone does not prove an EDRAM
  owner survived a clear. No new alias-clear rule was added.
- A separate 32-frame burst around briefing marker 8 shows the
  translucent saving panel and message fading over the briefing. The
  final resolve generation advances throughout; the sampled guest
  gamma-ramp entries remain constant. This rules out repeatedly
  presenting a single old frontbuffer in that burst, but does not
  identify the individual layers or prove that every overlap is
  intended. A loading-screen marker was also captured; intermittent
  loading flicker across other transitions is not cleared.
- The render path encodes guest gamma-target writes via translated
  shader flags and supports per-component guest gamma at texture fetch.
  Its host SRV selection also derives sRGB from descriptor bits 18–20
  of dword 3 (fetch exponent/filter bits, not the gamma signs). This is
  a separate color-path discrepancy to correlate with affected bindings.
  The present shader applies the existing host tone equation; the guest
  ramp is collected but not consumed there. No console-equivalent
  loading/briefing comparison established which conversion is visible
  in the reported examples. No transfer was changed in this stage.
- The prior radar readbacks isolated the 320-pixel × 352-pixel clear
  and the 352-pixel × 352-pixel resolve. Only 26 nonzero-alpha pixels
  were retained in the rightmost 32×352 of that verified sample. This
  does not identify the grey vertical element's draw or establish that
  it is an artifact. Neither the band's contents nor the radar and
  reticle code were changed.
- No matched console output was available for the UI, loading tint, or
  radar-side element. Replay completion is tracked separately from
  visual acceptance. Physical active lock and device-specific flight
  controls are not certified by a raw input replay.

## Staged validation

- The 23-file `.local/GFX-CORE-03/runtime-live-content` stage matched
  the final incremental build. Only the native backend and its
  symbols differ from GFX-CORE-02. No SDK rebuild.
- CTest: **5/5 passed**, including texture content, geometry, EDRAM,
  raw replay and profile isolation. Previous stages and the original
  recording/profile hashes reverified.
- Final campaign replay with marker captures: **85,550/85,550 events,
  19/19 markers, zero renderer rejects, no renderer fatal**. Native
  summary frame 14,237. Peak geometry live/cursor was 122.3/125.3 MiB
  of the unchanged 256 MiB arena. Peak texture pool was 357.75 MiB;
  resolve pool 538.38 MiB and DXGI local usage 1,386.79 MiB. These are
  residency measurements, not a paired memory regression estimate.
- The settings and main-menu captures retained readable, distinct
  labels. First Flight captures retained the circular disc, sweep,
  markers and ordinary reticle; recorded flight input progressed.
  The trace ends before the Escape radar-visible point. Credits,
  Escape radar, the reported radar-side element and physical active
  lock are not newly accepted by this route.
- Earlier cold and warm attempts on the intermediate coherency stage
  stopped at the same marker-9 readiness mismatch as both baselines.
  Readiness was not bypassed. Full replay completion is established
  for the final stage with marker captures, not repeatable cold-start
  gameplay timing or full physical visual acceptance.
