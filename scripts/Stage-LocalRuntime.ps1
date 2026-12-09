# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param(
  [Parameter(Mandatory)][string]$SdkSource,
  [string]$ControllerMappings
)
$ErrorActionPreference='Stop'
$sdk=(Resolve-Path -LiteralPath $SdkSource).Path
if ((git -C $sdk rev-parse HEAD) -ne 'ab174322e988a4f461b5adf0ae8ded366b7a1af9') {
  throw 'Wrong SDK pin.'
}
$modules='rexapp rexapu-sdl3 rexapu rexbase rexfilesystem rexgpu rexhid-sdl3 rexhid-xinput rexhid rexkernel rexppc rexui-sdl3 rexui rexxam rexxbdm SDL3 rexgpu-xenos-d3d12 rexgpu-xenos-vulkan' -split ' '
$bin=Join-Path $sdk 'out/install/win-amd64/bin'
$runtime=Join-Path $PSScriptRoot '../out/native-release/runtime'
if (!(Test-Path -LiteralPath (Join-Path $runtime 'IronMan.exe') -PathType Leaf)) {
  throw 'Build the Iron Man executable first.'
}
foreach ($module in $modules) {
  $source=Join-Path $bin "$module.dll"
  if (!(Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing SDK install module $module." }
}
foreach ($module in $modules) {
  $source=Join-Path $bin "$module.dll"
  $target=Join-Path $runtime "$module.dll"
  $hash = (Get-FileHash -LiteralPath $source).Hash
  if ((Test-Path -LiteralPath $target -PathType Leaf) -and (Get-FileHash -LiteralPath $target).Hash -eq $hash) {
    continue
  }
  Copy-Item -LiteralPath $source -Destination $target -Force
  if ($hash -ne (Get-FileHash -LiteralPath $target).Hash) {
    throw "Payload hash mismatch: $module"
  }
}
if ($ControllerMappings) {
  $target = Join-Path $runtime 'gamecontrollerdb.txt'
  if (!(Test-Path -LiteralPath $target -PathType Leaf) -or
      (Get-FileHash -LiteralPath $ControllerMappings).Hash -ne (Get-FileHash -LiteralPath $target).Hash) {
    Copy-Item -LiteralPath $ControllerMappings -Destination $target -Force
  }
}
"Verified $($modules.Count) runtime modules against the local SDK install."
