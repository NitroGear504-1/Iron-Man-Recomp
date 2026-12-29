# Third-party terms and proposed license scope

This candidate does not select a license for original project contributions.
GPL-3.0-only is a proposal for code the project owner can license, subject
to explicit approval, file-level provenance and compatibility review.
It would not override existing terms or grant rights to original game
executables, assets or generated game code.

- ReXGlue SDK runtime: BSD-3-Clause at the exact
  [current pin f27e3ff9](https://github.com/NitroGear504-1/rexglue-sdk/tree/f27e3ff951d9df08d42bde6bab11c0b0845c989a),
  with Xenia notices in its LICENSE. The fork adds input and GPU timing support
  to upstream v0.16.1. Obtain the SDK separately and initialize all 20
  recursive dependencies at their pinned commits. Preserve upstream notices
  and BSD non-endorsement.
- The rebase adds `thirdparty/smol-v` (`6303e979`) and `thirdparty/zstd`
  (`916e8e70`). See their pinned sources for notices and license terms.
- Vulkan dependencies include `thirdparty/Vulkan-Headers` (`9fbc2a78`), Apache-2.0, copyright
  The Khronos Group Inc., and `thirdparty/VulkanMemoryAllocator`
  (`0f1a757d`), MIT, copyright Advanced Micro Devices, Inc. Both are used by
  the SDK's Vulkan backend. Retain their notices for any redistribution.
- ReXGlue code generation uses the GNU PowerPC disassembler; the upstream
  tool's GPL terms are distinct from the BSD runtime. The candidate install
  states this itself: the `rexglue` tool is distributed under GPL 2.0 or later
  and ships `rexglue-COPYING.txt` and `rexglue-NOTICE.txt`, while the SDK
  libraries and the runtime stay under the SDK license. The tool is a build
  input only and is not redistributed here. See the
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

## Local transformation boundary

The wrapper preparer consumes the installed user's locally generated title
source and separately fetched SDK source. SDK-derived command processor
and DXBC translation files are emitted only in local build output. Preserve
the pinned BSD-3-Clause and Xenia notices and applicable embedded DXBC/RSA
notices; nothing here relicenses those files. No original game shader blobs
or controller mapping database are tracked. Supply any controller mapping
dataset independently under its applicable terms. The replacement sources
identified in PROVENANCE.md remain outside this export and are not required by the standard build.
