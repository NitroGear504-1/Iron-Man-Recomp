# Known limitations

Alpha.3 addressed radar compositing, partial hover with a full trigger press, menu text overlap, the bright menu-panel strip, loading-screen residuals, and several renderer artifacts. The remaining limitations are listed below.

- **Performance:** combat and certain flight views can slow down. No
  fixed-frame-rate or broad GPU compatibility guarantee is made.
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
