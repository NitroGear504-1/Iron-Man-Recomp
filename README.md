<div align="center">

<img src="docs/assets/iron-man-recomp-banner.svg" alt="Iron Man Recomp — unofficial work in progress, Windows x64, no game files or binaries; abstract project banner" width="100%">

</div>

# Iron Man Recomp

**Recompiling the 2008 Xbox 360 title for Windows, with a native Direct3D 12 renderer and PC-focused controls.**

An unofficial static recompilation of the Xbox 360 version of Iron Man (2008) for Windows, built on a customized ReXGlue SDK, featuring a custom native Direct3D 12 renderer, controller support, and native keyboard and mouse input.

This repository distributes project source code, documentation, and project branding assets.

The project is a work in progress, aiming to develop a maintainable native rendering and input stack, improve gameplay compatibility, and reduce performance overhead on modest hardware.

<div align="center">

[Overview](#overview) · [Project History](#project-history) · [Features](#features) · [Getting started](#getting-started) · [Known limitations](#known-limitations) · [Roadmap](#development-roadmap) · [Community](#community-and-support) · [Credits and contributing](#credits-and-contributing) · [Licensing](#licensing-and-disclaimer)

</div>

> [!IMPORTANT]
> This is an early alpha source candidate, not a finished PC port. No game files or precompiled executables are included. A lawfully obtained compatible copy of the game and the pinned SDK are required. See [Known limitations](#known-limitations) before building.

<div align="center">

[![Get it on RecompLauncher](https://recomplauncher.com/assets/press/launcher/badge-dark.svg)](https://recomplauncher.com/game/iron-man-recomp?view=game&game=iron-man-recomp)

[![Support NitroGear504 on Ko-fi](https://img.shields.io/badge/Ko--fi-NitroGear504-FF5E5B?style=for-the-badge&logo=kofi&logoColor=white)](https://ko-fi.com/NitroGear504)

[![Support Wastelander121 on PayPal](https://img.shields.io/badge/PayPal-Wastelander121-003087?style=for-the-badge&logo=paypal&logoColor=white)](https://paypal.me/wastelander121)

</div>

## Experimental alpha.3 - Graphics, menu and control fixes

The Windows x64 ZIP prepares the game locally, using your complete
supported Xbox 360 extraction and a separately installed development
toolchain. Read the [release notes](RELEASE-NOTES.md) and
[setup instructions](docs/BUILD.md).
RecompLauncher local-build validation does not imply a public listing.

Extract your own ISO first, then select the complete extracted folder
that directly contains `Default.xex`. Selecting the ISO itself or only
`Default.xex` is not accepted. Set Up is a one-time step that needs the
documented prerequisites; normal Play reuses the prepared runtime and
does not repeat toolchain setup.

## Overview

Iron Man Recomp combines a recompilation-based runtime with a custom D3D12 host renderer, native mouse camera support and local build tooling. The project began as a maintainer-directed, AI-assisted development effort and evolved through renderer, input and guest-integration work.

| Component | Role |
| --- | --- |
| `renderer/` | D3D12 rendering, resource management, submission, presentation and texture conversion |
| `src/` | Runtime integration, input, camera and telemetry |
| `config/` | Runtime options, hooks, input profiles and code-generation manifest |
| `scripts/` | Setup, generation, build, launch and validation |
| `tests/` | Included synthetic fixtures and selector tests |
| `docs/` | Build documentation, limitations, third-party terms and provenance |

## Project History

This project began on November 17, 2026, as a personal passion project aimed at bringing the Xbox 360 version of Iron Man (2008) to Windows through static recompilation, with improved performance and a more native PC experience.

The project initially relied on the ReXGlue SDK. However, the version available during early development exhibited noticeable performance overhead, averaging around 40 FPS on my hardware. This motivated me to develop a custom native Direct3D 12 RTV-based renderer from scratch, initially with assistance from Google's AI-powered search.

As the project evolved, development gradually expanded into project-specific runtime integration, shader translation, texture handling, GPU synchronization, performance optimization, and native keyboard and mouse controls.

On December 9, 2026, the project's source code was publicly released here on GitHub, marking its transition from private development to an open-source community project.

Development continues with a focus on rendering accuracy, gameplay compatibility, performance on modest hardware, and a more accessible PC experience while preserving the original game's identity.

## Features

These features describe builds from `main`. For the alpha.3 package, see the [release notes](RELEASE-NOTES.md).

| Area | Current status |
| --- | --- |
| **Native D3D12 renderer** | Implemented, experimental; draws, blending, presentation, resource management and texture conversion |
| **PC controls** | [In-game rebinding and mouse settings](#keyboard-and-mouse), clickable menus, an animated cursor and support for skipping videos. Controller support is conditional. |
| **Runtime integration** | Host scaffold, guest selectors, telemetry and staging implemented |
| **Validation** | Automated input, guest selector and targeted renderer regression checks completed in the development workspace |
| **[Graphics settings](#graphics-settings)** | Separate Video and Graphics menus, motion vectors, temporal anti-aliasing, AMD FSR 3 upscaling, dynamic lighting and optional ray tracing. |
| **Frame rate** | Choose 30, 60, 120 or 240 FPS in Settings → Video. The default is 60 FPS. The game uses elapsed time to keep movement and combat at normal speed when the frame rate drops. |
| **Campaign compatibility** | Not fully validated |

## Getting started

Use the [Windows x64 setup guide](docs/BUILD.md) to validate your own extracted game, build from the pinned SDK and launch with the PC controls. No binaries or game files are provided. Preparation requires the exact SDK revision, not the latest SDK release.

Extract the ISO to a local folder first and select that folder in Set Up. The folder must contain `Default.xex` at its top level together with the original packages, movies and audio; the ISO itself or a bare `Default.xex` is not accepted. The first-time Set Up needs the [documented prerequisites](docs/BUILD.md#prerequisites), including the LunarG Vulkan SDK with `glslc` and the `com.lunarg.vulkan.vma` component. If you install or change Vulkan SDK components, completely close and reopen RecompLauncher before retrying. After a successful Set Up, Play does not repeat the toolchain preparation.

### How to build

You need Windows x64, about 24 GB of free space, an internet connection and these free tools:

- [PowerShell 7.4 or newer](https://aka.ms/powershell), [Git](https://git-scm.com) and [Python 3](https://www.python.org)
- [Visual Studio C++ Build Tools](https://visualstudio.microsoft.com/downloads/) with the "Desktop development with C++" workload, which includes the Windows SDK, CMake and Ninja
- [LLVM/Clang 20 or newer](https://github.com/llvm/llvm-project/releases), x64

`Build.bat` does not need the Vulkan SDK.

1. Get the source: `git clone --recursive` this repository, or download the ZIP and extract it to a short path.
2. Put your own complete extracted Xbox 360 game in a folder named `extracted_game` inside the project, so that `extracted_game\Default.xex` exists. Only the [supported version](docs/BUILD.md) works.
3. Run `Build.bat`. The first build downloads and builds the SDK and takes a long time. Later builds are much faster.
4. Run `Play.bat`.

If your game is in another folder, create the file `.local\development.psd1` with this content instead of step 2:

```powershell
@{ GameRoot = 'D:\Path\To\Iron Man' }
```

If a build fails, the full log is in `.local\logs`.

### Optional: portable folder

After a build, `out\native-release\runtime` runs on its own, without this project and from any place you move it to:

```
runtime\
  IronMan.exe and its .dll files
  disc_path.txt  the folder with the game, normally just: game
  game\          your extracted game, with game\Default.xex
  user\          saves and settings
  ps3-files\     optional, for the Ultimate suit
  Suits\         optional, for suits of your own
```

Put your game into `game` and start `IronMan.exe`. A path in `disc_path.txt` without a drive starts at the folder of `IronMan.exe`, so it stays right when the folder moves. A full path works too. To keep the saves you made with `Play.bat`, copy the contents of `runtime\user` in the project into this `user` folder.

`Make-Portable.bat` makes the same folder without the debug files in `dist\IronMan-Portable`. Run it again after a new build: it replaces only the program files. The folder is meant for your own use, because `IronMan.exe` contains code translated from the game.

### Optional: Ultimate suit

The Ultimate suit is only on the PlayStation 3 version. If you own that version, copy `IronMan_Ultimate.pkg` from `PS3_GAME/USRDIR` of your own disc into the [`ps3-files`](ps3-files/README.txt) folder. The game converts it at the next start and adds the suit to the suit selection menu. Without the file the suit is not listed. This project does not include any part of it.

### Optional: films and pictures of your own for the suits

In the suit selection menu Iron Monger shows the film and the picture of the Hulkbuster, and Titanium Man and the Mark I show those of the Classic Mark I. To show your own, put them in the folder with the game files. The game looks for them at the start.

| Suit | Film | Picture |
| --- | --- | --- |
| Iron Monger | `EvolutionSuit_Monger.sfd` | `EvolutionSuit_Monger.png` |
| Titanium Man | `EvolutionSuit_Titanium.sfd` | `EvolutionSuit_Titanium.png` |
| Mark I | `EvolutionSuit_Escape.sfd` | `EvolutionSuit_Escape.png` |

The other suits can have a picture too: `Default` (Mark III), `Flight` (Mark II), `Classic`, `TinCans` (Classic Mark I), `Extremis`, `Hulkbuster`, `SilverCenturion` and `Ultimate`. Names that start with `Evolution_Suit_`, like those of the game, also work.

A picture is a PNG with a transparent background. It is shown in a space of 269 by 456 pixels, and any other size is made to fit.

### Optional: suits of your own

Every folder in [`Suits`](Suits/README.txt) with a changed suit package in it is one more suit in the suit selection menu, such as `Suits\GoldMarkI\IronMan_TinCanGold.pkg`. A `.txt` file next to it has the name and the description, and an `.ini` file the film for the menu, the stats and the special ability. The game reads the folder at the start and never changes your game files. It is the `Suits` folder next to `IronMan.exe`, or with `Play.bat` the one in the project. A `Suits` folder with the game files works too.

## Graphics settings

Open **Settings** from the main menu or pause menu.

| Menu | Options |
| --- | --- |
| **Video** | Resolution, aspect ratio, frame rate, V-Sync, field of view, sharpening and brightness |
| **Graphics** | Draw distance, upscaling and quality preset, anti-aliasing, anisotropic filtering, shadow resolution and Enhanced Lighting |
| **Ray Tracing** | Ambient occlusion, sun shadows, reflections, global illumination and ray tracing quality. With any of them on, the lights of Enhanced Lighting have soft shadows and light up what is around them by way of walls and ground. This menu appears only on supported hardware. |

For **standalone anti-aliasing**, set **Upscaling** to **None**. Choose Off, FXAA, SMAA, TAA or MSAA (2×, 4× or 8×).

For **AMD FSR 3**, set **Upscaling** to **FSR3** and choose an **Upscaling Quality** preset. Native keeps the output resolution for rendering. Ultra Quality, Quality, Balanced, Performance and Ultra Performance use progressively lower internal resolutions. FSR 3 handles anti-aliasing while active. Switching back to None restores your previous anti-aliasing choice.

**Enhanced Lighting** lets explosions and other effects illuminate nearby surfaces. If performance drops during combat, try disabling this option first.

## Keyboard and mouse

Open **Settings → Keyboard & Mouse** from the main menu or pause menu to change the 20 bindings, mouse speed and Y-axis inversion.

- **Rebind** an action by clicking its row and pressing the new key. If the key is already in use, the two actions swap bindings.
- **Cancel a rebind** with right-click or by holding **Esc** for a second. A quick tap binds **Esc** instead.
- **Save** with **Save and Return**, **Tab** or your current **A / Select** key (**Space** by default). Outside a rebind, **Esc** discards unsaved edits. **X** restores defaults in the editor.

**F1** shows or hides a performance overlay with frame rate, CPU, RAM, GPU and VRAM use. **F2** toggles mouse capture during gameplay. The mouse buttons stay mapped to RT and LT. You can change their keyboard alternatives. Function keys are reserved. Settings are saved in `IronMan.controls` next to the active configuration file.

## Known limitations

The maintainer accepted normal startup, save restoration and gameplay through Escape and FirstFlight on the private alpha candidate. Full campaign, graphics and controller coverage remain limited. See [the compatibility notes](docs/KNOWN-LIMITATIONS.md).

In preliminary First Flight tests at 1366×768 on a GTX 950, TAA reduced average performance by about 2–3 FPS compared with anti-aliasing off. During manual testing, enemy spawns and explosions sometimes caused frame time spikes. With Enhanced Lighting and FSR 3 at Native, heavy effects could push GPU usage to 100%. These observations cover one system and exclude ray tracing.

## Development Roadmap

| Focus | Status |
| --- | --- |
| [Keyboard & Mouse](#keyboard-and-mouse) · [NitroGear504](https://github.com/NitroGear504-1) | Tested on Windows. Both Settings menus show a dedicated page after Controller Map with all 20 bindings. Mouse speed and Y-axis inversion take effect without a restart. |
| Key rebinding | Implemented. Click a row to rebind it or use the current Select key to save. Assigning a key already in use swaps the bindings. Edits and resets stay in the editor until saved. |
| Control profiles | Implemented. `IronMan.controls` stores bindings and mouse settings. Invalid profiles fall back to launch settings. A failed save restores the previous controls. |
| Menu navigation | Implemented. Hover highlights a row, a single click selects it, and the wheel scrolls lists. Old pause highlights clear as the pointer moves. The binding list supports keyboard paging, taps and vertical swipes. |
| Prompts and dialogs | Implemented. Clickable prompts cover the title screen, Mission Archive, mission briefings, Controller Map and pause menu. Return to Main Menu and Exit to Desktop confirmations block clicks on the menu behind them. |
| Video skipping and mouse capture | Implemented. A click skips supported startup videos and mission intros. The pointer stays free while the HUD loads. The player camera restores the previous capture setting when gameplay starts. |
| Animated cursor | Implemented. The red and gold pointer has a rotating blue reactor that pulses over interactive controls while the arrow tip stays fixed. |
| [Support and Credits](#community-and-support) | Implemented. Two tabs at the bottom right of the main menu open developer links and project credits. Both tabs close during mission movies. |
| [Graphics and display settings · PR #7](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/7) · [Wastelander121](https://github.com/Wastelander121) | Merged. [Video, Graphics and Ray Tracing](#graphics-settings) work alongside keyboard and mouse navigation. The main menu now reapplies the saved brightness on startup. |
| Basic in-game mod support and a standalone PKG editor · [NitroGear504](https://github.com/NitroGear504-1) | Planned |
| Texture replacement, FBX import and export, and custom suits · [NitroGear504](https://github.com/NitroGear504-1) | Planned |
| Performance overlay · [Wastelander121](https://github.com/Wastelander121) | In progress |
| CPU and GPU optimization, VRAM usage and frame pacing on modest hardware | Ongoing. Investigate frame time spikes during enemy spawns and explosions. |
| Gameplay stability, full campaign compatibility and simpler setup | Planned |
| [ReXGlue SDK v0.16.1 rebase](https://github.com/NitroGear504-1/rexglue-sdk/commit/f27e3ff951d9df08d42bde6bab11c0b0845c989a) · [NitroGear504](https://github.com/NitroGear504-1) | Integrated |
| [Restored content, video options and PlayStation button prompts](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/4) · [Wastelander121](https://github.com/Wastelander121) | Merged |
| [Higher frame rates and gameplay timing fixes](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/5) · [Wastelander121](https://github.com/Wastelander121) | Merged |
| [Native resolutions, live video settings, ultrawide support and Exit to Desktop](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/6) · [Wastelander121](https://github.com/Wastelander121) | Merged |
| Graphics, HUD and control fixes | Included in alpha.3 |
| RecompLauncher achievement synchronization | Verified in alpha.3.1 |

## Community and support

This is an unofficial community project, and it moves on interest and
participation from the people who follow it.

- **Stars** — a star is a simple way to signal that the project is worth keeping an eye on.
- **Bug reports** — reproducible defects are valuable. Include the steps, the observed result and the expected result, and describe any capture or trace instead of attaching it.
- **Technical feedback** — comments on the renderer design, the build, the documentation, or the licensing and attribution wording are welcome, including disagreement.
- **Contributions** — see [CONTRIBUTING.md](CONTRIBUTING.md) for the licensing, sign-off and provenance requirements.

The **Support** and **Credits** tabs sit at the bottom right of the main menu.

- [Support NitroGear504 on Ko-fi](https://ko-fi.com/NitroGear504)
- [Support Wastelander121 on PayPal](https://paypal.me/wastelander121)

Issues and discussions belong on the
[project issue tracker](https://github.com/NitroGear504-1/Iron-Man-Recomp/issues).
Please do not attach game files, extracted assets, generated guest code or
captures to a report; describe them instead and keep them local.

## Credits and contributing

[**NitroGear504**](https://github.com/NitroGear504-1) created Iron Man Recomp and serves as project lead, main developer and maintainer. That work includes the native Direct3D 12 renderer, mouse camera control and in-game key rebinding.

### Contributors

[**Wastelander121**](https://github.com/Wastelander121) is a top contributor to graphics, gameplay improvements and new features.

- [PR #4](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/4) restored cut content, added playable suits, in-game settings and PlayStation button prompts, and improved graphics and performance.
- [PR #5](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/5) added frame rate options from 30 to 240 FPS, fixed gameplay timing and camera jitter, and introduced level preloading to reduce stutter.
- [PR #6](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/6) added native display resolutions, 21:9 and 32:9 ultrawide support, and an Exit to Desktop option. It also fixed menu scrolling and made it possible to change render and shadow resolutions without restarting the game.
- [PR #7](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/7) split display and graphics settings, added motion vectors, anti-aliasing options and FSR 3 upscaling, and introduced dynamic lighting and optional ray tracing.

### Projects and dependencies

| Project | Role |
| --- | --- |
| **ReXGlue** | Separately obtained, pinned SDK; BSD-3-Clause and applicable component terms |
| **AMD FidelityFX** | FSR 3 upscaler and shaders built from source in `renderer/d3d12/fsr3/` |
| **Xenia** | Upstream SDK components and adapted texture-layout/state-assembly helpers |
| **XenonRecomp** | MIT development reference, not bundled; no directly derived project material identified |
| **rexdex** | MIT reference in SDK documentation; not bundled or used directly |

The optional controller mapping database is not vendored. Applicable upstream credits and dependency obligations are documented in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) and [docs/THIRD-PARTY.md](docs/THIRD-PARTY.md).

### AI-assisted development

This project was
developed from scratch as a maintainer-directed project, with AI-assisted
guidance, implementation and correction from Gemini and ChatGPT, followed by
Codex and Cline-assisted development. Some regions were rewritten with
access to an earlier local baseline for behavioural comparison; they are
rewrites, not clean-room or independently created implementations. The
maintainer of record is NitroGear504. No claim of exclusive ownership is
made over AI-generated expression, and no AI chat transcript, tool state or
vendor material is included here.

### Contributing

Contributions are welcome under [CONTRIBUTING.md](CONTRIBUTING.md): inbound equals outbound, Developer Certificate of Origin 1.1 sign-off, and explicit provenance for imported, adapted or rewritten work. Do not submit game files, generated guest code, captures, binaries or credentials.

## Licensing and disclaimer

### Licensing

The eligible original project contributions in this repository are licensed
under **GPL-3.0-only**, to the extent rights subsist, for the contributions
identified in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md). File attribution is recorded through SPDX headers, sidecars or `REUSE.toml`. The full licence text
is in [LICENSE](LICENSE).

The grant is qualified on purpose. It covers the project's own contributions
only, to the extent rights subsist in them. It does **not** relicense
third-party material and does not clear the SDK, the tools or the game.
Third-party material keeps its upstream terms, and the upstream BSD-3-Clause
notice and component credits are preserved verbatim in
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

This repository distributes source code, documentation and project branding assets; no game files or executable binaries. No precompiled executables are
provided. Distribution of locally built executables requires separate
consideration of applicable GPL obligations, third-party dependencies and
proprietary game content. This project's licence grants no additional rights
over third-party or proprietary material.

Title compatibility metadata — register slots, offsets, ABI and format
constants, symbols, addresses, hook and mission keys — is carried as observed
compatibility constraints required for the project to function. It is not an
ownership claim, and it does not assert that the underlying game expression is
licensed or redistributable.

### Unofficial project and disclaimer

**Unofficial project.** Iron-Man-Recomp is an unofficial community project.
It is not affiliated with, sponsored by, or endorsed by the game's rights
holders, publishers, or platform vendors. Product names and marks identify
their respective products and belong to their owners.

**No game content is included.** This repository contains no proprietary game
files, extracted assets, generated guest code, shader dumps, captures,
executables or runtime binaries. It distributes project source code,
documentation and project branding assets only. You must supply your own
lawfully obtained compatible copy of the game to build and run the project.
Nothing in this repository grants any right in the game, its assets or any
third-party material that is not included here.

**Work in progress.** This is a development snapshot published as-is. See
`docs/KNOWN-LIMITATIONS.md` for what has been validated and what has not.
Parts of the project are incomplete or unverified; the project is provided
without warranty of any kind, to the extent permitted by applicable law.

**Third-party components.** Portions are derived from the ReXGlue SDK and
the Xenia project under the BSD-3-Clause licence; see
`THIRD-PARTY-NOTICES.md`. The SDK itself is not included and must be
obtained separately. Other third-party repositories were used as development
references only, and no material in this repository is derived from them.
Third-party material retains its own terms.

**No affiliation with the upstream SDK project.** This project is not
sponsored by or endorsed by the authors of the components it derives from.

### Further documentation

[Build guide](docs/BUILD.md) · [Known limitations](docs/KNOWN-LIMITATIONS.md) · [Provenance](docs/PROVENANCE.md) · [Third-party terms](docs/THIRD-PARTY.md) · [Publication manifest](EXPORT-MANIFEST.json)
