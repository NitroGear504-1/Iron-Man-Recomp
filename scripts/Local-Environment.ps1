# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
# Shared paths for the PowerShell entry points. Dot-source from scripts/.
$workspace = Split-Path -Parent $PSScriptRoot
$localSettingsPath = Join-Path $workspace '.local/development.psd1'
$localSettings = if (Test-Path -LiteralPath $localSettingsPath) {
    Import-PowerShellDataFile -LiteralPath $localSettingsPath
} else { @{} }

function Get-LocalPath([string]$Name, [string]$Override, [string]$Default) {
    if ($Override) { return (Resolve-Path -LiteralPath $Override).ProviderPath }
    $path = if ($localSettings[$Name]) { $localSettings[$Name] } else { $Default }
    if (!$path) { return }
    [IO.Path]::GetFullPath($path, $workspace)
}

$guestSdkPin = 'ab174322e988a4f461b5adf0ae8ded366b7a1af9'

function Assert-PinnedSdk([string]$Source) {
    $pin = $guestSdkPin
    $head = git -C $Source rev-parse HEAD
    if ($LASTEXITCODE -or $head -ne $pin) {
        throw "Expected SDK commit $pin at '$Source'."
    }
    $dependencies = @(git -C $Source submodule status --recursive)
    if ($LASTEXITCODE -or $dependencies.Count -ne 16 -or ($dependencies -match '^[-+U]')) {
        throw 'Initialize and verify all 16 recursive SDK pins first.'
    }
}

function Get-SupportedGuestHash([string]$GameRoot) {
    $game = Join-Path $GameRoot 'Default.xex'
    if (!(Test-Path -LiteralPath $game -PathType Leaf)) {
        throw 'Missing Default.xex. Supply your own locally extracted game directory with -GameRoot.'
    }
    $hash = (Get-FileHash -LiteralPath $game).Hash
    if ($hash -ne '3E857D04568EFD02C4F7B1CA4AB42892932FED0C7EEACDD1C4BD59606AF1AAF6') {
        throw 'Unsupported Default.xex revision.'
    }
    $hash
}

function Get-GuestOutputIdentity([string]$Output, [string]$GameHash, [string]$ToolHash) {
    # SDK codegen.stamp records inputs and output names, not output bytes.
    # Bind the selector's actual inputs to a successful local Generate run.
    $units = Get-ChildItem -LiteralPath $Output -File |
        Where-Object Extension -in '.cpp', '.h', '.cmake' | Sort-Object -Property Name -CaseSensitive |
        ForEach-Object { "$($_.Name) $((Get-FileHash -LiteralPath $_.FullName).Hash)" }
    [ordered]@{
        schema = 1
        game = $GameHash
        sdk = $guestSdkPin
        codegen = $ToolHash
        manifest = (Get-FileHash -LiteralPath (Join-Path $workspace 'config/IronMan_manifest.toml')).Hash
        units = @($units)
    } | ConvertTo-Json -Compress
}

function Assert-GuestOutputIdentity([string]$Output, [string]$GameRoot, [string]$SdkSource) {
    $gameHash = Get-SupportedGuestHash $GameRoot
    $receipt = Join-Path $Output 'ironman-input.json'
    if (!(Test-Path -LiteralPath $receipt -PathType Leaf)) {
        throw 'Missing local guest output identity. Move generated/default aside and run Generate.ps1 with the pinned SDK.'
    }
    $toolHash = (Get-FileHash -LiteralPath (Join-Path $SdkSource 'out/install/win-amd64/bin/rexglue.exe')).Hash
    if ([IO.File]::ReadAllText($receipt) -cne (Get-GuestOutputIdentity $Output $gameHash $toolHash)) {
        throw 'Generated guest inputs or outputs changed. Move generated/default aside and run Generate.ps1 again.'
    }
}
