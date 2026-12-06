#pragma once
// Bump when native PSO construction, root bindings, or generated native GS/PS
// semantics change. CMake also fingerprints guest shader translation and draw
// capture. Logging-only edits no longer invalidate every warmed pipeline.
inline constexpr unsigned NativePipelineContract = 4;
// v4: restore guest opaque copy state; remove broad HUD-alpha inference.
// v3: guarded straight-alpha HUD fallback (included in the PSO key).
// v2: Stage 5 color passthrough; alpha-channel factor mapping; SDK quad
// diagonal.
