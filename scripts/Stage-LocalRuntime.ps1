# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param(
  [Parameter(Mandatory)][string]$SdkSource,
  [string]$ControllerMappings,
  [string]$WorkRoot
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings:([bool]$WorkRoot)
$sdk=(Resolve-Path -LiteralPath $SdkSource).Path
Assert-PinnedSdk $sdk
$bin=Join-Path $sdk 'out/install/win-amd64/bin'
if (!$WorkRoot) { $WorkRoot = $workspace }
$runtime=Join-Path $WorkRoot 'out/native-release/runtime'
if (!(Test-Path -LiteralPath (Join-Path $runtime 'IronMan.exe') -PathType Leaf)) {
  throw 'Build the Iron Man executable first.'
}
# The inventory is derived from the pinned SDK install, not from a remembered
# count. Two install payloads are deliberately not staged:
$productModules=@{
  # The product builds its own native Xenos bridge under this exact module
  # name (CMake target ironman_xenos_bridge, OUTPUT_NAME rexgpu-xenos-null).
  # Staging the SDK's null provider would replace the product's own bridge.
  'rexgpu-xenos-null.dll' = 'the product provides its own native Xenos bridge under this module name'
}
$notRuntimeModules=@{
  # Tracy's profiler client is loaded by an instrumented build only; the
  # shipped runtime never loads it.
  'TracyClient.dll' = 'the Tracy profiler client is not a runtime module of the product'
}
$modules=@(Get-ChildItem -LiteralPath $bin -Filter '*.dll' -File |
  Where-Object { !$productModules.ContainsKey($_.Name) -and !$notRuntimeModules.ContainsKey($_.Name) } |
  Sort-Object -Property Name | ForEach-Object { $_.Name })
if (!$modules.Count) {
  throw "No runtime modules found in the pinned SDK install at '$bin'."
}
foreach ($module in $modules) {
  $source=Join-Path $bin "$module"
  if (!(Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing SDK install module $module." }
}
foreach ($module in $modules) {
  $source=Join-Path $bin "$module"
  $target=Join-Path $runtime "$module"
  $hash = (Get-FileHash -LiteralPath $source).Hash
  if ((Test-Path -LiteralPath $target -PathType Leaf) -and (Get-FileHash -LiteralPath $target).Hash -eq $hash) {
    continue
  }
  Copy-Item -LiteralPath $source -Destination $target -Force
  if ($hash -ne (Get-FileHash -LiteralPath $target).Hash) {
    throw "Payload hash mismatch: $module"
  }
}
# Integrity: every SDK-named module in the runtime must be the staged one, so a
# module left over from an older SDK cannot survive a pin move. The product's
# own modules must not be the SDK's copies.
foreach ($file in Get-ChildItem -LiteralPath $runtime -Filter '*.dll' -File) {
  $source=Join-Path $bin $file.Name
  if (!(Test-Path -LiteralPath $source -PathType Leaf)) { continue }
  $sdkHash=(Get-FileHash -LiteralPath $source).Hash
  $runtimeHash=(Get-FileHash -LiteralPath $file.FullName).Hash
  if ($productModules.ContainsKey($file.Name)) {
    if ($sdkHash -eq $runtimeHash) {
      throw "Refusing to stage: $($file.Name) in the runtime is the SDK's copy ($($productModules[$file.Name]))."
    }
    continue
  }
  if ($sdkHash -ne $runtimeHash) {
    throw "Stale runtime module: $($file.Name) does not match the pinned SDK install."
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
