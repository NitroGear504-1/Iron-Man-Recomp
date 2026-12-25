# GFX-CORE-05 — Presentation and replay checkpoint evidence

Baseline: `0105540`. See [GFX-CORE-04](GFX-CORE-04.md) for both
recordings, the original-console references, the resolve/clear correction,
and external report #203965. The older stages and event tapes are not edited.

## Replay acceptance

The old marker carries time, frame, index and a player-ready flag. In
particular, `escape-full` does **not** carry position, camera orientation,
mission progress, or HUD visibility. An accepted marker is not an assertion
that the player has reached the recorded location. The existing raw replay
could match input and readiness while moving beside the shelter instead
of into the radar-visible scene. The recorded shutdown image establishes
that the strip existed with the radar displayed, but it cannot supply a
missing position or camera expectation for either marker.

New recordings can append an actor-checkpoint record immediately after a
marker. It uses only a fresh sample from the established player actor
hook: position from the existing checked entity accessor, actor mode,
and horizontal camera heading from the existing matrix observation.
The marker thread does not read guest pointers. Samples from a different
player identity or more than two guest ticks old are not used. A new
recording without a valid sample keeps that marker readiness-only.

The raw and guest playback paths still enforce the existing marker tick
and readiness checks. When an actor expectation is present, playback also
requires the same actor mode, position within one guest unit and heading
within five degrees (with wraparound). A mismatch or unavailable sample
stops playback with a distinct reason. The new summary reports the count
of actor matches separately from readiness-only markers.
`checkpoint-state.csv` reports observed values and which checks were
available; it does not mark a legacy tape as spatially equivalent.
Older recordings still work in the new runtime; recordings containing the
new event require a runtime that understands it.
The replay comparison now outputs separate input comparability,
actor-checkpoint comparability, and visual status. The compatibility
field `evidenceComparable` still means input comparability only.

These checks strengthen player-state acceptance, not deterministic
simulation. Launch/profile fingerprints constrain the starting conditions;
they do not identify mission progression at a marker. Camera pitch,
mission objectives, the loading phase itself and pixel-level HUD
visibility are not inferred from actor mode or readiness. Neither input
completion nor an actor match alone certifies visual correctness.

## Color and presentation

The old upload code used bits 18–20 of fetch dword 3 as an sRGB selector.
In the pinned guest layout these are the high exponent-adjust bit and
magnification filter bits, not color-space signs. The translated fetch
shader already uses the swizzled component signs to apply the guest
piecewise gamma conversion after filtering. An sRGB host view instead
converts RGB before filtering and can transform even unsigned,
non-gamma components; alpha is not subjected to that conversion.

Decoded RGBA and BC uploads now expose normalized guest codes, consistent
with the shader contract. Signed compatible formats remain SNORM, render
targets and resolve formats are unchanged, and the existing blend factors
and color write masks are unchanged. In the sampled briefing frames, 69
BC2 bindings per frame changed from BC2_UNORM_SRGB to BC2_UNORM, while
the 14 RGBA8 resolve bindings and 389 R8 bindings retained their formats.
The change corrects a definite sampling error, not necessarily every
observed brightness or transparency difference.

The display shader still uses the existing host tone equation. The
guest display ramp is carried in the frame job and logged in bounded
captures, but is not applied by that shader. No global gamma curve or
blend-space policy was guessed. Capture windows now store the UNORM
presentation input separately from the displayed image, supplementing
the existing float input capture. The new readback runs only with an
explicit capture window; it is not used for timing.

In the 32-frame briefing burst, the saving text is already visible over
the briefing in the presentation input, and fades there as well as on
the displayed output. For example, at pixel (1000,400) the RGB bytes
went from (8,46,80) in the input to (24,77,109) in the output on frame
4090. The tone pass changes the tint/intensity, not the placement or
lifetime of the overlay. The front resolve generation advances and the
sampled ramp is unchanged across this burst. This locates the overlap
upstream of the display transfer, but does not prove whether it is an
authored fade or stale pixels within a newly resolved layer. The burst
does not settle the separately reported loading flicker.

A separate First Flight loading capture (frames 5100–5131) recorded
32 advancing front resolves and 32 distinct displayed frames, with no
uniform frames. The tip and stacked translucent art are present before
the tone pass; the loading chevrons animate and the gamma samples
remain constant. The [Xbox 360 loading reference](https://www.youtube.com/watch?v=CwWXDfOeO_Q&t=650s)
also shows the card motif. This is a stable sampled interval, not proof
that the intermittent flicker is fixed.

Around the start of CRIWARE, a bounded capture showed frame 891 black
both before and after presentation, with no three-plane movie draw.
At frame 892 the draw samples three live-verified R8 planes and the
resolved image advances. These planes do not use the changed BC/RGBA
view path, so the color fix is not credited for a black interstitial.
A complementary capture of the preceding animation shows moving colored
comic imagery through frame 892 of that run, followed by frames 893–899
with black output and no three-plane draw. Neither burst reproduced a
uniform grey interstitial. The movie's observed timing differs between
the two replays, and these are not frame-matched console captures.

The production format change adds no per-draw scan, barrier, or extra
cache invalidation. Filter changes no longer select a different upload
storage format for identical texture data; residency gains are not
assumed. Presentation copies are capture-only. The actor
sample adds a checked transform read and publication during GRD actor
updates; normal play continues without sampling. No frame-time claim is
made from runs with the readbacks enabled.

## Radar and preserved behavior

The [Xbox 360 reference](https://www.youtube.com/watch?v=CwWXDfOeO_Q&t=330s)
used in GFX-CORE-04 shows a green radar without the long adjacent strip.
The current shared player reports it cannot play the video; the previously
saved storyboard evidence is useful for layout, not frame-by-frame fades.
The local screenshot, older 352×352 consumer readbacks, and matching
on-screen strip position are not sufficient to link the strip to the
preserved 32-pixel resolve tail or to a particular draw. No radar alias
clear, clip rectangle, UV, shader, or mask was changed. The next useful
evidence is a short radar-visible capture tied to the draw, its UVs,
sampled generation and pre/post-compositor pixels, not another full
unverified replay of the same route.

The intentional orange menu artwork is unchanged. The local menu-text
fix and the physically accepted Escape ending-video correction are
preserved. The available tapes do not include that ending; AMD validation
of the current development build is still pending.

## Stage and regression results

The candidate rebuilt the native backend, executable and the two
affected tests, not the SDK. **All five CTest tests passed.** The new
tests cover checkpoint serialization, positional/mode/heading
disagreement, heading wraparound, and normalized upload format selection.
The 23-file stage was copied from checked build outputs. The replay
script also passed PowerShell parsing after its comparison result update.

| Route | Input progress | Actor acceptance and visuals |
| --- | --- | --- |
| Escape raw, DownAscends | 77,654/77,654 events, 2/2 markers, zero renderer rejects, no fatal. | Both markers are readiness-only. Observed positions were approximately (844.96, 172.50, 271.75) and (845.00, 172.27, 271.79), only 0.24 guest units apart despite 155 recorded ticks. Mode and heading were nearly unchanged. Both screenshots show the ordinary reticle by the shelter, with no radar. This is not the original graphical checkpoint. |
| Campaign raw, briefing readbacks enabled | 31,046/85,550 events, 8/19 markers, zero renderer rejects. | Stopped at the known marker-9 loading/readiness mismatch, without bypassing it. The separate briefing capture supports the presentation findings above. |
| Campaign raw, warm cache, marker captures only | 85,550/85,550 events, 19/19 markers, zero renderer rejects, no fatal. | All markers are readiness-only. Captures retained the readable menu and Settings, the corrected branding, the circular First Flight radar with sweep and markers, and the ordinary reticle during recorded flight. No fresh active-lock or radar-visible Escape match. |

The completed candidate is staged at
`.local/GFX-CORE-05/runtime-candidate`. No gameplay-state equivalence
is claimed for either legacy tape. Both original event and starting
profile fingerprints reverified. Peak live geometry was 218.71 MiB
in Escape and 122.51 MiB in the full campaign; these are bounded
replay observations, not a performance comparison.
