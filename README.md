<div align="center">

<img src="docs/assets/iron-man-recomp-banner.svg" alt="Iron Man Recomp — unofficial work in progress, Windows x64, local build required; abstract project banner" width="100%">

</div>

# Iron Man Recomp

**Recompiling the 2008 Xbox 360 title for Windows, with a native Direct3D 12 renderer and PC-focused controls.**

An unofficial static recompilation of the Xbox 360 version of Iron Man (2008) for Windows, built on a customized ReXGlue SDK, featuring a custom native Direct3D 12 renderer, controller support, and native keyboard and mouse input.

The repository includes source code, documentation, project branding and suit preview media. You supply the game and build the executable locally.

The project is a work in progress, aiming to develop a maintainable native rendering and input stack, improve gameplay compatibility, and reduce performance overhead on modest hardware.

<div align="center">

[Overview](#overview) · [Screenshots and gameplay](#screenshots-and-gameplay) · [Project History](#project-history) · [Features](#features) · [Getting started](#getting-started) · [Custom suits](#custom-suits) · [Graphics](#graphics-settings) · [Controls](#keyboard-and-mouse) · [Known limitations](#known-limitations) · [Roadmap](#development-roadmap) · [Community](#community-and-support) · [Credits and contributing](#credits-and-contributing) · [Licensing](#licensing-and-disclaimer)

</div>

> [!IMPORTANT]
> This is an experimental beta. You need a lawfully obtained compatible copy of the game and the pinned SDK. See [Known limitations](#known-limitations) before building.

<div align="center">

[![Get it on RecompLauncher](https://recomplauncher.com/assets/press/launcher/badge-dark.svg)](https://recomplauncher.com/game/iron-man-recomp?view=game&game=iron-man-recomp)

[![Support NitroGear504 on Ko-fi](https://img.shields.io/badge/Ko--fi-NitroGear504-FF5E5B?style=for-the-badge&logo=kofi&logoColor=white)](https://ko-fi.com/NitroGear504)

[![Support Wastelander121 on PayPal](https://img.shields.io/badge/PayPal-Wastelander121-003087?style=for-the-badge&logo=paypal&logoColor=white)](https://paypal.me/wastelander121)

</div>

## Beta 1 · New content, graphics options and mod support

Happy New Year! Thanks to everyone who tested the alpha builds, reported bugs and helped us get to `v0.1.0-beta.1`.

The Windows x64 ZIP prepares the game locally, using your complete
supported Xbox 360 extraction and a separately installed development
toolchain. Read the [release notes](RELEASE-NOTES.md) and
[setup instructions](docs/BUILD.md).
You can also [set up the game through RecompLauncher](https://recomplauncher.com/game/iron-man-recomp?view=game&game=iron-man-recomp).

Extract your own ISO first, then select the complete extracted folder
that directly contains `Default.xex`. Selecting the ISO itself or only
`Default.xex` is not accepted. Set Up is a one-time step that needs the
documented prerequisites; normal Play reuses the prepared runtime and
does not repeat toolchain setup.

## Screenshots and gameplay

<!-- Replace the placeholders with linked media. Keep the captures outside the source tree. -->
<table>
  <tr>
    <td width="50%" align="center">
      <!-- Screenshot 1. Replace the text below with an img tag and descriptive alt text. -->
      <br><em>Screenshot 1</em><br><br>
    </td>
    <td width="50%" align="center">
      <!-- Screenshot 2. Replace the text below with an img tag and descriptive alt text. -->
      <br><em>Screenshot 2</em><br><br>
    </td>
  </tr>
  <tr>
    <td colspan="2" align="center">
      <!-- Gameplay. Replace the text below with a thumbnail linking to the video. -->
      <br><em>Gameplay video</em><br><br>
    </td>
  </tr>
</table>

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

These features describe builds from `main`. For the beta.1 package, see the [release notes](RELEASE-NOTES.md).

**Beta 1 highlights** · [PR #9](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/9) adds optional path tracing, automatic FSR 3 scaling and finer frame rate controls. [PR #8](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/8) adds [custom suits](#custom-suits) and the **F1** overlay. You can also configure controls, graphics and cheats in RecompLauncher.

| Area | Current status |
| --- | --- |
| **Native D3D12 renderer** | Implemented, experimental; draws, blending, presentation, resource management and texture conversion |
| **PC controls** | [In-game rebinding and mouse settings](#keyboard-and-mouse), clickable menus, an animated cursor and support for skipping videos. Controller support is conditional. |
| **[Custom suits](#custom-suits)** | Add a suit in its own slot without replacing an existing suit or editing the original packages. |
| **Performance overlay** | Press **F1** during gameplay to show or hide FPS, frame time, CPU and GPU usage, RAM and VRAM. |
| **Runtime integration** | Host scaffold, guest selectors, telemetry and staging implemented |
| **Validation** | Automated input, guest selector and targeted renderer regression checks completed in the development workspace |
| **[Graphics settings](#graphics-settings)** | Separate Video and Graphics menus, motion vectors, temporal anti-aliasing, AMD FSR 3 with automatic resolution scaling, dynamic lighting, ray tracing and optional path tracing. |
| **Frame rate** | Set **Max Frame Rate** in Settings → Video, from 30 FPS up to your display's refresh rate. The default is 60 FPS. The game uses elapsed time to keep movement and combat at normal speed when the frame rate drops. |
| **Campaign compatibility** | Not fully validated |

## Getting started

Use the [Windows x64 setup guide](docs/BUILD.md) to validate your extracted game, build with the pinned SDK revision and launch with PC controls.

Extract the ISO to a local folder first and select that folder in Set Up. The folder must contain `Default.xex` at its top level together with the original packages, movies and audio; the ISO itself or a bare `Default.xex` is not accepted. The first-time Set Up needs the [documented prerequisites](docs/BUILD.md#prerequisites), including the LunarG Vulkan SDK with `glslc` and the `com.lunarg.vulkan.vma` component. If you install or change Vulkan SDK components, completely close and reopen RecompLauncher before retrying. After a successful Set Up, Play does not repeat the toolchain preparation.

### Rebuilding after an update

On `main`, RecompLauncher can verify an existing game snapshot while compiling a new runtime. This happens automatically with at least four build jobs when setup finds no cached build for this version. First imports run sequentially by default. If setup finds a possible match, it checks the cached runtime before starting another build.

If parallel reads slow down your drive, set `IRONMAN_OVERLAP_VERIFY=0` before opening RecompLauncher. See [launcher setup and timing logs](docs/LAUNCHER.md) for details.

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

### Restored suit previews

The [`game`](game/) folder in this repository includes rotating previews (`.sfd`) and hologram images (`.png`) for three restored suits. If you use a separate extracted game folder, copy the files below next to `Default.xex` before launching. Keep any custom previews you already use. Without these files, Iron Monger uses Hulkbuster’s preview, and Titanium Man and the movie Mark I use Classic Mark I’s preview.

| Suit | Rotating preview | Hologram |
| --- | --- | --- |
| Iron Monger | `Evolution_Suit_Monger.sfd` | `Evolution_Suit_Monger.png` |
| Titanium Man | `Evolution_Suit_Titanium.sfd` | `Evolution_Suit_Titanium.png` |
| Mark I (movie) | `EvolutionSuit_Escape.sfd` | `EvolutionSuit_Escape.png` |

The loader accepts both `Evolution_Suit_` and `EvolutionSuit_` prefixes. To supply a hologram for another suit, use `Default` (Mark III), `Flight` (Mark II), `Classic`, `TinCans` (Classic Mark I), `Extremis`, `Hulkbuster`, `SilverCenturion` or `Ultimate` as the suffix. For example, `Evolution_Suit_Default.png` changes the Mark III hologram.

A picture is a PNG with a transparent background. It is shown in a space of 269 by 456 pixels, and any other size is made to fit.

## Custom suits

Each suit gets its own folder and a separate slot in **Suit Selection**. The original suit stays available. You can install a prepared suit by hand.

1. Open the project's `Suits` folder if you use `Play.bat`. For a portable build, use `Suits` next to `IronMan.exe`. The game also checks `Suits` next to `Default.xex`.
2. Create one subfolder per suit. Put one compatible Xbox 360 suit package in it. Only the `.pkg` is required.
3. Restart the game. Custom suits are unlocked automatically and appear when Suit Selection becomes available from the third mission onward.

For example, a Gold Mark I mod could use this layout.

```text
Suits\
  GoldMarkI\
    IronMan_TinCanGold.pkg
    suit.txt
    suit.ini
    GoldMarkI.sfd
```

| Optional file | What it controls |
| --- | --- |
| `suit.txt` | Suit name on the first line and description on the following lines. Without it, the folder name appears in the menu. |
| `suit.ini` | Menu preview, component stats and special ability. See the [configuration examples](Suits/README.txt). |
| `GoldMarkI.sfd` | A rotating suit preview for the selection menu. |

To disable a suit, prefix its folder name with `_` and restart. If a save used that suit, the game falls back to its base suit. For a missing slot, search for `Suits` in the latest `IronMan_001.log` under `captures` or, for portable builds, `logs\latest`.

## Graphics settings

Open **Settings** from the main menu or pause menu.

RecompLauncher also offers video, graphics, ray tracing, button icon, mouse and cheat settings on the game’s page. Key bindings are under **Advanced**. Use the in-game menus for **HDR Settings**, **Path Tracing**, **FSR 3 Auto** and frame rate adjustments in 1 FPS steps.

| Menu | Options |
| --- | --- |
| **Video** | Resolution, aspect ratio, frame rate, V-Sync, field of view, sharpening and brightness |
| **HDR Settings** | On an HDR display, enable HDR in Windows, then turn it on in the game. Adjust paper white, peak brightness, shadows and UI brightness. Set **Upscaling** to **FSR3** to preserve detail above white. Other modes brighten existing highlights. |
| **Graphics** | Draw distance, upscaling and quality preset, anti-aliasing, anisotropic filtering, shadow resolution and Enhanced Lighting |
| **Ray Tracing** | On supported hardware, enable experimental **Path Tracing** or adjust individual effects including ambient occlusion, sun shadows, reflections and global illumination. **Ray Tracing Quality** sets the ray budget. Enabling a ray tracing effect gives Enhanced Lighting soft shadows and indirect light from surrounding surfaces. |

For **standalone anti-aliasing**, set **Upscaling** to **None**. Choose Off, FXAA, SMAA, TAA or MSAA (2×, 4× or 8×).

For **AMD FSR 3**, set **Upscaling** to **FSR3** and choose an **Upscaling Quality** preset. Auto changes the internal resolution while you play, so that the graphics card can keep up with Max Frame Rate. It does not lower the resolution when the processor is the limit. Native keeps the output resolution for rendering. Ultra Quality, Quality, Balanced, Performance and Ultra Performance use progressively lower internal resolutions. FSR 3 handles anti-aliasing while active. Switching back to None restores your previous anti-aliasing choice.

**Enhanced Lighting** lets explosions and missiles in flight illuminate nearby surfaces. If performance drops during combat, try disabling this option first.

## Keyboard and mouse

Open **Settings → Keyboard & Mouse** from the main menu or pause menu to change the 20 bindings, mouse speed and Y-axis inversion.

- **Skip a cutscene** by clicking during a level intro, boss scene or ending.
- **Navigate menus** by moving the pointer over a row or scrolling the wheel. The main menu selection bar follows the pointer vertically. In the pause menu, action names scroll with their assigned keys.
- **Change a setting** by clicking the left or right arrow beside its value.
- **Create a save** by clicking **Create** on the storage prompt. You can also click **Cancel** or **Select a storage device**.
- **Continue after a mission** by clicking **Proceed** on **Mission Complete** and **New Movie Available**.
- **Choose a suit** by hovering over its row to update the preview, then clicking to select it. In Suit Configuration, click **A** to select, **X** to upgrade or **B** to go back. When a dialog opens, click its visible **OK**, **Yes** or **No** prompt.
- **Rebind** an action by clicking its row and pressing the new key. If the key is already in use, the two actions swap bindings.
- **Cancel a rebind** with right-click or by holding **Esc** for a second. A quick tap binds **Esc** instead.
- **Save** with **Save and Return**, **Tab** or your current **A / Select** key (**Space** by default). Outside a rebind, **Esc** discards unsaved edits. **X** restores defaults in the editor.

**F1** toggles the [performance overlay](#features). **F2** toggles mouse capture during gameplay. The mouse buttons stay mapped to RT and LT. You can change their keyboard alternatives. Function keys are reserved. Settings are saved in `IronMan.controls` next to the active configuration file.

## Known limitations

A cutscene may briefly hitch as playback starts. AMD GPUs and two-way key binding sync with RecompLauncher still need more testing.

Earlier testing covered startup, save restoration, Escape and First Flight. Testing across the full campaign, graphics configurations and controllers remains limited. See [the compatibility notes](docs/KNOWN-LIMITATIONS.md).

In preliminary First Flight tests at 1366×768 on a GTX 950, TAA reduced average performance by about 2–3 FPS compared with anti-aliasing off. During manual testing, enemy spawns and explosions sometimes caused frame time spikes. With Enhanced Lighting and FSR 3 at Native, heavy effects could push GPU usage to 100%. These observations cover one system and exclude ray tracing.

## Development Roadmap

### Implemented

These changes are on `main`. Individual releases may include only a subset.

<details>
<summary>Graphics, gameplay and restored content</summary>

| Area | Changes |
| --- | --- |
| Rendering and HUD | Graphics, HUD and control fixes shipped in alpha.3. A later fix removed bright strips during reactor power rerouting at 1366×768. |
| Restored content · [PR #4](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/4) | Restored cut content and playable suits, added video options and PlayStation button prompts. |
| Frame rate · [PR #5](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/5) | Added higher frame rates, corrected gameplay timing and reduced camera jitter. |
| Display · [PR #6](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/6) | Added native resolutions, 21:9 and 32:9 support, live resolution changes and Exit to Desktop. |
| [Graphics settings](#graphics-settings) · [PR #7](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/7) | Separated Video, Graphics and Ray Tracing settings. Added FSR 3 upscaling and restored saved brightness at startup. |
| [Custom suits](#custom-suits) and telemetry · [PR #8](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/8) | Added custom suit slots, startup loading and a performance overlay toggled with **F1**. |
| Path tracing and performance · [PR #9](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/9) | Added path tracing, FSR 3 Auto, a frame rate slider, multithreaded draw preparation and shader precompilation. |
| HDR and frame pacing · [PR #10](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/10) | Added HDR controls, adjusted frame delivery and corrected drone colors in First Flight with path tracing enabled. |

</details>

<details>
<summary>Controls and menus</summary>

| Area | Changes |
| --- | --- |
| [Keyboard and mouse](#keyboard-and-mouse) | Both Settings menus list all 20 bindings. Mouse speed and Y-axis inversion take effect immediately. |
| Key bindings and profiles | Rebinding swaps conflicting keys. Changes and resets apply on save. `IronMan.controls` stores bindings and mouse settings. Invalid profiles fall back to launch settings, and failed saves restore the previous controls. |
| Menu navigation | The selection bar and suit previews follow the pointer. Core Systems supports hovering in both directions, and binding labels stay aligned while scrolling. |
| Prompts and dialogs | Mouse input covers briefings, equipment, suits, save prompts, mission results and movie unlocks. Open dialogs block clicks on underlying controls. |
| Cursor and video playback | The animated cursor highlights interactive controls. Click to skip supported videos and cutscenes. Mouse capture resumes when gameplay starts. |
| [Support and Credits](#community-and-support) | Main menu tabs display project credits and developer links. Both close during mission movies. |

</details>

<details>
<summary>Build tools, launcher integration and mod support</summary>

| Area | Changes |
| --- | --- |
| [ReXGlue SDK](https://github.com/NitroGear504-1/rexglue-sdk/commit/f27e3ff951d9df08d42bde6bab11c0b0845c989a) | Integrated the v0.16.1 rebase. |
| Achievements | Verified RecompLauncher achievement synchronization in alpha.3.1. |
| [RecompLauncher setup](#rebuilding-after-an-update) | Setup checks the SDK generator early, limits parallel jobs based on available memory and verifies game files in parallel on eligible rebuilds. |
| [ARC Mod Manager](https://github.com/NitroGear504-1/ARC-Mod-Manager) | The companion tool supports package editing, texture replacement and custom suits. The Windows preview uses GPU rendering by default, with a CPU fallback, and displays levels with terrain, lighting and shadows. |

</details>

### In progress and planned

| Status | Area | Next steps |
| --- | --- | --- |
| In progress | RecompLauncher build time | Reduce SDK verification and compilation time. Measure first installs and rebuilds separately. |
| In progress | Runtime performance | Investigate frame time spikes during enemy spawns and explosions. Reduce CPU, GPU and video memory pressure on lower-end hardware. |
| In progress | [ARC Mod Manager](https://github.com/NitroGear504-1/ARC-Mod-Manager) | Validate replacement assets before installation. Rigged GLB import is planned. FBX support is under evaluation. |
| Planned | Campaign compatibility | Test every mission, including checkpoints, level transitions and save recovery. |
| Planned | **F1** performance overlay | Restyle the FPS counter and detailed metrics with a blue, JARVIS-inspired display. |
| Planned | Application icon | Use the icon selected in RecompLauncher when available. Download it once while online, cache it locally and use a fallback if the first launch is offline. |
| Planned | Built-in launcher | Add a customizable background, Play, settings, controls, achievements, diagnostics, Credits and Support. Preserve direct launch through RecompLauncher. |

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

### Project lead

[**NitroGear504**](https://github.com/NitroGear504-1) — Creator and maintainer of Iron Man Recomp. Responsible for the native Direct3D 12 renderer, SDK integration, input systems and RecompLauncher support. Co-creator of [ARC Mod Manager](https://github.com/NitroGear504-1/ARC-Mod-Manager).

<details>
<summary>NitroGear504 · Selected contributions</summary>

- Built the native Direct3D 12 renderer and customized the ReXGlue SDK.
- Added mouse camera controls, in-game key rebinding and [RecompLauncher settings](https://github.com/NitroGear504-1/Iron-Man-Recomp/commit/8e53e5f11eb81bfb93e64566779ba59934934c17).
- Fixed [menu navigation](https://github.com/NitroGear504-1/Iron-Man-Recomp/commit/35ec666cd415e5b5c5d359aa67323c56803452e5), [keyboard binding labels](https://github.com/NitroGear504-1/Iron-Man-Recomp/commit/388ee3b611e05f2658c753109893add43282a2a0), [mouse clicks on prompts and settings arrows](https://github.com/NitroGear504-1/Iron-Man-Recomp/commit/9af3152506365072512712eb63763e5479379329) and glow sampling during power rerouting.
- Improved [launcher setup times](https://github.com/NitroGear504-1/Iron-Man-Recomp/commit/49ce482f2446ec64bf417c482856c2ab47726efd) and built the GPU viewport in ARC Mod Manager.

</details>

### Principal contributor

[**Wastelander121**](https://github.com/Wastelander121) — Graphics, frame pacing, gameplay timing and content restoration. Co-creator of ARC Mod Manager.

<details>
<summary>Wastelander121 · Merged pull requests (#4–#10)</summary>

- [PR #10](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/10) added HDR output and in-game brightness controls, improved frame pacing and grass transitions, and fixed drone colors in First Flight when path tracing is enabled.
- [PR #9](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/9) added path tracing, automatic FSR 3 scaling and a frame rate slider. It also improved lighting, shader preparation, enemy spawning and cutscene loading.
- [PR #8](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/8) added custom suit slots, restored suit previews, the F1 overlay and ray tracing quality settings. It improved missile lighting, corrected excessive darkening and transparency issues in ray-traced global illumination, and fixed menu input lock, missing labels and flickering support buttons.
- [PR #7](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/7) split display and graphics settings, added motion vectors, anti-aliasing options and FSR 3 upscaling, and introduced dynamic lighting and optional ray tracing.
- [PR #6](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/6) added native display resolutions, 21:9 and 32:9 ultrawide support, and an Exit to Desktop option. It also fixed menu scrolling and made it possible to change render and shadow resolutions without restarting the game.
- [PR #5](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/5) added frame rate options from 30 to 240 FPS, fixed gameplay timing and camera jitter, and introduced level preloading to reduce stutter.
- [PR #4](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/4) restored cut content, added playable suits, in-game settings and PlayStation button prompts, and improved graphics and performance.

</details>

### Projects and dependencies

| Project | Role |
| --- | --- |
| **ReXGlue** | Separately obtained, pinned SDK; BSD-3-Clause and applicable component terms |
| **AMD FidelityFX** | FSR 3 upscaler and shaders built from source in `renderer/d3d12/fsr3/` |
| **Xenia** | Upstream SDK components and adapted texture-layout/state-assembly helpers |
| **XenonRecomp** | MIT development reference, not bundled; no directly derived project material identified |
| **rexdex** | MIT reference in SDK documentation; not bundled or used directly |

The optional controller mapping database is not vendored. Applicable upstream credits and dependency obligations are documented in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) and [docs/THIRD-PARTY.md](docs/THIRD-PARTY.md).

### Development history and AI assistance

NitroGear504 directed development from the outset. Gemini, ChatGPT and Claude assisted with design, implementation and corrections. Later work also used Codex and Cline. Some rewrites used an earlier local baseline for behavioral comparison and do not qualify as clean-room or independent implementations.

The maintainer claims no exclusive ownership of AI-generated expression. The repository excludes AI chat transcripts, tool state and vendor material from those sessions.

### Contributing

[CONTRIBUTING.md](CONTRIBUTING.md) defines the submission requirements. Contributions follow the license of the affected work. New original project code defaults to GPL-3.0-only. Upstream material retains its original terms.

- Sign off each commit under the [Developer Certificate of Origin 1.1](https://developercertificate.org/) with `git commit -s`.
- Identify the sources of imported, adapted or rewritten material. Include the upstream revision, file paths, license, notices and a description of the changes.
- Disclose AI assistance in the pull request. Name the tools used and confirm that you reviewed and edited the work and can publish it under the applicable terms.
- Exclude game data, generated guest code, captures, binaries, credentials and material of unknown origin.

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

This repository includes source code, documentation, branding and suit preview media. No precompiled executables are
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

**The original game is required.** The included suit previews are menu media. The repository does not supply the Xbox 360 game, its suit packages, generated guest code or a playable executable. You must supply your own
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
