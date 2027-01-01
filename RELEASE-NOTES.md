# Iron Man Recomp v0.1.0-beta.1 — experimental Windows x64

🎆 **Happy New Year 2027!** Here’s our first beta. Thanks to everyone who tested the alpha builds and reported issues.

This unofficial Windows x64 beta works with RecompLauncher. The game and a playable executable are not included.
See the [build requirements](https://github.com/NitroGear504-1/Iron-Man-Recomp/blob/main/docs/BUILD.md).
Use your own **complete extraction** of the supported Xbox 360 title
(Title ID `534507F2`, Media ID `3A8D6F4B`, version `0.0.0.1`).
Setup builds the runtime on your PC using the pinned SDK.

## Beta 1 - New content, graphics options and mod support

Download **IronManRecomp-v0.1.0-beta.1-Windows-x64.zip** and extract it into a fresh folder. In RecompLauncher, select the folder containing `recomplauncher.json`, choose your extracted game folder containing `Default.xex`, then use **Check again → Set Up → Play**.

Special thanks to our top contributor [**@Wastelander121**](https://github.com/Wastelander121) for restoring cut content and adding custom suits and graphics options. His [work on PR #9](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/9) brings path tracing and performance improvements.

### Gameplay and content since Alpha 3

- Restored cut content, including OMA Long Beach.
- Added more playable suits, including Iron Monger, Titanium Man and Mark I.
- The Ultimate suit is optional and needs `IronMan_Ultimate.pkg` from your own
  PlayStation 3 copy.
- Added custom suit slots in `Suits`, with support for your own previews and holograms. Restored suits use fallback previews if their optional media is missing.
- Added cheats, including unlimited health and energy and missile reload.

### Graphics and performance

- Added FSR 3 upscaling and FXAA, SMAA, TAA and MSAA anti-aliasing.
- Added dynamic lighting and optional ray tracing. On supported GPUs, enable **Settings → Ray Tracing → Path Tracing** for light from the sky and nearby surfaces, shadows and reflections.
- Added **Auto** under **Settings → Graphics → Upscaling Quality** for FSR 3. It lowers the internal resolution when the GPU falls behind and keeps it steady when the CPU is the limit.
- Adjust **Max Frame Rate** in-game from 30 FPS to your display’s refresh rate in 1 FPS steps. RecompLauncher offers presets. The default is 60 FPS, capped by the display.
- Added native resolutions and 21:9 and 32:9 ultrawide support.
- Added a performance overlay on **F1**.
- Preloaded levels and spread enemy spawns across frames to reduce stutter.
- Reduced flicker on shiny suits, in reflections and along fence shadows. Wastelander121 measured a drop in peak VRAM use from 5.6 GB to 4.6 GB at 4K with path tracing in [PR #9](https://github.com/NitroGear504-1/Iron-Man-Recomp/pull/9).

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
- You can now click to skip boss and ending cutscenes.
- Fixed mouse input on **Create**, **Cancel** and **Select a storage device**. Opening Settings no longer triggers repeated storage checks on the save prompt.
- Fixed the locked cursor after Escape. You can click **Proceed** on **Mission Complete** and **New Movie Available**.
- Fixed the left and right arrows in the pause menu so you can change control settings with the mouse.

### Under the hood

- Moved to the customized ReXGlue SDK v0.16.1.
- Parallelized draw preparation, lighting and resource loading. Shaders compile ahead of gameplay with a progress window.
- Kept the video library loaded between cutscenes and added timing logs for rendering, missions, dialogue and cinematics.

### Still being verified

- A brief hitch can still occur when a cutscene starts.
- Two-way key binding sync between the game and RecompLauncher still needs testing.
- Path tracing, ray tracing, FSR 3 and custom suits are new, so please report issues.
- AMD graphics hardware has not been fully verified.
- Frame rate drops can still occur, especially during enemy spawns and explosions.

## Mod support and ARC Mod Manager

You can add custom suits in their own slots without replacing the originals. See the [custom suits guide](https://github.com/NitroGear504-1/Iron-Man-Recomp#custom-suits).

[ARC Mod Manager](https://github.com/NitroGear504-1/ARC-Mod-Manager), a separate tool by NitroGear504 and Wastelander121, is still in development. The prototype supports package editing, texture replacement and custom suit creation.

## Support Iron Man Recomp

Iron Man Recomp began in November 2026 as a personal passion project to bring
the 2008 Xbox 360 version of *Iron Man* to Windows. It has since grown into a
public community project. You can support either developer through the links below.

- [Support NitroGear504 on Ko-fi](https://ko-fi.com/NitroGear504)
- [Support Wastelander121 on PayPal](https://paypal.me/wastelander121)
