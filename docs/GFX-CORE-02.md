# GFX-CORE-02 — render-target ownership and UI composition

## Starting checkpoint

The local GRD-02R1 checkpoint records the source used for the verified
23-file `runtime-final` development stage. The original 85,550-event,
19-marker campaign recording and all prior runtime stages remain private
and unchanged. See [GRD-02](GRD-02.md) for the full replay, allocator
measurements and opt-in flight steering validation.

This is a development checkpoint, not Alpha 3 acceptance. The maintainer
confirmed the First Flight radar improvement, but Escape had not reached
its radar-visible checkpoint; active lock and physical device-specific
flight steering remain unverified. The original renderer freeze did not
recur in the full raw replay, which does not prove the original device
failure was eliminated. Menu overprinting and other composition issues
remain open at the checkpoint.

## Marker 5 HUD overlap handover

### Status and scope

The marker-5 overlap is **diagnosed, not yet corrected**. This section is
the evidence checkpoint for a narrow Xbox 360 EDRAM alias-transition fix.
The checkpoint contains only source, script and documentation changes. It
contains no runtime binary, recording, readback, shader dump, image or other
`.local` evidence. The unrelated flight-steering work present in the working
tree is deliberately excluded.

The diagnostics are opt-in. `IRONMAN_NATIVE_UI_READBACK=1` adds the guest
depth-clear evidence and the bounded UI target readback; the
`GameplayReplay.ps1 -Diagnostic` switch enables it together with the existing
probes. No correction is enabled by this checkpoint.

### Reproducible evidence

The fresh bounded replay stopped at the recorded marker with cursor `16073`,
five markers and zero renderer rejects. Its private evidence is under
`.local/GRD-01/recordings/campaign-graphics/runs/20261213-104031353/logs/20261213-174032-537/manual-frame-2711`.
The preserved pre-change evidence is under
`.local/GFX-CORE-02/marker5-before/logs/20261213-150006-216/manual-frame-2708`.
Both are ignored and remain private.

The fresh and preserved `om-bindings.jsonl` files are byte-identical
(SHA-256 `A78E60ABF46837BF36D93CE34FB2B341CE3904EAEB89C0591BAA3986FBD0C87D`).
The fresh and preserved `resources.jsonl` files are also byte-identical
(SHA-256 `DA7147D7FA4219B8A5662B1023792BE12494F43A096EE428C17978620BBA30FE`).
All eight raw UI captures match byte-for-byte:

| Capture | SHA-256 |
| --- | --- |
| `ui_before_depth_draw_282.gpu` | `A3006418FF294838828937CC64E8A52EEBD4D1A28A69A2ECF6EC2AC47E229393` |
| `ui_after_depth_draw_282.gpu` | `A3006418FF294838828937CC64E8A52EEBD4D1A28A69A2ECF6EC2AC47E229393` |
| `ui_before_depth_draw_285.gpu` | `7B86F826753804E0C827E425AA1993CC0E3171BA6CC1F986823F9A65F9D26736` |
| `ui_after_depth_draw_285.gpu` | `7B86F826753804E0C827E425AA1993CC0E3171BA6CC1F986823F9A65F9D26736` |
| `ui_before_copy_284.gpu` | `7B86F826753804E0C827E425AA1993CC0E3171BA6CC1F986823F9A65F9D26736` |
| `ui_resolved_284.gpu` | `281BD6DB9830B4179B1DC0FB4B19C0FE42E4F747A7EDAB526A8250D0BB3D829A` |
| `ui_before_copy_314.gpu` | `48EBABC41D7F46057D0DEED2BD765CD3B59347FF011A94086EF29D5519ECCD76` |
| `ui_resolved_314.gpu` | `EEF2CBF1311838DC7895B907CDC5C2FBA4691785000A6163EDA70D5A6034B426` |

### Exact command correlation

Command indices below are the native worker indices in
`manual-frame-2708/om-bindings.jsonl`; guest packet numbers are included to
make the correlation independent of the worker index.

| Command | Guest packet | Binding and effect |
| ---: | ---: | --- |
| 282 | 294 | Depth-only clear, EDRAM base `1440`, pitch `160`, 4x samples, color writes disabled, depth base `1440`. This is the first draw with the pitch-160/4x depth-only-clear signature. |
| 283 | 295 | First pitch-320/1x color producer for the shared marker target; it writes the red backing used by resolve 284. |
| 284 | — | Copy/resolve of the 320x32 marker target; destination generation `39834`. |
| 285 | 296 | Next identical depth-only-clear separator. It must clear the aliased color tiles before the following producer sequence. |
| 286-313 | 297-324 | Pitch-320/1x color producer sequence. The first draw uses pixel shader `18306049946854788608`; the sequence writes the 1,803 new marker pixels over retained state. |
| 314 | — | Copy/resolve of the second 320x32 marker target; destination generation `39835`. This is the first incorrect publication. |
| 315 | 325 | Full-screen compositor consuming the two published marker targets. It exposes the bad pixels but does not create them. |

The frame contains 22 commands with the same pitch-160/4x depth-only-clear
binding signature (commands `282, 285, 318, 321, 354, 357, 378, 381, 396,
399, 416, 419, 436, 439, 460, 463, 480, 483, 518, 521, 542, 545`). Therefore
the eventual correction must use a narrow layout/semantic predicate, never a
packet or command number.

### Guest clear intent and EDRAM mapping

The guest probe recorded the clear as uniform stencil-zero, normalized depth
approximately zero (`-3.7252907e-09`, clamped to zero), with guest bounds
`[-0.5,-0.5,159.5,15.5]`. The associated shader is the verified pass-through
clear shader (raw vertex-shader hash
`751289524084006695`; translated key `15127336368909671628`).

The bounds describe a 160x16 guest-pixel depth region. For the observed
pitch-160/4x depth layout at base `1440`, its tile footprint is four 40x8
tiles across by two tile rows. The corresponding pitch-320/1x color layout at
base `1440` has an 80x16 tile and the same four-tile row pitch. The clear
therefore projects to the 320x32 color rectangle `[0,0,320,32]`. This is the
distinct pitch-160/4x-to-pitch-320/1x transition; it is not the existing
pitch-80 HUD transition and not the pitch-200 HUD-03 radar transition.

The observed host target before command 282 contains 8,100 non-zero pixels in
`[0,0,300,26]`: 5,133 retained red (`01,00,00,FF`) pixels and 2,967 grayscale
pixels. Before command 285 it contains 8,100 retained red pixels. The current
host performs neither depth-only clear as an alias transition: the before and
after captures for each clear are byte-identical.

### Three-level attribution

1. **Earliest host semantic divergence: command 282.** The guest issues a
   pitch-160/4x depth-only clear that aliases the pitch-320/1x color layout,
   but the host leaves color state untouched. Pre-282 pixels are retained
   state, not the source of the overlap.
2. **Earliest defect-producing separator: command 285.** The identical clear
   is a color no-op on the host. Command 286 and its successors therefore
   overlay the new marker pixels onto the 8,100 retained red pixels instead
   of onto a cleared aliased target.
3. **First incorrect publication: resolve 314.** The pre-copy target contains
   8,100 non-zero pixels: 6,297 retained red and 1,803 new grayscale pixels.
   Resolve 314 publishes that mixed target exactly; its source crop and
   resolved texture are byte-identical. Command 315 is only the compositor
   that makes the result visible.

Resolve 284 is correct and unchanged. Its 320x32 source crop and resolved
texture match byte-for-byte, and both contain the expected 8,100 red pixels.
This separates the missing alias transition from a readback encoding or
broad HUD-alpha-blending defect.

### Pre-correction pixel hypothesis

The current resolve 314 has 8,100 non-zero pixels and 43 distinct RGBA
colors: 6,297 retained red plus 1,803 grayscale pixels. Clearing only those
retained red pixels produces the expected corrected resolve:

| Metric | Current resolve 314 | Expected corrected resolve 314 |
| --- | ---: | ---: |
| Non-zero pixels | 8,100 | 1,803 |
| Retained red pixels | 6,297 | 0 |
| Grayscale pixels | 1,803 | 1,803 |
| Distinct RGBA colors | 43 | 42 |
| SHA-256 | `EEF2CBF1311838DC7895B907CDC5C2FBA4691785000A6163EDA70D5A6034B426` | `822CBC978FA66A7EBBE6CD9B644EC893E46976090F0C98E326EFE4ED16E59949` |

The expected 320x320 pre-copy source hash is
`18F3BDDF7CBB970EC7E3AB3766AE9AD1C6183622BDEFAE2870C7A2F7EC5D770B`;
its top 320x32 crop has the expected resolve hash above. The correction
changes 6,297 pixels, 12,594 bytes, with an aggregate absolute channel delta
of 1,612,032 and bounds `[0,0,299,26]`.

Resolve 284 must remain byte-for-byte unchanged at SHA-256
`281BD6DB9830B4179B1DC0FB4B19C0FE42E4F747A7EDAB526A8250D0BB3D829A`.
A post-correction replay must also retain cursor `16073`, five markers and
zero renderer rejects.

### Original handover proposal (superseded below)

The correction should add a new, separately gated alias-clear kind for the
pitch-160/4x depth-to-pitch-320/1x color transition. It should require the
verified clear shader, no pixel shader, one vertex stream, depth base `1440`,
D24 depth format, 4x samples, pitch `160`, the verified clear state and
whole-tile pixel-aligned geometry. The projected color rectangle must be
derived through the EDRAM layout model and checked against the actual
pitch-320/1x target. It must not alter the base-720, pitch-80 or pitch-200
paths, use a packet-number gate, or apply an unconditional/full target clear.

The focused layout regression in `tests/edram_layout.cpp` must cover this
base-1440 pitch-160/4x-to-pitch-320/1x projection, its whole-tile
requirements, the projected 320x32 rectangle, and rejection of partial tiles
or a mismatched destination layout. The source-only CTest baseline is 4/4
passing in 5.92 seconds.

After implementation, acceptance requires a rebuilt native renderer, CTest,
and a bounded marker-5 replay. The replay must show an unchanged resolve
284, a resolve 314 matching the derived 1,803-pixel expectation above, zero
renderer rejects, and no regression in the existing pitch-80 or pitch-200
alias paths. Until those checks pass, this handover records attribution only
and the marker-5 defect remains open.

## Resumed implementation

The handover checkpoint is `6debc03`, on top of `12c77d2`.
It adds readback and geometry evidence, not a renderer fix. The four
unstaged host flight-setting files were reviewed and retained. There
was no running game or compiler at takeover. The original recording
and the 23-file GRD-02R1 stage still match their saved hashes.

The fix recognizes a conservative position pass-through *instruction
shape*, not a shader hash. It also requires a depth-only D24 draw
with full depth/stencil writes, a validated axis-aligned rectangle,
pixel and whole-physical-tile coverage, and a compatible 1x RGBA8
producer. The frame planner must find consecutive writes through
that exact native color target, a copy covering the projected tiles,
and a subsequent consumer of the same resolved generation. Different
layouts, partial tiles, unrelated writers, and a rewrite of the
resolved backing before consumption do not qualify. The packed
depth/stencil value is mirrored only over the projected RTV
rectangle, at the depth draw's position in the command stream.
It does not change the other established HUD rules or introduce
a general arbitrary-format EDRAM transfer.

At marker 5, the two depth draws now clear the top 32 rows only.
Rows 32–319 are byte-identical before and after each draw. Both
resolves match their source crop exactly; the first resolve retains
its original hash. The second resolve contains 2,206 nonzero pixels
and no retained opaque-red pixels. Its actual hash is
`FF37609B40C873AA555D1E3B441DD660C729054F8B3CA07D0A86B60B64952A6A`.
The handover's 1,803-pixel prediction removed red from the *already
blended* bad output. Reblending onto transparent contents instead
also changes glyph edge color and alpha, so that prediction is
not a correct golden hash. The Settings shot has separate, readable
submenu labels and no pile of retained labels in the left column.

For normal local launches, the host now accepts its own TOML
setting, separate from the guest save:

```toml
[ironman]
flight_down_ascends = true
```

Omission/default is Guest. This is a host restart setting. An
explicit replay choice still wins over it so an old recording can
keep Guest steering. It does not modify the guest inversion flag
or introduce any second inversion at the steering boundary.

An isolated startup loaded the host TOML and logged
`host flight pitch DownAscends`. The campaign replay's explicit
Guest mode remained Guest. A fresh final-stage marker-5 diagnostic
again stopped at cursor 16073 with five accepted markers and zero
renderer rejects; both captured resolve hashes matched the
validated values above. The strengthened qualifier also checks
for distinct rectangle corners and confirms the raster mapping
before projecting any physical tiles.

With probes off, the final-stage marker captures show:

| Marker | Visual comparison |
| --- | --- |
| 5, Settings submenu | Previously overprinted left-column labels are gone; the submenu text and translucent row backgrounds are readable. Matches the targeted diagnostic result. |
| 6, return to main menu | Previously overprinted right-column labels are gone; the left column is readable and the selected row stays highlighted. |
| 7, First Flight briefing | The large cyan header overlap is reduced relative to the prior capture; other layered briefing elements remain. Not a general briefing/mission-selection fix. |
| 10, First Flight | Circular radar and ordinary center reticle are retained. No active-lock or Escape-radar acceptance is implied. |

The intro branding still shows overlapping logos at marker 2 on
the UI candidate, and the loading transition is not a proven fix.
Separate effects in these screens still need their own producer
evidence. No new UI defect was inferred from animation timing alone.

The complete raw replay on the final stage consumed all 85,550
events and all 19 markers, with zero renderer rejects and no
renderer fatal. It reached frame 14239 in the native summary,
past the previous stall range, before the recording's end in Escape.
This does not establish the original freeze's cause or exercise
the Escape radar checkpoint. All four CTest tests passed.
The 23-file local verification stage is
`.local/GFX-CORE-02/runtime-final`; the old stages were not replaced.
