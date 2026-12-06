# Local build preparation

Use Windows x64, PowerShell 7, Git, Ninja, CMake 3.25+ (preset support
required), Visual Studio x64 C++ tools with Clang and the Windows SDK, and
the Vulkan SDK with glslc and VMA. Build inside a disposable checkout if
you want the review tree to remain free of local outputs.

1. Clone the SDK fork listed in [third-party terms](THIRD-PARTY.md), check out
   the exact pin, and initialize its recursive submodules.
2. Install the pinned SDK, generate the guest code from your own supported
   game input, then build and launch:

   ```powershell
   ./scripts/Setup.ps1 -SdkSource $sdk
   ./scripts/Generate.ps1 -GameRoot $game -SdkInstall "$sdk/out/install/win-amd64"
   ./scripts/Build.ps1 -SdkSource $sdk -LocalReplacementSource $replacements
   ./scripts/Launch.ps1 -GameRoot $game -ControlProfile PC -DeveloperMission FirstFlight
   ```

   Setup installs the exact SDK from source. Generate rejects missing or
   unsupported Default.xex before producing output. Build prepares local
   wrappers, compiles local guest units and stages the fresh SDK DLLs beside
   IronMan.exe in out/native-release/runtime. It does not read a private
   build or a prepopulated dist directory. Optionally pass
   -ControllerMappings with a locally authorized controller database.
3. The eight replacement sources in [the provenance review](PROVENANCE.md)
   are required and are not redistributed. Only use locally authorized
   files at that boundary. The candidate remains incomplete for contributors
   who lack those inputs; codegen cannot recreate them.
4. Use -ListDeveloperMissions to list the original developer mission
   selections. Omit PC or use -ControlProfile Legacy for controller input.
   Use -CameraProbe for diagnostic CSVs and -Telemetry without a timer
   for the optional manual trace. No developer output is tracked.

## Physical acceptance

Repeat the same FirstFlight route in the accepted private build and this
build, with matching resolution, settings, SDK pin and diagnostics off.
Check ground aim and movement, sustained boost, double-click hover, flight
recenter and landing, Unibeam buildup/full charge/release and a contextual
return. Repeat controller handoff in PC and controller-only in Legacy.
Repeat the accepted Mark I to Mark II progression without F2. Compare
frame-time median and p95 in matched ordinary and charging windows after
warming each cache. Startup timing is not a gameplay performance result.
