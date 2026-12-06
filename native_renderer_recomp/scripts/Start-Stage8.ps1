param([ValidateRange(0,600)][int]$TestSeconds=0,[string]$TitleArguments='-level Escape -mission DefaultMission',[switch]$Synchronous,[switch]$Metadata,[switch]$Capture,[switch]$Diagnostics,[switch]$OriginalTone,[switch]$HDR,[switch]$Telemetry,[switch]$VisualSnapshot,[double]$ShadowLift=0.72,[double]$HighlightRoll=0.42,[double]$Exposure=1.16,[switch]$DumpDraws,[switch]$ClearCache,[switch]$KeyboardMouse,[ValidateRange(0.01,100.0)][double]$MouseSensitivity=1.0,[switch]$InvertMouseY,[switch]$MouseProbe,[switch]$MouseProbeInject,[switch]$RawMouse,[switch]$MouseSteps,[switch]$MouseTrace,[switch]$MouseAxisTrace,[switch]$CameraProbe,[switch]$ActorProbe,[switch]$NativeCamera,[switch]$AxisMouse,[switch]$CameraTrace,[switch]$InputProbe,[switch]$ContinuousMouse,[ValidateSet('horizontal','vertical','diagonal','circle','eight','reverse','alternating','small')][string]$MousePattern='horizontal',[ValidateRange(-1,7)][int]$MouseDirection=-1,[ValidateSet('constant','ramp','sinus')][string]$MouseProfile='constant',[ValidateRange(1,4000)][int]$MouseRate=500,[ValidateRange(1,300)][int]$MouseSeconds=10,[ValidateRange(0.1,64.0)][double]$MouseStep=2.0,[switch]$ForceInputCapture,[string]$DeveloperMission,[switch]$ListDeveloperMissions,[switch]$GuestCollisionReference,[string]$GameRoot,[ValidateSet("Legacy","PC")][string]$ControlProfile="Legacy")
$ErrorActionPreference='Stop'
if($HDR){throw 'Custom HDR was removed; this build uses the original Stage 4/5 color path.'}
if($Telemetry -and ($Diagnostics -or $Metadata -or $Capture -or $TestSeconds)) {throw '-Telemetry uses real controls with no debug layer, captures, metadata dump or automatic exit. Press F6 in gameplay.'}
if($ControlProfile -eq 'PC'){
  if($AxisMouse){throw '-AxisMouse is only available with the legacy control profile'}
  $KeyboardMouse=$RawMouse=$NativeCamera=$ActorProbe=$true
}
if($RawMouse -and !$KeyboardMouse){throw '-RawMouse requires -KeyboardMouse'}
$taskRoot=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if(!$ListDeveloperMissions){
  if(!$GameRoot -or !(Test-Path -LiteralPath (Join-Path $GameRoot 'Default.xex') -PathType Leaf)){throw 'Pass -GameRoot with your local extracted game.'}
  $GameRoot=(Resolve-Path -LiteralPath $GameRoot).Path
}
if($DeveloperMission -or $ListDeveloperMissions){
  $taskMissionCatalog=Import-PowerShellDataFile (Join-Path $PSScriptRoot '../stage8/developer-missions.psd1')
  if($ListDeveloperMissions){
    if($DeveloperMission){throw 'Use -ListDeveloperMissions alone to list identifiers.'}
    foreach($taskLevel in $taskMissionCatalog.Levels){
      [pscustomobject]@{Level=$taskLevel;Mission=$taskMissionCatalog.Mission}
    }
    return
  }
  if($PSBoundParameters.ContainsKey('TitleArguments')){throw '-DeveloperMission cannot be combined with explicit -TitleArguments.'}
  $taskSelectedLevel=@($taskMissionCatalog.Levels | Where-Object {$_ -eq $DeveloperMission})
  if($taskSelectedLevel.Count -ne 1){throw "Unverified developer mission '$DeveloperMission'. Use -ListDeveloperMissions for supported internal level identifiers."}
  $DeveloperMission=$taskSelectedLevel[0]
  foreach($taskPackage in @('CoreGameCode',"DVD_$DeveloperMission","CIS_$DeveloperMission")){
    if(!(Test-Path -LiteralPath (Join-Path $GameRoot "$taskPackage.pkg"))){throw "Missing extracted game package: $taskPackage.pkg"}
  }
  $TitleArguments="-level $DeveloperMission -mission $($taskMissionCatalog.Mission)"
}
if(!$PSBoundParameters.ContainsKey('HDR')){$HDR=[bool](Get-Content (Join-Path $taskRoot 'native_renderer_recomp/stage8/package/IronMan-native.json') -Raw|ConvertFrom-Json).hdr}
$taskRuntime=Join-Path $taskRoot 'native_renderer_recomp/out/stage8-release/runtime'
if(Get-Process ironman_recomp,ironman_native_stage*,ironman_stage*_oracle -ErrorAction SilentlyContinue){throw 'Close the running title first'}
$taskOutput=Join-Path $taskRoot ("native_renderer_recomp/captures/"+(Get-Date -Format 'yyyyMMdd-HHmmss'))
if($ClearCache){
  $cacheDir = Join-Path $taskRoot 'native_renderer_recomp/cache/stage8/pipelines'
  if(Test-Path $cacheDir){ Remove-Item -Recurse -Force $cacheDir }
}
New-Item -ItemType Directory -Force $taskOutput|Out-Null
$taskUserRoot=Join-Path $taskRoot 'runtime/user'
if($DeveloperMission){
  # A direct level boot can update the guest profile. Give each developer run
  # a fresh XAM content/profile root; never copy or open the campaign saves.
  $taskUserRoot=Join-Path $taskOutput ('developer-user-'+[Guid]::NewGuid().ToString('N'))
  New-Item -ItemType Directory -Path $taskUserRoot|Out-Null
  Write-Output "Developer mission: $DeveloperMission / $($taskMissionCatalog.Mission); isolated user data: $taskUserRoot"
}
$taskInfo=[Diagnostics.ProcessStartInfo]::new()
$taskInfo.FileName=Join-Path $taskRuntime 'ironman_native_stage8.exe';$taskInfo.WorkingDirectory=$taskRuntime
$taskInfo.UseShellExecute=$false;$taskInfo.CreateNoWindow=$true
$taskInfo.Environment['IRONMAN_VISUAL_SNAPSHOT']=$(if($VisualSnapshot){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_MANUAL_TELEMETRY']=$(if($Telemetry){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_PIPELINE_CACHE']=Join-Path $taskRoot $(if($HDR){'native_renderer_recomp/cache/stage8/hdr-pipelines'}else{'native_renderer_recomp/cache/stage8/pipelines'})
$taskInfo.Environment['IRONMAN_RENDER_SCALE']='1.0'
$taskInfo.Environment['IRONMAN_NATIVE_BUFFER_WATCH']='1'
$taskInfo.Environment['IRONMAN_NATIVE_NO_DEPTH']='0'
$taskInfo.Environment['IRONMAN_NATIVE_NO_CULL']='0'
$taskInfo.Environment['IRONMAN_NATIVE_ALIAS_CLEARS']='1'
$taskInfo.Environment['IRONMAN_NATIVE_RESOLVE_POOL_MIB']='128'
$taskInfo.Environment['IRONMAN_NATIVE_GPU_UNTILE']='1'
$taskInfo.Environment['IRONMAN_NATIVE_VERIFY_UNTILE']='0'
$taskInfo.Environment['IRONMAN_GUEST_PROBE']='0'
$taskInfo.Environment['IRONMAN_SAFE_SIMULATION']='1'
$taskInfo.Environment['IRONMAN_REALTIME_DELTA']='1'
$taskInfo.Environment['IRONMAN_SIM_TRACE']=$(if($Diagnostics){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_CRT']='1'
$taskInfo.Environment['IRONMAN_NATIVE_HDR']=$(if($HDR){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_SORTED_MAP']='1'
$taskInfo.Environment['IRONMAN_VERIFY_SORTED_MAP']='0'
$taskInfo.Environment['IRONMAN_NATIVE_AABB_UPDATE']='1'
$taskInfo.Environment['IRONMAN_VERIFY_AABB_UPDATE']='0'
$taskInfo.Environment['IRONMAN_NATIVE_ASSET_DECODE']='1'
$taskInfo.Environment['IRONMAN_COOPERATIVE_GPU_WAIT']='1'
$taskInfo.Environment['IRONMAN_NATIVE_TEXTURE_HEAPS']='1'
$taskInfo.Environment['IRONMAN_VERIFY_ASSET_DECODE']='0'
$taskInfo.Environment['IRONMAN_VERIFY_CRT']='0'
$taskInfo.Environment['IRONMAN_NATIVE_BROADPHASE']='1'
$taskInfo.Environment['IRONMAN_VERIFY_BROADPHASE']='0'
$taskInfo.Environment['IRONMAN_NATIVE_ENDPOINTS']='1'
$taskInfo.Environment['IRONMAN_NATIVE_OVERLAP_BITS']='1'
$taskInfo.Environment['IRONMAN_NATIVE_NODE_INDICES']='1'
$taskInfo.Environment['IRONMAN_VERIFY_NODE_INDICES']='0'
$taskInfo.Environment['IRONMAN_VERIFY_OVERLAP_BITS']='0'
$taskInfo.Environment['IRONMAN_PACED_LOADING']='1'
$taskInfo.Environment['IRONMAN_VERIFY_ENDPOINTS']='0'
if($GuestCollisionReference){
  # Diagnostic A/B only: dispatch the five collision kernels to their original
  # generated guest bodies. Keep the existing timestep and all camera settings.
  $taskReferenceFlags=[ordered]@{}
  foreach($taskKernel in 'BROADPHASE','AABB_UPDATE','ENDPOINTS','OVERLAP_BITS','NODE_INDICES'){
    $taskInfo.Environment["IRONMAN_NATIVE_$taskKernel"]='0'
    $taskInfo.Environment["IRONMAN_VERIFY_$taskKernel"]='0'
    $taskReferenceFlags["IRONMAN_NATIVE_$taskKernel"]='0'
    $taskReferenceFlags["IRONMAN_VERIFY_$taskKernel"]='0'
  }
  [ordered]@{GuestCollisionReference=$true;SafeSimulation=$taskInfo.Environment['IRONMAN_SAFE_SIMULATION'];Flags=$taskReferenceFlags} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $taskOutput 'collision-reference.json') -Encoding utf8
  Write-Output 'Guest collision reference: five original guest kernels; Stage 8 timestep unchanged.'
}
$taskInfo.Environment['IRONMAN_REGISTRATION_PROFILE']='0'
$taskInfo.Environment['IRONMAN_NATIVE_TONE_MAPPING']='1'
$taskInfo.Environment['IRONMAN_TONE_LIFT']=[string]$ShadowLift
$taskInfo.Environment['IRONMAN_TONE_ROLL']=[string]$HighlightRoll
$taskInfo.Environment['IRONMAN_TONE_EXPOSURE']=[string]$Exposure
$taskInfo.Environment['IRONMAN_DUMP_DRAWS']=$(if($DumpDraws){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_GPU_PROFILE']=$(if($Diagnostics){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_DEBUG']=$(if($Diagnostics){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_OUTPUT']=$taskOutput
$taskInfo.Environment['IRONMAN_TEST_SECONDS']=[string]$TestSeconds
$taskInfo.Environment['IRONMAN_NATIVE_ASYNC']=$(if($Synchronous){'0'}else{'1'})
$taskInfo.Environment['IRONMAN_NATIVE_METADATA']=$(if($Metadata){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_AUDIT']='0'
$taskInfo.Environment['IRONMAN_TEST_CAMERA_SWEEP']='0'
$taskInfo.Environment['IRONMAN_TEST_COMBAT']='0'
$taskInfo.Environment['IRONMAN_TEST_MOVEMENT_ONLY']='0'
$taskInfo.Environment['IRONMAN_KEYBOARD_MOUSE']=$(if($KeyboardMouse){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_KEYBOARD_MOUSE_PROBE']=$(if($KeyboardMouse -and ($MouseProbe -or $MouseProbeInject -or $InputProbe -or $ContinuousMouse)){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_KEYBOARD_MOUSE_PROBE_INJECT']=$(if($KeyboardMouse -and $MouseProbeInject){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE']=$(if($RawMouse -and $AxisMouse){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_CAMERA']=$(if($NativeCamera -or ($RawMouse -and !$AxisMouse)){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_CAMERA_TRACE']=$(if($CameraTrace){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE_SENSITIVITY']=[string]$MouseSensitivity
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE_TRACE']=$(if($MouseTrace){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE_TRACE_AXES']=$(if($MouseAxisTrace){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_STEPS']=$(if($MouseSteps){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_FORCE_INPUT_CAPTURE']=$(if($ForceInputCapture){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_CAPTURE_EVERY']=$(if($Capture){'600'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_CAPTURE_FRAME']='0'
$taskInfo.Environment['IRONMAN_CAMERA_PROBE_FILE']=$(if($CameraProbe){Join-Path $taskOutput 'camera-probe'}else{''})
$taskInfo.Environment['IRONMAN_ACTOR_PROBE']=$(if($ActorProbe){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_MOUSE_PROBE_FILE']=$(if($InputProbe){Join-Path $taskOutput 'mouse-probe'}else{''})
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_CONTINUOUS']=$(if($ContinuousMouse){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_RATE']=[string]$MouseRate
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_PATTERN']=$MousePattern
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_DIRECTION']=[string]$MouseDirection
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_PROFILE']=$MouseProfile
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_SECONDS']=[string]$MouseSeconds
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_STEP']=[string]$MouseStep
foreach($taskArg in @(
 '--gpu.driver=null','--gpu.vsync=false','--gpu.frame_limit=0','--ui.window_width=1280','--ui.window_height=720',
 '--ui.video_mode_width=1280','--ui.video_mode_height=720','--ui.video_mode_refresh_rate=60',
 '--title.game_writable=false','--runtime.writable_code_segments=false','--apu.max_queued_frames=32',
 "--title.game_root=$GameRoot",
 "--app.user_root=$taskUserRoot",
 "--app.cache_root=$(Join-Path $taskRoot 'native_renderer_recomp/cache/stage8')",
 "--app.log_root=$taskOutput",
 "--hid.sdl.mappings_file=$(Join-Path $taskRuntime 'gamecontrollerdb.txt')"
)){$taskInfo.ArgumentList.Add($taskArg)}
if($KeyboardMouse){
  $taskProfile=Import-PowerShellDataFile (Join-Path $taskRoot 'native_renderer_recomp/stage8/keyboard-mouse-profile.psd1')
  foreach($taskName in $taskProfile.settings.Keys){
    $taskInfo.ArgumentList.Add("--$taskName=$($taskProfile.settings[$taskName])")
  }
  $taskInfo.ArgumentList.Add("--hid.mnk_sensitivity=$(if($RawMouse){'4.0'}else{$MouseSensitivity})")
  $taskInfo.ArgumentList.Add("--hid.mnk_invert_y=$(if($InvertMouseY){'true'}else{'false'})")
  if($RawMouse){
   # The native camera path owns the rotation, so the mouse contribution to
   # the title stick stays small and a carrier rides along with every mouse
   # move. The carrier follows the mouse direction, so it never cancels the
   # mouse contribution, and the title reads its camera axes in every
   # direction. The native axis replaces the carrier at the camera boundary.
   $taskInfo.ArgumentList.Add("--hid.mnk_stick_limit=800")
   $taskInfo.ArgumentList.Add("--hid.mnk_stick_carrier=9000")
  }
}
if($ControlProfile -eq 'PC'){
  $taskPC=Import-PowerShellDataFile (Join-Path $PSScriptRoot '../stage8/native-pc-profile.psd1')
  foreach($taskName in $taskPC.defaults.Keys){
    if(!$taskInfo.Environment.ContainsKey($taskName)){
      $taskInfo.Environment[$taskName]=[string]$taskPC.defaults[$taskName]
    }
  }
  # Keep runtime actor identity enabled, but do not inherit CSV probes
  # accidentally from a previous investigation.
  if(!$CameraProbe){
    foreach($taskName in $taskPC.csvFlags){$taskInfo.Environment[$taskName]='0'}
  }
}
if($TitleArguments){$taskInfo.ArgumentList.Add("--kernel.command_line=$TitleArguments")}
$taskGame=[Diagnostics.Process]::Start($taskInfo)
if($Telemetry){
 $taskMonitor=[Diagnostics.ProcessStartInfo]::new()
 $taskMonitor.FileName=Join-Path $PSHOME 'pwsh.exe'
 $taskMonitor.UseShellExecute=$false;$taskMonitor.CreateNoWindow=$true
 foreach($taskArg in @('-NoProfile','-File',(Join-Path $PSScriptRoot 'Watch-Stage8Telemetry.ps1'),'-GameProcessId',[string]$taskGame.Id,'-OutputDirectory',$taskOutput)){$taskMonitor.ArgumentList.Add($taskArg)}
 $taskCollector=[Diagnostics.Process]::Start($taskMonitor);$taskCollector.Dispose()
 Write-Output 'Manual telemetry armed. In gameplay press F6 for 30 seconds; F7 marks AI anomalies, F8 unprovoked barrel explosions, F9 shot/hit barrel explosions. The game stays open afterward.'
}
Write-Output "Native Stage 8 PID=$($taskGame.Id); one-frame submission worker=$(!$Synchronous); captures/logs: $taskOutput. Close the window to exit."
if($KeyboardMouse){Write-Output "Keyboard and mouse profile on: WASD move, mouse looks, Space A, Escape B, X, Y, Q/E shoulders, Z/RMB left trigger, C/LMB right trigger, F/G stick presses, arrows D pad, Return start, Tab back. F2 toggles the captured mouse. Inverted Y=$(if($InvertMouseY){'on'}else{'off'})."}
if($RawMouse){Write-Output "Native mouse camera on: the mouse distance drives the camera at a fixed rate, the guest stick deadzone no longer discards small moves, and the mouse never reaches the title stick, so the camera never turns twice."}
$taskGame.Dispose()
