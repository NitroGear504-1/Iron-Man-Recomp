# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param([Parameter(Mandatory)][int]$GameProcessId,[Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference='Stop'
# Observer only: never sends input, pauses, terminates or changes game priority.
[Diagnostics.Process]::GetCurrentProcess().PriorityClass='BelowNormal'
$taskStage=Join-Path (Split-Path -Parent $PSScriptRoot) 'renderer/d3d12'
$taskGpu=Join-Path $OutputDirectory 'manual-gpu.csv'
$taskErrors=Join-Path $OutputDirectory 'manual-collector-errors.log'
$taskNvml=$false;$taskSamples=0;$taskFailures=0;$taskStart=$null;$taskState=$null
$taskClock=[Diagnostics.Stopwatch]::StartNew()
try {
 try {. (Join-Path $taskStage 'nvml_sampler.ps1');[IronManNvml8]::Start();$taskNvml=$true}
 catch { $_ | Out-String | Set-Content -LiteralPath $taskErrors }
 'seconds,timestamp,gpu_percent,memory_percent,board_used_mib,clock_mhz,power_w' | Set-Content -LiteralPath $taskGpu
 while($taskClock.Elapsed.TotalMinutes -lt 30){
  $taskStatus=Join-Path $OutputDirectory 'manual-status.jsonl'
  if(Test-Path -LiteralPath $taskStatus){
   $taskLast=Get-Content -LiteralPath $taskStatus -Tail 1
   if($taskLast){try{$taskState=$taskLast|ConvertFrom-Json}catch{}}
  }
  if($taskState.state -eq 'recording' -and $null -eq $taskStart){$taskStart=[Diagnostics.Stopwatch]::StartNew()}
  if($null -ne $taskStart -and $taskNvml){
   try{
    $taskLine=[IronManNvml8]::Sample()
    [IO.File]::AppendAllText($taskGpu,($taskStart.Elapsed.TotalSeconds.ToString('F6',[cultureinfo]::InvariantCulture)+','+$taskLine+[Environment]::NewLine))
    $taskSamples++
   }catch{$taskFailures++;[IO.File]::AppendAllText($taskErrors,($_|Out-String))}
  }
  if($taskState.state -in 'complete','interrupted'){break}
  if(!(Get-Process -Id $GameProcessId -ErrorAction SilentlyContinue)){break}
  Start-Sleep -Milliseconds $(if($null -eq $taskStart){200}else{1000})
 }
 # Allow the nonblocking runtime writer to drain its final messages.
 Start-Sleep -Milliseconds 500
 $taskFrames=@(Import-Csv -LiteralPath (Join-Path $OutputDirectory 'manual-frames.csv') | Where-Object {[double]$_.interval_ms -gt 0})
 $taskGpuRows=@(Import-Csv -LiteralPath $taskGpu)
 $taskEvents=@(Import-Csv -LiteralPath (Join-Path $OutputDirectory 'manual-events.csv'))
 $taskCalls=@(Import-Csv -LiteralPath (Join-Path $OutputDirectory 'manual-guest-calls.csv'))
 $taskHotspots=@($taskCalls|Group-Object site,target|ForEach-Object {
  $taskTimes=$_.Group|Measure-Object inclusive_ms -Maximum -Sum
  [pscustomobject]@{Site=$_.Group[0].site;Target=$_.Group[0].target;Calls=$_.Count;MaxInclusiveMs=$taskTimes.Maximum;TotalInclusiveMs=$taskTimes.Sum}
 }|Sort-Object MaxInclusiveMs -Descending|Select-Object -First 12)
 $taskIntervals=@($taskFrames | ForEach-Object {[double]$_.interval_ms} | Sort-Object)
 $taskTiming=$null
 if($taskIntervals.Count){
  $taskMean=($taskIntervals|Measure-Object -Average).Average
  $taskTiming=[ordered]@{Frames=$taskIntervals.Count;MeanFrameMs=$taskMean;MeanFPS=1000/$taskMean;P95FrameMs=$taskIntervals[[Math]::Min($taskIntervals.Count-1,[int][Math]::Ceiling($taskIntervals.Count*.95)-1)];MaxFrameMs=$taskIntervals[-1];FramesOver22ms=@($taskIntervals|Where-Object {$_ -gt 22}).Count;MeanEntityUpdateInclusiveMs=($taskFrames|Measure-Object entity_update_inclusive_ms -Average).Average;MeanBroadphaseMs=($taskFrames|Measure-Object broadphase_ms -Average).Average}
 }
 $taskResult=[ordered]@{
  Mode='manual foreground playtest';State=$taskState.state;DurationSeconds=30
  DebugLayer=$false;ScriptedInput=$false;GameLeftRunning=[bool](Get-Process -Id $GameProcessId -ErrorAction SilentlyContinue)
  Timing=$taskTiming
  SlowGuestCalls=$taskHotspots
  EnemyAiMilliseconds=$null;EnemyAiStatus='Not isolated; entity-update and address/callsite timings are recorded, with nested inclusive costs.'
  BarrelCallbackStatus='Not isolated; F8/F9 events are user annotations, not automatic damage observations.'
  BarrelUnprovokedMarkers=@($taskEvents|Where-Object event -eq 'barrel_unprovoked').Count
  BarrelShotOrHitMarkers=@($taskEvents|Where-Object event -eq 'barrel_shot_or_hit').Count
  PhysicsStepClampEvents=@($taskEvents|Where-Object event -eq 'physics_step_clamped').Count
  GpuSamples=$taskSamples;GpuSampleFailures=$taskFailures
  MeanBoardGpuPercent=($taskGpuRows|Measure-Object gpu_percent -Average).Average
  PeakBoardMemoryMiB=($taskGpuRows|Measure-Object board_used_mib -Maximum).Maximum
  Acceptance='Pending user review; no automatic pass, commit, tag or export.'
 }
 $taskResult|ConvertTo-Json -Depth 6|Set-Content -LiteralPath (Join-Path $OutputDirectory 'manual-summary.json')
}catch{$_|Out-String|Add-Content -LiteralPath $taskErrors}
finally{if($taskNvml){[IronManNvml8]::Stop()}}
