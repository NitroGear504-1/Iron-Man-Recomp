# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
#Requires -Version 7.4
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Destination)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings
$repository = 'https://github.com/NitroGear504-1/rexglue-sdk.git'
# Fetch the exact commit, never a floating branch head. This checkout is a new
# unpublished SDK slot; interrupted retrieval is not used on the next run.
git init --quiet $Destination
if ($LASTEXITCODE) { throw 'Could not initialize the managed SDK checkout.' }
git -C $Destination remote add origin $repository
if ($LASTEXITCODE) { throw 'Could not configure the SDK source remote.' }
git -C $Destination fetch --no-tags origin $guestSdkPin
if ($LASTEXITCODE) { throw "Could not fetch SDK $guestSdkPin. Check network access to GitHub or supply a verified prebuilt checkout with -SdkSource." }
git -C $Destination checkout --quiet --detach $guestSdkPin
if ($LASTEXITCODE) { throw 'Could not select the exact SDK revision.' }
git -C $Destination fetch --no-tags https://github.com/rexglue/rexglue-sdk.git refs/tags/v0.13.0:refs/tags/v0.13.0
if ($LASTEXITCODE) { throw 'Could not fetch the SDK version tag from upstream. Check network access to GitHub and retry.' }
git -C $Destination submodule update --init --recursive
if ($LASTEXITCODE) { throw 'Could not obtain the pinned SDK dependencies. Check GitHub access and retry.' }
Assert-PinnedSdk $Destination
"Verified SDK source $guestSdkPin."
