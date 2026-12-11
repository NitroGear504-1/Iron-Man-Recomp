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
# Handle Git's exit codes here while preserving its diagnostic on stderr.
$PSNativeCommandUseErrorActionPreference = $false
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
    if ($LASTEXITCODE) {
        throw "Git could not clone SDK branch '$Branch' from '$Repository'. See the Git error above. For DNS or connection errors, restore access and retry, or use a verified local SDK checkout."
    }
}
$head = git -C $destination rev-parse HEAD
if ($LASTEXITCODE) { throw "Cannot read the SDK checkout at '$destination'. See the Git error above." }
if ($head -ne $pin) {
    & git -C $destination fetch --no-tags origin $Branch
    if ($LASTEXITCODE) {
        throw "Git could not fetch SDK branch '$Branch' at '$destination'. See the Git error above. Retry after restoring access or use a verified checkout of $pin."
    }
    $fetched = git -C $destination rev-parse FETCH_HEAD
    if ($LASTEXITCODE -or $fetched -ne $pin) {
        throw "SDK branch '$Branch' did not resolve to accepted commit $pin. Do not substitute another SDK revision."
    }
    & git -C $destination checkout --detach $pin
    if ($LASTEXITCODE) { throw "The SDK checkout could not select accepted commit $pin." }
}
try {
    Assert-PinnedSdk $destination
} catch {
    & git -C $destination submodule update --init --recursive
    if ($LASTEXITCODE) { throw 'Git could not initialize the SDK recursive dependencies. See the Git error above, then retry with the same SDK checkout.' }
    Assert-PinnedSdk $destination
}
$changes = @(git -C $destination status --porcelain --untracked-files=no --ignore-submodules=untracked)
if ($LASTEXITCODE -or $changes.Count) { throw 'The SDK checkout has tracked changes after retrieval.' }
# The fork has the release commit but does not advertise the upstream
# v0.13.0 tag used by the SDK to derive the installed version.
$versionTag = 'refs/tags/v0.13.0'
$versionBase = 'c6a2915b67f2d62103a896cb5f8ff17c50dd185e'
$tagCommit = git -C $destination rev-parse --verify "${versionTag}^{commit}" 2>$null
if ($LASTEXITCODE) {
    & git -C $destination fetch --no-tags https://github.com/rexglue/rexglue-sdk.git "${versionTag}:$versionTag"
    if ($LASTEXITCODE) { throw 'Could not retrieve the upstream SDK version tag.' }
    $tagCommit = git -C $destination rev-parse --verify "${versionTag}^{commit}"
}
if ($LASTEXITCODE -or $tagCommit -cne $versionBase) {
    throw 'The upstream SDK version tag does not match the expected commit.'
}
Write-Output "Pinned SDK ready at $destination ($pin)."
