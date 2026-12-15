# Build and prepare on Windows x64

This alpha runs on a compatible D3D12 GPU/driver. The tested build used
Visual Studio 2026 Clang/LLD and the Windows SDK. Install the tools and
the current official x64 Visual C++ Redistributable before setup. A
preparation tool never elevates or installs system prerequisites.

## Prerequisites

- x64 PowerShell 7.4+, Git, CMake 3.25+, Ninja, and Python 3 on PATH.
- Visual Studio C++ Build Tools and the Windows SDK.
- Compatible x64 LLVM Clang 20 or newer with matching LLD.
  Either Visual Studio's bundled LLVM or a standalone LLVM installation
  can be used.
- LunarG Vulkan SDK with `glslc` and AMD Vulkan Memory Allocator
  headers (the VMA component, `com.lunarg.vulkan.vma`). The SDK's `Bin`
  directory must contain `glslc.exe`; select the VMA component in the
  LunarG installer.
- About 24 GiB free for the first managed build and internet access to
  the SDK fork, the upstream v0.13.0 tag, and pinned dependencies.
- A complete extracted Xbox 360 game folder; see [Game folder](#game-folder).

### First-time Set Up vs normal Play

Set Up is a one-time preparation step. It validates the extracted game,
fetches and builds the pinned SDK and runtime, and needs the full
toolchain above. Normal Play launches the prepared runtime and does not
run preparation or download tools.

If you install or change Vulkan SDK components, completely close and
reopen RecompLauncher before retrying Set Up so the new environment is
inherited. See [Troubleshooting Vulkan detection](#troubleshooting-vulkan-detection).

## LLVM compiler selection

Setup checks the Visual Studio LLVM installation, the standard standalone
LLVM installation directory, and LLVM installations available on PATH.
An incompatible bundled compiler does not prevent selection of a
compatible external installation.

For manual setup, an explicit LLVM bin-directory override is supported:

```powershell
$env:IRONMAN_LLVM_BIN = 'C:\Program Files\LLVM\bin'
```

Set this before starting preparation. The directory must contain compatible
clang.exe, clang++.exe and lld-link.exe binaries. For RecompLauncher,
the variable must be present in the environment inherited by the launcher.

Setup reports the selected LLVM directory and version. Visual Studio
C++ libraries and the Windows SDK are still required.

Existing CMake caches using different compiler paths are rejected rather
than silently reused. Use a fresh SDK build checkout for a compiler change,
or Build.ps1 -Clean for a manual title rebuild.

Failed preparation can be retried without deleting the entire data
directory. Read-only files in validated abandoned staging slots are
handled automatically. Files that remain locked are left for a later
cleanup attempt. Close the application holding those files and retry.

## Game folder

Set Up needs the complete extracted game folder, not the ISO and not a
single file.

1. Extract your own lawfully obtained ISO to a local folder.
2. Select that extracted folder in Set Up.
3. The folder must directly contain `Default.xex` together with the
   original packages, movies (`.sfd`) and audio (`.fsb`/`.fev`) files.

Selecting the ISO itself, only `Default.xex`, or an incomplete folder
fails validation. The correct folder has `Default.xex` at its top level,
not inside an extra nested directory. Keep the extraction outside the
install and player-data directories. Setup checks the exact XEX and
required file inventory, then verifies the copied bytes.

## Troubleshooting Vulkan detection

During first-time Set Up, the script looks for a complete Vulkan SDK in
this order:

1. `VULKAN_SDK` in the current user environment.
2. `VULKAN_SDK` in the machine environment.
3. `VULKAN_SDK` in the current process environment.
4. Installations under `C:\VulkanSDK`, newest first.

A complete SDK root must contain all of:

- `Include\vulkan\vulkan.h`
- `Lib\vulkan-1.lib`
- `Bin\glslc.exe`

The selected root must also contain the VMA header
`Include\vma\vk_mem_alloc.h`. VMA failure is reported separately from a
missing core Vulkan SDK. If the SDK was installed without the
`com.lunarg.vulkan.vma` component, modify the installation and add it.

If detection reports no complete SDK, Set Up lists each candidate root
that was checked and which files were missing. Correct the installation
and retry. After installing or changing SDK components, completely close
and reopen RecompLauncher so the updated environment variables are
inherited.

## RecompLauncher and manual use

In RecompLauncher, after approved listing, use Set Up and select your
extraction. To test locally, enable Developer tools and add the unpacked
folder as a local build. The [launcher details](LAUNCHER.md) describe the
validated version and limits. Setup is an explicit action; a normal
Play launches the prepared result and does not download tools.

Otherwise unpack the ZIP and run from its root in x64 PowerShell.
Set these shell variables to absolute local drive paths before use:

```powershell
# $game: complete compatible game extraction
# $data: disposable or existing player data, separate from the game
./IronManRecomp.cmd --prepare "--game=$game" "--data=$data"
./IronManRecomp.cmd --play "--data=$data"
```

The data folder can be exactly `<install>/recompdata` or separate from
the install. Use ordinary local paths without traversal, junctions,
symlinks, mapped or substituted drives. Use a short install path if
SDK tools hit path-length limits. Setup reports input/dependency errors
and progress. Correct the cause and run Prepare again; it verifies the
result and recovers incomplete staging without deleting saves. Logs are
under the chosen data folder. When updating manually, never extract a
package over your game extraction; keep player data separate or back
it up first.

## SDK identity

The managed route retrieves and verifies ReXGlue
`64cf64ec7db94f1c0aa8b42944bd7565a4756c26` and the required v0.13.0 tag
and recursive pins. If you have already built and installed that exact
SDK checkout, the optional developer path is:

```powershell
# $sdk: absolute path to the verified prebuilt checkout, not an SDK DLL folder
./scripts/Play.ps1 -Prepare -GameRoot $game -DataRoot $data -SdkSource $sdk
./scripts/Play.ps1 -DataRoot $data
```

Use the same provider and options for repeat preparation. This override
does not bypass version, content, input or runtime verification. The
default RecompLauncher route uses its managed SDK instead. No SDK,
compiler, proprietary binary or player input is distributed.
