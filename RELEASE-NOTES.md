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
- Frame rate drops can still occur in combat and some flight views, though improved in this alpha.
