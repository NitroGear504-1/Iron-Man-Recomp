# Alpha compatibility and known limitations

**Visual-flicker warning:** the Escape ending cutscene can flash repeatedly
and change color abruptly. If flashing or flickering images are a concern for
you, avoid this alpha until the issue is fixed.

| Area | Verified evidence or current limit |
| --- | --- |
| Host | Windows 11 x64, GeForce GTX 950, native D3D12 RTV. Other configurations are not certified. |
| Game revision | Xbox 360 Title ID `534507F2`, Media ID `3A8D6F4B`, version `0.0.0.1`, with the exact [supported XEX hash](BUILD.md#first-time-preparation). |
| Campaign | The maintainer accepted main-menu startup, campaign selection, save restoration, Escape and FirstFlight gameplay, normal shutdown and repeat launch on ALPHA-03B-R2. This does not cover the full campaign, later missions or all checkpoints. |
| PC controls | Native mouse camera, movement and flight verified on that route with the PC profile. |
| Physical controller | Recognition and concurrent PC/controller use verified on a matched FirstFlight session; no candidate-specific regression reported. Acceptance is conditional. Physical A/B testing was unavailable. Legacy mode and reconnect remain unverified. |
| INPUT-02 | A single full physical left-trigger press can intermittently produce partial instead of full hover. Repeated presses can restore full hover. The cause has not been isolated. The existing right-stick deadzone asymmetry also remains. |
| HUD-03B | Escape radar corruption was reported again and now resembles the FirstFlight issue: an incorrect rectangular background and incorrect compositing, with some Escape markers still visible. The regression origin is unconfirmed. |
| GFX-01 | The Escape ending cutscene can repeatedly flash its first frame during playback, with orange/yellow discoloration. The cause and regression status are unconfirmed. |
| GFX-02 / GFX-03 | Loading screens can smear or retain parts of earlier images. Main-menu and other UI rendering inaccuracies remain. |
| GFX-04 | Lighting, shadows, reflections, effects and post-processing are not fully accurate. First-use shader compilation can stall; no locked frame rate or performance parity is claimed. |

Preparation and gameplay were tested on the maintainer's Windows x64 system.
A clean non-developer installation, preparation cancellation and retry,
settings restoration and update/rollback are not certified. This is a
manual local build; see the [setup guide](BUILD.md). The included
RecompLauncher manifest is a prototype, not a supported launcher release.
