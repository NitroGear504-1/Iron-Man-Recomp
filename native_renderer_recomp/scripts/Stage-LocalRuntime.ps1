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
$runtime=Join-Path $PSScriptRoot '../out/stage8-release/runtime'
if (!(Test-Path -LiteralPath (Join-Path $runtime 'ironman_native_stage8.exe') -PathType Leaf)) {
  throw 'Build the Stage 8 executable first.'
}
foreach ($module in $modules) {
  $source=Join-Path $bin "$module.dll"
  if (!(Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing SDK install module $module." }
}
foreach ($module in $modules) {
  $source=Join-Path $bin "$module.dll"
  $target=Join-Path $runtime "$module.dll"
  Copy-Item -LiteralPath $source -Destination $target -Force
  if ((Get-FileHash -LiteralPath $source).Hash -ne (Get-FileHash -LiteralPath $target).Hash) {
    throw "Payload hash mismatch: $module"
  }
}
if ($ControllerMappings) {
  Copy-Item -LiteralPath $ControllerMappings -Destination (Join-Path $runtime 'gamecontrollerdb.txt')
}
"Verified $($modules.Count) runtime modules against the local SDK install."
