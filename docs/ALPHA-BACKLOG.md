# ALPHA-03B follow-up

The maintainer accepted main-menu startup, campaign selection, save restoration,
Escape and FirstFlight gameplay, normal exit and repeat play on ALPHA-03B-R2.
The following reports are not part of the release-verification fix. Keep the
original captures unchanged and use separate captures for comparisons.

| ID | Reported behavior | Next investigation |
| --- | --- | --- |
| HUD-03B | Escape radar corruption has returned and now resembles the FirstFlight radar issue. The background is an incorrect rectangle and the radar composites incorrectly; some Escape markers are still visible. | Compare matched Escape and FirstFlight captures with the previously accepted HUD-03 correction. Identify the first divergent pass before assigning a regression origin. |
| GFX-01 | The Escape ending cutscene repeatedly flashes its first frame while playback continues, with orange/yellow discoloration. | Reproduce against the same scene and check video-frame selection and color independently. Root cause and regression status are unconfirmed. |
| GFX-02 | Loading screens show smeared artifacts and residual image contents. | Compare transitions into the affected screens, including FirstFlight, to separate retained contents from new draws. |
| GFX-03 | Main-menu graphical issues and other UI rendering inaccuracies remain. | Collect matched menu and UI captures before changing composition. |
| GFX-04 | General inaccuracies remain in lighting, shadows, reflections, effects and post-processing. | Use scene-specific comparisons and isolate each affected pass. |
| INPUT-02 | One full physical left-trigger press can produce partial hover instead of full hover. Repeated presses can restore full hover. | Compare raw trigger values, normalization, gesture state, input mixing and guest hover state in the same run; repeat with another controller to separate software from hardware. |

Visual-flicker warning for playtests: if flashing or flickering images are a
concern for you, skip the affected cutscene or avoid this alpha until it is fixed.
