# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param([string]$SdkSource)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Local-Environment.ps1"
$taskWorkspace=Split-Path -Parent $PSScriptRoot
$taskNative=$taskWorkspace
$taskSdk=Get-LocalPath SdkSource $SdkSource '.local/sdk'
Assert-PinnedSdk $taskSdk
$taskBuild=Join-Path $taskNative 'out/input02f-tests'
$taskRuntime=Join-Path $taskNative 'out/native-release/runtime'
New-Item -ItemType Directory -Path $taskBuild -Force | Out-Null
. (Join-Path $taskWorkspace 'scripts/Enter-Environment.ps1')
# Standalone headless check, not a CMake/CTest target. The allocator forwarder
# is mandatory for C++ objects exchanged with the SDK DLLs.
$taskArgs=@('/nologo','/std:c++latest','/EHsc','/MD','/O2',
  "/I$taskSdk/out/install/win-amd64/include",
  "/I$taskSdk/src",
  (Join-Path $taskNative 'tests/partial_hover_input.cpp'),
  (Join-Path $taskSdk 'out/install/win-amd64/lib/cmake/rexglue/rexglue_host_alloc_stub.cpp'),
  "/Fo$taskBuild/", "/Fe$taskRuntime/partial_hover_input.exe", '/link',
  "/LIBPATH:$taskSdk/out/install/win-amd64/lib", "/LIBPATH:$taskSdk/out/win-amd64/Release",
  'rexapp.lib','rexbase.lib','rexhid.lib','rexui.lib')
& clang-cl @taskArgs
if($LASTEXITCODE -ne 0){throw 'Headless input check did not compile'}
$taskProfile=Import-PowerShellDataFile (Join-Path $taskNative 'config/keyboard-mouse-profile.psd1')
$taskBindings=@($taskProfile.settings.Keys|Where-Object{$_ -like 'hid.keybind_*' -and $_ -ne 'hid.keybind_guide'}|ForEach-Object{"--$_=$($taskProfile.settings[$_])"})
$taskSaved=@{}
foreach($name in @('IRONMAN_PARTIAL_HOVER','IRONMAN_PARTIAL_HOVER_KEY','IRONMAN_PARTIAL_HOVER_STYLE',
    'IRONMAN_PARTIAL_HOVER_DOUBLE_CLICK_MS','IRONMAN_TRIGGER_PROBE_FILE')){
  $taskSaved[$name]=[Environment]::GetEnvironmentVariable($name,'Process')
}
try {
  foreach($case in @(@{Name='unset';Enabled=$null;Key='V'},@{Name='enabled';Enabled='1';Key='V'},
      @{Name='custom';Enabled='1';Key='P'},@{Name='conflict';Enabled='1';Key='W'},
      @{Name='invalid';Enabled='1';Key='F2'},
      @{Name='double';Enabled='1';Key='V';Style='double_click'},
      @{Name='double-custom';Enabled='1';Key='F2';Style='double_click';Window='1000'},
      @{Name='double-disabled';Enabled=$null;Key='V';Style='double_click'},
      @{Name='double-invalid-window';Enabled='1';Key='V';Style='double_click';Window='250x'},
      @{Name='invalid-style';Enabled='1';Key='V';Style='unknown'})){
    [Environment]::SetEnvironmentVariable('IRONMAN_PARTIAL_HOVER',$case.Enabled,'Process')
    $env:IRONMAN_PARTIAL_HOVER_KEY=$case.Key
    [Environment]::SetEnvironmentVariable('IRONMAN_PARTIAL_HOVER_STYLE',$case.Style,'Process')
    [Environment]::SetEnvironmentVariable('IRONMAN_PARTIAL_HOVER_DOUBLE_CLICK_MS',$case.Window,'Process')
    $env:IRONMAN_TRIGGER_PROBE_FILE=Join-Path $taskBuild ($case.Name+'.triggers.csv')
    Push-Location $taskRuntime
    try {
      & ./partial_hover_input.exe @taskBindings *> (Join-Path $taskBuild ($case.Name+'.log'))
      if($LASTEXITCODE -ne 0){throw "Headless input case $($case.Name) failed: exit $LASTEXITCODE"}
    } finally { Pop-Location }
    Get-Content (Join-Path $taskBuild ($case.Name+'.log')) -Tail 1
    $rows=Import-Csv $env:IRONMAN_TRIGGER_PROBE_FILE
    if(!$rows.Count -or @($rows|Where-Object{[int]$_.merged_lt -ne [Math]::Max([int]$_.physical_lt,[int]$_.synthetic_lt)}).Count){
      throw "Trigger provenance merge failed in $($case.Name)"
    }
  }
} finally {
  foreach($name in $taskSaved.Keys){[Environment]::SetEnvironmentVariable($name,$taskSaved[$name],'Process')}
}
