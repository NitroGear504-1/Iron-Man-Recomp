param(
 [Parameter(Mandatory)][string]$SdkSource,
 [string]$ControllerMappings,
 [ValidateRange(1,16)][int]$Jobs=8
)
$ErrorActionPreference='Stop'
$env:IRONMAN_LOCAL_SDK_SOURCE=(Resolve-Path -LiteralPath $SdkSource).Path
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
