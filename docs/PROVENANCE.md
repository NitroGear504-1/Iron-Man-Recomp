# Provenance

This document records how the material in this repository was produced and
where it came from. It is an engineering and attribution record. It is not an
ownership certification, a legal clearance, or a claim that any particular
expression is protectable in any jurisdiction.

## Development history and AI-assisted development

This project was developed from scratch as a maintainer-directed project, with
AI-assisted guidance, implementation and correction from Gemini and ChatGPT,
followed by Codex and Cline-assisted development. The maintainer of record is
**NitroGear504**.

The disclosure is made once, at project level. It describes how the work was
produced, not where an individual expression came from, so no source file in
this repository carries a per-file AI marker. The one published image is the
project's own abstract vector banner, which carries an in-file SPDX header and
is recorded below. No AI chat transcript, tool state, account data or vendor
material is published.

## The rewritten regions

The renderer bodies and the guest selectors were rewritten with access to the
local baseline for behavioural comparison. They are rewrites, not clean-room
or independently created implementations, and no exclusive-ownership claim is
made over AI-generated expression. The work was written from the documented
interfaces and the behaviour specification recorded for each region:

- the native pipeline contract, the sparse constant-register packing and the
  typed resolve and presentation transfers were written from the documented
  ReXGlue interface contracts and the observed transfer specification;
- the guest selectors were written against the pinned emitter format and the
  established integration behaviour, and were compared with the accepted
  wrapper output.

Pre-remediation expressions whose origin could not be established are not part
of this repository, and the development history that contained them is not
published here.

## Third-party classification

| Category | Material | Treatment |
| --- | --- | --- |
| Dependency | The ReXGlue SDK and its tools, at the pinned revision | Obtained and built separately by the recipient; not redistributed. The SDK's own obligations stay documented in [THIRD-PARTY.md](THIRD-PARTY.md). |
| Adapted implementation | The upstream-derived portions of `src/main.cpp`, `config/IronMan_manifest.toml`, `renderer/d3d12/gpu_texture_upload.h`, `renderer/d3d12/guest_driver.cpp` and `scripts/Prepare-Runtime.ps1` | The upstream BSD-3-Clause notice and the component credits are preserved verbatim in [THIRD-PARTY-NOTICES.md](../THIRD-PARTY-NOTICES.md); each of these five files carries a section notice marking the upstream portion; the remainder is project contribution. |
| Reference-only repository | XenonRecomp and the rexdex recompiler | Used as development references. No material in this repository is derived from them. Their MIT permission notice is retained if any part is ever copied. |
| Optional external input | The controller mapping database (SDL_GameControllerDB, zlib) | Not vendored; recipients supply it under its own terms. |

The upstream-derived portions are:

| File | Upstream-derived portion |
| --- | --- |
| `src/main.cpp` | The title-app scaffold, the ReXGlue include set and the registration; the remainder is the project's lifecycle, input, camera, probe, timing and launch integration. |
| `config/IronMan_manifest.toml` | The generated header and the base template structure; the title values are compatibility metadata and the added annotations are project contributions. |
| `renderer/d3d12/gpu_texture_upload.h` | The `tiled_offset` helper, an HLSL adaptation of the SDK's `GetTiledOffset2D`; the surrounding upload, endian handling and format conversion are project contributions. |
| `renderer/d3d12/guest_driver.cpp` | The state-assembly region covering point size, divide-by-W flags, alpha test and alpha-to-mask handling and the gamma conversion; the remainder of the driver is a project contribution. |
| `scripts/Prepare-Runtime.ps1` | The SDK packet anchor and the particle VPOS anchor, which are interface text from the pinned SDK; the preparation logic is a project contribution. |

These five files are partially covered: each carries a section notice that marks
the upstream-derived portion, and the repository licence mapping records the
partial coverage instead of guessing an `AND` or `OR` expression. The text of
`LICENSES/LicenseRef-ReXGlue-Partial.txt` states the applicable GPL-3.0-only
and BSD-3-Clause terms for them and reproduces the standard BSD-3-Clause
licence text.

## Title compatibility metadata

Register slots, offsets, ABI and format constants, symbols, addresses, hook
keys and mission identifiers are carried as observed compatibility constraints
required for the project to function. They are not licensed expression: no
ownership is claimed over them, and nothing here asserts that the underlying
game expression is licensed or redistributable. The recipient supplies their
own lawful copy of the game.

## The branding image

The repository publishes exactly one image, the original abstract vector banner
`docs/assets/iron-man-recomp-banner.svg` (4,056 bytes, SHA-256
`f3a1f7a7840d8f6a7d1ee21b5b99468dd57c1d348b3ebc7c7994c57946b9d546`). It is a
self-contained SVG: no script, no external resource, no embedded raster data
and no remote font. It is the same file, byte for byte, that the earlier
candidate published; the four SVG badges remain unpublished, and no asset
remains that the README does not reference.

| Property | Recorded value |
| --- | --- |
| Origin | Project-authored vector artwork, written for this project |
| Format | SVG 1.1, 1280 × 360, text source, no raster data |
| Attribution | An in-file SPDX header in the SVG itself: `Copyright (C) 2026 NitroGear504`, `GPL-3.0-only` |
| Depicted subject | An abstract geometric energy core over a dark technical grid; no character, no game artwork, no extracted texture, no promotional image |

No binary asset exception is in force. Every published file is text, `.png` and
every other binary, raster or archive extension stays forbidden everywhere, and
the shipped policy script asserts that the published tree contains no binary
file at all.

The AI-generated cinematic raster banner considered for the earlier candidate is
**not** published. It carries no path in this repository, no sidecar, no
`REUSE.toml` annotation and no C2PA container; the file itself is retained
privately in the publication tooling and is not part of the published tree. The
publication-eligibility question that was recorded for that artwork - whether
the qualified GPL-3.0-only grant covers the depiction of a protected character,
and on which terms it could be published - is therefore not carried into this
candidate. It is not answered, confirmed or waived here, and nothing in this
record asserts clearance of trademark, character-design or publicity rights in
that artwork.

## What is deliberately not published

The repository contains no game files, extracted assets, generated guest code,
translated guest bodies, shader dumps, captures, executables, runtime binaries,
SDK payload, controller mapping database or private optimisation sources. The
development history of this project, and the private archive it was assembled
from, are not published either.

## The published file set

The ALPHA-03B-R1 launcher layout check, SDK retrieval diagnostics, and
directory-layout tests are project contributions under GPL-3.0-only.
They do not redistribute or change the separately obtained SDK.

The ALPHA-03B-R2 launcher startup correction and its regression tests are
project contributions under GPL-3.0-only. No guest implementation, save
format, or SDK code was changed.

[EXPORT-MANIFEST.json](../EXPORT-MANIFEST.json) lists every published file
with its published blob identity and its provenance class, and records the
milestone state this snapshot was taken at. The internal engineering records
behind that state are not part of the published tree;
[docs/KNOWN-LIMITATIONS.md](KNOWN-LIMITATIONS.md) is the public summary.

## Alpha.2 distribution preparation

This candidate carries the unchanged public host renderer and control
sources with the accepted transactional launcher preparation port. The
new extraction inventory contains file names and sizes for validating
a player's own input, not content. It is not an ownership claim over
the title or its metadata. The runtime and generated wrappers are built
on the player's machine. The archive excludes vendor tools, proprietary
content, test receipts and captures, private source history, and all
locally built payloads. Existing file notices and the mixed-provenance
licence treatment remain in place.
