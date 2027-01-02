# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
#Requires -Version 7.4
[CmdletBinding()]
param([string]$Destination)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings

if (!$Destination) { $Destination = 'external/rexglue' }
$Destination = [IO.Path]::GetFullPath($Destination, $workspace)

$repository = 'https://github.com/NitroGear504-1/rexglue-sdk.git'
$upstream = 'https://github.com/rexglue/rexglue-sdk.git'
$versionTag = 'v0.16.1'
$versionTagSha = '62ca06cdb403dcd7c3b87407d8295d6ec90d5e60'

# Initialize or reuse an existing Git submodule checkout. After a plain clone the
# folder is there but empty, and Git run in it would work on this project's own
# repository. --show-cdup prints nothing only at the top of a repository.
$above = git -c core.longpaths=true -C $Destination rev-parse --show-cdup 2>$null
$newCheckout = ($LASTEXITCODE -ne 0 -or [bool]$above)
if ($newCheckout) {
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

# The current SDK is one commit past the lightweight version tag.
# Limit history only in a fresh checkout for this verified pin pair.
$short = $newCheckout -and $guestSdkPin -ceq 'f27e3ff951d9df08d42bde6bab11c0b0845c989a' -and
    $versionTagSha -ceq '62ca06cdb403dcd7c3b87407d8295d6ec90d5e60'
$tagOptions = @()
git -c core.longpaths=true -C $Destination cat-file -e "${guestSdkPin}^{commit}" 2>$null
if ($LASTEXITCODE) {
    if ($short) {
        git -c core.longpaths=true -C $Destination fetch --depth=2 --no-tags origin $guestSdkPin
        if ($LASTEXITCODE) { $short = $false }
        else { $tagOptions = @('--depth=1') }
    }
    if (!$short) {
        git -c core.longpaths=true -C $Destination fetch --no-tags origin $guestSdkPin
        if ($LASTEXITCODE) { throw "Could not fetch SDK $guestSdkPin. Check network access to GitHub or supply a verified prebuilt checkout with -SdkSource." }
    }
}

git -c core.longpaths=true -C $Destination checkout --quiet --detach $guestSdkPin
if ($LASTEXITCODE) { throw 'Could not select the exact SDK revision.' }

# Ensure the upstream v0.16.1 tag is present locally (idempotent: skip when
# already recorded at the expected SHA, try the fork first, then upstream).
# Use ${versionTag} (braced) so PowerShell does not interpret the trailing ':'
# as a drive/scope qualifier, which would mangle the Git refspec.
$tagRef = "refs/tags/${versionTag}"
$tagSha = git -c core.longpaths=true -C $Destination rev-parse refs/tags/${versionTag} 2>$null
if ($LASTEXITCODE -or $tagSha -cne $versionTagSha) {
    git -c core.longpaths=true -C $Destination fetch --no-tags @tagOptions origin "${tagRef}:${tagRef}" 2>$null
    if ($LASTEXITCODE) {
        git -c core.longpaths=true -C $Destination fetch --no-tags @tagOptions $upstream "${tagRef}:${tagRef}"
        if ($LASTEXITCODE) { throw 'Could not fetch the SDK version tag from the SDK fork or upstream. Check network access to GitHub and retry.' }
    }
}

$verifiedTag = git -c core.longpaths=true -C $Destination rev-parse --verify $tagRef
if ($LASTEXITCODE -or $verifiedTag -cne $versionTagSha) { throw "Unexpected SDK version tag $versionTag." }
if ($short) {
    $description = git -c core.longpaths=true -C $Destination describe --tags --long --match $versionTag HEAD
    if ($LASTEXITCODE -or $description -cnotmatch '^v0\.16\.1-1-g[0-9a-f]+$') {
        throw 'SDK version ancestry does not match the pinned revision.'
    }
}

# Clone dependencies concurrently while preserving exact recursive pins.
git -c core.longpaths=true -C $Destination submodule update --init --recursive --jobs 4 --depth 1
if ($LASTEXITCODE) {
    Write-Warning 'Shallow dependency checkout failed. Retrying without the depth limit.'
    git -c core.longpaths=true -C $Destination submodule update --init --recursive --jobs 2
}
if ($LASTEXITCODE) { throw 'Could not obtain the pinned SDK dependencies. Check GitHub access and retry.' }

Assert-PinnedSdk $Destination
"Verified SDK source $guestSdkPin."
