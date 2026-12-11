# Alpha compatibility and known limitations

| Area | Verified evidence or current limit |
| --- | --- |
| Host | Windows 11 x64, GeForce GTX 950, native D3D12 RTV. Other configurations are not certified. |
| Game revision | Xbox 360 Title ID `534507F2`, Media ID `3A8D6F4B`, version `0.0.0.1`, with the exact [supported XEX hash](BUILD.md#first-time-preparation). |
| Campaign | The maintainer completed Escape, passed the Mission 2 load, moved and flew, and exited normally on the accepted SDK-01G development build. Full campaign compatibility, later missions and checkpoint coverage are unverified. |
| PC controls | Native mouse camera, movement and flight verified on that route with the PC profile. |
| Physical controller | Recognition and concurrent PC/controller use verified on a matched FirstFlight session; no candidate-specific regression reported. Acceptance is conditional. Physical A/B testing was unavailable. Legacy mode and reconnect remain unverified. |
| INPUT-02 | A full physical left-trigger press can intermittently leave the suit in partial hover. Repeated presses may be needed. The existing right-stick deadzone asymmetry also remains. |
| Graphics and performance | Mission 2 radar remains a known issue. Rendering accuracy is experimental; lighting, shadows, video and effects may differ. First-use shader compilation can stall, and no locked frame rate or active-gameplay performance parity is claimed. |

The first ALPHA-03B-R1 play session also showed cutscene first-frame flickering
and orange/yellow discoloration. The cause and whether this is a regression
are unconfirmed. Mission 2 loading-screen corruption was also reported.
These graphical issues were not addressed by the ALPHA-03B-R2 startup fix.

The gameplay observations describe the accepted development build, not a
fresh public install or RecompLauncher test. The alpha uses a manual local
build; see the [setup guide](BUILD.md). No builds are currently supplied to
RecompLauncher.
