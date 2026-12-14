# GFX-CORE-06 — Renderer work reduction and physical acceptance

Baseline: `b5277f2`, the 23-file GFX-CORE-05 candidate. See
[the replay and presentation report](GFX-CORE-05.md), [composition and
external report](GFX-CORE-04.md), [texture coherency](GFX-CORE-03.md),
[UI text](GFX-CORE-02.md), [ordered RTV aliases](GFX-CORE-01.md),
[the stability investigation](GRD-02.md), and [the backlog](ALPHA-BACKLOG.md).

## Work removed

- A translated shader can request signed, unsigned, or dimensional
  variants of one fetch constant. The command processor now prepares that
  fetch once per draw packet and passes its descriptor hash and swizzled
  signs to the native backend. Variant-specific selection is unchanged.
  Inactive variants exit before the frame cache lookup. For live-validated
  byte planes, skip cache lookups whose hits are not eligible, but still
  lock, hash the entire source range and retain the same version and
  resource bookkeeping. No residency pointer or decoded contents are
  reused across draws on the strength of descriptor identity.
- The HUD03 planner receives the candidate indices in command order
  instead of walking the entire command stream to rediscover them. Tile
  projection, intervening-writer, resolve-generation and consumer checks
  are unchanged. No extra synchronizations or changes to the arena.
- The private snapshot probe can select the dimensions of the shared UI
  resolve pair. The original 320×32 default is unchanged; the briefing
  pair can be inspected without changing its clears or draw state. This
  probe is not enabled in timed runs.

The host is an i7-3770 / GTX 950 / 16 GB. The published Alpha 2 stage
does not implement the GRD boundary; the old physical-run results do
not establish an equivalent replay workload. They are not used as an
Alpha 2 performance delta.

## Timing and memory

Two probe-free guest-input First Flight fixture runs each on GFX-CORE-03,
04, 05 and 06 used the same copied starting profile, recorded inputs,
display mode, Guest flight setting, and fresh pipeline-cache directories.
The run order was 03/04/05/05/04/03/06/06. Compare only frames in the
same fixture window (1,500–2,750), within 100 frame indices, ten native
draws, 1% of submitted indices, one color resolve, and one offscreen
draw; use each frame at most once in each comparison. GPU timestamps
are joined by source frame. This is workload matching, not a matched
pixel or position claim. A later start in the sequence can still affect
OS cache and display scheduling.

| Comparison | Pairs | Frame P50/P95/P99, baseline → candidate (ms) | Driver texture P95 (ms) |
| --- | ---: | --- | --- |
| 03 run A → 06 A | 140 | 16.625/17.720/18.911 → 16.563/20.154/22.864 | 0.834 → 0.777 |
| 03 run B → 06 B | 350 | 16.459/21.133/22.465 → 16.581/19.592/21.283 | 0.759 → 0.675 |
| 04 run B → 06 B | 383 | 16.642/17.541/17.779 → 16.677/20.018/22.006 | 0.769 → 0.685 |
| 05 run B → 06 A | 254 | 16.612/18.437/20.523 → 16.593/20.154/22.738 | 0.992 → 0.777 |
| 05 run A → 06 B | 495 | 16.684/17.543/18.595 → 16.607/19.592/21.095 | 0.759 → 0.670 |

04 A → 06 A and 05 B → 06 B matched only one and five frames
respectively; those are not timing estimates. The last two rows pair
each GFX-CORE-05 trial with a different candidate trial. In those rows:

| P95 cost | 05 B → 06 A (ms) | 05 A → 06 B (ms) |
| --- | --- | --- |
| Draw preparation | 10.873 → 9.329 | 8.853 → 7.699 |
| Backend texture CPU | 3.897 → 3.246 | 3.173 → 2.729 |
| Worker record/submit | 9.489 → 8.322 | 7.844 → 7.332 |
| GPU | 6.208 → 6.207 | 6.273 → 6.230 |
| Present inside worker | 8.733 → 11.426 | 11.630 → 11.951 |
| Queue wait | 1.598 → 6.850 | 0.342 → 6.682 |
| Slot fence wait | 0.002 → 0.001 | 0.001 → 0.001 |

Driver preparation and recording came down, but frame P95 and P99
rose in both GFX-CORE-05 comparisons. Queue wait measures the producer
waiting for the preceding worker job, which includes `Present`; it is
not the GPU fence wait. Present and queue wait rose without a matching
increase in GPU time. Reduced CPU work and worse pacing coexisted in
these runs; the exact presentation scheduling cause is not isolated.
No matched frame in these pairs exceeded 33.333 ms. These figures do not
show end-to-end recovery or exclude spikes in combat.

Warm PSO enqueue timing was below CSV precision in the matched windows;
worker PSO waits were around 0.01 ms. Pipeline lookup and alias
matching are not timed in isolation. Texture CPU includes resource
lookup/validation, and the byte counter combines texture and geometry
hashing; the results do not imply that less live texture content was
verified. Command-processor and worker CPU samples are too coarsely
quantized here to assign the sub-millisecond deltas. The matched fixture
retained two executed alias clears per frame. Geometry peaks were about
23–24 MiB live and 24–25 MiB cursor; the texture pool was about
209 MiB on 05 and 208 MiB on 06. Candidate fixture DXGI local peaks
were 912–913 MiB versus 908–1,113 MiB for 05, with different
minimum budgets in one trial. These are occupancy samples, not an
allocator or total memory improvement claim.

In the extended candidate campaign, the First Flight window at frames
5,600–9,000 contains 2,710 frames with over 1,100 native draws after
excluding the marker readbacks and their immediate neighbors. Frame
P50/P95/P99 was **17.06/23.68/31.52 ms**, with 24 frames over
33.333 ms. This run was not a probe-free cross-build benchmark.
The worst sampled interval (231 ms) included 219 ms of command
processor idle time and a long guest update, with about 5 ms of GPU
work, under 0.001 ms of slot-fence wait, and effectively no worker
queue wait. The next two largest spikes also coincided with long
command processor idle intervals. Those samples do not support
attributing the biggest hitches to GPU execution, an alias scan, or
geometry reclamation. The logged guest render scopes at those three
frames were approximately 240, 167 and 111 ms, with no charged guest
update CPU quantum in those samples; the measured Havok scopes were
below 0.05 ms. That narrows the next investigation to a blocked or
descheduled guest render path. It does not identify its wait site or
the original freeze's cause.

## Briefing readback attribution

At campaign marker 8 the exact 448×64 pair identified in GFX-CORE-04 was
captured before and after both pitch-240 4x depth draws and through
publication. The source view was pitch-480 RGBA8. Depth draws at
commands 656 and 660 changed 7,401 and 3,995 pixels respectively in the
copied rectangle, with no changed pixels outside it. Both left identical
post-clear contents: a 1,024-pixel cyan graphic at x=400–441, y=15–46,
not lingering glyphs. The two published images match their immediate
source crops byte for byte and show distinct telemetry patterns; command
664 samples both. This is the small header artwork, not the central
saving dialog. Clearing its preserved region would remove drawn artwork.

The later dialog candidate is a separate pitch-800 chain: command 738
publishes the first 800×512 image, 740 samples it after a pitch-400 4x
depth draw, and 741 republishes the result before command 742 blends it
onto the main surface. The evidence from the smaller pair must not be
applied to this chain or to the radar.

A second marker-8 snapshot targeting 800×512 captured the saving
dialog itself. The two alias clears (commands 681 and 739) zeroed
all RGBA in the copied region and left the rest of the 800×720
allocation unchanged. The clears changed 193,363 and 194,875 pixels,
respectively. Both resolves match their source crops byte for byte.
Generation 76026 contains the freshly drawn panel and text;
generation 76027 contains its attenuated version. For example,
the texel at (400,150) changes from RGBA (15,76,107,238) to
(4,21,30,67). The main-surface draw samples **76027** with
`ONE/INV_SRC_ALPHA`, so the underlying briefing remains visible
through the partially transparent panel. The examined overlap is
produced by the live dialog draw, not by retained briefing text in
that offscreen resource or presentation replaying an older generation.
No clear, mask or blend change is justified by this case. Other
briefing/loading transitions were not established as the same case;
no new intermittent branding failure was reproduced.

## Consolidated regression results

The affected native backend and guest bridge were rebuilt without an
SDK rebuild. All five CTest tests passed. The candidate is staged at
`.local/GFX-CORE-06/runtime-candidate` with a checked 23-file inventory;
the bridge and backend must be used together.

| Route | Input result | State and visual result |
| --- | --- | --- |
| Campaign, raw, Guest flight setting | 85,550/85,550 events, 19/19 markers, zero renderer rejects, no fatal. | Legacy readiness only. The checked captures retain the readable menu, intentional artwork, separate branding, and First Flight radar disc/sweep/markers and ordinary reticle. |
| Escape, raw, DownAscends | 77,654/77,654 events, 2/2 markers, zero renderer rejects, no fatal. | Legacy readiness only. Captures retain the ordinary reticle but again miss the radar-visible scene. The observed actor moved about 0.65 guest units between the markers; no original marker position exists for comparison. |

Both consolidated replays used the unchanged 256 MiB arena. Campaign /
Escape peak live geometry was 146.37 / 181.56 MiB (cursor 154.67 /
187.06 MiB). Process-local DXGI peaks were 1,304 / 1,037 MiB.
Host working-set/private-byte sample peaks were 1,766/2,739 MiB
for campaign and 1,537/2,468 MiB for Escape, sampled about every eight
seconds. These are bounds observed during these runs, not matched
cross-build memory improvements. The original recordings and initial
profiles are unchanged. No candidate physical active-lock, late
Escape radar, ending-cutscene, or AMD acceptance is inferred from
replay completion.

A separate, private First Flight smoke take captured a new actor
checkpoint after the intro had ended. The guest-input replay consumed
21,194/21,194 events, with **one actor match, zero readiness-only
markers, and zero renderer rejects**. The observed position was within
0.002 guest units of the recorded position, actor mode matched, and
heading differed by less than 0.00001 rad. Two earlier smoke markers
placed around direct-boot intro activity had readiness but no fresh
actor sample; they were not counted as state matches. Tests also cover
rejecting position, mode and heading mismatches. This validates the new
checkpoint path in the fixture, not gameplay-state equivalence of
either legacy campaign tape.

## Short radar diagnostic

The legacy `escape-full` tape checked readiness, not the saved radar
scene. Its shelter trajectory cannot verify the radar strip. Start from
an **isolated test profile** with a confirmed resume point close to the
radar-visible scene (the private recording's end profile is a candidate
only if Continue actually resumes there). Do not point the test at a
writable production save. The recording runner itself copies the supplied
profile before running.

```powershell
$runtime = '.local/GFX-CORE-06/runtime-candidate'
# Set $checkpoint to the copied, radar-near test profile.
./scripts/GameplayReplay.ps1 Record escape-radar-short -NewTake -RuntimeRoot $runtime -ProfileRoot $checkpoint -FlightPitch DownAscends -MarkerLabel 'Radar strip, stable view' -Seconds 90
```

At the radar-visible point stop moving, keep the camera fixed, press F7,
and press F8 a few seconds later. Use the printed take name for one
diagnostic replay, with the same runtime and steering option:

```powershell
./scripts/GameplayReplay.ps1 Replay $take -RuntimeRoot $runtime -Mode raw -Until marker:1 -Diagnostic -Seconds 90
```

Require an actor checkpoint match **and** visually check radar visibility.
If the raw route or visual match fails, do not relax the checks: use
a one-frame F10 visual snapshot while the strip is visible on the test
profile. For that run, use the freeplay command below with the radar-near
profile copied in place of the seed, set
`$env:IRONMAN_NATIVE_HUD03_RADAR_READBACK = '1'` and add
`-VisualSnapshot` to the launch. Reset that environment variable
afterward. Correlate the pre/post producer pixels, actual sampled generation,
consumer geometry/UVs, and compositor output before changing the
320-pixel clear boundary. The Xbox 360 reference does not show the long
strip. That establishes an artwork difference, not a particular producer.

## Freeplay and physical acceptance

From the workspace in PowerShell 7, launch a disposable copy. This
creates a new profile/cache/output directory for each session.

```powershell
. ./scripts/GameplayReplayProfile.ps1
$m = Get-Content .local/GRD-01/recordings/escape-full/recording.json -Raw | ConvertFrom-Json
$play = New-Item -ItemType Directory (Join-Path .local/GFX-CORE-06 ('play-' + [guid]::NewGuid()))
Copy-Profile '.local/GRD-01/recordings/escape-full/initial-profile' (Join-Path $play.FullName 'profile')
./scripts/Launch.ps1 -RuntimeRoot (Resolve-Path '.local/GFX-CORE-06/runtime-candidate').Path -GameRoot $m.gameRoot -UserRoot "$($play.FullName)/profile" -CacheRoot "$($play.FullName)/cache" -CaptureRoot "$($play.FullName)/logs" -ControlProfile PC
```

- Check branding, both menu columns, briefing transitions and loading
  fades. Keep the intentional orange artwork. Check the Escape ending
  once as a preservation check, not a new root-cause investigation.
- In radar-visible Escape and First Flight, inspect disc, markers,
  sweep, strip, and both ordinary and active-lock reticles. Check
  keyboard/mouse and controller flight, including configured pitch.
- Exercise sustained combat, flight and a mission transition at the
  normal 256 MiB geometry capacity. Note slow frames and any fatal,
  device-removal or loading-boundary symptoms. The precise cause of the
  earlier freeze is still unproven.
- Check the development stage on AMD separately. Do not finalize Alpha
  3 without the maintainer's physical acceptance.
