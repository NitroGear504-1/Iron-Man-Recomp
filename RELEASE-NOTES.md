# Iron Man Recomp v0.1.0-beta.1 — experimental Windows x64

🎆 **Happy New Year!** The first beta is here.

This package is an unofficial, experimental launcher-compatible beta.
It prepares the Windows runtime on your PC; it is not a precompiled game.
Use your own **complete extraction** of the supported Xbox 360 title
(Title ID `534507F2`, Media ID `3A8D6F4B`, version `0.0.0.1`).
No game files, SDK binaries, generated code or guest-linked executable
are included.

## Beta 1 - New content, graphics options and mod support

This beta adds restored content, new graphics options and custom suits.
It contains no game files or prebuilt executables. You still need your own
supported Xbox 360 copy, and setup builds the game on your PC.

A huge thank you to **@Wastelander121**, top contributor, whose work
made much of this release possible.

Here are the changes and features that we've made since the Alpha 3 release:

### Gameplay and content

- Restored cut content, including OMA Long Beach.
- Added more playable suits, including Iron Monger, Titanium Man and Mark I.
- The Ultimate suit is optional and needs `IronMan_Ultimate.pkg` from your own
  PlayStation 3 copy.
- Added custom suit slots in `Suits`, with custom previews and holograms.
- Added cheats, including unlimited health and energy and missile reload.

### Graphics and performance

- Added FSR 3 upscaling and FXAA, SMAA, TAA and MSAA anti-aliasing.
- Added dynamic lighting and optional ray tracing.
- Added 30, 60 (default), 120 and 240 FPS options.
- Added native resolutions and 21:9 and 32:9 ultrawide support.
- Added a performance overlay on **F1**.
- Added level preloading to reduce stutter, plus other performance fixes.

### Menus and controls

- Added in-game key rebinding, mouse settings and clickable menus.
- Added PlayStation button prompts and an Exit to Desktop option.
- Improved mouse navigation in menus and suit configuration.
- Added video, graphics, mouse, key binding and cheat settings to the game's
  page in RecompLauncher.

### Fixes

- Fixed gameplay timing and camera jitter at high frame rates.
- Fixed a freeze after finishing the Maggia Compound level.
- Fixed bright screen edges when rerouting arc reactor power.
- Fixed scrolling key labels in the pause menu.
- Fixed boss and ending cutscenes not skipping on a mouse click.

### Under the hood

- Moved to ReXGlue SDK v0.16.1.

### Still being verified

- The save prompt shown when there is no save data may not respond to mouse
  clicks. Use a controller or the keyboard there.
- Ray tracing, FSR 3 and custom suits are new, so please report issues.
- AMD graphics hardware has not been fully verified.
- Frame rate drops can still occur, especially during enemy spawns and explosions.

## Mod support and ARC Mod Manager

Mod support is already built in: add custom suits in their own slots without replacing the originals. See the [custom suits guide](https://github.com/NitroGear504-1/Iron-Man-Recomp#custom-suits).

**Coming later:** [ARC Mod Manager](https://github.com/NitroGear504-1/ARC-Mod-Manager), a separate tool by NitroGear504 and Wastelander121, is still in development. The prototype supports package editing, texture replacement and custom suit creation.

## Support Iron Man Recomp

Iron Man Recomp began in November 2026 as a personal passion project to bring
the 2008 Xbox 360 version of *Iron Man* to Windows. It has since grown into a
public community project. If you'd like to support it:

- [Support NitroGear504 on Ko-fi](https://ko-fi.com/NitroGear504)
- [Support Wastelander121 on PayPal](https://paypal.me/wastelander121)
