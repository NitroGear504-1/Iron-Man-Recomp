# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
#Requires -Version 7.0
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/../scripts/Preparation-Paths.ps1"

$root = (New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) "ironman-layout-$([guid]::NewGuid())")).FullName
$install = Join-Path $root 'install'
$game = Join-Path $root 'game'
$data = Join-Path $root 'data'

function Test-Layout($Name, $Install, $Game, $Data, $Sdk, $ExpectedError) {
    $actualError = $null
    try {
        Assert-PreparationLayout -Install $Install -Game $Game -Data $Data -Sdk $Sdk
    } catch {
        $actualError = $_.Exception.Message
    }
    if ($ExpectedError) {
        if ($actualError -notlike "*$ExpectedError*") {
            throw "$Name did not reject the layout as expected: $actualError"
        }
    } elseif ($actualError) {
        throw "$Name rejected a supported layout: $actualError"
    }
    Write-Output "PASS $Name"
}

try {
    Test-Layout 'managed SDK (not yet downloaded)' $install $game $data "$data/sdk"
    Test-Layout 'managed SDK with case and separator variations' $install $game $data "$data/SDK/"
    Test-Layout 'explicit development SDK' $install $game $data "$install/.local/sdk"
    Test-Layout 'external SDK with a shared name prefix' $install $game $data "$data-sdk"
    Test-Layout 'repeat launch without SDK' $install $game $data
    Test-Layout 'SDK equals data' $install $game $data $data 'Use a separate SDK'
    Test-Layout 'SDK is an ancestor of data' $install $game "$root/external/profile" "$root/external" 'Use a separate SDK'
    Test-Layout 'arbitrary SDK child of data' $install $game $data "$data/another-sdk" 'Use a separate SDK'
    Test-Layout 'SDK below managed SDK' $install $game $data "$data/sdk/nested" 'Use a separate SDK'
    Test-Layout 'SDK in saves and settings' $install $game $data "$data/user" 'Use a separate SDK'
    Test-Layout 'SDK under cache' $install $game $data "$data/cache/sdk" 'Use a separate SDK'
    Test-Layout 'SDK under logs' $install $game $data "$data/logs/sdk" 'Use a separate SDK'
    Test-Layout 'SDK in game' $install $game $data "$game/sdk" 'Use a separate SDK'
    Test-Layout 'SDK encompasses game' $install "$game/retail" $data $game 'Use a separate SDK'
    Test-Layout 'SDK equals installation' $install $game $data $install 'Use a separate SDK'
    Test-Layout 'SDK under build output' $install $game $data "$install/out/sdk" 'Use a separate SDK'
    Test-Layout 'SDK under generated output' $install $game $data "$install/generated/sdk" 'Use a separate SDK'
    Test-Layout 'SDK equals installation state' $install $game $data "$install/.local" 'Use a separate SDK'
    Test-Layout 'game in managed SDK' $install "$data/sdk" $data "$data/sdk" 'Keep the game extraction'
    Test-Layout 'game in installation' $install "$install/game" $data $null 'Keep the game extraction'
    Test-Layout 'data in installation' $install $game "$install/data" $null 'Choose a player data directory'
    Test-Layout 'installation in data' "$data/install" $game $data $null 'Choose a player data directory'

    New-Item -ItemType Directory -Path $data, "$root/redirected-saves" | Out-Null
    $link = New-Item -ItemType Junction -Path "$data/user" -Target "$root/redirected-saves"
    try {
        Test-Layout 'external SDK aliases redirected saves' $install $game $data "$root/redirected-saves/sdk" 'Keep the SDK separate'
        New-Item -ItemType Directory -Path "$data/sdk" | Out-Null
        Test-Layout 'existing managed SDK beside redirected saves' $install $game $data "$data/sdk"
    } finally {
        # Delete the junction itself, not its target.
        [IO.Directory]::Delete($link.FullName)
    }
    [IO.Directory]::Delete((Join-Path $data 'sdk'))
    $link = New-Item -ItemType Junction -Path "$data/sdk" -Target "$root/redirected-saves"
    try {
        $userLink = New-Item -ItemType Junction -Path "$data/user" -Target "$root/redirected-saves"
        try {
            Test-Layout 'managed SDK junction aliases saves' $install $game $data "$data/sdk" 'Keep the SDK separate'
        } finally {
            [IO.Directory]::Delete($userLink.FullName)
        }
    } finally {
        [IO.Directory]::Delete($link.FullName)
    }
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force
}
