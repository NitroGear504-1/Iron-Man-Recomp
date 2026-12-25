# GRD-02 — recorded campaign and renderer stability

## Original evidence

The private `campaign-graphics` recording finalized as `recorded`
when the maintainer stopped it. Its 3,079,812-byte stream is exactly
12 + 85,550 × 36 bytes. The recorded SHA-256, initial-profile fingerprint
and all 23 original runtime file hashes match. The stream includes
56,028 XAM polls, 14,007 motion samples, 15,496 right-stick snapshots
and 19 markers. It has monotonic ticks and a last port-0 poll at tick
14007 (successful, neutral buttons/sticks/triggers). Final summary:
frame 14068, tick 14008; max visible marker elapsed time 171.026 s.
The original presentation timeline totals approximately 263 s, including
the freeze. No prefix recovery or mutation was needed.

## Replay and marker index

The original-runtime guest replay reached marker 1 at the CRIWARE
branding screen. A separate full-route attempt reached eight markers,
but stopped at marker 9: recorded tick 5173, observed tick 5174, with
the recording's player ready while replay was still on the loading
screen. That is state divergence, not an input-event ordering error.
Neither direct mission boot nor suppressing the readiness check is a
substitute for this campaign route.

The recording labels all markers only as `bug`. Frames below are from
the original take; they are not claimed to match exactly at capture
time. Unassigned means the symptom cannot yet be attached to that
marker from inspected evidence.

| Marker | Tick | Frame | Evidence / assignment |
| ---: | ---: | ---: | --- |
| 1 | 1003 | 1020 | CRIWARE branding screen reached and captured in replay. |
| 2 | 1189 | 1206 | Replay frame 1199: branding transition with CRI artwork over FMOD/Havok. |
| 3 | 1849 | 1873 | Replay frame 1914: main menu, “Continue Game” selected. |
| 4 | 2237 | 2261 | Replay frame 2302: main menu with intact label placement. |
| 5 | 2678 | 2702 | Replay frame 2743: Settings submenu open, left-column labels visibly overprinted. |
| 6 | 3290 | 3314 | Replay frame 3355: left column is clean; right-column Settings labels are overprinted. |
| 7 | 3930 | 3954 | Replay frame 3995: First Flight mission briefing with strong overlapping borders. |
| 8 | 4069 | 4093 | Replay frame 4134: First Flight briefing with saving message superimposed. |
| 9 | 5173 | 5264 | Recorded player ready; replay still loading. |
| 10 | 6858 | 6949 | Player ready; left-stick Y positive near marker. |
| 11 | 6919 | 7010 | Player ready; both left-stick Y signs near marker. |
| 12 | 6957 | 7048 | Player ready; left-stick Y positive near marker. |
| 13 | 6991 | 7082 | Player ready; both left-stick Y signs near marker. |
| 14 | 7036 | 7127 | Player ready; left-stick Y negative near marker. |
| 15 | 7337 | 7428 | Player ready; left-stick Y positive near marker. |
| 16 | 7412 | 7503 | Player ready; left-stick Y negative near marker. |
| 17 | 7497 | 7588 | Player ready; left-stick Y positive near marker. |
| 18 | 9447 | 9580 | Player ready; exact symptom unassigned. |
| 19 | 9558 | 9691 | Player ready; exact symptom unassigned. |

The sampled neighborhoods of markers 10–17 contain left-stick Y
excursions up to the signed limits, with zero right-stick Y and
zero consumed pointer Y in those neighborhoods. That points to the
guest body-steering path for those samples, not a mouse or right-stick
camera sign. It does not prove which two markers refer to flight,
which physical device sourced the mixed left-stick input, or what
the actor's direction and inversion setting were. No sign was changed.

## Arena and cascading failure

The exception originates in the shared 256 MiB geometry arena (a
DEFAULT buffer paired with mapped UPLOAD staging), used by single or
packed vertex streams and indices. Each request reserves
`Align(bytes + 16, 256)`. It uses free spans and a high-water cursor,
not a ring. Completed slot fences release frame owners; eviction only
returns ranges with no surviving draw/frame references. The original
stdout/stderr is not in the recording; the size, kind, offset and
exact ordering of the original reported fatal errors are unknown.

The original telemetry shows 14,067 completed worker rows, queue
publication through frame 14068, then 146 presentation attempts
without another completed frame over about 15.2 s. This matches a
worker failure being rethrown from `DrainRecording` before frame-local
queues and caches reset. Draw preparation can keep accumulating on
that stalled frame and cause secondary arena pressure. The final
shutdown worker message alone cannot prove that exhaustion preceded
`Close list`. Conversely, an allocation exception exits draw setup
before the draw is appended, so it does not itself enqueue an invalid
vertex/index address. Existing upload counters mix geometry and
textures (peak total 58,883,300 bytes in frame 10529); they do not
measure arena occupancy, fragmentation or the failed request.

Two independent issues were corrected:

- Reclamation now joins a retired highest-address span to the virgin
  tail and preserves larger holes by taking the smallest fitting free
  span. The test reproduces a 9-slot allocation incorrectly rejected
  by the old separate 5-slot retired range and 4-slot tail. Fence
  ownership, 256 MiB capacity and the normal asynchronous path remain
  unchanged. This removes a proven false-exhaustion case, not proof
  that this exact layout caused the recorded freeze.
- A geometry allocation failure or fatal worker/present exception
  latches the first error, quarantines subsequent native work and stops
  playback. The failing list is not submitted after a failed close.
  The submitted-fence watermark is not advanced on a failed signal.
  The first error and arena geometry are written once, with the GRD
  summary holding nearby input events. No new GPU frame is forced
  through a failed command list.

## Candidate validation

The native build and all four CTest tests passed, including the
allocator regression and existing GRD/profile/EDRAM tests. The
private stage matches all 23 build files; the original recording's
runtime remains separately available.

The candidate replay accepted markers 1–8 and emitted the eight
listed captures without full diagnostic mode. The output confirms
an overprinting case affecting either menu column and provides
separate branding and briefing/loading checkpoints. The latter
captures alone do not distinguish intentional transitions from bad
alpha or stale contents. No common blend/resolve cause was assigned.

A separate stress replay on the same verified campaign and starting
profile used a deliberately reduced **1 MiB** geometry arena and
stopped cleanly with `renderer_fatal`. The first failure was frame
1260, packet 258: single vertex stream, 319,488 input bytes,
319,744 aligned bytes, 256-byte alignment, bump offset 889,344,
266,752 total free, 159,232 largest free, completed fence 1258.
The request exceeded total free space in this controlled case.
It emitted one fatal record, did not submit the failing frame and
retained the preceding replay events. This is fault-path validation,
not a reproduction of the original full-capacity freeze.

Normal GRD recording does not retain geometry or request a readback
at each F7 marker; it writes buffered input events. CPU or disk timing
can still affect streaming. No equivalent GRD-disabled campaign
input run exists, so no performance or causality claim is made.

## Native-boundary replay

The first candidate raw run got past marker 9, but stopped at tick
6822 (nine accepted markers). The next recorded boundary was the
port-0 poll at tick 6823; the runtime made another read of the
same-tick physical right-stick snapshot instead. Those SDK reads
do not poll or consume the device. Replay now reuses the preceding
sample only immediately before a later-tick guest poll, in the
same tick and on the same channel. It can also skip exact recorded
duplicates before the next poll. Both deviations are counted in
the summary. Missing mouse samples, changed snapshots, camera reset
events and unexpected guest polls still produce divergence.

The retest reused four reads and reached marker 14. It stopped at
tick 7147 while the trace still expected a second stick observation
at tick 7146. The two recorded observations had the same controller
sequence and axes but ages of 1 and 4 ms, so they were deliberately
not considered exact duplicates. Later markers remain unvalidated.

That retest produced 619 qualified forward-flight observations.
Both guest inversion flags were zero throughout. The contiguous
non-neutral sequence agrees in sign with the recorded guest left
stick across all 347 matched samples. Of 181 positive body-steering
samples, 175 raised the forward basis's Y component; of 166 negative
samples, 164 lowered it. This shows non-inverted **guest body pitch**
in the tested profile, the opposite of down-to-ascend steering. It
does not measure absolute altitude, identify the source device
of the mixed left stick, or show when/how the guest setting was
persisted. The native relative-look adapter does not write that
body basis. The second reported occurrence was not reached; no
global input or saved configuration was changed.

The separate diagnostic replay at marker 5 reproduced the same
left-column overprinting and captured bounded draw visibility.
Those counts establish multiple visible UI draws, but without matched
per-draw texture/UV and output-pixel provenance they do not identify
the stale producer or distinguish blend from texture/layout errors.
No speculative UI correction was made.

To rerun from the original campaign profile and input, use the staged
candidate explicitly. The default GRD runtime is still the recording
build.

```powershell
.\scripts\GameplayReplay.ps1 Replay campaign-graphics -Mode guest -Until marker:8 -CaptureMarkers -RuntimeRoot .\.local\GRD-02\runtime-r1
.\scripts\GameplayReplay.ps1 Replay campaign-graphics -Mode guest -ArenaMiB 1 -RuntimeRoot .\.local\GRD-02\runtime-r1
```

The arena limit is for controlled fault testing only; omit it for
normal replay. Marker capture is capped at 24; it requests output
frames, not per-frame readback.

## R1 — flight option, replay and stability follow-up

The body pitch flag is guest-owned. In the forward-flight helper
(`C0370`, caller return `C1220`), the guest obtains the character
configuration from the manager holder's vtable slot +48. It reads
the body invert flag from that object at +56, separately from the
relative-look flags at +48 and +52. The verified player tracker uses
the same accessor. Historical SDK mouse-Y handling and the existing
native relative-look adapter do not initialize or modify that flag.
The recorded starting profile recreates the flag-off behavior. The
guest's exact settings-menu writer and save serialization for this
field have not been verified, so this is not evidence of a lost
save preference or a change in the SDK.

`-FlightPitch DownAscends` is an explicitly selected native PC
option. Default `Guest` preserves the existing guest behavior and
saves. The override is restricted to the verified player
forward-flight body damper call: it checks the stack and destination
and verifies the scaled value, then overrides only the vertical
scratch-vector input at that call. The caller scratch slot is
restored afterward. Already inverted guest input is not flipped
again. Ground and hover, the physical/keyboard input samplers,
relative camera look and global mouse Y are unchanged.

```powershell
.\scripts\GameplayReplay.ps1 Replay campaign-graphics -Mode raw -FlightPitch DownAscends -RuntimeRoot .\.local\GRD-02R1\runtime-final -Seconds 295
```

The raw boundary now also treats duplicate stick observations with
the same sequence, flags, axes and freshness class as the same
read-only sample; it still requires that they be consecutive and
in the same recorded tick before a later guest poll. The freshness
threshold is shared with native camera ownership. Raw motion,
consuming polls, changed physical samples and marker readiness
are not relaxed. A mismatch summary records both expected and
observed player readiness. The original marker format has no
mission ID or explicit load-completion event, so R1 does not wait,
skip or rebase input across a loading transition.

Arena ownership/retirement policy is unchanged. New frame counters
give live bytes, high-end cursor, cumulative allocations,
free-span reuse and retired bytes separately from texture uploads.
Tests cover the capacity boundary, alignment rejection, adjacent
retired ranges coalescing in either return order, allocations wrapping
into freed low spans, and refusal to retire while either simulated
in-flight frame still owns a range.

The raw Guest control reached marker 17 (7,600 completed frame rows).
Its peak live geometry was 108,102,144 bytes (103.1 MiB); peak cursor
112,758,016 bytes (107.5 MiB). Of 5,828,494,592 cumulative allocation
bytes, 5,232,512,768 came from free spans, with 5,745,079,040 retired.
The renderer did not hit capacity or fail command-list closure in this
prefix. It did not reach the original freeze.

Both recorded steering windows produced qualified body telemetry. The
counts below measure pitch (change in the forward basis Y), not altitude
or immediate response while damping reverses direction.

| Input window (guest ticks) | Guest, down rises / up falls | DownAscends, down rises / up falls |
| --- | --- | --- |
| 6800–7149 | 2/98 / 6/122 | 84/86 / 102/108 |
| 7250–7499 | 0/1 / 1/43 | 56/56 / 70/74 |

Every nonzero applied damper component in these DownAscends windows
had the intended polarity. The comparison uses recorded normalized
left-stick input; it does not identify its source device or verify
physical device-specific behavior.

The Guest run's marker-17 stop was another read-only snapshot
boundary case. The repeated snapshots (same sequence/axes, 2 ms and
5 ms ages) were separated by the marker observation, not by actual
input. Checking a marker remains mandatory, but a successfully checked
marker no longer hides the preceding input boundary when matching a
duplicate snapshot.

With DownAscends enabled, the replay completed 85,550 events and all
19 markers. It ended in Escape before the radar checkpoint, at frame
14233 in the native summary, with 14,236 completed frame rows and no
renderer fatal. Peak live geometry was 162.7 MiB, peak residency
cursor 165.6 MiB, and 20,840,590,848 of 22,316,317,440 cumulative
allocation bytes reused holes. Peak DXGI process-local VRAM accounting
was 1,498.7 MiB. This crosses the original failure's frame and input
range but does not prove the original cause was fixed: the steering
override can change what gets rendered. In the same-runtime paired
180-frame menu prefix, before body steering could differ, both runs
averaged 571.9 guest draws/frame and peaked at 7.23 MiB live geometry.
Median frame time was 16.64 vs 16.68 ms and median GPU time
2.51 vs 2.50 ms. This is a narrow workload check, not a whole-game
performance comparison.

The marker-5 snapshot now includes bounded command-ordered OM and
texture bindings. It locates the overprinted column's label work in
204 glyph draws (PS `18306049946854788608`) into an RGBA8 layout
at EDRAM base 1440/pitch 320 with scissor 300×27, followed by paired
320×32 copies. As one example, commands 284 and 314 publish
generations 39834 and 39835 and the same screen compositor consumes
both at command 315 (PS `15764042926804656159`, base 720/pitch 1280).
The observed color write mask is RGBA and the blend register is
`0x07010701` (ONE / inverse-source-alpha). Neither copy clears;
depth-only draws of pitch 160 precede both producer groups. Shared
offscreen contents across those passes are a concrete suspect,
separate from a stale final resolve binding. The current snapshot
does not prove what physical samples the depth-only draws overwrite,
dump the producer contents before/after them, or establish a common
cause with the branding and briefing/loading artifacts. No UI mask,
blend override or mission-specific render fix was added.

The final staged runtime also completed all 85,550 events and 19
markers with **Guest** steering and probes off. This run lasted
244.6 seconds and ended in Escape with the ordinary reticle visible,
before the radar checkpoint. It logged 14,215 completed renderer
and worker rows with no fatal. Peak live geometry was 122.1 MiB
and peak cursor 125.5 MiB at the unmodified 256 MiB capacity.
It allocated 20,571,403,520 cumulative geometry bytes, including
18,853,049,344 reused from free spans, and retired 20,514,682,880.
Peak DXGI process-local VRAM accounting was 1,367.4 MiB. Both
full runs crossed the previous stall range; the original device
failure was not reproduced and its precise cause remains open.
No change to load pacing was required for these raw runs; the
previous guest-only readiness mismatch remains a real limitation.
All four CTest tests passed and all 23 files in `runtime-final`
were verified against the completed build.
