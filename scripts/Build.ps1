# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param(
 [string]$SdkSource,
 [string]$ControllerMappings,
 [ValidateRange(1,16)][int]$Jobs=8,
 [switch]$Clean,
 [string]$GameRoot
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Local-Environment.ps1"
$SdkSource = Get-LocalPath SdkSource $SdkSource '.local/sdk'
$ControllerMappings = Get-LocalPath ControllerMappings $ControllerMappings
Assert-PinnedSdk $SdkSource
if (!(Test-Path -LiteralPath (Join-Path $SdkSource 'out/install/win-amd64/bin/rexglue.exe') -PathType Leaf)) {
    throw 'Run Setup.ps1 for the selected SDK before building.'
}
if (!(Test-Path -LiteralPath (Join-Path $workspace 'generated/default/sources.cmake') -PathType Leaf)) {
    throw 'Run Generate.ps1 before building.'
}
. "$PSScriptRoot/Enter-Environment.ps1"
$buildDirectory = Join-Path $workspace 'out/native-release'
if ($Clean -and (Test-Path -LiteralPath $buildDirectory)) {
    foreach ($directory in @((Split-Path -Parent $buildDirectory), $buildDirectory)) {
        if ((Get-Item -LiteralPath $directory).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Cannot clean through a redirected directory: $directory"
        }
    }
    Remove-Item -LiteralPath $buildDirectory -Recurse -Force
}
& "$PSScriptRoot/Prepare-Runtime.ps1" -SdkSource $SdkSource -GameRoot $GameRoot
Push-Location $workspace
try {
 cmake --preset native-local "-DSDK:PATH=$SdkSource"
 if($LASTEXITCODE){throw 'Runtime configure failed. Use -Clean if switching SDKs or moving the workspace.'}
 ninja -C out/native-release -j $Jobs IronMan
 if($LASTEXITCODE){throw 'Runtime build failed.'}
 & "$PSScriptRoot/Stage-LocalRuntime.ps1" -SdkSource $SdkSource -ControllerMappings $ControllerMappings
} finally { Pop-Location }
