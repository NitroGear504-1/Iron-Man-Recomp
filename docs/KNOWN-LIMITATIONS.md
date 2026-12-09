# Known limitations and roadmap

This document states what has been validated and what has not, without
describing deferred work as passed.

## Status

This is a **development snapshot (WIP)**. The renderer and guest-selector
remediation work is technically complete and validated against synthetic
fixtures and a limited live capture. Physical gameplay acceptance and matched
performance validation are **not performed** and are tracked as deferred work
below.

## What has been validated

- The standard build completes and the 18 staged runtime modules verify.
- 5,816 input assertions pass, together with the guest selector LF/CRLF
  fixtures and 12 selector rejection fixtures.
- The synthetic renderer fixtures (rectangle geometry, point-sprite geometry,
  presentation, resolve, texture upload, shader constant packing) pass
  against frozen local baselines, comparing bytes, coverage and constants.
- In a live capture, 339 GPU/CPU texture-untile comparisons covering
  190.02 MiB across guest formats 2, 6, 15, 18, 19, 20 and 49 agreed exactly,
  with zero mismatched rows.
- Live geometry counters recorded 255,432 point-list and 162,235 rectangle-list
  primitives during that capture.

## What the live capture does not establish

- The counters are **recorded primitive activity**, not a visual comparison.
- The capture ran with the experimental D3D12 native RTV backend,
  `full_game_renderer=false`, `tone_mapping=false` and the stage-5 passthrough
  colour pipeline, so the full game renderer path and the tone-transfer path
  were not exercised by it.
- No pixel-level, frame-level or campaign-level acceptance follows from it.

## Deferred acceptance work (not performed, not passed)

| Item | Status | Notes |
| --- | --- | --- |
| Physical PC and Legacy control acceptance | Deferred | Requires a human session with physical input devices |
| Mark I to Mark II campaign transition | Deferred | Requires a repeatable in-session transition route |
| Full campaign compatibility | Deferred | Requires an end-to-end campaign run |
| Visual regression investigation | Deferred | Requires matched reference/candidate visual comparison over representative scenes |
| Matched performance comparisons | Deferred | Combat and certain flight-view frame-rate drops remain open performance work |

Direct mission startup is not an in-session campaign transition, and the
synthetic harness results do not satisfy any of the items above.

## Other known limitations

- The project builds from the pinned ReXGlue SDK, which is obtained
  separately; no SDK payload is included.
- The SDK's own third-party obligations — Microsoft PE/DXC header terms,
  DXBC/RSA signature tooling, GPL-tool terms for the code-generation path and
  static LGPL components — remain open and are documented in
  `docs/THIRD-PARTY.md`. They are not cleared by this source publication.
- No executable or runtime binary is published with this snapshot. Distribution
  of locally built executables requires separate consideration of applicable
  GPL obligations, third-party dependencies and proprietary game content.
- The controller mapping database is not vendored; supply it separately under
  its own terms.
- Some host paths remain experimental, including the native D3D12 RTV backend
  and parts of the telemetry and capture tooling.
- The project was developed from scratch under maintainer direction with
  AI-assisted guidance, implementation and correction; that history is
  disclosed in `README.md`, `CONTRIBUTING.md` and `THIRD-PARTY-NOTICES.md`. The
  licence grant covers the eligible contributions to the extent rights subsist
  in them, and no exclusive-ownership claim is made over AI-generated
  expression. The rewritten renderer and selector regions were written with
  access to the local baseline for behavioural comparison; they are rewrites,
  not clean-room or independently created implementations.

## Roadmap

| Milestone | Content | State |
| --- | --- | --- |
| M1 — Acceptance follow-up | The five deferred acceptance items above, each with entry conditions and required evidence | Not started; scheduled separately from publication |
| M2 — Performance follow-up | Combat and flight-view frame-rate drops, measured by matched comparison | Open |
| M3 — Publication execution | Approved notices and licence applied to a fresh snapshot of the approved tree, verified against the publication manifest | Source snapshot prepared and verified; publication is a separate, explicit step |
| M4 — Post-publication maintenance | Inbound contribution handling under the published policy; decision on publishing the synthetic fixture tooling; binary-distribution track if wanted | Not started |

The internal engineering records behind these milestones are not part of the
published tree; this document is the public summary.
