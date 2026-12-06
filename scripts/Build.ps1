param(
 [Parameter(Mandatory)][string]$SdkSource,
 [Parameter(Mandatory)][string]$LocalReplacementSource,
 [string]$ControllerMappings,
 [ValidateRange(1,16)][int]$Jobs=8
)
$ErrorActionPreference='Stop'
$env:IRONMAN_LOCAL_SDK_SOURCE=(Resolve-Path -LiteralPath $SdkSource).Path
$env:IRONMAN_LOCAL_REPLACEMENT_SOURCE=(Resolve-Path -LiteralPath $LocalReplacementSource).Path
foreach($name in 'guest_aabb_update.cpp','guest_asset_decode.cpp','guest_broadphase.cpp','guest_endpoints.cpp','guest_memory.cpp','guest_node_indices.cpp','guest_overlap_bits.cpp','guest_sorted_map.cpp'){
 if(!(Test-Path -LiteralPath (Join-Path $env:IRONMAN_LOCAL_REPLACEMENT_SOURCE $name) -PathType Leaf)){
   throw "Missing authorized local source: $name (see docs/PROVENANCE.md)"
 }
}
. "$PSScriptRoot/Enter-Environment.ps1"
& "$PSScriptRoot/Prepare-Runtime.ps1" -SdkSource $env:IRONMAN_LOCAL_SDK_SOURCE
$env:REXGLUE_PRESET='native-local'
Import-Module (Join-Path $env:IRONMAN_LOCAL_SDK_SOURCE 'scripts/PSReX/PSReX.psd1')
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
 Invoke-ReXConfigure
 ninja -C out/native-release -j $Jobs IronMan
 if($LASTEXITCODE){throw 'Runtime build failed.'}
 & "$PSScriptRoot/Stage-LocalRuntime.ps1" -SdkSource $env:IRONMAN_LOCAL_SDK_SOURCE -ControllerMappings $ControllerMappings
} finally { Pop-Location }
