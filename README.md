<div align="center">

<img src="docs/assets/iron-man-recomp-banner.svg" alt="Iron Man Recomp — unofficial work in progress, Windows x64, no game files or binaries; abstract project banner" width="100%">

</div>

# Iron Man Recomp

**Recompiling the 2008 Xbox 360 title for Windows, with a native Direct3D 12 renderer and PC-focused controls.**

An unofficial static recompilation of the Xbox 360 version of Iron Man (2008) for Windows, built on a customized ReXGlue SDK, featuring a custom native Direct3D 12 renderer, controller support, and native keyboard and mouse input.

This repository distributes project source code, documentation, and project branding assets.

The project is a work in progress, aiming to develop a maintainable native rendering and input stack, improve gameplay compatibility, and reduce performance overhead on modest hardware.

<div align="center">

[Overview](#overview) · [Project History](#project-history) · [Features](#features) · [Getting started](#getting-started) · [Known limitations](#known-limitations) · [Roadmap](#development-roadmap) · [Community](#community-and-support) · [Credits](#credits-and-contributing) · [Licensing](#licensing-and-disclaimer)

</div>

> [!IMPORTANT]
> This is a development snapshot, not a finished PC port. No game files or precompiled executables are included. A lawfully obtained compatible copy of the game and the pinned SDK are required. See [Known limitations](#known-limitations) before building.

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
| **PC controls** | PC input profile and native mouse camera implemented; physical acceptance of this snapshot deferred |
| **Runtime integration** | Host scaffold, guest selectors, telemetry and staging implemented |
| **Validation** | Automated input, guest selector and targeted renderer regression checks completed in the development workspace |
| **Campaign compatibility** | Not fully validated |

### Validation highlights

| Input assertions | Live texture comparisons | Runtime modules | Selector rejection fixtures |
| :---: | :---: | :---: | :---: |
| **5,816 passed** | **339 / 339 passed** | **18 / 18 verified** | **12 / 12 passed** |

These are recorded development-baseline results, not an independent build or gameplay test of this exported snapshot. Targeted renderer fixtures covered rectangle and point-sprite geometry, presentation, resolve, texture upload and shader constant packing. Some fixture tooling and frozen references remain local and are not distributed here. The live untile check compared 190.02 MiB across seven guest formats with zero mismatched rows; live primitive counters establish activity, not visual correctness. See [validation scope and limitations](docs/KNOWN-LIMITATIONS.md).

## Getting started

### Requirements

| Requirement | Notes |
| --- | --- |
| Windows x64 | The supported host platform. |
| PowerShell 7 | The setup, generation, build and launch entry points are PowerShell scripts. |
| Git | The SDK checkout is pinned by revision and pulls 16 recursive submodules. |
| CMake 3.25 or newer, and Ninja | The native build graph. |
| Python 3 | Required by the local generator. |
| Visual Studio x64 C++ tools with Clang, and the Windows SDK | The native toolchain. |
| Vulkan SDK with `glslc` and VMA | Shader compilation and memory allocation for the host renderer. |
| ReXGlue SDK checkout | Obtained separately and pinned to the recorded revision; a local input, not part of this repository. |
| A lawful copy of the supported game | Supplied by the user. The generator validates the supported `Default.xex` SHA-256 before generating guest source. |

### Build and run

The full preparation — the SDK checkout, the game tree and the configuration
defaults — is documented in [docs/BUILD.md](docs/BUILD.md).

```powershell
# 1. Place the pinned SDK checkout at .local/sdk, then fetch its submodules.
git clone https://github.com/NitroGear504-1/rexglue-sdk.git .local/sdk
git -C .local/sdk checkout --detach ab174322e988a4f461b5adf0ae8ded366b7a1af9
git -C .local/sdk submodule update --init --recursive

# 2. Put your own extracted game tree in extracted_game/, then prepare,
#    generate, build and check the input path.
./scripts/Setup.ps1
./scripts/Generate.ps1
./scripts/Build.ps1
./scripts/Test-PartialHoverInput.ps1

# 3. Launch the recompiled title.
./scripts/Launch.ps1 -ControlProfile PC
```

The launcher also requires the game's packages, movies and audio at runtime.
The selector fixtures run without a game or the SDK:
`./tests/guest_selectors.ps1`.

## Known limitations

- The D3D12 native RTV backend is experimental. The recorded live capture used the stage-5 pass-through colour pipeline; the full-game renderer and tone-transfer paths were not exercised in that capture.
- Physical PC and Legacy control acceptance, Mark I → Mark II transition testing and full campaign compatibility are deferred for this snapshot.
- Radar, interface composition, shadows, lighting, reflections, video and effects remain areas of development.
- Combat and certain flight-view frame-rate drops remain open; matched performance comparison is deferred. There is no locked-60-FPS guarantee.

For the complete validation boundaries and deferred work, see [docs/KNOWN-LIMITATIONS.md](docs/KNOWN-LIMITATIONS.md).

## Development Roadmap

Iron Man Recomp is under active development, with the following areas of improvement:

| Development Area | Objectives | Status |
|---|---|---|
| SDK Modernization | Integrate upstream ReXGlue improvements while preserving project-specific functionality | In Progress |
| Rendering Accuracy | Resolve graphical issues involving shadows, lighting, reflections, textures, and visual effects | Ongoing |
| HUD and User Interface | Fix radar, briefing screens, text rendering, and interface composition issues | Planned |
| Input and Controls | Revalidate and refine native keyboard and mouse controls, camera behavior, and controller support | Ongoing |
| Performance | Reduce CPU and GPU overhead, optimize VRAM usage, and improve frame pacing on modest hardware | Ongoing |
| Gameplay Compatibility | Improve stability, mission transitions, and full campaign compatibility | Ongoing |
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
