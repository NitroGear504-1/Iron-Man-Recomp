# GRD-01: local gameplay recording and replay

GRD is off unless the developer runner arms it. Use a GRD-enabled runtime;
the runner will not replay into the published Alpha 2 runtime. To compare
revisions, build each privately with the same GRD boundary/version and
pass their runtime directories. No SDK changes are required.

## Record a campaign route

Run from the workspace root in PowerShell 7. Recording starts with the
title's normal menu, with **no recording timeout by default**. F7 places
a marker; F8 requests graceful shutdown and saves the recording. Normal
window closure also finalizes it. The terminal reports elapsed time,
event count, and marker count without drawing on captured frames.
Use `-Seconds` only for an intentional limit, or `-NewTake` to give
another recording the same descriptive name without replacing an older take. An optional
`-ProfileRoot` is copied *before* launch; omitting it starts a fresh
profile. The recording itself uses a second copy, and each replay starts
from a fresh copy of the saved initial profile and an empty cache.

```powershell
.\scripts\GameplayReplay.ps1 Record escape-radar -MarkerLabel "radar visible"
.\scripts\GameplayReplay.ps1 Record first-flight-strip -NewTake -ProfileRoot .\.local\GFX-CORE-01\R2\physical\profile -MarkerLabel "white strip visible"
.\scripts\GameplayReplay.ps1 Record first-flight-kbm -MarkerLabel "start down/up keyboard and mouse"
.\scripts\GameplayReplay.ps1 Record first-flight-pad -MarkerLabel "start down/up physical controller"
.\scripts\GameplayReplay.ps1 Record campaign-transition -MarkerLabel "before selecting mission"
```

The name never selects a level. An empty profile follows the game's
new-campaign path, which starts in Escape. To reach First Flight via the
menu, use a copied **test** profile that has unlocked it and select the
mission in-game. For an explicitly different direct-boot take, use
`Record first-flight-direct -DeveloperMission FirstFlight` instead.
The startup arguments are saved in the manifest and reused on replay.

Use a copy of a checkpoint-enabled test profile for Escape through the
radar-visible checkpoint. Enter First Flight from the menu, mark the
strip while visible, then continue for a few seconds before F8. Mark
flight inputs before the first movement and use one device per take.
Keep focus and mouse capture stable during the take. Focus and F2
capture resets can change the native camera call stream; the current
raw mode detects those differences instead of replaying them.
For the transition test, mark the selection, then include briefing,
loading and the first playable frames. Keep both snapshots of the save
and all recordings private; nothing under the developer recording root
belongs in an export.

## Replay, stop, and compare

```powershell
.\scripts\GameplayReplay.ps1 Replay <take-id> -Seconds 180
.\scripts\GameplayReplay.ps1 Replay <take-id> -Until marker -Diagnostic
.\scripts\GameplayReplay.ps1 Replay <take-id> -Until marker:2 -Diagnostic
.\scripts\GameplayReplay.ps1 Replay <take-id> -Until renderer-reject -Diagnostic
.\scripts\GameplayReplay.ps1 Replay <take-id> -Until frame:3500
.\scripts\GameplayReplay.ps1 Compare <take-id> -BaselineRuntime <baseline> -RuntimeRoot <candidate>
.\scripts\GameplayReplay.ps1 Inspect <take-id> | ConvertTo-Json -Depth 8
.\scripts\GameplayReplay.ps1 Cancel <take-id>
```

`marker` means marker 1. Multiple F7 markers are numbered in order;
`Inspect` lists each take's index, elapsed milliseconds from startup,
guest tick and frame. `Mark <take-id>` and `Stop <take-id>` from a
second PowerShell window use the same recording paths as F7 and F8.
Use the concrete suffixed take ID printed by `-NewTake`.
The earlier `first-flight-strip` take remains available for inspection:
it used an empty profile, had no level override and stopped after the old
180-second limit (58,534 events, no markers).

By default the runner selects the private GRD stage. If the local physical
receipt is absent, pass your extracted input with `-GameRoot`. All run
summaries, profiles and captures are under the ignored `.local/GRD-01`
directory. Cancel from a second terminal or press F8 in the focused game.
The replay stops providing input on a stop or mismatch, requests one
ordinary output-frame capture, then requests normal shutdown. A bounded
host watchdog stops an unresponsive child. No rendered frame can be
captured after a crash or if presentation has stopped; the wrapper still
records the process failure. Optional diagnostics use the existing HUD
logs and make the stop capture eligible for the existing bounded
resolved-texture readbacks. A renderer stop observes rejections from the HUD alias matcher,
including resolve identity/generation failures, not every GPU invariant.

## Format and determinism

The little-endian `IMGRD001` event stream stores ordered XAM poll results
(including the full controller packet), consumed pointer deltas,
physical right-stick snapshots, marker observations and guest ticks.
The companion JSON contains the hash of the event stream, the initial
profile/game inventories' digests, the local SDK pin, the runtime
inventory, the PC control configuration digest and launch arguments.
Each execution records the selected runtime hashes again. Do not
substitute a different game or starting profile.
R1 writes incrementally through a bounded stream buffer and holds only
the next playback event plus the last eight events in memory. The count
is committed on normal shutdown. An interrupted stream stays visibly
incomplete and cannot be mistaken for a shorter valid take. A disk
write failure or format capacity exhaustion explicitly fails the run
and preserves the partial file. Existing v1 recordings still work.

`raw` plays the recorded pointer and physical-right-stick samples at
the native camera boundaries as well as reproducing XAM results. It
does not synthesize OS events, replay device reports below the SDK HID
mapper, or distinguish the original source of mixed buttons, triggers
and left-stick fields. `guest` replays only the XAM boundary and
neutralizes the native side inputs; it is not suitable for validating
mouse camera behavior by itself. No unrelated desktop keys are
recorded. The recorder only checks its two fixed controls while the
game is foreground.

Replay validates ordered boundary/site identity, a bounded guest tick
window, and the marker's player-ready checkpoint. Repeated polls are
recorded individually. End-of-stream, divergence and early shutdown
are different results; compare only runs reaching the same verified
stop. Wall-clock order, audio, load timing and simulation state can
still diverge. Full campaign determinism, replay below the existing
SDK normalization boundary and automated final physical acceptance
are outside this foundation.

## Verified development run

The private `fixture-direct` run used the existing movement fixture
on a First Flight direct boot. It recorded 18,884 ordered events
(12,588 XAM polls and 660 non-neutral analog polls); guest replay
completed all 18,884. Both end captures show the First Flight rooftop
and radar; the tutorial overlay is not pixel-identical. Raw mode
reached 18,403 events in one attempt and stopped on a camera reset
ordering difference at guest tick 3068. A second attempt detected a
live focus reset at tick 901. These are correctly reported divergences,
not successful raw replays.

A same-runtime exercise of the comparison runner stopped the first
guest replay at the tick-2900 checkpoint and wrote a presented frame
plus six bounded HUD texture readbacks. The second run was cancelled
from another PowerShell process. The comparison marked the results
non-comparable, as expected.

CTest covers round-trip encoding, repeated polls, analog/relative input,
malformed files, order and tick rejection, stop predicates, and fresh
profile copies. Runner preflight also rejected changed profile,
altered stream and incompatible schema fixtures. With GRD off, the
hooks do not initialize the session, allocate the trace buffer, start a
monitor or write files; no timing delta is claimed without a matched
benchmark.

R1's stream test round-tripped 1,000,003 events, above the previous
limit. A staged First Flight take used an isolated test-profile copy,
recorded two timestamped markers, and finalized via the same native
stop path as F8. A replay restored that starting profile and stopped
at marker 2. A separate test closed the title window normally and
verified the recording was finalized. These checks did not need
physical key injection.
