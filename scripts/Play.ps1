# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
#Requires -Version 7.0
[CmdletBinding()]
param(
    [switch]$Prepare,
    [Parameter(Mandatory)][string]$GameRoot,
    [string]$SdkSource,
    [string]$PythonExecutable,
    [string]$DataRoot,
    [ValidateRange(1,16)][int]$Jobs = 4,
    [ValidateRange(0,600)][int]$TestSeconds = 0
)

$ErrorActionPreference = 'Stop'
if (!$IsWindows -or [Runtime.InteropServices.RuntimeInformation]::ProcessArchitecture -ne 'X64') {
    throw 'Use x64 PowerShell 7 on Windows x64.'
}
. "$PSScriptRoot/Local-Environment.ps1"
. "$PSScriptRoot/Preparation-Paths.ps1"

function Get-RuntimeHashes([string]$Directory) {
    $names = @('IronMan.exe', 'ironman_native_backend.dll', 'rexgpu-xenos-null.dll')
    foreach ($name in $names) {
        if (!(Test-Path -LiteralPath (Join-Path $Directory $name) -PathType Leaf)) {
            throw "Missing runtime file $name. Run preparation again."
        }
    }
    Get-ChildItem -LiteralPath $Directory -File |
        Where-Object { $_.Extension -eq '.dll' -or $_.Name -in @('IronMan.exe', 'gamecontrollerdb.txt') } |
        Sort-Object Name -CaseSensitive |
        ForEach-Object { "$($_.Name) $((Get-FileHash -LiteralPath $_.FullName).Hash)" }
}

if (!(Test-Path -LiteralPath $GameRoot -PathType Container)) {
    Write-Output 'wrong-input game Choose your complete extracted Iron Man game folder.'
    exit 2
}
$GameRoot = (Resolve-Path -LiteralPath $GameRoot).ProviderPath
try {
    $gameHash = Get-SupportedGuestHash $GameRoot
} catch {
    Write-Output "wrong-input game $($_.Exception.Message)"
    exit 2
}
# A matching XEX alone is not a playable extraction. Check the bootstrap and
# first route packages; the rest of the intact extraction is still required.
foreach ($package in 'CoreGameCode', 'DVD_MainMenu', 'CIS_MainMenu', 'DVD_Escape', 'CIS_Escape') {
    $file = Get-Item -LiteralPath (Join-Path $GameRoot "$package.pkg") -ErrorAction SilentlyContinue
    if (!$file -or $file.PSIsContainer -or !$file.Length) {
        Write-Output "wrong-input game Missing or empty $package.pkg. Select the complete extraction."
        exit 2
    }
}

$data = if ($DataRoot) {
    $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($DataRoot)
} else {
    Join-Path $env:LOCALAPPDATA 'IronManRecomp'
}
$local = Join-Path $workspace '.local'
$output = Join-Path $workspace 'generated'
$build = Join-Path $workspace 'out'
$sdk = $null
if ($Prepare) {
    $sdk = Get-LocalPath SdkSource $SdkSource ''
    $managedSdk = !$sdk
    if ($managedSdk) { $sdk = Join-Path $data 'sdk' }
}
Assert-PreparationLayout -Install $workspace -Game $GameRoot -Data $data -Sdk $sdk

$runtime = Join-Path $build 'native-release/runtime'
$receipt = Join-Path $local 'alpha-runtime.json'
New-Item -ItemType Directory -Force -Path $local | Out-Null
try {
    $lock = [IO.File]::Open((Join-Path $local 'alpha.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
} catch {
    throw "Cannot lock this installation. Close the game or other preparation session: $($_.Exception.Message)"
}
try {
    if ($Prepare) {
        if (Get-Process IronMan -ErrorAction SilentlyContinue) { throw 'Close Iron Man before preparing.' }
        foreach ($command in 'git.exe', 'cmake.exe', 'ninja.exe') {
            if (!(Get-Command $command -CommandType Application -ErrorAction SilentlyContinue)) {
                throw "Missing $command. Install it, add it to PATH and reopen PowerShell."
            }
        }
        $cmakeVersion = (& cmake.exe --version | Select-Object -First 1)
        if ($LASTEXITCODE -or $cmakeVersion -notmatch '^cmake version (\d+\.\d+)' -or
            [version]$Matches[1] -lt [version]'3.25') {
            throw 'CMake 3.25 or newer is required.'
        }
        if ($managedSdk) {
            Write-Output 'progress 0.05 Obtaining the pinned SDK source'
            & "$PSScriptRoot/Get-Sdk.ps1" -Destination $sdk
        }
        if (!(Test-Path -LiteralPath $sdk -PathType Container)) {
            throw "Missing SDK at '$sdk'. Obtain the exact checkout ($guestSdkPin); see docs/BUILD.md."
        }
        Assert-PinnedSdk $sdk
        $sdkChanges = @(git -C $sdk status --porcelain --untracked-files=no --ignore-submodules=untracked)
        if ($LASTEXITCODE -or $sdkChanges.Count) {
            throw 'The SDK or a submodule has tracked changes. Use a clean checkout of the accepted pin.'
        }
        if (Test-Path -LiteralPath $receipt) { Remove-Item -LiteralPath $receipt }
        if (!(Test-Path -LiteralPath (Join-Path $sdk 'out/install/win-amd64/bin/rexglue.exe') -PathType Leaf)) {
            Write-Output 'progress 0.15 Building the pinned SDK tools'
            & "$PSScriptRoot/Setup.ps1" -SdkSource $sdk -PythonExecutable $PythonExecutable -Jobs $Jobs
        }
        if (!(Test-Path -LiteralPath (Join-Path $output 'default'))) {
            Write-Output 'progress 0.55 Generating local guest source'
            & "$PSScriptRoot/Generate.ps1" -SdkSource $sdk -GameRoot $GameRoot
        }
        Write-Output 'progress 0.75 Compiling the local runtime'
        & "$PSScriptRoot/Build.ps1" -SdkSource $sdk -GameRoot $GameRoot -Jobs $Jobs
        $inventory = [ordered]@{ schema = 1; game = $gameHash; sdk = $guestSdkPin; files = @(Get-RuntimeHashes $runtime) }
        [IO.File]::WriteAllText("$receipt.tmp", ($inventory | ConvertTo-Json))
        [IO.File]::Move("$receipt.tmp", $receipt, $true)
        Write-Output 'progress 1 Preparation complete'
        Write-Output 'Preparation completed. Run Play.ps1 again without -Prepare to start.'
        return
    }

    if (!(Test-Path -LiteralPath $receipt -PathType Leaf)) {
        throw 'This copy is not prepared. Run Play.ps1 with -Prepare first.'
    }
    $inventory = Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
    if ($inventory.schema -ne 1 -or $inventory.game -ne $gameHash -or $inventory.sdk -ne $guestSdkPin -or
        ($inventory.files -join "`n") -cne ((Get-RuntimeHashes $runtime) -join "`n")) {
        throw 'The staged runtime changed or is incomplete. Run preparation again.'
    }
    & "$PSScriptRoot/Launch.ps1" -GameRoot $GameRoot -ControlProfile PC -Wait -TestSeconds $TestSeconds `
        -UserRoot (Join-Path $data 'user') -CacheRoot (Join-Path $data 'cache') -CaptureRoot (Join-Path $data 'logs')
} finally {
    $lock.Dispose()
}
