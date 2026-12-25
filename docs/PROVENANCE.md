# Stage 8 source provenance review

This is an engineering classification for a local review candidate, not an
ownership certification or distribution license. The export manifest lists
the exact baseline blobs copied unchanged. Build-script and preset adaptations
are separately listed. No guest-derived outputs are in the Git tree.

| Files or sections | Classification and treatment |
| --- | --- |
| native_d3d12.cpp | Host renderer: D3D12 resource management, queue/fence choreography, draws, blending and presentation. The in-source HLSL constructs host geometry, texture untile/conversions and presentation; these are text compiled by the host, not bundled guest shaders. Layout/format constants, resource keys, hook IDs and observed state signatures describe title behavior; do not treat those as licensed original assets. Keep SDK headers and translator implementation external. |
| guest_driver.cpp, bridge.h | Host adapter and ABI/data contracts. Translates packets/resources and calls the pinned SDK shader translator on local inputs. No pre-translated title shader payload included. SDK types and algorithms reached through the SDK retain their original terms. |
| async_trace.h, gpu_draw.h, gpu_texture_upload.h, gpu_wait.h, pipeline_cache.h, pipeline_contract.h, pso_workers.h, texture_heaps.h, video_memory.h | Host scheduling, diagnostics, cache/worker/resource code. Embedded values describe GPU resource layout or host scheduling; no opaque blobs shipped. |
| guest_gpu_wait.cpp, loading_pacer.h, tick_clock.h, simulation_trace.h | Host hooks, timing, local scheduling and observation against the existing ABI. Guest instruction bodies are not checked in. |
| guest_probe.h, guest_profile_redirects.cpp, guest_registration_probe.cpp, manual_telemetry.h, validation_input.cpp, Watch-Stage8Telemetry.ps1 | Host instrumentation, dispatch wrappers, input tests and sampling. No telemetry, saves or trace records shipped. |
| hook_catalog.json, developer-missions.psd1, package/IronMan-native.json, keyboard-mouse-profile.psd1, native-pc-profile.psd1 | Declarative I/O and runtime options, hook addresses, mission identifiers and control bindings. Not a dump of game configuration/assets. |
| Prepare-Stage8.ps1: title wrappers | Host transformation tooling with narrow generated-code anchors. It finds routine definitions in local codegen output, checks expected anchors and adds host timing/control calls. Full extracted/relabelled bodies, including the loader, strings, assets, GPU wait, scene/entity and physics profiler paths, exist only in local output. Unit numbering is discovered by symbol. |
| Prepare-Stage8.ps1: command processor and DXBC | Local transforms of the separately fetched BSD SDK sources. These derivatives are built locally and not copied into Git; retain source headers and SDK/Xenia and covered embedded notices. Raw game shaders are generated/read locally. |
| CMakeLists.txt, CMakePresets.json, Start-Stage8.ps1, Stage-LocalRuntime.ps1, Enter-Environment.ps1 | Host build and launch tooling. Direct local compilation replaces imported baseline objects; installed SDK payload replaces dist. No absolute private checkout path in tracked config. |
| guest_aabb_update.cpp, guest_broadphase.cpp, guest_endpoints.cpp, guest_node_indices.cpp, guest_overlap_bits.cpp | **Withheld:** native replacements for original guest physics routines. Their original-call wrappers and timing counters are ordinary host glue, but the inner endpoint/index/overlap/AABB logic implements guest layout and algorithm behavior from reverse engineering. Need source-level provenance clearance, not mere renaming or formatting. |
| guest_asset_decode.cpp, guest_sorted_map.cpp, guest_memory.cpp | **Withheld:** replacements for the title LZF decoding, sorted map and CRT memory boundaries. The functional concepts are generic, but exact guest compatibility/error-path behavior and provenance must be reviewed before including these implementations. |
| nvml_sampler.ps1, package/Run-IronMan.ps1, staged READMEs and audit notes | Nonessential developer/packaging materials; not required by the compile/link pipeline. |
| Generated guest units, objects, wrappers, SDK payload, controller DB | Local inputs or outputs, untracked. Controller mappings can be supplied independently for validation; the local dataset is not cleared for redistribution here. |

The eight withheld sources are not build inputs. Codegen generates the
original functions, not the private replacements. The standard build
does not link those overrides or insert substitute implementations.
## Replacement origin check

Git attributes both the original fast-path commit 2673343 and the later
source split 6aab678 to the project account. Commit authorship is evidence
of integration, not evidence of independent authorship of every routine.
The eight files have no file-level license grant identifying their origin.
Their host wrappers call or verify against local original guest functions;
the inner replacements are C++ source, not codegen outputs. None has an
identified third-party license covering the implementation as shipped.

| Withheld file | Earliest located path history | Relationship to guest | Classification |
| --- | --- | --- | --- |
| guest_aabb_update.cpp | 6aab678 | Endpoint crossing order, dirty indices and guest broadphase layout; 82597878 and 824BCD88 boundaries | Unresolved |
| guest_asset_decode.cpp | 6aab678 | Title LZF byte stream with original-compatible rejection/aliasing; 82279748 | Unresolved |
| guest_broadphase.cpp | 2673343 | Guest pair ordering and phantom updates; 82599710 and 824BCD88 | Unresolved |
| guest_endpoints.cpp | 2673343 | Guest 16-bit endpoint indices; 82595C38 | Unresolved |
| guest_memory.cpp | 2673343 | Host memory operations with original forward-copy and special cases; 82606E20 and 826074A0 | Unresolved |
| guest_node_indices.cpp | 2673343 | SIMD lane shuffling and guest node index layout; 82594C40 | Unresolved |
| guest_overlap_bits.cpp | 2673343 | Guest overlap bit update semantics; 82595418 | Unresolved |
| guest_sorted_map.cpp | 6aab678 | Comparison and update semantics of the original sorted lookup; 82274138 and 822740B0 | Unresolved |

Calling the locally generated originals would avoid including replacement
source, but has not been verified equivalent for timing or performance.
The standard runtime now retains the original calls. Generic CRT, compression or collision
libraries are not proven drop-in equivalents for these call boundaries.

The existing controller database identifies SDL_GameControllerDB as its
source. Its [upstream license](https://github.com/mdqinc/SDL_GameControllerDB/blob/master/LICENSE)
is zlib: retain the license notice, credit the actual origin and mark
modifications if redistributing. The local copy's exact revision and
modification status are not established, so it remains an optional local
input, not a vendored database.

## Original-function dispatch review

The names in this table are guest entry points. Each is defined once by
local codegen and appears in the generated registration table. None is
redefined by the host integration. Removing the override translation
units lets the existing generated entry point and indirect registration
resolve to the original body. No forwarding hook, host signature
adapter, extra invocation or argument conversion is introduced: the same
PPC context and guest memory flow through the original codegen ABI,
including return registers, guest writes and original error/overlap paths.

| Removed private unit | Locally generated entry points | Dispatch detail |
| --- | --- | --- |
| AABB update | 82597878 | Guest update and downstream callbacks remain original. Manual telemetry can observe call timing. |
| Asset decode | 82279748 | Original stream/error behavior; the local asset-constructor wrapper still calls it normally. |
| Broadphase | 82599710 | Original pair and phantom work. World broadphase instrumentation is a separate entry at 8259B5D0; it selects the original world body or its locally prepared instrumented body once. |
| Endpoints | 82595C38 | Original endpoint update; no replacement layout or index conversion. |
| Memory | 82606E20, 826074A0 | Original guest routines keep their copy and memory semantics; hook-catalog references are observations, not definitions. |
| Node indices | 82594C40 | Original guest indexing, without native SIMD override. |
| Overlap bits | 82595418 | Original guest mutation. |
| Sorted map | 82274138, 822740B0 | Both original lookup/update entries remain; no partial override. |

The optimized private checkout is an engineering baseline only. Original
dispatch does not establish timing parity with those optimizations. The
optional controller mapping file remains local; no unverified revision
has been selected for redistribution.
## Guest preparation selectors (PUBLIC-01B.10A)

The [selector implementation](../scripts/Guest-Selectors.ps1) replaces the
G1–G3 literal anchors from the PUBLIC-01B.8 targeted evidence and PUBLIC-01B.9
work plan. It retains only the site PCs, routine IDs, and operand and edge
constraints needed to validate the supported game revision. The pinned
ReXGlue emitter supplies the disassembly comments, local labels and emitted
call-link PCs. See ReXGlue `70519495`, `src/codegen/function_graph.cpp`
(`FunctionNode` code emission) and `src/codegen/builder/context.cpp`
(`BuilderContext::ConsumeNext`). The modernized emitter keeps this format
byte for byte, so the selectors run against it unchanged. Comments still delimit consumed instructions;
labels and emitted call links check their PC associations.

- G1 selects the deadline addition and the callback back edge after cursor
  commit and the success gate. It wraps the existing budget operand and
  uses the original fall-through destination for expiry.
- G2 selects the post-frame resume point, loop entry and both existing
  success assignments. It retains the original exit and stack setup.
- G3 inserts the existing poll only on the taken fence-wait back edge.

Only the user's local generation produces the bodies and wrappers. The
implementation was written against the pinned emitter format and the
established integration behavior; it was compared with the accepted wrapper
output, not developed as a clean-room replacement. No SDK implementation was
ported by this change. The SDK's BSD-3-Clause notices and existing ReXGlue/Xenia
credits still apply to the adapted SDK portions identified in
[THIRD-PARTY.md](THIRD-PARTY.md); the preparer's SDK adaptations are unchanged.
The maintainer still needs to confirm ownership and grant authority for the
retained project code and selectors, and the rights basis for the title
metadata, any unresolved regions, local derivatives, and any proposed public
history that still contains the prior expressions. This change grants no
license and does not clear publication.

## Renderer leaf remediations (PUBLIC-01B.10B)

The packing change uses the pinned ReXGlue `70519495`
`Shader::ConstantRegisterMap` contract
(`src/gpu/xenos/pipeline/shader/shader.h`) and the Xenos shader register
banks (`include/rex/xenos/register.h`). Similar sparse traversal in the
SDK and Xenia did not establish the prior loop's origin. The
[replacement](../renderer/d3d12/shader_constants.h) copies contiguous runs
of selected registers as raw bytes, in ascending stage-local order. It
preserves the minimum float4 staging size and does not replace the adjacent
BSD-attributed system-state assembly or change the upload ABI. The
[fixture](../tests/shader_constants.cpp) uses independent per-register
expectations. This work was developed with access to the baseline for
behavioral comparison; it does not grant a license or resolve rights in
retained project code, prior expressions in history, or local derivatives.

Typed resolve is an integer translation between two half-open rectangles.
The output pixel is the dispatch coordinate plus destination origin; the
input pixel is that position displaced by source origin minus destination
origin. Mip zero is read using [HLSL Texture2D.Load][hlsl-load]; the scalar
depth or four-component color value is scaled by the existing exposure
before a typed UAV store. The [dispatch ID][hlsl-dispatch] and
[RWTexture2D][hlsl-rwtexture] contracts specify the shader interfaces. The
SDK downscale shader is not a source for this implementation. The host
continues to choose the typed or direct-copy path, order clears and resolves,
and apply the same resource states and view formats.

[hlsl-load]: https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx-graphics-hlsl-to-load
[hlsl-dispatch]: https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/sv-dispatchthreadid
[hlsl-rwtexture]: https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/sm5-object-rwtexture2d

Presentation derives clip positions from the first three corners of a
double-span quad using [HLSL system-value semantics][hlsl-semantics].
The pixel stage truncates the viewport pixel center to its integer mip-zero
texel. The preserved transfer is per channel: clamp negative input to zero,
raise it to the lift parameter, divide by one plus that result times roll,
multiply by exposure, then saturate. Alpha is clamped below zero and goes
directly to the existing UNORM target. This is the observed transfer
specification, not an upstream license for the previous shader body.

[hlsl-semantics]: https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx-graphics-hlsl-semantics

Rectangle expansion uses the documented [geometry shader stage][d3d-gs]
triangle input and triangle-strip output. The local compatibility contract
chooses the opposite corner by squared projected edge length with the fixed
1280:720 weighting and tie priority 2, 1, 0. The remaining corner is extended
in homogeneous clip space and independently in all sixteen varying vectors
by summing the adjacent corners before subtracting the opposite corner.
The strip retains the original winding and interpolation semantics.

Point sprites use the same [geometry shader stage][d3d-gs] point input and
triangle-strip output. The half extent is the guest diameter (the system
constant point diameter, or the explicit per-point size) scaled by the
screen-diameter-to-NDC radius factor and by the center's W, so the sprite keeps
a fixed size in screen pixels after the perspective divide. The four corners
are emitted in the original strip order from fixed clip-space directions, the
sprite texture coordinate is derived from those same directions so the original
top-left orientation is preserved, and the sixteen varyings plus Z and W are
copied from the input point unchanged. The rewrite was compared against the
frozen baseline geometry shader with paired stream-out and rasterization
captures: the emitted positions, varyings, corner texture coordinates and the
covered pixels matched for the default and explicit size variants. This work
was developed with access to the baseline for behavioral comparison; it grants
no license and does not clear the retained project code, prior expressions in
history, or local derivatives.

The native pipeline contract was raised to 5 because the host geometry shader
bytecode is not part of the pipeline cache fingerprint. The cache namespace
changes with the contract, so pipelines warmed from the previous host geometry
shader are not reused. Cached entries from earlier namespaces are left on disk
and are ignored by the current build.

[d3d-gs]: https://learn.microsoft.com/en-us/windows/win32/direct3d11/geometry-shader-stage

Texture upload keeps one dispatch per layer and the existing buffer contract.
A thread owns four texels when the guest format stores one byte per texel and
writes them as one 32-bit word, and owns one compressed block otherwise. The
byte-order mapping is written from the four Xenos endian modes: none,
8-in-16, 8-in-32 and 16-in-32 each name the source byte lane that lands on a
destination byte lane inside a 32-bit word. The format conversions are written
from the channel widths: 1_5_5_5 uses three 5-bit color channels and one alpha
bit, 4_4_4_4 uses four 4-bit channels, and DXT3A holds sixteen 4-bit alpha
values in row-major order inside a 4x4 block; the remaining formats copy the
block unchanged. A block whose source range exceeds the source size writes one
zero word, and texels past the end of a row stay zero. The tiled addressing
helper is the confirmed BSD-3-Clause adaptation of
`rex::xenos::GetTiledOffset2D` and is retained unchanged, as are the
linear or tiled selection, the layer base, the pitch and the origin offsets.
No readback and no CPU fallback was added, and the compute pipeline is not
stored in the graphics pipeline cache, so the native pipeline contract is
unchanged. The replacement was compared against the frozen baseline shader
and against independently computed CPU vectors for all four endian modes,
tiled and linear addressing, an odd pitch, two layers, block and row
boundaries, the last partial group, short sources, 1_5_5_5, 4_4_4_4 and
DXT3A; the bytes matched exactly and the sentinels outside the valid output
were unchanged. This work was developed with access to the baseline for
behavioral comparison; it grants no license and does not clear the retained
project code, prior expressions in history, or local derivatives.



The export manifest listed the pipeline contract header and the texture upload
header as unchanged copies of the baseline snapshot. Both files were rewritten
in this round, so they are now listed with the other rewritten export files;
their previous snapshot blobs remain in the repository history.

## Modernized SDK adaptation (SDK-01C)

The SDK pin moved from the fork base `ab174322` to the modernized candidate
`70519495`, which is upstream v0.13.0 plus the Iron Man fork's five ported units
across six commits. The upstream `LICENSE` is byte-identical between the two pins; the SDK libraries
and the runtime stay under it. The `rexglue` code generator is a separate
build input under GPL 2.0 or later, as the candidate install states in
`rexglue-NOTICE.txt`, and is not redistributed here. See
[THIRD-PARTY.md](THIRD-PARTY.md) for the two dependencies the pin adds.

The project-side changes are limited to what the new upstream contracts
require:

| Area | Original behaviour | Adapted behaviour | Reason |
| --- | --- | --- | --- |
| Xenos wait hooks | `PrepareForWait()` and `ReturnFromWait()` without arguments, called by the SDK only around a long `WAIT_REG_MEM` poll | the same two overrides with upstream's `(bool is_memory, u32 address, u32 attempt)` signature, forwarding every argument to the base class | upstream v0.13.0 changed the internal base class; the old overrides no longer override anything and do not compile |
| The memory-wait case | the old contract could not express a memory poll, so the capture path never saw one | no extra action: the polled guest dword is published by the native renderer through the normal resource and write-watch path, and the SDK's poll loop re-reads guest memory on every back-off, so the value converges on its own | upstream offers the hook so a backend with deferred submission can commit and converge the polled dword; this frontend has no deferred command buffer to flush, and flushing one would change the frame the capture records |
| Host idle bracket | `IronManCpuWait(true/false)` bracketed the long polls and the command ring stall | unchanged; the SDK now also reports the short spin polls, so the bracket covers them too | the bracket measures the time the command processor spends blocked in a GPU wait; the reported quantity keeps its meaning and becomes more complete |
| SDK revision guard | the exact commit and 16 recursive pins | the exact commit and 18 recursive pins, each verified at its recorded commit | the pin moves to upstream v0.13.0, which adds two gitlinks |
| Runtime module list | 18 module names written out in the staging script | the inventory is derived from the SDK install; the product's own `rexgpu-xenos-null` bridge and the Tracy profiler client are excluded by name and reason | a module the candidate adds or drops is staged automatically; the product's own bridge keeps that module name and must not be replaced by the SDK's null provider |
| Staging integrity | each staged module was hash-checked after copying | the same check, plus every SDK-named module already in the runtime must match the install, so a module from an older SDK cannot survive a pin move | the pin move invalidates every staged module |
| Code generator revision | the tool's `--version` printed one line | the tool prints its licence notice under the version line, so the revision is read from the first line | the candidate tool is GPL 2.0 or later and states so on every run |
| Generated guest source | produced by the v0.11.0-era generator | regenerated with the candidate's generator: the same 104 units and the same 28,892 routines, 28,890 of them byte-identical | the codegen changed since the merge base; the old sources are stale by construction |

The two guest routines that changed are the title's own memset
implementations, whose granularity moved from 32 to 128 bytes. The generated
precompiled header gained a dedicated `REX_FUNCTION_TABLE_BASE` for the
recompiled function table, and the generated init descriptor passes it. The
project references neither the image base nor the function table, so no
product source follows from those two changes.

The guest preparation selectors were written against the pinned emitter's
format. The modernized emitter keeps that format byte for byte: the same
routine prologue, the same `loc_` labels, the same disassembly comments and
the same emitted call links. The selectors therefore needed no change, and
their rejection fixtures still reject every malformed input. No selector
constraint was relaxed.

The export manifest records the move in two places. The `developmentMilestone`
block still describes the PUBLIC-01B.5 milestone as it was validated, against
the `ab174322` pin and its sixteen recursive pins. A new top-level `currentSdk`
block states the pin in force for this adaptation, the candidate's version
string, the eighteen recursive pins, the integration branch and the validation
totals, so the current pin is never read out of a historical record. The
manifest's per-file `sourceBlob` entries were re-verified against the working
tree after every file changed.

