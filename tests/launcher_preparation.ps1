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
