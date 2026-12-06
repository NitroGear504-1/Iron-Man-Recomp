# Local build preparation

Use Windows x64, PowerShell 7, Git, CMake 3.25 or later, Ninja, Visual Studio
x64 C++ tools with Clang and Windows SDK, and a Vulkan SDK with glslc and VMA
for the pinned ReXGlue SDK. Start in an x64 developer shell; do not use the
old private machine's CMake presets.

1. Obtain the exact SDK source and recursively check out the pins described in
   THIRD-PARTY.md. In that separate checkout, configure using its win-amd64
   preset and build the Release install target. Supply the resulting install
   directory explicitly. No legacy patch or prepopulated dist is needed by
   the local generation entry point.
2. Point the generation script at an existing, lawfully obtained local game
   directory. It checks the supported executable hash, then invokes codegen
   without copying the input. Keep locally generated files out of Git.

   ```powershell
   ./scripts/Generate-Local.ps1 -GameRoot <local-game-directory> -SdkInstall <pinned-sdk-install>
   ```

3. For the baseline host integration only, configure iron_man with Ninja
   Multi-Config and clang++, setting CMAKE_PREFIX_PATH to the SDK install.
   Build ironman_recomp in Release. Use a new build directory beneath out/.
   This baseline is separate from the custom D3D12 Stage 8 runtime.

Stage 8 is blocked in this export. Its internal builder extracts and
annotates generated guest routines, links a separately generated guest object
library, stages a populated dist payload and relies on private provenance
decisions for guest replacements and renderer integration. These pieces are
withheld as a group: no workarounds or behavior changes are implied. The
candidate does not claim a self-contained Stage 8 or PC startup path.

XenonRecomp is not linked by the baseline host or Stage 8; the historical
renderer workspace uses it for developer reference checks. It is omitted
from the candidate. See the private review for actual validation results.
