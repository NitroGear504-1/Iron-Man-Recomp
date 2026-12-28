# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
#Requires -Version 7.4
[CmdletBinding()]
param([string]$Destination)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings

if (!$Destination) { $Destination = 'external/rexglue' }
$Destination = [IO.Path]::GetFullPath($Destination, $workspace)

$repository = 'https://github.com/NitroGear504-1/rexglue-sdk.git'
$upstream = 'https://github.com/rexglue/rexglue-sdk.git'
$versionTag = 'v0.13.0'
$versionTagSha = 'c6a2915b67f2d62103a896cb5f8ff17c50dd185e'

# Initialize or reuse an existing Git submodule checkout. After a plain clone the
# folder is there but empty, and Git run in it would work on this project's own
# repository. --show-cdup prints nothing only at the top of a repository.
$above = git -c core.longpaths=true -C $Destination rev-parse --show-cdup 2>$null
if ($LASTEXITCODE -or $above) {
    git -c core.longpaths=true init --quiet $Destination
    if ($LASTEXITCODE) { throw 'Could not initialize the managed SDK checkout.' }
}

# Configure the SDK source remote idempotently.
$remotes = @(git -c core.longpaths=true -C $Destination remote)
if ($remotes -notcontains 'origin') {
    git -c core.longpaths=true -C $Destination remote add origin $repository
    if ($LASTEXITCODE) { throw 'Could not configure the SDK source remote.' }
} else {
    $currentUrl = @(git -c core.longpaths=true -C $Destination remote get-url origin)
    if ($currentUrl -ne $repository) {
        git -c core.longpaths=true -C $Destination remote set-url origin $repository
        if ($LASTEXITCODE) { throw 'Could not update the SDK source remote.' }
    }
}

# Fetch the exact commit, never a floating branch head.
git -c core.longpaths=true -C $Destination fetch --no-tags origin $guestSdkPin
if ($LASTEXITCODE) { throw "Could not fetch SDK $guestSdkPin. Check network access to GitHub or supply a verified prebuilt checkout with -SdkSource." }

git -c core.longpaths=true -C $Destination checkout --quiet --detach $guestSdkPin
if ($LASTEXITCODE) { throw 'Could not select the exact SDK revision.' }

# Ensure the upstream v0.13.0 tag is present locally (idempotent: skip when
# already recorded at the expected SHA, try the fork first, then upstream).
# Use ${versionTag} (braced) so PowerShell does not interpret the trailing ':'
# as a drive/scope qualifier, which would mangle the Git refspec.
$tagRef = "refs/tags/${versionTag}"
$tagSha = git -c core.longpaths=true -C $Destination rev-parse refs/tags/${versionTag} 2>$null
if ($LASTEXITCODE -or $tagSha -cne $versionTagSha) {
    git -c core.longpaths=true -C $Destination fetch --no-tags origin "${tagRef}:${tagRef}" 2>$null
    if ($LASTEXITCODE) {
        git -c core.longpaths=true -C $Destination fetch --no-tags $upstream "${tagRef}:${tagRef}"
        if ($LASTEXITCODE) { throw 'Could not fetch the SDK version tag from the SDK fork or upstream. Check network access to GitHub and retry.' }
    }
}

git -c core.longpaths=true -C $Destination submodule update --init --recursive
if ($LASTEXITCODE) { throw 'Could not obtain the pinned SDK dependencies. Check GitHub access and retry.' }

Assert-PinnedSdk $Destination
"Verified SDK source $guestSdkPin."
