# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/Enter-Environment.ps1"

$project = Split-Path -Parent $PSScriptRoot
$testOutput = Join-Path $project 'out/camera-identity-tests'
New-Item -ItemType Directory -Force -Path $testOutput | Out-Null
$source = Join-Path $project 'tests/camera_player_identity_test.cpp'
$object = Join-Path $testOutput 'camera_player_identity_test.obj'
$exe = Join-Path $testOutput 'camera_player_identity_test.exe'

& clang-cl /nologo /std:c++17 /EHsc /W4 /WX "/Fo$object" "/Fe$exe" $source
if ($LASTEXITCODE -ne 0) { throw 'Camera player identity test did not compile.' }

& $exe
if ($LASTEXITCODE -ne 0) { throw "Camera player identity test failed (exit $LASTEXITCODE)." }
