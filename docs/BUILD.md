# Install and play on Windows x64

This source package builds the game locally. It contains no SDK, game files,
generated guest source, runtime DLLs or executable. Keep each release in a
separate writable folder and keep your complete Xbox 360 game extraction
outside the build and player-data folders. Do not install into Program Files.

## Requirements

- Windows x64 with a Direct3D 12-capable GPU and current driver. Windows 11
  x64 and a GeForce GTX 950 are the tested reference, not minimum specs.
- x64 PowerShell 7; Git, CMake 3.25 or newer and Ninja on PATH.
- Visual Studio 2026 or its Build Tools, Desktop development with C++ for
  x64, C++ Clang Compiler for Windows, and a Windows SDK.
- LunarG Vulkan SDK with glslc and the Vulkan Memory Allocator component
  (`com.lunarg.vulkan.vma`) for the build, even though gameplay uses D3D12.
- A real Python 3 install on PATH for SDK setup (not the Microsoft Store
  alias); use `-PythonExecutable` if necessary. The tested build used Python
  3.14.
- Allow several GiB and time for the SDK and native build. Start with at
  least 15 GiB free for build files as a planning allowance, separate from
  the extraction. Reduce `-Jobs` if compilation exhausts memory.
- If Windows reports missing MSVC runtime DLLs, install the current official
  [Microsoft Visual C++ x64 Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist).

## First-time preparation

1. Extract the source archive and use the folder containing
   `IronManRecomp.cmd` as the source root. This is a manual Windows x64 build,
   not a supported RecompLauncher installation. Install the prerequisites
   above before preparing from an ordinary PowerShell 7 session.
2. Preparation uses the exact ReXGlue source checkout
   `64cf64ec7db94f1c0aa8b42944bd7565a4756c26`
   (`0.13.0.6-dev.g64cf64ec`) and all 18 recursive submodule pins.
   The launcher obtains it from the [project SDK fork](https://github.com/NitroGear504-1/rexglue-sdk)
   in the player data folder's `sdk` subdirectory. If that checkout already
   has the exact commit and all pins, preparation reuses it. It fetches the
   upstream version tag if missing. For an external SDK checkout, fetch the
   tag before building the SDK, from that checkout:

   ```powershell
   git fetch --no-tags https://github.com/rexglue/rexglue-sdk.git refs/tags/v0.13.0:refs/tags/v0.13.0
   git rev-parse 'refs/tags/v0.13.0^{commit}'
   ```

   Confirm the tag resolves to `c6a2915b67f2d62103a896cb5f8ff17c50dd185e`.
   Use a fresh source and SDK checkout rather than reusing an SDK install
   or generated tree stamped with the old revision. Keep any old receipts
   with the old install. The older fork pin and vanilla upstream v0.13.0
   are not substitutes.
3. Select the directory containing your extracted `Default.xex` **and** all
   original packages, movies and audio. Do not pass an ISO, a single file, a
   DLC tree or a patched executable. It stays in place and is opened read-only.
   Only Title ID `534507F2`, Media ID `3A8D6F4B`, version `0.0.0.1`, with the
   following exact executable SHA-256 is currently accepted:

   ```text
   3E857D04568EFD02C4F7B1CA4AB42892932FED0C7EEACDD1C4BD59606AF1AAF6
   ```

   The script also checks for nonempty startup packages. This does not certify
   every asset; use the complete extraction of your own supported disc.
4. From the unpacked source folder in PowerShell 7, run either the portable
   entry point or the equivalent PowerShell commands:

   ```powershell
   $game = Read-Host 'Path to your extracted game folder'
   .\scripts\Play.ps1 -Prepare -GameRoot $game
   .\scripts\Play.ps1 -GameRoot $game
   ```

   The launcher-compatible form is:

   ```powershell
   .\IronManRecomp.cmd --prepare --game "$game"
   .\IronManRecomp.cmd --play --game "$game"
   ```

   To use a clean checkout elsewhere, add `-SdkSource 'D:\ReXGlue SDK'` to
   the PowerShell preparation command. An explicit `.local/sdk` checkout
   under the install is also supported. Keep the SDK separate from the game,
   saves, settings, logs, caches and installation output.
   Preparation checks the tools and pins, builds the SDK if needed, generates
   guest source and builds and stages the native runtime. It reports completion
   only after recording the staged runtime's hashes. The second command
   verifies that runtime and starts the PC profile without compiling or
   requiring the SDK. To launch later, run only the second command. Normal
   play lets the title open its own menu and use the selected profile's
   campaign progress. Use the same data root for each launch.

For testing a specific level, list the supported developer selectors with
`./scripts/Launch.ps1 -ListDeveloperMissions`, then pass an identifier to
`./scripts/Launch.ps1 -GameRoot $game -ControlProfile PC -DeveloperMission Escape -Wait`.
This bypasses the title menu intentionally and uses a separate, disposable
profile. Do not use it to validate campaign save restoration.

WASD moves, the mouse controls the camera, Space maps to A, Escape maps to B,
and F2 toggles mouse capture. See the controls printed at launch. Existing
controllers can be used with the PC profile; see [compatibility](KNOWN-LIMITATIONS.md).

## Files, updates and recovery

- Player data defaults to `%LOCALAPPDATA%\IronManRecomp`: `user` for saves,
  profile and `IronMan.toml` settings, `logs` for session logs and `cache` for
  caches. For a disposable test or separate profile, pass `-DataRoot` to the
  play command or `--data` to the CMD entry point. Do not use the game or
  installation folder as a data root.
  Renderer traces can grow during play; after closing the game, you can
  remove old session folders from `logs` without touching saves or settings.
- The managed `sdk` directory is a sibling of `user`, `cache` and `logs`
  under the data root. The generated tree and `out/native-release/runtime`
  belong to the installation. To update, unpack a new source folder and prepare
  it with the same data root. To roll back, launch from the old prepared folder.
  Back up `user` first when changing versions; save-format compatibility across
  future releases has not been verified. Deleting an install does not remove
  the separate player-data folder or its managed SDK.
- If a prerequisite is missing, install it and retry preparation. For a moved
  SDK or source folder, use a fresh unpacked folder and SDK build tree. If
  generation was interrupted, move this install's `generated/default` aside
  before retrying. Do not copy another build's identity receipt.
- If preparation still fails, report the failing step and the last relevant
  error lines with private paths redacted. If launch fails, check the new folder
  under `logs`. Do not attach game files or generated code.
- Developers can still use the individual `Setup.ps1`, `Generate.ps1`,
  `Build.ps1` and `Launch.ps1` scripts. The standard build does not require the
  withheld guest replacements or optional controller mapping database.
