# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
#Requires -Version 7.4
param([string]$SchemaPath)
$ErrorActionPreference = 'Stop'
if (!$IsWindows) { throw 'These fixtures require Windows.' }
$root = Split-Path -Parent $PSScriptRoot
. "$root/scripts/Preparation-Paths.ps1"
. "$root/scripts/Preparation-Identity.ps1"

function Assert-Rejected([scriptblock]$Action, [string]$Expected) {
    try { $null = & $Action }
    catch {
        if ($_.Exception.Message -like "*$Expected*") { return }
        throw
    }
    throw "Expected a rejection containing '$Expected'."
}

$fixture = Join-Path $root ('.local/launcher-fixture-' + [guid]::NewGuid().ToString('N').Substring(0,12))
$install = Join-Path $fixture 'install & test'
$managed = Join-Path $install 'recompdata'
$manual = Join-Path $fixture 'separate data'
$game = Join-Path $fixture 'extraction'
foreach ($directory in $install, $manual, $game) {
    [void][IO.Directory]::CreateDirectory($directory)
}
Assert-PreparationLayout $install $game $managed ''
Assert-PreparationLayout $install $game $manual ''
Assert-Rejected { Assert-PreparationLayout $install $game (Join-Path $managed 'child') '' } 'exact install/recompdata'
Assert-Rejected { Assert-PreparationLayout $install $game (Join-Path $game 'recompdata') '' } 'original extraction separate'
Assert-Rejected { Assert-PreparationLayout $install $game $manual (Join-Path $manual 'user/sdk') } 'separate read-only SDK'
Assert-Rejected { Get-PreparationPath "$fixture/../escape" } 'Unsupported path'
Assert-Rejected { Get-PreparationPath "$fixture/data:stream" -File } 'absolute local drive'
$alias = Join-Path $fixture 'alias'
New-Item -ItemType Junction -Path $alias -Target $game | Out-Null
Assert-Rejected { Get-PreparationPath "$alias/new" } 'Redirected path'

[IO.File]::WriteAllText((Join-Path $game 'Default.xex'), 'unsupported fixture')
[void][IO.Directory]::CreateDirectory((Join-Path $install 'scripts'))
[void][IO.Directory]::CreateDirectory((Join-Path $install 'config'))
Copy-Item -LiteralPath "$root/IronManRecomp.cmd" -Destination $install
$launcherScripts = 'Play.ps1','Local-Environment.ps1','Preparation-Paths.ps1','Preparation-Identity.ps1','Preparation-Sdk.ps1'
foreach ($name in $launcherScripts) {
    Copy-Item -LiteralPath "$root/scripts/$name" -Destination "$install/scripts"
}
Copy-Item -LiteralPath "$root/config/extracted-game-files.json" -Destination "$install/config"
$output = @(& "$install/IronManRecomp.cmd" --prepare "--game=$game" "--data=$managed")
if ($LASTEXITCODE -ne 2 -or ($output -join ' ') -notlike '*wrong-input game*Unsupported Default.xex*' -or
    (Test-Path -LiteralPath $managed)) {
    throw 'The launcher did not reject the wrong input before writing player data.'
}

$runtime = Join-Path $manual 'runtime'
[void][IO.Directory]::CreateDirectory($runtime)
foreach ($name in 'IronMan.exe', 'ironman_native_backend.dll', 'rexgpu-xenos-null.dll') {
    [IO.File]::WriteAllText((Join-Path $runtime $name), "Fixture: $name")
}
$gameDigest = 'A' * 64
$inputs = [ordered]@{ game = $gameDigest; options = [ordered]@{ controllerMappings = $null } }
$key = Get-IdentityHash $inputs
$receipt = Join-Path $manual 'receipt.json'
Write-PreparationRecord $receipt ([ordered]@{
    schema = 2; key = $key; inputs = $inputs; gameSnapshot = "$gameDigest-123456789abc"
    guestReceipt = 'B' * 64; files = @(Get-RuntimeHashes $runtime)
})
$null = Read-PreparedRuntime $manual $key
$inputs.options.controllerMappings = 'C' * 64
if ((Get-IdentityHash $inputs) -ceq $key) { throw 'The effective mapping option did not change the key.' }
[IO.File]::WriteAllText((Join-Path $runtime 'unexpected.dll'), 'unlisted')
Assert-Rejected { Read-PreparedRuntime $manual $key } 'runtime is incomplete or has changed'

$manifestPath = Join-Path $root 'recomplauncher.json'
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
if ($manifest.start.args -match '\{input:' -or $manifest.prepare.keeps_copy -or
    $manifest.prepare.done -cne '{data}/builds/prepared.json') {
    throw 'The manifest does not match the prepared Play contract.'
}
if ($SchemaPath -and !(Test-Json -LiteralPath $manifestPath -SchemaFile $SchemaPath)) {
    throw 'The manifest does not pass the supplied official launcher schema.'
}
"Launcher path, input, manifest and receipt fixtures passed in $fixture."

# SETUP-01 cleanup fixtures

$stageRoot = Join-Path $manual 'stage'
$saveRoot = Join-Path $manual 'user'
$buildRoot = Join-Path $manual 'builds'

foreach ($directory in $stageRoot, $saveRoot, $buildRoot) {
    [void][IO.Directory]::CreateDirectory($directory)
}

$save = Join-Path $saveRoot 'save.fixture'
$prepared = Join-Path $buildRoot 'prepared.fixture'

[IO.File]::WriteAllText($save, 'preserve-save')
[IO.File]::WriteAllText($prepared, 'preserve-runtime')

# Read-only Git pack file.

$slot = Join-Path $stageRoot 'aaaaaaaaaaaa'
$packDirectory = Join-Path $slot '.git/objects/pack'

[void][IO.Directory]::CreateDirectory($packDirectory)

$pack = Join-Path $packDirectory 'pack-fixture.idx'
[IO.File]::WriteAllText($pack, 'read-only fixture')

[IO.File]::SetAttributes(
    $pack,
    ([IO.File]::GetAttributes($pack) -bor [IO.FileAttributes]::ReadOnly)
)

Remove-AbandonedStage $stageRoot $slot

if (Test-Path -LiteralPath $slot) {
    throw 'Read-only staging cleanup failed.'
}

'PASS: Read-only Git pack cleanup'

# Genuine file lock.

$slot = Join-Path $stageRoot 'bbbbbbbbbbbb'
[void][IO.Directory]::CreateDirectory($slot)

$locked = Join-Path $slot 'locked.idx'
[IO.File]::WriteAllText($locked, 'locked fixture')

$handle = [IO.File]::Open(
    $locked,
    [IO.FileMode]::Open,
    [IO.FileAccess]::ReadWrite,
    [IO.FileShare]::None
)

try {
    Remove-AbandonedStage $stageRoot $slot

    if (!(Test-Path -LiteralPath $slot)) {
        throw 'Expected locked staging slot to remain.'
    }
} finally {
    $handle.Dispose()
}

Remove-AbandonedStage $stageRoot $slot

if (Test-Path -LiteralPath $slot) {
    throw 'Cleanup failed after releasing the file lock.'
}

'PASS: Locked file recovery'

# Junction protection.

$slot = Join-Path $stageRoot 'cccccccccccc'
[void][IO.Directory]::CreateDirectory($slot)

New-Item -ItemType Junction `
    -Path (Join-Path $slot 'redirected') `
    -Target $saveRoot | Out-Null

Remove-AbandonedStage $stageRoot $slot

if (!(Test-Path -LiteralPath $slot) -or
    !(Test-Path -LiteralPath $save)) {
    throw 'Junction protection failed.'
}

'PASS: Redirected directory protection'

# Hard-link protection.

$slot = Join-Path $stageRoot 'dddddddddddd'
[void][IO.Directory]::CreateDirectory($slot)

New-Item -ItemType HardLink `
    -Path (Join-Path $slot 'linked.idx') `
    -Target $save | Out-Null

Remove-AbandonedStage $stageRoot $slot

if (!(Test-Path -LiteralPath $slot) -or
    !(Test-Path -LiteralPath $save)) {
    throw 'Hard-link protection failed.'
}

'PASS: Hard-link protection'

# Ignore directories that are not staging slots.

$other = Join-Path $stageRoot 'not-a-staging-slot'
[void][IO.Directory]::CreateDirectory($other)

Remove-AbandonedStage $stageRoot

if (!(Test-Path -LiteralPath $other)) {
    throw 'Unexpected directory was removed.'
}

if ((Get-Content -LiteralPath $save -Raw) -ne 'preserve-save' -or
    (Get-Content -LiteralPath $prepared -Raw) -ne 'preserve-runtime') {
    throw 'Protected data was modified.'
}

'PASS: Unrelated directories, saves and runtimes preserved'

# Test compiler selection using simulated installations.
# No real compiler installation is modified.

. "$root/scripts/Preparation-Sdk.ps1"

& {
    function Get-IronManLlvmCandidate([string]$Directory) {
        switch ($Directory) {
            'fixture-old' {
                throw 'Clang 19.1.5 is too old.'
            }
            'fixture-new' {
                [pscustomobject]@{
                    Directory = $Directory
                    Version = [version]'22.1.3'
                }
            }
            default {
                throw 'Unavailable fixture installation.'
            }
        }
    }

    $selected = Select-IronManLlvm `
        -Bundled 'fixture-old' `
        -PathCandidates @('fixture-new')

    if ($selected.Directory -ne 'fixture-new') {
        throw 'External LLVM fallback failed.'
    }

    'PASS: Old bundled LLVM rejected; compatible external LLVM selected'

    $selected = Select-IronManLlvm `
        -Bundled 'fixture-old' `
        -Override 'fixture-new'

    if ($selected.Directory -ne 'fixture-new') {
        throw 'Explicit LLVM override failed.'
    }

    'PASS: Explicit LLVM override'

    Assert-Rejected {
        Select-IronManLlvm -Override 'fixture-old'
    } 'too old'

    'PASS: Incompatible explicit override rejected'

    Assert-Rejected {
        Select-IronManLlvm -Bundled 'fixture-old'
    } 'No compatible LLVM'

    'PASS: Missing compatible LLVM rejected'
}

'All SETUP-01 regression fixtures passed.'

# CMake compiler-cache fixtures.

$cacheFixture = Join-Path $fixture 'compiler cache'
[void][IO.Directory]::CreateDirectory($cacheFixture)

$cache = Join-Path $cacheFixture 'CMakeCache.txt'
$current = Join-Path $fixture 'LLVM current/bin/clang++.exe'
$previous = Join-Path $fixture 'LLVM old/bin/clang++.exe'

$argsFixture = @(
    "-DCMAKE_CXX_COMPILER:FILEPATH=$current"
)

Assert-IronManCompilerCache `
    -BuildDirectory $cacheFixture `
    -CompilerArgs $argsFixture

'PASS: Fresh CMake directory accepted'

[IO.File]::WriteAllText(
    $cache,
    "CMAKE_CXX_COMPILER:FILEPATH=$($current.Replace('\','/'))"
)

Assert-IronManCompilerCache `
    -BuildDirectory $cacheFixture `
    -CompilerArgs $argsFixture

'PASS: Matching CMake compiler cache accepted'

[IO.File]::WriteAllText(
    $cache,
    "CMAKE_CXX_COMPILER:FILEPATH=$previous"
)

$before = (Get-FileHash -LiteralPath $cache).Hash

Assert-Rejected {
    Assert-IronManCompilerCache `
        -BuildDirectory $cacheFixture `
        -CompilerArgs $argsFixture
} 'Stale CMake toolchain'

if ((Get-FileHash -LiteralPath $cache).Hash -ne $before) {
    throw 'Rejected cache was modified.'
}

'PASS: Stale CMake compiler rejected without modifying cache'
'All compiler-cache fixtures passed.'