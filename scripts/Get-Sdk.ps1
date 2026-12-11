# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Destination,
    [string]$Repository = 'https://github.com/NitroGear504-1/rexglue-sdk.git',
    [string]$Branch = 'alpha-02-sdk-v0.13-port'
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/Local-Environment.ps1"
$pin = $guestSdkPin
$destination = [IO.Path]::GetFullPath($Destination)
if (Test-Path -LiteralPath $destination) {
    if (!(Test-Path -LiteralPath (Join-Path $destination '.git'))) {
        throw "SDK destination exists but is not a Git checkout: $destination"
    }
} else {
    $parent = Split-Path -Parent $destination
    New-Item -ItemType Directory -Force -Path $parent | Out-Null
    & git clone --branch $Branch --recurse-submodules --no-tags $Repository $destination
    if ($LASTEXITCODE) { throw "Could not retrieve SDK branch $Branch from $Repository. The maintainer must publish it or provide a local checkout." }
}
$head = (git -C $destination rev-parse HEAD 2>$null).Trim()
if ($head -ne $pin) {
    & git -C $destination fetch --no-tags origin $Branch
    if ($LASTEXITCODE) { throw "The SDK repository does not expose branch $Branch at accepted commit $pin. Do not substitute another SDK revision." }
    & git -C $destination checkout --detach "origin/$Branch"
    if ($LASTEXITCODE) { throw "The SDK checkout could not select accepted commit $pin." }
}
& git -C $destination submodule update --init --recursive
if ($LASTEXITCODE) { throw 'The SDK recursive dependencies could not be retrieved.' }
Assert-PinnedSdk $destination
$changes = @(git -C $destination status --porcelain --untracked-files=no --ignore-submodules=untracked)
if ($LASTEXITCODE -or $changes.Count) { throw 'The SDK checkout has tracked changes after retrieval.' }
Write-Output "Pinned SDK ready at $destination ($pin)."
