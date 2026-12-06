# Stage 8 local build preparation

This is the original Stage 8 integration, with local compilation replacing
cached guest objects and SDK install output replacing the private dist payload.
It is not a standalone release recipe until the eight missing replacement
sources listed in PROVENANCE.md are cleared. Do not download unreviewed copies
or use compiled game objects as a substitute.

1. Use Windows x64, PowerShell 7, Git, CMake 3.25+, Ninja, the x64 Visual Studio
   Clang and Windows SDK, and Vulkan SDK including VMA/glslc. The supplied
   Enter-Environment.ps1 discovers the Visual Studio C++ tools and Vulkan
   SDK; use it in the child build shell to avoid changing other workflows.
2. Fetch the external SDK fork at the exact SHA in THIRD-PARTY.md and check
   out its recursive pins. In that separate SDK workspace, configure the
   win-amd64 preset and build the Release install target. Do not apply the
   private project's legacy patches or reuse a dist directory.
3. Run local generation, then prepare wrappers and shaders:

   ```powershell
   ./scripts/Generate-Local.ps1 -GameRoot <local-game-directory> -SdkInstall <sdk-install>
   ./native_renderer_recomp/scripts/Prepare-Stage8.ps1 -SdkSource <sdk-checkout>
   ```

   The game input stays in place. Missing or unsupported Default.xex
   fails before code generation. The wrapper preparer reads that local
   codegen output and the pinned SDK checkout; it writes all transformed
   bodies beneath native_renderer_recomp/out.
4. Point the environment variables IRONMAN_LOCAL_SDK_SOURCE and
   IRONMAN_LOCAL_REPLACEMENT_SOURCE at the exact SDK checkout and a directory
   of locally authorized replacement source files. Open the Stage 8 CMake
   project in VS Code, select the stage8-local configure/build presets and
   build ironman_native_stage8. An empty output directory works with the
   generation/preparation steps above; no prior game object library is read.
5. Run Stage-LocalRuntime.ps1 with -SdkSource to stage and verify the installed
   modules. Supply -ControllerMappings only with a locally authorized
   controller mapping file. This is local runtime setup, not binary packaging.
6. If the build links, test the same isolated FirstFlight route first with
   -ControlProfile PC and then -ControlProfile Legacy using Start-Stage8.ps1.
   Pass -GameRoot and -DeveloperMission FirstFlight. Check that the profile
   is reported at boot, then test controller priority, mouse look, hover,
   flight, boost and return handling. Compare frame times and behavior on
   equivalent repeated routes; a successful launch is not gameplay parity.

XenonRecomp is not linked by the Stage 8 or baseline target. It is only
needed by historical developer reference checks and is omitted.
