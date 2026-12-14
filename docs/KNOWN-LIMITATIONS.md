# Known limitations

**Visual-flicker warning:** the Escape ending cutscene can repeatedly flash
its first frame and show orange/yellow discoloration. If flashing or
flickering images are a concern, skip that scene or avoid this alpha.

- **HUD-03B:** Escape and First Flight radar can composite incorrectly.
- **GFX-01/02/03/04:** cutscene artifacts, loading-screen residuals, menu
  text overlap, and other experimental renderer inaccuracies remain.
- **Performance:** combat and certain flight views can slow down. No
  fixed-frame-rate or broad GPU compatibility guarantee is made.
- **INPUT-02:** intermittent partial hover with a full physical trigger
  press has been reported. Controller coverage is limited.
- **Coverage:** Escape, First Flight and campaign save/load were tested on
  the maintainer's PC. Full campaign, clean-machine, offline and broad
  hardware coverage have not been established.
- **Launcher:** requires separately preinstalled development tools.
  Update/rollback, backup behavior, and launcher settings integration
  are not validated. See [Launcher contract](LAUNCHER.md).

- **Setup:** Visual Studio environment initialization may report a
  command-line length warning. It was non-blocking on the tested host.
  Standalone LLVM fallback was tested with synthetic fixtures; the
  reporter's exact LLVM 23 installation remains unverified.
