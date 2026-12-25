# Iron Man Recomp v0.1.0-alpha.3 — experimental Windows x64
This package is an unofficial, experimental launcher-compatible alpha.
It prepares the Windows runtime on your PC; it is not a precompiled game.
Use your own **complete extraction** of the supported Xbox 360 title
(Title ID `534507F2`, Media ID `3A8D6F4B`, version `0.0.0.1`).
No game files, SDK binaries, generated code or guest-linked executable
are included.


## Alpha 3 - Graphics, menu and control fixes

This alpha is mainly a fix release for graphics, menus and controls.
It contains no game files or prebuilt executables. You still need your own
supported Xbox 360 copy, and setup builds the game on your PC.

### Graphics and UI

- Fixed shadows being cut in half.
- Fixed old shadow shapes flickering near enemies.
- Fixed radar compositing.
- Fixed overlapping text and panels in mission briefings and menus.
- Fixed the bright strip on the right side of menu panels.
- Fixed some known crashing issues.
- Fixed the global gamma balance and lighting adjustment on the Escape mission.
- Fixed the flickering "Saving content" popup.
- Fixed the blue disc appearing behind the Mission Archive image after a mission.
- Fixed remaining loading screen, menu and in-game settings problems.

### Controls

- A nearly full left-trigger pull (200 of 255 or more) now counts as full, so
  uneven triggers reach full hover. Set `IRONMAN_TRIGGER_FULL_AT` to change
  this point, or to `0` to turn it off.
- The mouse camera now works while charging the chest beam on the ground.
- The mouse camera now works with the grabbed missile launcher. Set
  `IRONMAN_NATIVE_GRAB_CAMERA=0` to turn this off.

### Still being verified

- AMD graphics hardware has not been fully verified.
- Frame rate drops might occur in combat and some flight views (But it feels better now).


## Alpha 2.2 - Setup onboarding hotfix

This maintenance release improves first-time setup for players who had
trouble selecting their game folder or resolving Vulkan SDK detection.

- Added clear ISO extraction and game-folder selection guidance to the
  README, build guide, launcher contract and the RecompLauncher input
  help text.
- Added a Prerequisites section and explained the difference between
  first-time Set Up and normal Play.
- Added Vulkan SDK detection diagnostics that list the candidate roots
  checked and the required files that are missing, while keeping VMA
  failures separate from missing core SDK files.
- Added a reminder to completely close and reopen RecompLauncher after
  installing or changing Vulkan SDK components.
- Added automated Vulkan detection tests.

The SDK revision, native renderer, game identity validation and runtime
behaviour are unchanged from Alpha 2.1. No renderer or gameplay fixes are
included.


## Alpha 2.1 - Installation Hotfix

This maintenance release addresses installation issues reported in
GitHub Issue #1 and additional problems discovered during validation.

- Added version-aware LLVM discovery and standalone LLVM fallback.
- Added the optional IRONMAN_LLVM_BIN compiler-directory override.
- Passed explicit compiler and linker paths to CMake.
- Added protection against incompatible cached compiler paths.
- Corrected cleanup of read-only files in abandoned staging slots.
- Improved recovery when files remain locked by another process.
- Accepted empty or absent Git submodule descriptions while retaining
  exact revision verification.
- Enabled scoped Git long-path support for SDK operations.

Validated on the maintainer's Windows x64 PC using LLVM 22.1.3:
managed SDK compilation, SDK cache recovery, native title compilation,
runtime integrity, repeat preparation and main-menu launch with normal
exit. Existing player data was preserved.

Cached preparation completed in approximately 1 minute 56 seconds
without recompiling the SDK or title.

The reporter's exact standalone LLVM 23 environment has not yet been
independently retested. Visual Studio environment initialization can
still emit a non-blocking command-line length warning on the tested host.

This release does not include the upcoming renderer or gameplay fixes.
The SDK revision and native renderer remain unchanged from Alpha 2.

## Before setup

Preinstall x64 PowerShell 7.4+, Git, CMake 3.25+, Ninja, Python 3,
Visual Studio C++ Build Tools, the Windows SDK, compatible x64 LLVM Clang 20 or newer with LLD,
and the LunarG Vulkan SDK with glslc and Vulkan Memory Allocator.
See [setup instructions](docs/BUILD.md). Allow about 24 GiB of free disk
space on the install drive. An internet connection is required to fetch
the pinned SDK and its dependencies on first preparation. The launcher
does not install the prerequisites.

Run **Set Up**, choose the extracted game folder, and let preparation
finish before Play. The accepted cold setup took **about 40 minutes**
on the maintainer's already-provisioned Windows x64 PC; your time may vary.
Repeat Play does not compile. Exact repeat Prepare verifies the input,
SDK and local runtime, then reports `Already built` without recompiling.
Do not assume that verification itself is instant.

## Validation and remaining limitations

The maintainer tested the underlying preparation and Play workflow in
RecompLauncher 0.95.0-beta.1, including Escape, First Flight, campaign
save/load, cutscene playback and clean exit. Light validation does not
establish full campaign or broad hardware/controller compatibility.
The native D3D12 renderer remains experimental: radar corruption is
known in Escape and First Flight, menu text may overlap, loading screens
can smear or retain stale imagery, and cutscenes can flicker or have
incorrect colors. Combat and some flight views can slow down.
No graphical corrections are included.

The launcher does not expose game settings controls. The default run
did not create `IronMan.toml`; launcher settings persistence is not
validated. An existing player settings file is not included or
overwritten by this archive. Clean-machine provisioning, launcher
update/rollback and backup behavior, Windows 10 compatibility, and
offline operation were not established. See
[known limitations](docs/KNOWN-LIMITATIONS.md).
