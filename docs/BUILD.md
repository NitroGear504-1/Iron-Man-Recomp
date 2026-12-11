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

1. Extract the private ALPHA-03 test archive. It expands into the
   `IronManRecomp-v0.1.0-alpha.1-ALPHA-03-private-test` directory; use that
   directory as the source root. This is a maintainer test package, not a
   RecompLauncher release.
2. Obtain the exact ReXGlue source checkout
   `7051949553c2437e0962ad9d88482cb3fec97740`
   (`0.13.0.6-dev.g70519495`) and initialize its 18 recursive submodules
   with `git submodule update --init --recursive` in that checkout.
   Use `.local/sdk` or pass `-SdkSource` explicitly. Once the maintainer has
   published the pin, use the [project SDK fork](https://github.com/NitroGear504-1/rexglue-sdk):

   ```powershell
   git clone https://github.com/NitroGear504-1/rexglue-sdk.git .local/sdk
   git -C .local/sdk checkout --detach 7051949553c2437e0962ad9d88482cb3fec97740
   git -C .local/sdk submodule update --init --recursive
   ```

   If checkout reports an unknown commit, stop: the pin is not reachable yet.
   An existing, clean checkout of that exact pin also works. The older public
   fork pin and vanilla upstream v0.13.0 are not substitutes.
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

   With an external SDK, add `-SdkSource 'D:\ReXGlue SDK'` to the first command.
   Preparation checks the tools and pins, builds the SDK if needed, generates
   guest source and builds and stages the native runtime. It reports completion
   only after recording the staged runtime's hashes. The second command
   verifies that runtime and starts the PC profile without compiling or
   requiring the SDK. To launch later, run only the second command.

WASD moves, the mouse controls the camera, Space maps to A, Escape maps to B,
and F2 toggles mouse capture. See the controls printed at launch. Existing
controllers can be used with the PC profile; see [compatibility](KNOWN-LIMITATIONS.md).

## Files, updates and recovery

- Player data defaults to `%LOCALAPPDATA%\IronManRecomp`: `user` for saves,
  profile and `IronMan.toml` settings, `logs` for session logs and `cache` for
  caches. For a disposable test or separate profile, pass `-DataRoot` to the
  play command. Do not use the game or installation folder as a data root.
  Renderer traces can grow during play; after closing the game, you can
  remove old session folders from `logs` without touching saves or settings.
- The source, SDK, generated tree and `out/native-release/runtime` are separate
  from that data. Do not share your local build output. To update, unpack a
  new source folder and prepare it. To roll back, launch from the old prepared
  folder. Back up `user` first when changing versions; save-format compatibility
  across future releases has not been verified. Deleting an install does not
  remove the default player-data folder.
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
