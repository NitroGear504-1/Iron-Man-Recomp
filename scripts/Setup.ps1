# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param([string]$SdkSource, [string]$PythonExecutable, [ValidateRange(1,16)][int]$Jobs=8, [switch]$PreparedEnvironment)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings:$PreparedEnvironment
$sdk = Get-LocalPath SdkSource $SdkSource '.local/sdk'
Assert-PinnedSdk $sdk
$PythonExecutable = Get-LocalPath PythonExecutable $PythonExecutable
if (!$PythonExecutable) {
    $PythonExecutable = (Get-Command python.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
}
if (!$PythonExecutable -or !(Test-Path -LiteralPath $PythonExecutable -PathType Leaf)) {
    throw 'Python 3 is required by the pinned SDK. Add it to PATH or pass -PythonExecutable.'
}
if (!$PreparedEnvironment) { . "$PSScriptRoot/Enter-Environment.ps1" }
. "$PSScriptRoot/Preparation-Sdk.ps1"
$compilerArgs = @(Get-IronManCompilerArgs)
Assert-IronManCompilerCache `
    -BuildDirectory (Join-Path $sdk 'out/build/win-amd64') `
    -CompilerArgs $compilerArgs
Push-Location $sdk
try {
    cmake --preset win-amd64 @compilerArgs "-DPYTHON_EXECUTABLE:FILEPATH=$PythonExecutable"
    if ($LASTEXITCODE) { throw 'SDK configure failed.' }
    ninja -C out/build/win-amd64 -f build-Release.ninja -j $Jobs install
    if ($LASTEXITCODE) { throw 'SDK install failed.' }
} finally { Pop-Location }
