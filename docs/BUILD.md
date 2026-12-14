# Permanent Windows development workspace

Use Windows x64, PowerShell 7.4+, Git, Ninja, CMake 3.25 or newer, Python 3, Visual Studio x64 C++ Build Tools and the Windows SDK, compatible x64 LLVM Clang 20 or newer with matching LLD, and the LunarG Vulkan SDK with glslc and Vulkan Memory Allocator (VMA). Either Visual Studio's bundled LLVM or a standalone LLVM installation can be used. Install the current official x64 Visual C++ Redistributable before setup. Preparation tools never elevate or install system prerequisites. Run the following commands from the repository root.

## Prerequisites

- x64 PowerShell 7.4+, Git, CMake 3.25+, Ninja, and Python 3 on PATH.
- Visual Studio x64 C++ Build Tools and the Windows SDK. These remain required when using standalone LLVM.
- Compatible x64 LLVM Clang 20 or newer, with matching `clang.exe`, `clang++.exe`, and `lld-link.exe`. Visual Studio's bundled LLVM or a standalone LLVM installation is supported.
- LunarG Vulkan SDK with `glslc` and AMD Vulkan Memory Allocator headers (the VMA component, `com.lunarg.vulkan.vma`).
- The current official x64 Visual C++ Redistributable.
- About 24 GiB free for an initial managed SDK/title build and internet access to the SDK fork, upstream v0.13.0 tag, and pinned dependencies.
- A complete supported Xbox 360 extraction outside the install and player-data directories. Select the extraction folder, not an XEX or ISO.

## LLVM compiler selection

The Windows setup scripts check compatible LLVM installations from Visual Studio, the standard standalone LLVM installation directory, and locations available on `PATH`. An older bundled compiler does not prevent selection of a compatible external installation.

For an explicit LLVM bin-directory override, set this before starting setup or preparation:

```powershell
$env:IRONMAN_LLVM_BIN = 'C:\Program Files\LLVM\bin'
```

The selected directory must contain compatible `clang.exe`, `clang++.exe`, and `lld-link.exe` binaries. Setup reports the selected LLVM directory and version. Visual Studio C++ libraries and the Windows SDK are still required. For RecompLauncher, the override must be present in the environment inherited by the launcher.

Existing CMake caches that use different compiler paths are rejected rather than silently reused. Use a fresh SDK build checkout when changing the SDK compiler, or `Build.ps1 -Clean` for a manual title rebuild.

Managed preparation can be retried without deleting the entire player-data directory. Cleanup is restricted to validated abandoned staging slots. Read-only files are handled automatically; files that remain locked by another process are left for a later retry. Close the application holding those files and retry. The cleanup checks also reject redirected directories and hard-linked files rather than risking unrelated data.

The managed SDK Git operations enable Git for Windows long-path support for those commands without changing the user's global Git configuration. This does not make every SDK build tool long-path-aware; keep workspace paths reasonably short if another tool reports a path-length problem.

## First-time setup

Place the exact SDK checkout under `.local/sdk`. For a fresh checkout:

```powershell
git -c core.longpaths=true clone https://github.com/NitroGear504-1/rexglue-sdk.git .local/sdk
git -c core.longpaths=true -C .local/sdk checkout --detach 64cf64ec7db94f1c0aa8b42944bd7565a4756c26
git -c core.longpaths=true -C .local/sdk fetch --no-tags https://github.com/rexglue/rexglue-sdk.git refs/tags/v0.13.0:refs/tags/v0.13.0
git -c core.longpaths=true -C .local/sdk submodule update --init --recursive
```

The upstream version tag must resolve to `c6a2915b67f2d62103a896cb5f8ff17c50dd185e`. The SDK version should be `0.13.0.6-dev.g64cf64ec`. Historical validation below used the source-equivalent predecessor. Keep the prior receipts with the SDK install and generated tree that produced them.

An existing checkout at the same pin can be reused outside this repository, as long as it is independent of any workspace you plan to rename. If copying a checkout, copy the Git repositories and submodule worktrees, not their build caches. `Setup.ps1` checks the SDK commit and all 18 recursive Git links and builds the Release install under that checkout's `out/install/win-amd64`.

Put the complete, user-supplied extracted game tree in `extracted_game/`, or configure a stable external location. Keep the original media and extraction intact. The generator validates the supported `Default.xex` SHA-256 before generating guest source. The launcher also requires the game's packages, movies and audio for runtime.

```powershell
./scripts/Setup.ps1
./scripts/Generate.ps1
./scripts/Build.ps1 -Clean
./scripts/Test-PartialHoverInput.ps1
./scripts/Test-CameraPlayerIdentity.ps1
```

The optional ignored `.local/development.psd1` can override these defaults:

```powershell
@{
    SdkSource = '.local/sdk'
    # PythonExecutable = 'path/to/python.exe' # if Python 3 is not on PATH
    GameRoot = 'extracted_game'
    # ControllerMappings = '.local/gamecontrollerdb.txt'
    UserRoot = 'runtime/user'
    CacheRoot = 'out/cache'
    CaptureRoot = 'captures'
}
```

Paths in this file may be absolute or relative to the workspace. Explicit `-SdkSource`, `-PythonExecutable`, `-GameRoot` and `-ControllerMappings` arguments, where supported, override their settings and are resolved from the current directory. Use ignored locations or paths outside the repo. If generating with an explicit `-SdkInstall`, it must be the Release install from the same SDK pin used for the build; its generator must match the install from the selected SDK checkout. If using `-GameRoot` for generation, use the same option for build and launch or set `GameRoot` in local settings. The optional controller mapping database must be obtained separately; provide it to each build via the setting or argument. A clean build without it stages no mapping database.

## Daily development and clean rebuilds

```powershell
./scripts/Build.ps1
./scripts/Launch.ps1 -ControlProfile PC
```

Build updates local wrappers, configures the existing Ninja tree, builds only changed targets, and verifies the staged SDK modules by hash. It writes `out/native-release/runtime/IronMan.exe`. Use `Build.ps1 -Clean` to discard that build tree and rebuild without old objects or CMake state. Clean does not remove guest source, the SDK, saves, captures, or pipeline caches. Re-run Setup when installing the SDK at a new location. If guest generation needs to be repeated, move `generated/default` out of the way, then run Generate and Build -Clean. Generate refuses to mix old and new generated units. The normal runtime uses the original guest functions and requires none of the private optimized replacements.

Preparation checks a local identity receipt produced by Generate against the supported XEX, pinned code generator, manifest, and generated source files. If an older generated tree has no receipt, move it aside and regenerate; do not copy a receipt between output trees. Run the source-only selector fixtures with `./tests/guest_selectors.ps1` (no game or SDK needed).

| Local path | Contents |
| --- | --- |
| `.local/sdk/` | Pinned SDK source, dependencies (18 recursive pins), build and install |
| `.local/` | Local paths and generated codegen manifest |
| `extracted_game/` | Original read-only runtime inputs |
| `generated/default/` | Locally generated guest source |
| `out/native-release/` | Ninja/CMake tree, wrappers, executable and runtime DLLs |
| `out/input02f-tests/` | Headless input check logs and trigger CSVs |
| `runtime/user/` | Campaign profile and saves |
| `out/cache/` | Runtime and pipeline caches |
| `captures/` | Launch logs, diagnostic files and isolated developer saves |

## Modernized SDK validation (SDK-01C)

The historical SDK-01C validation evaluated candidate commit `70519495`, based on upstream v0.13.0 plus the Iron Man fork's five ported units. These results describe that candidate at the time; they do not identify the current workspace pin. The active workspace pin is `64cf64ec7db94f1c0aa8b42944bd7565a4756c26`, as specified in "First-time setup" and `scripts/Local-Environment.ps1`. The runtime module inventory is now derived from the SDK install instead of a remembered list, so a module the candidate adds or drops is staged automatically; the product's own native Xenos bridge keeps the `rexgpu-xenos-null` module name and is never replaced by the SDK's null provider.

- Installed ReXGlue `0.13.0.6-dev.g70519495` after checking the exact commit and all 18 recursive pins.
- Regenerated the guest source with the candidate's generator: 216 files, the same 104 translation units and the same 28,892 guest routines as before. The emitter format is unchanged, so the selectors in `Guest-Selectors.ps1` needed no adjustment and still reject every malformed fixture.
- Compiled and linked `IronMan.exe` and both native renderer modules with no compiler warnings, and staged 18 SDK modules that match the install by hash.
- The generated guest code changed in exactly two places: the two memset routines use a 128-byte instead of a 32-byte granularity, and the function table moved to its own `REX_FUNCTION_TABLE_BASE` address. The product references neither address.

## Physical acceptance and diagnostics

```powershell
./scripts/Launch.ps1 -ListDeveloperMissions
./scripts/Launch.ps1 -ControlProfile PC -DeveloperMission FirstFlight
./scripts/Launch.ps1 -ControlProfile Legacy
./scripts/Launch.ps1 -ControlProfile PC -DeveloperMission FirstFlight -Capture -CameraProbe
```

Close the title between runs. Developer mission runs never open campaign saves. Without a mission selector or explicit title arguments, the launcher opens the game's main menu and uses the campaign profile. To boot directly into Escape for diagnostics, pass `-DeveloperMission Escape`. For timed startup smoke tests use `-TestSeconds 30 -Wait`; keep diagnostics off for ordinary gameplay. In FirstFlight, check ground aim, movement, boost, double-click hover, recenter and landing, Unibeam charge and release, and controller handoff. In Legacy, check controller-only input. In a campaign run check the Mark I to Mark II progression without F2. See [performance follow-up](PERFORMANCE.md) for later matched measurements. See the [alpha follow-up backlog](ALPHA-BACKLOG.md) for open graphics and input reports from the accepted launch path.

### SDK-01F-R1: Escape to Mission 2

During mission unload, the native camera replacement check could follow a cached player actor's stale manager address and fault while reading the manager type. The correction reads through bounded copies, validates the manager's backlink, and uses the existing no-identity path when the read or ownership check fails. It does not change the camera's rebind criteria.

Run `./scripts/Test-CameraPlayerIdentity.ps1` alongside the standalone input check. It verifies a live identity and rejects a wrong owner, decommitted pages, and a read that crosses into an unreadable page. It needs the Windows build environment but does not need game data or a built ReXGlue runtime. Separately, the maintainer played Escape into controllable Mission 2 with the PC profile, confirmed native mouse camera, movement and flight, and exited normally. This does not establish physical-controller or full-campaign compatibility.

## PUBLIC-01B.5 validation

This section records the PUBLIC-01B.5 milestone as it was run, against the SDK pin and the submodule count that were current **at that time**. The active pin is specified in "First-time setup" and `scripts/Local-Environment.ps1`. The older pin and submodule count recorded below are historical.

- Installed ReXGlue `ab174322` from the local SDK checkout after checking all 16 recursive pins. Verified all 227 extracted game files against the preserved originals; an unsupported executable revision was rejected.
- Generated 104 guest translation units and compiled and linked `IronMan.exe` and both native renderer modules from a build tree with no previous objects. The subsequent scripted build reported no work to do and verified all 18 staged SDK DLLs against the local install.
- Passed the SDK `PadState` ABI checks, 5,816 input assertions across ten cases, and trigger CSV merge checks. Timed Legacy/Escape and PC/FirstFlight runs started and exited cleanly with isolated saves. The PC run produced eight renderer frames and eleven camera CSVs.
- Checked 17 active configuration and build-graph files, including both CMake caches and the launch configuration: no old workspace path. Private inputs, generated code, binaries, local configuration and diagnostics remained ignored; the 63-file source allowlist passed.

The earlier physical acceptance applies to the independently built original-function reference. The new workspace passed automated smoke tests; those tests did not repeat physical gameplay or measure performance.

## Archive and publication

Keep the private workspace and optimized runtime as historical references. Their historical CMake caches, Ninja files and IDE presets may embed the old absolute paths. The migration inventory found 18 such CMake caches: two title boot/playtest caches, two standalone renderer caches, eight numbered renderer build caches, three private validation title caches, and three SDK caches (two main and one private). After an archive rename, reconfigure from a fresh build tree rather than reusing those caches; confirm any old launch shortcuts and private scripts before running them. Do not repoint the active workspace to the archived SDK, extracted files or runtime.

Before publication, approve ownership and select a project license, finalize file-level redistribution review and third-party notices, and repeat the source-only allowlist check. No asset, generated guest source, binary, personal configuration or capture is part of the export. Private optimization sources remain excluded; they would need a separate rights review before any redistribution.

## RecompLauncher preparation (RL-01)

For the launcher entry point, persistent data layout, and the prebuilt SDK option for a local developer test, see [Launcher preparation](LAUNCHER.md). The development commands above remain supported and do not use the launcher profile or its prepared builds.