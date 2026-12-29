# Third-party notices

This notice covers the published snapshot of project source code, documentation
and project branding assets in this repository. It
does not grant a new licence, does not certify ownership of project changes,
and does not clear the SDK or the game.

This repository distributes project source code, documentation and project
branding assets. It contains no proprietary game files, extracted assets,
generated guest code, SDK payloads or precompiled executable binaries.
Distribution of locally built executables requires separate consideration of
applicable GPL obligations, third-party dependencies and proprietary game
content. This project's licence grants no additional rights over third-party or
proprietary material.

## Development history and AI-assisted development

This project was developed from scratch as a maintainer-directed project, with
AI-assisted guidance, implementation and correction from Gemini and ChatGPT,
followed by Codex and Cline-assisted development. The maintainer of record is
**NitroGear504**. Third-party repositories, including ReXGlue and XenonRecomp,
were used as dependencies or development references; the material they
contribute is classified in the next sections, and the upstream notices and
licensing terms are preserved unchanged.

The regions that were rewritten during remediation — the renderer bodies and
the guest selectors — were rewritten with access to the local baseline for
behavioural comparison. They are rewrites, not clean-room or independently
created implementations, and no exclusive-ownership claim is made over
AI-generated expression. No AI chat transcript, tool state, account data or
vendor material is published. No game content is published, and this notice
grants no right in it.

## Material included in this snapshot

| File | Upstream-derived portion and changes | Treatment |
| --- | --- | --- |
| `src/main.cpp` | The title-app scaffold, the ReXGlue include set and the registration are the ReXGlue title-application template. The remainder adds host input, lifecycle, diagnostics, camera, input and telemetry integration. | The ReXGlue attribution and the BSD terms below are retained for the scaffold portion only. |
| `config/IronMan_manifest.toml` | The generated header and the base template structure are the ReXGlue manifest template. The title paths and entry-point values are substitutions; the added explanation and the non-local-jump annotations are later project additions based on observed compatibility evidence. | The ReXGlue attribution and the BSD terms below are retained for the template-derived text. The game values are not licensed by this notice. |
| `renderer/d3d12/gpu_texture_upload.h` | The `tiled_offset` helper is an HLSL adaptation of the Xenia-derived ReXGlue texture-layout helper, unchanged from the upstream calculation. The dispatch, endian handling, format conversions and buffer plumbing are project contributions. | The 2022 Ben Vanik/Xenia credit and Tom Clay's 2026 adaptation credit are retained below, together with the BSD terms. This does not establish ownership of the surrounding upload shader. |
| `renderer/d3d12/smaa/` | The SMAA library, `AreaTex.h` and `SearchTex.h` of [iryoku/smaa](https://github.com/iryoku/smaa). `smaa_library.h` is `SMAA.hlsl` without its comments, as text for the compiler. The tables are unchanged. | Under the MIT-style terms of the authors, in `renderer/d3d12/smaa/LICENSE.txt` and at the top of each file. |
| `renderer/d3d12/fsr3/` | The upscaler of AMD FSR 3.1.4, from tag `v1.1.4` of the [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK). Only the files that it needs, unchanged. | MIT, Copyright (C) 2024 Advanced Micro Devices, Inc., in `renderer/d3d12/fsr3/LICENSE.txt` and at the top of each file. |
| `renderer/d3d12/guest_driver.cpp` | The state-assembly region — point size, divide-by-W flags, alpha test and alpha-to-mask handling, and the gamma conversion — is adapted from the ReXGlue D3D12 command processor, corroborated by upstream Xenia. The region also contains project-specific HUD compare/reference fallback and native SNORM bias policy. | The Ben Vanik/Xenia 2022 and Tom Clay 2026 ReXGlue adaptation credits are retained below, together with the BSD terms. The remainder of the driver is not cleared by this attribution. |
| `scripts/Prepare-Runtime.ps1` and `scripts/Prepare-Dxbc.ps1` | The scripts use source excerpts from the pinned ReXGlue SDK to instrument command processing and adjust shader translation for the native renderer. The full processor and shader-translator sources are not included here. | The command processor's 2022 and the DXBC translator's 2018 Ben Vanik/Xenia notices are retained below, together with Tom Clay's 2026 ReXGlue adaptation credit. |

Each of these five files carries a section notice marking the upstream portion.
The repository licence mapping records the file as partially covered, and the
text of `LICENSES/LicenseRef-ReXGlue-Partial.txt` states the applicable
GPL-3.0-only and BSD-3-Clause terms and reproduces the standard BSD-3-Clause
licence text. No combined expression is asserted for a file whose portions are
covered by different terms. The remaining files are project contributions.

## Component credits

The upstream sources identify their own copyright holders in their file
headers. Where material from those components is conveyed in this repository,
their notices are retained. The credits that apply to the material conveyed
here are:

- `Copyright (c) 2026, Tom Clay` — the ReXGlue adaptations and the template
  material.
- `Copyright (c) 2022, Ben Vanik and Xenia project contributors` — the command
  processor, the D3D12 backend and the texture-layout helper.
- `Copyright (c) 2018, Ben Vanik` — the DXBC translator anchor.
- `Copyright (c) 2021, Ben Vanik` — the local-only OM translator. That
  component is emitted only into local build output and is not conveyed here;
  the credit is recorded for completeness.

## ReXGlue and Xenia notice

The following notice is reproduced from the historical SDK root `LICENSE` at
`c87f6d8194c0fad114da0501dfa5ffe4404b1e2c`. The common root notice is not a
substitute for the component notices listed above, and those notices are
retained where their material is conveyed. The current pin carries the same root notice.

```text
Copyright (c) 2026, Tom Clay <tomc@tctechstuff.com>

Portions of this software are derived from the Xenia project:
Copyright (c) 2022, Ben Vanik and Xenia project contributors
https://xenia.jp

All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

The copyright holder's address in the notice above is part of the upstream
copyright notice and is reproduced verbatim. The published source-policy check
(`scripts/Test-SourceCandidate.ps1`) therefore does not apply its e-mail
address pattern to that single literal in that one file; every other pattern,
every other file and every other address in that file are scanned unchanged.

## Dependencies, reference-only repositories and optional inputs

Third-party material is classified as follows. The classification is recorded
in `docs/PROVENANCE.md`.

| Category | Material | Upstream | Status | Treatment |
| --- | --- | --- | --- | --- |
| Dependency | ReXGlue SDK runtime and code-generation tools | ReXGlue, BSD-3-Clause runtime, pin `f27e3ff951d9df08d42bde6bab11c0b0845c989a` | **Not redistributed.** Obtained and built separately by the recipient | The SDK's own third-party obligations — Microsoft PE/DXC header terms, DXBC/RSA signature tooling, GPL-tool terms for the code-generation path, and static LGPL components (libmspack, FFmpeg) — are separate and unresolved; see `docs/THIRD-PARTY.md` |
| Reference-only repository | XenonRecomp | MIT, `ddd128bcca99fe8bfbb99bea583c972351fa6ace` | Used as a development reference; not bundled, and no material in this snapshot is derived from it | No notice is required because nothing is carried. Retain the MIT permission notice if any part is ever copied. The SDK's own headers acknowledge XenonRecomp-derived parts inside the SDK, which is a dependency and is not redistributed |
| Reference-only repository | rexdex recompiler | MIT | Referenced by the SDK documentation; not used, bundled or derived from | No notice is required because nothing is carried |
| Optional external input | Controller mapping database | SDL_GameControllerDB, zlib | Optional local input, not vendored | Recipients supply it under its own terms |

## Excluded from the snapshot

No SDK payload, reference checkout, generated guest code, translated guest
bodies, shader dumps, extracted assets, captures, executables, runtime DLLs,
controller mapping database, private optimisation sources or game data are
redistributed. The recipient supplies their own lawfully obtained compatible
copy of the game. Nothing in this notice grants any right in those materials.
