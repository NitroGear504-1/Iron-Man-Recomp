# RL-01 launcher preparation

This is a Windows x64 local-build candidate, not a release or a launcher
submission. It ports the reviewed public prototype's CMD, manifest and
PowerShell entry points as source files, without merging histories.

## Prepare and play

From the source package, use either a separate writable player data directory
or the launcher's exact `recompdata` child of the install. The extraction must
be outside both. Use ordinary local drive paths (no junctions, symlinks, mapped
or substituted drives, or traversal). The existing development scripts and
their manual configuration are unchanged as an entry point.

```powershell
./IronManRecomp.cmd --prepare "--game=$game" "--data=$data"
./IronManRecomp.cmd --play "--data=$data"
```

The CMD also accepts separate option/value arguments. Without `--data` it
uses `RECOMPLAUNCHER_DATA`, then the manual per-user fallback. An explicit,
already built, clean SDK checkout may be reused without rebuilding or modifying
it:

```powershell
./scripts/Play.ps1 -Prepare -GameRoot $game -DataRoot $data -SdkSource $sdk
./scripts/Play.ps1 -DataRoot $data
```

### Reducing first setup time

Keep the same player data directory across setups. The managed SDK and
runtime each have a verified cache. A new release can require a title build
while still using the existing SDK. Changing build scripts also changes the
release identity.

New checkouts of the current pin fetch the SDK commit and its version parent.
Git clones up to four dependencies concurrently and retries without a depth
limit on failure. The revision, version tag and recursive pin checks still run.

If you already built a clean, trusted SDK for this revision, set
`IRONMAN_PREBUILT_SDK` to its absolute checkout path before starting the launcher.
Point it at the source root containing `out/install/win-amd64`. The launcher
verifies the checkout as it does with `-SdkSource` and stops if validation fails.
Unset the variable to return to managed setup. Leave it unset on a fresh PC.

Setup checks a disposable copy of the installed generator before reading
the full extraction. An older generator can remain after a Git update.
For a development checkout, run `./scripts/Setup.ps1 -SdkSource $env:IRONMAN_PREBUILT_SDK`
to rebuild and install the pinned version. Keep the same player data directory.

On a first import, setup hashes the source while copying it and then verifies
the copy independently. With snapshots present it hashes the input and checks
the matching snapshot before reuse. A same-size edit still invalidates the copy.

When a game snapshot exists and setup uses at least four Ninja jobs,
RecompLauncher verifies the game files alongside a new title build. A possible
runtime cache hit always takes priority. First imports and direct runs of
Play.ps1 use sequential verification by default.

Set `IRONMAN_OVERLAP_VERIFY=0` before opening the launcher to keep verification
sequential if parallel disk access slows setup down. Set it to `1` to try
parallel verification even on a first import or a manual run. Unset it to
restore automatic selection. The log shows the selected mode, worker duration
and time spent waiting. The worker runs during the build, so its duration
already counts toward the total.

Parallel builds use a private, hash-checked copy of Default.xex for code
generation. Setup publishes the runtime only after the build and full game
verification both succeed.

Preparation chooses up to 16 Ninja jobs using the logical processor count
and a memory budget of 2 GiB per job plus 2 GiB reserved. Use
`IRONMAN_BUILD_JOBS` (1 through 16) to override it or pass `-Jobs` directly
to Play.ps1. Lower it if the machine starts paging. See the latest
`logs/prepare-*.log` for timings and cache hits.

Preparation holds an exclusive OS file lock per data directory. Build work lives
in a disposable stage, not the package or extraction. A retry removes abandoned
stages, then starts a fresh one; it does not depend on a cancelled process
running its cleanup handler. A completed runtime and its receipt are moved
together into a new slot before the small completion marker is atomically
replaced. An exact match verifies the staged files and returns
`progress 1 Already built` without generation or compilation. Preparation
never replaces an existing runtime directory; a previous build or repair can
keep running against its own files.

| Path below player data | Purpose |
| --- | --- |
| `user/` | Persistent profile, saves, and `IronMan.toml`; only this directory is listed for backups |
| `logs/` | Per-attempt build diagnostics and per-session game logs |
| `cache/play/` | Pipeline caches and other disposable runtime cache |
| `cache/game/` | Byte-verified, player-local input snapshots, excluded from saves |
| `sdk/` | Versioned verified managed SDK source, installation and SDK build outputs |
| `stage/` | Temporary game import, SDK retrieval, generation, compile and publication work |
| `builds/<key>-<slot>/` | Receipt and complete staged runtime; old slots are retained |
| `builds/prepared.json` | Atomic launcher `prepare.done` marker selecting a runtime and matching local input |

The build key covers the release's build/launch sources, exact verified SDK
revision and recursive pins, SDK install and companion artifacts, host tool
binaries and selected MSVC/Windows SDK paths and versions, SHA-256 of the
complete accepted input inventory, and effective build options. Worker count
only controls scheduling. The receipt includes the guest-generation receipt
digest and the size and SHA-256 of **every** runtime file. Play verifies the
release and runtime receipt and checks the local input's complete file/size
inventory and exact XEX before boot. Prepare rehashes all the accepted game
payload bytes before reuse. Manually deleting a selected slot or game snapshot
can leave the static launcher marker present; run Prepare again to repair it.

## Game input and the launcher contract

The supported XEX is Title ID `534507F2`, Media ID `3A8D6F4B`, version
`0.0.0.1`, SHA-256
`3E857D04568EFD02C4F7B1CA4AB42892932FED0C7EEACDD1C4BD59606AF1AAF6`.
The selected XEX must match exactly, and all 226 expected player files must be
present at the expected sizes. The inventory is names and byte lengths, not
game data. Preparation fingerprints the actual readable bytes; it does not
claim that files other than the XEX are independently authenticated against
the disc. Unrelated files in the selected directory are not copied.

The pinned SDK mounts the title directory read-only and loads its entry XEX;
the host also uses game packages, audio and movies. The retained set is the
accepted extraction **minus the console system update**, about 6.7 GiB. A
smaller campaign-complete asset set has not been established. Play uses only
the player-local snapshot and does not take a launcher input placeholder.
Preparation still requires the selected extraction for a rebuild, including
after an update or rollback. The manifest deliberately keeps
`keeps_copy: false`. This is not a claim of full offline/campaign compatibility
or launcher-side verified copy support.

The manifest targets the pinned
[RecompLauncher developer contract](https://github.com/elripalda/RecompLauncher/blob/a2c037e8f5f7177f40f7d0585c1d20cf32535ba5/docs/DEVELOPERS.md).
No game files, guest translation units or guest-linked executable are packaged
or published by this work.

## Clean-machine and SDK feasibility

For the default cold path, preprovision x64 PowerShell 7.4+, Git, CMake 3.25+,
Ninja, Python 3, Visual Studio C++ Build Tools with x64 Clang/LLD and the
Windows SDK, and the LunarG Vulkan SDK with glslc and VMA. Git needs access to
the pinned SDK fork, upstream version tag and recursive dependencies. Setup
neither elevates nor installs vendor tools. Allow roughly 24 GiB free for a
first managed setup (SDK build, player-local copy and title compile), with
extra space for retained versions. A compatible D3D12 driver/GPU is needed
for play. Import inspection also found the MSVC v14 runtime (including
`MSVCP140_ATOMIC_WAIT.dll` and `VCRUNTIME140_1.dll`) and the Windows UCRT.
Verify the current official x64 Visual C++ Redistributable on a machine that
does not have Build Tools. The manifest's Windows/D3D12 metadata is not clean-machine
certification.

For current builds, use the SDK pinned in [BUILD.md](BUILD.md). The older
DEV-01 validation used an independently compiled, game-independent SDK install for
`64cf64ec7db94f1c0aa8b42944bd7565a4756c26` (`0.13.0.6-dev.g64cf64ec`).
Those tests used that prebuilt checkout without Python or
Vulkan SDK tools in the guest build environment. The local title build still
needs the code generator and its DLLs, SDK headers, CMake exports and import
libraries, generated SDK build headers, the four companion libraries
(`xxhash.lib`, `rexgpu-xenos-base.lib`, `rexgpu.lib` and `rexhid.lib`), and
the exact SDK source used by the host bridge. It still uses Git for pin checks
and the build's pipeline-cache identity. CMake/Ninja and the x64 compiler,
linker, Windows headers/import libraries and MSVC ABI/CRT are required.
A standalone host SDK would need to export those interfaces and source
inputs, remove assumptions about a Git/build tree, and prove a relocatable
clean-machine link. No standalone SDK bundle was made.

Do not bundle Visual Studio Build Tools, Windows SDK/sysroot components, or
vendor binaries without distribution rights for the exact files and usage.
For a possible host-only SDK distribution, inventory the actual linked and
shipped components first:

- SDK/runtime libraries carry BSD-3-Clause and inherited Xenia notices, plus
  linked component licenses. Check the pinned install and upstream third-party
  inventory rather than assuming all artifacts use the SDK's license.
- The generator incorporates the GNU PowerPC disassembler under GPL-2.0-or-later.
  Redistributing the generator requires its GPL notices and corresponding
  source obligations. The generator is separate from the native runtime.
- Check actual FFmpeg and libmspack configuration and linkage, preserve their
  LGPL notices and corresponding source, and provide required replacement or
  relinking materials for static linkage. Check DXBC/RSA, DXC, Vulkan, VMA and
  other vendor or bundled components individually.
- LLVM uses Apache-2.0 with LLVM exceptions, Ninja Apache-2.0, CMake
  BSD-3-Clause, PowerShell MIT, and Python PSF terms. Check the exact portable
  distributions' bundled-component notices and licenses as well. This is
  not a decision to bundle them.

See [Third-party terms](THIRD-PARTY.md) and the
[SDK inventory](https://docs.rexglue.com/appendix/third-party/).

## Actual launcher test gate

Use **Developer > Add a local build** with disposable player data and a
preprovisioned Windows x64 machine. Exercise the real setup UI, cancellation
and retry, no-build repeat, Play after the original input is no longer selected,
settings and save round trips, and uninstall/backup boundaries. Update and
rollback in the launcher require a local feed/updater test against two
versions; adding a local build alone does not prove them.

## Focused validation

Use `./tests/launcher_preparation.ps1` for source-only regression fixtures.
Its optional `-SchemaPath` checks a local copy of the pinned official schema.
The fixtures and existing guest selector tests also passed from a clean
export of the implementation commit.

Observed on the preprovisioned Windows x64 test host, with disposable
profiles and the already validated DEV-01 SDK:

| Check | Result |
| --- | --- |
| Input and paths | CMD reported wrong revision before writing data; traversal, overlap and junction redirection were rejected. Schema and runtime receipt tampering fixtures passed. |
| Lock and interrupted build | A second setup was rejected during an active compile. Killing the compile tree left an unpublished stage. Retry removed the orphan, completed 162 steps and left the previous runtime intact. |
| Manual and managed layouts | Preparation succeeded with separate manual data and with the exact `install/recompdata` child. The staged include path took precedence over a stale package-side development header. |
| Reuse and isolation | Distinct source/options produced independent build slots using the same verified local game snapshot. An exact repeat changed only the worker count, reported **Already built**, and neither compiled nor rewrote the marker. |
| Startup and persistent state | CMD Play used only the retained input, rendered frames and exited 0 with both title termination notifications. Release and runtime hashes, a disposable TOML settings file and a save sentinel were unchanged. This was not a guest save/load round trip. Existing manual startup also rendered frames and exited normally. |

Cold SDK provisioning and setup through the actual RecompLauncher UI remain
unverified. The host preflight reported the missing Python dependency for the
cold path; title preparation with the supplied pinned SDK did not need Python
or Vulkan SDK tools in its environment. DEV-01 native startup evidence was
reused rather than repeating the SDK modernization matrix.

## RL-01B.2 follow-up

The maintainer subsequently passed the actual local-build workflow on
RecompLauncher 0.95.0-beta.1. See [the accepted run and exact-Prepare
repeat](RL-01B.2.md) for evidence and remaining limitations.
