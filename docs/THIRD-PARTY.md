# Third-party terms and licence scope

The eligible original project contributions in this repository are licensed
under GPL-3.0-only, to the extent rights subsist, as recorded in the
authorization record and applied per file through SPDX headers, sidecars and the
repository licence mapping. The election is qualified: it covers the project's
own contributions only, it does not override existing terms, and it grants no
rights in original game executables, assets or generated game code, or in the
SDK.

This repository distributes project source code, documentation and project
branding assets. It contains no proprietary game files, extracted assets,
generated guest code, SDK payloads or precompiled executable binaries.
Distribution of locally built executables requires separate consideration of
applicable GPL obligations, third-party dependencies and proprietary game
content. This project's licence grants no additional rights over third-party or
proprietary material.

- ReXGlue SDK runtime: BSD-3-Clause at the exact
  fork pin `64cf64ec7db94f1c0aa8b42944bd7565a4756c26`,
  with the same Xenia and BSD notices in its LICENSE as the previous pin. The fork is based on upstream v0.13.0 plus six project-specific commits. Obtain it separately; recursively use
  the gitlinks at that pin. Preserve upstream notices and BSD non-endorsement.
- ReXGlue code generation uses the GNU PowerPC disassembler; the upstream
  tool's GPL-2.0-or-later terms are distinct from the BSD runtime. Its local install includes `rexglue-COPYING.txt` and `rexglue-NOTICE.txt`. See the
  [SDK dependency inventory](https://docs.rexglue.com/appendix/third-party/)
  and check the actual pinned sources before redistributing any tool.
- New pinned dependencies are Vulkan-Headers (Apache-2.0) and VulkanMemoryAllocator (MIT); neither is bundled here.
- The SDK includes LGPL libmspack and FFmpeg components and other dependencies
  under MIT, BSD, zlib, Boost and component-specific terms. Retain original
  notices; source availability and relinkability for any later binary
  distribution need a separate review of exact linkage and components.
- The optional [XenonRecomp reference](https://github.com/hedge-dev/XenonRecomp/tree/ddd128bcca99fe8bfbb99bea583c972351fa6ace)
  is MIT and not bundled. Retain its permission notice for any future copies.

No SDK/runtime payload, reference checkout or tools are redistributed here.
Do not infer license clearance from a public dependency URL.

## Local transformation boundary

The wrapper preparer consumes the installed user's locally generated title
source and separately fetched SDK source. SDK-derived command processor
and DXBC translation files are emitted only in local build output. Preserve
the pinned BSD-3-Clause and Xenia notices and applicable embedded DXBC/RSA
notices; nothing here relicenses those files. No original game shader blobs
or controller mapping database are tracked. Supply any controller mapping
dataset independently under its applicable terms. The private replacement sources
are not part of this repository and are not required by the standard build.
