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

The eight withheld sources are an explicit CMake input. They cannot be
reconstructed by ReXGlue codegen; they are project replacements separate
from the original guest bodies. No stub or fallback build is substituted.
A developer who already has those sources lawfully can validate the local
integration, but a contributor with only the candidate, SDK and game
input cannot reproduce the accepted Stage 8 build yet.
