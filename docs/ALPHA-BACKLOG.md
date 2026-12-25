# ALPHA-03B follow-up

The maintainer accepted main-menu startup, campaign selection, save restoration,
Escape and FirstFlight gameplay, normal exit and repeat play on ALPHA-03B-R2.
The following reports are not part of the release-verification fix. Keep the
original captures unchanged and use separate captures for comparisons.

| ID | Reported behavior | Next investigation |
| --- | --- | --- |
| HUD-03B | Escape radar corruption has returned and now resembles the FirstFlight radar issue. The background is an incorrect rectangle and the radar composites incorrectly; some Escape markers are still visible. | Compare matched Escape and FirstFlight captures with the previously accepted HUD-03 correction. Identify the first divergent pass before assigning a regression origin. |
| GFX-01 / #203965 | Public Alpha 2 Escape ending cutscene flashed its initial frame over the playing video. The maintainer physically verified that this flicker no longer occurred at `85f39be`. | Preserve the texture-coherency correction. Neither recorded route includes this cutscene; AMD-side verification and the separate color report remain open. See [GFX-CORE-04](GFX-CORE-04.md). |
| GFX-02 | Loading screens show smeared artifacts and residual image contents. | Compare transitions into the affected screens, including FirstFlight, to separate retained contents from new draws. |
| GFX-03 | Main-menu graphical issues and other UI rendering inaccuracies remain. | Collect matched menu and UI captures before changing composition. |
| GFX-04 | General inaccuracies remain in lighting, shadows, reflections, effects and post-processing. | Use scene-specific comparisons and isolate each affected pass. |
| INPUT-02 | One full physical left-trigger press can produce partial hover instead of full hover. Repeated presses can restore full hover. | Compare raw trigger values, normalization, gesture state, input mixing and guest hover state in the same run; repeat with another controller to separate software from hardware. |

Visual-flicker warning for playtests: if flashing or flickering images are a
concern for you, skip the affected cutscene on unpatched public Alpha 2.

## DEV-01 diagnostic follow-up

**INPUT-DIAG-01 (unconfirmed, diagnostic only):** An Escape run with the
synthetic pointer probe reached gameplay, injected 750 events and logged both
title termination notifications, then exited with `0xC0000005`. The failure
did not recur in the matched-duration run without the probe. The cause is
unknown; this is not a confirmed normal-play regression. Preserve the original
DEV-01 logs and captures under the ignored `.local/DEV-01/` evidence tree.
RL-01 did not change input or renderer code.

## GFX-00 audit

See [the renderer baseline and correction order](GFX-00.md). First Flight
radar corruption was reproduced with a pitch-200 resolve-matching rejection;
that finding does not establish a common cause for Escape, cutscene flicker,
loading residuals or menu composition.
