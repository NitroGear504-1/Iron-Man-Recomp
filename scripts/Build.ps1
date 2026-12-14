# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param(
 [string]$SdkSource,
 [string]$ControllerMappings,
 [ValidateRange(1,16)][int]$Jobs=8,
 [switch]$Clean,
 [string]$GameRoot,
 [string]$WorkRoot
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings:([bool]$WorkRoot)
$SdkSource = Get-LocalPath SdkSource $SdkSource '.local/sdk'
$ControllerMappings = Get-LocalPath ControllerMappings $ControllerMappings
Assert-PinnedSdk $SdkSource
if (!(Test-Path -LiteralPath (Join-Path $SdkSource 'out/install/win-amd64/bin/rexglue.exe') -PathType Leaf)) {
    throw 'Run Setup.ps1 for the selected SDK before building.'
}
$buildRoot = if ($WorkRoot) { $WorkRoot } else { $workspace }
$guestDirectory = Join-Path $buildRoot 'generated/default'
if (!(Test-Path -LiteralPath (Join-Path $guestDirectory 'sources.cmake') -PathType Leaf)) {
    throw 'Run Generate.ps1 before building.'
}
if (!$WorkRoot) { . "$PSScriptRoot/Enter-Environment.ps1" }
. "$PSScriptRoot/Preparation-Sdk.ps1"
$compilerArgs = @(Get-IronManCompilerArgs)
$buildDirectory = Join-Path $buildRoot 'out/native-release'
if ($Clean -and (Test-Path -LiteralPath $buildDirectory)) {
    foreach ($directory in @((Split-Path -Parent $buildDirectory), $buildDirectory)) {
        if ((Get-Item -LiteralPath $directory).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Cannot clean through a redirected directory: $directory"
        }
    }
    Remove-Item -LiteralPath $buildDirectory -Recurse -Force
}
Assert-IronManCompilerCache `
    -BuildDirectory $buildDirectory `
    -CompilerArgs $compilerArgs

& "$PSScriptRoot/Prepare-Runtime.ps1" -SdkSource $SdkSource -GameRoot $GameRoot -WorkRoot $WorkRoot
Push-Location $workspace
try {
 if ($WorkRoot) {
    cmake -S $workspace -B $buildDirectory -G Ninja "-DSDK:PATH=$SdkSource" "-DGUEST_DIR:PATH=$guestDirectory" '-DCMAKE_BUILD_TYPE=Release' @compilerArgs
 } else {
    cmake --preset native-local @compilerArgs "-DSDK:PATH=$SdkSource" "-DGUEST_DIR:PATH=$guestDirectory"
 }
 if($LASTEXITCODE){throw 'Runtime configure failed. Use -Clean if switching SDKs or moving the workspace.'}
 ninja -C $buildDirectory -j $Jobs IronMan
 if($LASTEXITCODE){throw 'Runtime build failed.'}
 & "$PSScriptRoot/Stage-LocalRuntime.ps1" -SdkSource $SdkSource -ControllerMappings $ControllerMappings -WorkRoot $WorkRoot
} finally { Pop-Location }
