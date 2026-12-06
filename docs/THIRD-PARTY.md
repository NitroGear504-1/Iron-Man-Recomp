# Third-party terms and proposed license scope

This candidate does not select a license for original project contributions.
GPL-3.0-only is a proposal for code the project owner can license, subject
to explicit approval, file-level provenance and compatibility review.
It would not override existing terms or grant rights to original game
executables, assets or generated game code.

- ReXGlue SDK runtime: BSD-3-Clause at the exact
  [fork pin ab174322](https://github.com/NitroGear504-1/rexglue-sdk/tree/ab174322e988a4f461b5adf0ae8ded366b7a1af9),
  with Xenia notices in its LICENSE. Obtain it separately; recursively use
  the gitlinks at that pin. Preserve upstream notices and BSD non-endorsement.
- ReXGlue code generation uses the GNU PowerPC disassembler; the upstream
  tool's GPL terms are distinct from the BSD runtime. See the
  [SDK dependency inventory](https://docs.rexglue.com/appendix/third-party/)
  and check the actual pinned sources before redistributing any tool.
- The SDK includes LGPL libmspack and FFmpeg components and other dependencies
  under MIT, BSD, zlib, Boost and component-specific terms. Retain original
  notices; source availability and relinkability for any later binary
  distribution need a separate review of exact linkage and components.
- The optional [XenonRecomp reference](https://github.com/hedge-dev/XenonRecomp/tree/ddd128bcca99fe8bfbb99bea583c972351fa6ace)
  is MIT and not bundled. Retain its permission notice for any future copies.

No SDK/runtime payload, reference checkout or tools are redistributed here.
Do not infer license clearance from a public dependency URL.

## Stage 8 local transformation boundary

The wrapper preparer consumes the installed user's locally generated title
source and separately fetched SDK source. SDK-derived command processor
and DXBC translation files are emitted only in local build output. Preserve
the pinned BSD-3-Clause and Xenia notices and applicable embedded DXBC/RSA
notices; nothing here relicenses those files. No original game shader blobs
or controller mapping database are tracked. Supply any controller mapping
dataset independently under its applicable terms. The replacement sources
identified in PROVENANCE.md remain outside this export and are not required by the standard build.
