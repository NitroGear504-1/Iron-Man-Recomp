# Iron Man Recomp v0.1.0-alpha.2 — experimental Windows x64

This package is an unofficial, experimental launcher-compatible alpha.
It prepares the Windows runtime on your PC; it is not a precompiled game.
Use your own **complete extraction** of the supported Xbox 360 title
(Title ID `534507F2`, Media ID `3A8D6F4B`, version `0.0.0.1`).
No game files, SDK binaries, generated code or guest-linked executable
are included.

**Visual-flicker warning:** the Escape ending cutscene can repeatedly
flash and show orange/yellow discoloration. If flashing or flickering
images are a concern, skip the affected scene or avoid this alpha.

## Before setup

Preinstall x64 PowerShell 7.4+, Git, CMake 3.25+, Ninja, Python 3,
Visual Studio C++ Build Tools with x64 Clang/LLD and the Windows SDK,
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
