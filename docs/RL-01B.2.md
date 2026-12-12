# RL-01B.2 — accepted launcher integration

The maintainer accepted the actual Windows x64 RecompLauncher
**0.95.0-beta.1** local build on 2026-12-12: cold SDK retrieval/build,
local game preparation, runtime installation, Escape and First Flight
gameplay, campaign save/load and cutscene playback. This supersedes the
pre-test status in the private package handoff. It does not certify rendering
fidelity; see [GFX-00](GFX-00.md).

## Corroboration

- The installed launcher executable reports 0.95.0-beta.1. Its local library
  entry and trail identify the private folder, selected extraction, and two
  starts through the CMD. The trail logged a refusal for online achievements
  because the recomp was not listed; local play continued. No online
  achievement support or publication is claimed.
- Cold setup was approximately **39m 37s**, from the first lock file
  creation (18:34:25) to marker publication (19:14:02), using local time.
  The captured subprocess log spans 38m 49s (18:35:01–19:13:50); neither
  interval measures time spent in the UI before invoking Prepare.
- The SDK fetched the exact fork commit and upstream v0.13.0 tag and
  verified the recursive dependency pins. Seven Git Bash missing-`/tmp`
  messages were nonfatal. Configure also logged missing optional PkgConfig
  and LibUSB, and a glslang CMake policy warning; SDL's GNU-style
  version-script and no-undefined linker options were ignored. SDK
  configure reported 295.2 s, Ninja installed the SDK (progress displayed
  1116/1118 at the install line), codegen emitted 216 files in 15.7 s, and
  title compilation/link completed 162/162 with 18 staged SDK modules
  verified. No second cold setup was done for this audit.
- Managed tool binary reports `0.13.0.6-dev.g64cf64ec`, checkout
  `64cf64ec7db94f1c0aa8b42944bd7565a4756c26`. Managed provider key, SDK
  inventory digest, host tool identity and installed release identity were
  matched against the recorded provider and runtime receipts. The schema-2
  completion marker selects build key
  `5B2267DD7D305503FBA766779C71BEA122427CFCCE6CA869B13CB442F00E02B3`.
  All 23 runtime files passed the production receipt verifier. IronMan.exe SHA-256: `FA781479E114153263354D25F3C90E2057FF8F2778A001E1F12EF1ACC81C24C1`.
- Both native sessions (19:28 and 19:37 local) logged both title
  termination notifications. The player profile contains a 32,768-byte
  campaign payload and 328-byte header (last written 19:35:39). The
  maintainer's save/load result is physical acceptance; file presence is
  only corroboration. The achievement TOML is not a settings file.
  **`recompdata/user/IronMan.toml` was not created.** The manifest names that path but declares no launcher settings controls.

## Remaining limits

This was one already-provisioned host, not a clean-machine compatibility
or automatic provisioning test. Launcher update/rollback and backup/uninstall
remain untested. Settings UI read/write was not accepted; a game-side
settings save and a launcher's read/write round trip still need verification.
The managed build did not establish a redistributable SDK/compiler bundle.
Do not redistribute any player data, game snapshot, generated code or
guest-linked binaries. `keeps_copy` remains false.

## Exact repeat

Reran the installed CMD with the launcher's recorded extraction and normal
managed SDK path (no `-SdkSource`, overrides or relocated provider), using
the app's Prepare arguments and launcher environment. Verified the host,
source, provider and extraction identity before repeating. This repeat was
a direct CMD check, not an Easy Setup UI replay. It took **204.5 s** including
verification and returned exit 0 with `progress 1 Already built`. There was
no SDK download, code generation or compilation. The existing marker's
hash and timestamp, receipt hash, runtime hashes, managed SDK slot and all
player-file hashes stayed unchanged. New audit output was kept separate
under the ignored `.local/RL-01B.2-final/` directory.
