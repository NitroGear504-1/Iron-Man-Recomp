# GFX-CORE-04 — Composition and external report #203965

Baseline: `85f39be`, GFX-CORE-03's verified 23-file live-content stage.
The earlier [HUD ownership](GFX-CORE-01.md), [UI text](GFX-CORE-02.md),
and [texture coherency](GFX-CORE-03.md) corrections remain in place.

## External report and physical acceptance

The supplied Alpha 2 report describes first-frame flicker in the Escape ending
cutscene and overprinted menu text. It records about 13 minutes of activity,
including an achievement and title termination notifications, on a Ryzen 9
7900X and Radeon RX 7900 XTX (driver 32.0.32029.2010), Windows 11 Pro with
63 GB reported RAM. SDK `0.13.0.6-dev.g64cf64ec` and native guest shaders
initialized successfully; ROV and CPU vertex interpretation were disabled.
There is a controller-mapping file warning, but no logged fatal renderer or
explicit device-removal error. The log contains neither an exit code nor a
GPU trace; this does not establish a clean exit or a driver-specific fault.
The reported ramp at indices 0/64/128/192/255 changed from
0/193/461/739/1020 to 42/267/513/766/1020 between 14:10:05 and 14:10:10
and stayed constant thereafter. It does not identify the cause of
either symptom.

- **Menu text:** corrected in GFX-CORE-02 and locally accepted at
  `85f39be`; this stage checks it again on the campaign route.
- **Escape ending:** the maintainer physically verified that the initial
  frame no longer flickers at `85f39be`. Neither recording reaches the
  ending. Preserve the existing content identity, write-watch fallback and
  fence ownership behavior. The report resembles the stale uploaded planes
  proven on branding, but no ending-cutscene binding trace establishes
  that it used the same path. Do not infer a fix to its separate color
  report. If the symptom recurs, capture a short burst at the ending with
  consecutive bindings, live/uploaded content keys and present generations;
  there is no need to record another full mission for this check.
- **AMD:** this is external Alpha 2 gameplay evidence, not Alpha 3 or
  candidate verification. No vendor-specific behavior was added. No raw
  player log or player filesystem path is included here.

## Composition evidence and correction

- The original [PS3 menu image](https://psgames.ca/images/screens/ps3-iron-man-2.jpg)
  shows the same repeated orange tabs along the continuous selection bar.
  The main-menu motif is intentional; it is not the GFX-CORE-02 text
  duplication. This single reference does not validate all Settings and
  Credits transitions.
- The original [PS3 First Flight briefing](https://psgames.ca/images/screens/ps3-iron-man-13.jpg)
  shows the layered map thumbnails, translucent background and side panels.
  It is a layout reference, not a same-frame Xbox 360 alpha or tint reference.
  [Xbox 360 longplay frames around 10:40–11:10](https://www.youtube.com/watch?v=CwWXDfOeO_Q&t=640s)
  also show stacked translucent cards as part of the briefing/loading
  design. The 10-second storyboard cadence cannot rule out one-frame
  flicker or establish parity of the saving overlay.
  In the existing 32-frame briefing burst the saving overlay fades over the
  briefing, the presentation resolve generation changes every frame, and
  sampled ramp values are constant. The five direct glyph draws clip to
  the upper-right header, outside the center saving-text area. A different
  full-scissor compositor at command 664 samples two newly published
  448×64 RGBA8 resolves and writes all channels with
  `ONE/INV_SRC_ALPHA`. Each producer sequence uses a pitch-480 1x color
  view after a pitch-240 4x depth-only draw at the same physical base.
  That makes it an alias candidate, but the binding trace lacks the
  depth quad's exact coverage and pre/post-clear texels, and a full
  scissor does not prove geometry touched the saving-text pixels.
  Advancing generations rule out a repeated old frontbuffer, not
  stale texels in a freshly published image or incorrect premultiplication.
  Confirm the applicable footprint and trace the pixels to that draw
  before changing the alias rule. Intermittent loading flicker is not
  reproduced by this burst.
- The renderer initializes a new native color view once and a depth view
  on first use in a frame. Those lifetimes are distinct from physical
  EDRAM ownership. Draws still use the guest viewport, scissor and enabled
  channels. For a bounded alias transfer the worker checks the intervening
  physical tile coverage, then the ordered resolve and sampled generation.
  This stage does not turn those checks into a global content discard.
- Confirmed shared defect: native resolve setup clipped copy dimensions to
  the texture destination, then reused those clipped dimensions for the
  subsequent EDRAM clear. The pinned SDK's clear path instead clips the
  guest rectangle against the render-target bounds. A clipped copy can
  therefore leave part of the requested clear untouched; an empty clear
  formerly acquired a synthetic one-pixel extent.
- Keep the requested EDRAM clear rectangle separate from the destination
  copy extent. Clip it independently against the color and depth targets
  at execution and use the same clipping in the alias conflict check.
  Copy-before-clear ordering and pixels outside the explicit clear remain
  unchanged. Clear-only packets no longer flush sampled descriptor entries:
  the existing invalidation happens on texture publication. No new alias
  clear, shader/address special case, synchronization or resource scan.
  Regression assertions cover destination-versus-source clipping and empty
  bounds. This does not attribute the reported UI or radar artifacts to
  the confirmed clear-bounds defect.

## Radar-side strip

The original Escape recording's shutdown capture (frame 13,048) has a
working green disc and a bright, irregular strip at about x=1195–1225 in
the 1280-pixel output. The green disc appears without the long strip in
[Xbox 360 Escape footage around 5:30–6:20](https://www.youtube.com/watch?v=CwWXDfOeO_Q&t=330s);
the [Xbox 360 First Flight footage around 12:00–12:50](https://www.youtube.com/watch?v=CwWXDfOeO_Q&t=720s)
and [PS3 First Flight image](https://psgames.ca/images/screens/ps3-iron-man-20.jpg)
also show the circular radar without it. These frames identify the long
adjacent strip as inconsistent with the normal radar artwork; the sparse,
320×180 Xbox 360 samples cannot classify a thin subpixel seam or exhaust
every HUD animation. Earlier pitch-400 producer and 352-pixel consumer
readbacks leave the rightmost 32 pixels beyond the proven 320-pixel clear,
but do not identify the writer or how the strip's pixels reach the
compositor. The original Escape run's resource log confirms a
pitch-400 color allocation and a 352×352 RGBA8 resolve allocation,
but it does not bind those allocations to the strip's pixels or give
the compositor's geometry at the captured frame. The band and HUD alias
rules remain untouched.

The baseline raw Escape replay consumed all 77,654 events, including both
markers, but both marker images and the shutdown image show the player
by the wooden shelter with no radar displayed. Marker acceptance is not
a spatial or HUD assertion, so this replay does not reproduce the
maintainer's radar-visible frame. Use a matched radar-visible capture
and isolate the sampled generation and compositor geometry before any
change to those pixels.

## Candidate validation

The incremental build rebuilt the native backend and EDRAM layout test,
not the SDK. All five CTest tests passed. All 23 candidate runtime files
were checked against build output and the baseline stage against its
saved receipt. The Escape replay used the recorded `DownAscends`
setting and both replays used isolated profile copies and cache roots.

| Route | Candidate result |
| --- | --- |
| Escape raw | 77,654/77,654 events, 2/2 markers, zero renderer rejects, no fatal (native summary frame 13,055). Both marker captures have the ordinary reticle; neither matches the original radar-visible checkpoint. |
| Campaign raw, cold cache | 31,046/85,550 events, 8/19 markers, zero renderer rejects. Stopped at marker 9 because the player was still loading. This same readiness mismatch occurred on earlier baseline attempts; no checkpoint was bypassed. |
| Campaign raw, copied warm pipeline cache | 85,550/85,550 events, 19/19 markers, zero renderer rejects, no fatal (native summary frame 14,251). Warm retry used the same starting profile and readiness checks. |

The campaign captures retained separate Settings and main-menu labels,
the corrected branding frames, and the briefing layout. The warm retry
passed the loading checkpoint and showed the circular First Flight radar,
its sweep and markers, and the ordinary reticle during recorded flight.
The translucent saving message was still visible during the briefing
transition; neither the shared clear fix nor the main-menu reference
settles the reported intermittent briefing/loading artifacts. No active
lock capture was accepted as part of these runs.

Escape candidate peak geometry was 188.01 MiB live (188.71 MiB cursor),
texture pool 263.69 MiB, resolve pool 368.19 MiB and sampled local GPU
usage 1,079.28 MiB. The repeat baseline had a different trajectory and
peaked at 245.50 MiB live geometry; both were below the unchanged
256 MiB arena capacity. These are stability and memory bounds, not
claims about comparable gameplay performance.

The full campaign's peak live geometry was 121.76 MiB with
1,486.26 MiB peak sampled local GPU usage. The validated stage is
`.local/GFX-CORE-04/runtime-candidate`. Both original event
streams and initial-profile fingerprints reverified after the runs.

### Probe-free First Flight fixture

The baseline and candidate used the same fixture, isolated starting
profile, display mode, Guest flight setting and guest input, without
readbacks or verbose renderer tracing. Both reached the bounded frame
checkpoint without rejects. The 1,251-frame windows differ in workload:
medians of 1,094 versus 1,152 guest draws and frame P95 of 19.91 versus
20.36 ms. To compare overlapping workload, pair frames within 100 frame
indices, ten native draws, 1% of submitted indices, one color resolve,
and one offscreen draw; use each frame at most once. There were 255 pairs
(1,108 versus 1,110 median guest draws):

| Metric | Baseline P50/P95/P99 (ms) | Candidate P50/P95/P99 (ms) |
| --- | --- | --- |
| Frame interval | 16.784/21.354/22.384 | 16.599/19.391/21.333 |
| GPU | 5.976/6.355/6.461 | 5.865/6.121/6.259 |
| Worker record/submit | 7.092/8.218/8.859 | 6.026/7.470/7.862 |
| Draw preparation | 7.786/9.598/10.401 | 6.636/8.808/9.603 |
| Texture CPU | 2.532/3.546/4.041 | 2.211/3.232/3.587 |
| Queue wait | 1.744/4.748/4.827 | 4.883/5.849/5.955 |
| Fence wait | 0.001/0.001/0.002 | 0.001/0.001/0.002 |

There were no intervals over 33.333 ms in either sampled window.
Full-window peak live geometry was 23.95/23.87 MiB and the texture
pool 226.12/224.38 MiB. Sampled process-local DXGI peak was
1,040/879 MiB; minimum observed budget was 1,696 MiB in both runs.
The matched subset did not reproduce the full-window frame-time
increase, but queue waits did rise. This one pair does not isolate the
cause of that wait difference or establish campaign-wide recovery.
