#pragma once
// Bump when native PSO construction, root bindings, or generated native GS/PS
// semantics change. CMake also fingerprints guest shader translation and draw
// capture. Logging-only edits no longer invalidate every warmed pipeline.
inline constexpr unsigned NativePipelineContract = 6;
// v6: stored by what a pipeline is, see pipeline_cache.h.
// v5: native GS bytecode rewritten (point sprite and rectangle expansion).
// native_d3d12.cpp is not part of the cache fingerprint, so warmed pipelines
// built from the previous host GS must not be reused.
// v4: restore guest opaque copy state; remove broad HUD-alpha inference.
// v3: guarded straight-alpha HUD fallback (included in the PSO key).
// v2: Stage 5 color passthrough; alpha-channel factor mapping; SDK quad
// diagonal.
