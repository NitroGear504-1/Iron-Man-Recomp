This is a fork of NitroGear504-1's original recomp project, with several enhancements.

[Cut content restored]
>
- The Iron Man Mark I suit is now playable in other missions, with flight and repulsors. The game's data suggests this was always planned, but removed. Uses Tin Can Armor icons as placeholders.
- One Man Army vs. Home Defense, a mission over Long Beach left unfinished on the disc, unlocks after the last story mission. It uses the objectives of the Maggia mission, and replaces four enemy types that have no model in that level. Completing it is not recorded in the save.
- Iron Monger and Titanium Man as suits, made from the boss models on your own disc at the first start. Titanium Man unlocks with "On Defense", Iron Monger with One Man Army vs. Home Defense. The animations are fitted to their proportions. Iron Monger handles like the Hulkbuster, Titanium Man like the Ultimate suit.
- The developers' Debug Archive: press X in the main menu to switch "Mission Archive" to it.

[Enhancements]
>
- You can now use other suits without finishing the mission first.
- Settings > Controls has Button Icons, to show Xbox or PlayStation buttons in menus, hints and the HUD. The Xbox 360 disc has both.
- Settings > Cheats, in the main menu and the pause menu, has Unlimited Health, Unlimited Energy and No Missile Reload.
- Hulkbuster armor unlocked by default.
- If you have the PS3 version of the game, the Ultimate Iron Man Armor can be converted and added to the suits list. Details in ps3-files\README.txt. No game files are provided. You must provide your own.
>
[InGame Graphics Menu]
>
- Resolution options
- Frame Rate: 30, 60, 120 or 240 FPS. The game, its weapons and its enemies are as fast at all of them
- Aniso Filtering up to 16x
- Draw Distance
- Shadow Resolution

[Bug fixes]
>
- Fixed draw distance
- The game keeps its speed when frames are lost. It used to slow down.
- Fixed several performance issues (issues are being fixed per level, could take some time)
- Fixed overexposure
- Fixed low res blocks when using high resolutions

<img width="3840" height="2160" alt="image" src="https://github.com/user-attachments/assets/9b8e636c-3922-4037-b38b-cfd47127f037" />


=================================ORIGINAL README.md=================================

>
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

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/NitroGear504)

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

| Area | Current status |
| --- | --- |
| **Native D3D12 renderer** | Implemented, experimental; draws, blending, presentation, resource management and texture conversion |
| **PC controls** | Native keyboard and mouse verified on the accepted development build; controller support is conditional |
| **Runtime integration** | Host scaffold, guest selectors, telemetry and staging implemented |
| **Validation** | Automated input, guest selector and targeted renderer regression checks completed in the development workspace |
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
```

Put your game into `game` and start `IronMan.exe`. A path in `disc_path.txt` without a drive starts at the folder of `IronMan.exe`, so it stays right when the folder moves. A full path works too. To keep the saves you made with `Play.bat`, copy the contents of `runtime\user` in the project into this `user` folder.

`Make-Portable.bat` makes the same folder without the debug files in `dist\IronMan-Portable`. Run it again after a new build: it replaces only the program files. The folder is meant for your own use, because `IronMan.exe` contains code translated from the game.

### Optional: Ultimate suit

The Ultimate suit is only on the PlayStation 3 version. If you own that version, copy `IronMan_Ultimate.pkg` from `PS3_GAME/USRDIR` of your own disc into the [`ps3-files`](ps3-files/README.txt) folder. The game converts it at the next start and adds the suit to the suit selection menu. Without the file the suit is not listed. This project does not include any part of it.

## Known limitations

The maintainer accepted normal startup, save restoration and gameplay through Escape and FirstFlight on the private alpha candidate. Full campaign, graphics and controller coverage remain limited. See [the compatibility notes](docs/KNOWN-LIMITATIONS.md).

## Development Roadmap

Iron Man Recomp is under active development, with the following areas of improvement:

| Development Area | Objectives | Status |
|---|---|---|
| SDK Modernization | Integrate upstream ReXGlue improvements while preserving project-specific functionality | Integrated |
| Rendering Accuracy | Resolve graphical issues involving shadows, lighting, reflections, textures, and visual effects | Completed — alpha.3 |
| HUD and User Interface | Fix radar, briefing screens, text rendering, and interface composition issues | Completed — alpha.3 |
| Input and Controls | Revalidate and refine native keyboard and mouse controls, camera behavior, and controller support | Completed — alpha.3 |
| Performance | Reduce CPU and GPU overhead, optimize VRAM usage, and improve frame pacing on modest hardware | Ongoing |
| Gameplay Compatibility | Improve stability and full campaign compatibility | Planned |
| Features | Achievements support for RecompLauncher, widescreen and ultrawide support, higher FPS unlock without slowdown (beyond the 60 FPS default), mod support, and in-game upscaling | Ongoing |
| Accessibility | Simplify the setup, build, and configuration process | Planned |

Development priorities may evolve as improvements are implemented and new technical challenges are discovered. The project prioritizes accuracy, performance, stability, and maintainability.

Community contributions, technical feedback, and bug reports are welcome and greatly appreciated.

## Community and support

This is an unofficial community project, and it moves on interest and
participation from the people who follow it.

- **Stars** — a star is a simple way to signal that the project is worth keeping an eye on.
- **Bug reports** — reproducible defects are valuable. Include the steps, the observed result and the expected result, and describe any capture or trace instead of attaching it.
- **Technical feedback** — comments on the renderer design, the build, the documentation, or the licensing and attribution wording are welcome, including disagreement.
- **Contributions** — see [CONTRIBUTING.md](CONTRIBUTING.md) for the licensing, sign-off and provenance requirements.

If you find the project useful and want to help cover development and testing costs, you can support the maintainer on Ko-fi:

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/NitroGear504)

Issues and discussions belong on the
[project issue tracker](https://github.com/NitroGear504-1/Iron-Man-Recomp/issues).
Please do not attach game files, extracted assets, generated guest code or
captures to a report; describe them instead and keep them local.

## Credits and contributing

Maintained by **NitroGear504**.

| Project | Role |
| --- | --- |
| **ReXGlue** | Separately obtained, pinned SDK; BSD-3-Clause and applicable component terms |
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
