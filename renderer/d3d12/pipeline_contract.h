// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once
// Bump when native PSO construction, root bindings, or generated native GS/PS
// semantics change. CMake also fingerprints guest shader translation and draw
// capture. Logging-only edits no longer invalidate every warmed pipeline.
inline constexpr unsigned NativePipelineContract = 5;
// v5: native GS bytecode rewritten (point sprite and rectangle expansion).
// native_d3d12.cpp is not part of the cache fingerprint, so warmed pipelines
// built from the previous host GS must not be reused.
// v4: restore guest opaque copy state; remove broad HUD-alpha inference.
// v3: guarded straight-alpha HUD fallback (included in the PSO key).
// v2: Stage 5 color passthrough; alpha-channel factor mapping; SDK quad
// diagonal.
