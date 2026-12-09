# Iron Man Recomp

**An unofficial Xbox 360 recompilation project for *Iron Man* (2008), featuring a custom native Direct3D 12 renderer for Windows.**

## Unofficial project notice

This is a fan-made, non-commercial project. It is not affiliated with, endorsed by, sponsored by or approved by Marvel, Disney or any other rights holder of *Iron Man*, its characters, its music or its other franchise assets. *Iron Man* and related names, characters and assets are the property of their respective owners.

This repository contains **no game files, no game content, no generated guest code, no SDK payloads, no franchise artwork and no compiled binaries**. You must supply your own legally obtained copy of the game; nothing proprietary is redistributed here.

## What the project is

*Iron Man* (2008) was built for the Xbox 360. Iron Man Recomp aims to run that original game code natively on a modern 64-bit Windows PC by **recompiling** it rather than emulating it, and by replacing the presentation layer with a renderer written against modern graphics APIs.

The project is **human-directed and AI-assisted**: NitroGear504 directs the architecture, the features, the performance objectives, the testing, the debugging and the corrective work, with AI tooling used alongside that work.

## Development status

**Work in progress — active development, no release build.**

- A source snapshot has been prepared and independently verified: 94 files, 24 of 24 automated checks passing, licence-compliance tooling green, and no binary assets in the published tree.
- Its publication to this repository is a separate, explicitly authorised step, and it has **not** happened yet.
- This branch is deliberately an **announcement only**: it carries no implementation source. The `main` branch is reserved for the verified source snapshot, so that when its publication is authorised it can be added without rewriting any history.

## Feature overview

- **Static recompilation instead of emulation** — the original console code is recompiled ahead of time into native x64 code and executed directly by Windows.
- **A custom native Direct3D 12 renderer** — rendering is reimplemented natively on D3D12, the direction taken to meet the project's performance objectives; the project began on the ReXGlue runtime and SDK before moving toward its own renderer.
- **A modern Windows target** — the project targets 64-bit Windows, with its build and preparation scripts forming part of the source release.
- **Acknowledged upstream tooling** — the ReXGlue SDK and the rexdex recompiler are recognised dependencies and development references, and their own licence terms and attribution travel with the source.
- **Documented provenance** — the project records what it adapted, what it only references, what remains a dependency, and how it was built, so that reviewers can check the claims instead of taking them on trust.

## What a source user needs

Your own legally obtained copy of *Iron Man* (2008) for Xbox 360, and the Xbox 360 runtime environment the recompilation targets. The project ships no game content and cannot supply any.

## Contributing

Development is ongoing. Once the source branch is published, issues, corrections and pull requests are welcome; the contribution terms, the licence and the full set of upstream notices are provided there.

---

*Unofficial fan project. Use it only with software and assets you legally own, and only in accordance with the applicable terms.*
