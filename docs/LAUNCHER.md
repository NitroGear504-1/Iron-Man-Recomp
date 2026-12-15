# Launcher contract and local data

The Windows x64 archive ships one CMD entry point used for both Prepare
and Play. It was exercised through local build in RecompLauncher
0.95.0-beta.1 on a preprovisioned host. This is experimental support:
public catalog/beta listing is separate and requires team approval.
See [BUILD.md](BUILD.md) for prerequisites and [release notes](../RELEASE-NOTES.md)
for the scope of validation.

The compatible input is a player-owned full extracted Xbox 360 game
(Title ID `534507F2`, Media ID `3A8D6F4B`, version `0.0.0.1`). Setup checks
the exact XEX and required file inventory, then verifies the copied
bytes. It does not claim RecompLauncher's Verified Copies badge.

Select the extracted game folder, not an ISO or a single file. The folder
must contain `Default.xex` at its top level along with the original
packages, movies and audio; an incomplete selection fails validation.
See [BUILD.md](BUILD.md#game-folder).

RecompLauncher uses `<install>/recompdata`. Its `user/` stores saves
and the optional user settings file; `logs/` stores preparation and
game logs. The SDK, local game snapshot (~6.7 GiB), cache, private
staging and versioned runtimes remain under the data root. The completion
marker is published only after verification. Play uses the local
snapshot; Prepare still requires the original selection. The manifest
does not claim retained-source rebuilds (`keeps_copy` is false).

There are no launcher settings controls. The manifest identifies an
optional `user/IronMan.toml` location, but the accepted run did not
create one and launcher settings round trips were not tested. The
archive does not include or create a replacement settings file.
Online Recomp Achievements is not advertised.
