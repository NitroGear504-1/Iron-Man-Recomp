param([ValidateSet('auto','on','off','tone')][string]$TitleGammaMode='auto',[ValidateRange(0,600)][int]$TestSeconds=0,[string]$TitleArguments,[switch]$Synchronous,[switch]$Metadata,[switch]$Capture,[switch]$Diagnostics,[switch]$OriginalTone,[switch]$HDR,[switch]$VisualSnapshot,[double]$ShadowLift=0.72,[double]$HighlightRoll=0.42,[double]$Exposure=1.16,[ValidateRange(0.1,2.0)][double]$GuestMaterialScale=1.0,[switch]$DumpDraws,[switch]$GuestShaderDump,[switch]$ClearCache,[ValidateRange(0.01,100.0)][double]$MouseSensitivity=1.0,[switch]$InvertMouseY,[switch]$ForceInputCapture,[string]$DeveloperMission,[switch]$ListDeveloperMissions,[string]$GameRoot,[switch]$Wait,[string]$RuntimeRoot,[string]$UserRoot,[string]$CacheRoot,[string]$CaptureRoot,[switch]$BriefingReadback,[switch]$MarkerReadback)
$ErrorActionPreference='Stop'
if($HDR){throw 'Custom HDR was removed; this build uses the original color path.'}

# PC control profile is now the only supported option
$ControlProfile = 'PC'
$KeyboardMouse = $true
$RawMouse = $false
$NativeCamera = $false
$AxisMouse = $false
$ActorProbe = $false
$MouseProbe = $false
$MouseProbeInject = $false
$RawMouse = $false
$CameraProbe = $false
$InputProbe = $false
$ContinuousMouse = $false
$MouseSteps = $false
$MouseTrace = $false
$MouseAxisTrace = $false
$RawMouse = $false
$NativeCamera = $false
$Telemetry = $false
$CameraProbe = $false
$MouseSteps = $false
$MouseTrace = $false
$MouseAxisTrace = $false
$ActorProbe = $false
$MouseProbe = $false
$MouseProbeInject = $false
$RawMouse = $false
$NativeCamera = $false

. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings:([bool]$RuntimeRoot)
$taskRoot=$workspace
if (!$ListDeveloperMissions) {
  $GameRoot = Get-LocalPath GameRoot $GameRoot 'extracted_game'
  if (!(Test-Path -LiteralPath (Join-Path $GameRoot 'Default.xex') -PathType Leaf)) {
    throw 'Missing Default.xex. Set GameRoot or pass -GameRoot with your local extracted game.'
  }
}
if($DeveloperMission -or $ListDeveloperMissions){
  $taskMissionCatalog=Import-PowerShellDataFile (Join-Path $PSScriptRoot '../config/developer-missions.psd1')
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
if(!$PSBoundParameters.ContainsKey('HDR')){$HDR=[bool](Get-Content (Join-Path $taskRoot 'config/IronMan-native.json') -Raw|ConvertFrom-Json).hdr}
$taskRuntime=if($RuntimeRoot){$RuntimeRoot}else{Join-Path $taskRoot 'out/native-release/runtime'}
if(Get-Process IronMan,ironman_recomp,ironman_native_stage* -ErrorAction SilentlyContinue){throw 'Close the running title first'}
if (!(Test-Path -LiteralPath (Join-Path $taskRuntime 'IronMan.exe') -PathType Leaf)) {
  throw 'Run Build.ps1 before launching.'
}
$taskCacheRoot = Get-LocalPath CacheRoot $CacheRoot 'out/cache'
$taskCaptureRoot = Get-LocalPath CaptureRoot $CaptureRoot 'captures'
$taskOutput = Join-Path $taskCaptureRoot (Get-Date -Format 'yyyyMMdd-HHmmss-fff')
if ($ClearCache) {
  $cacheDir = Join-Path $taskCacheRoot 'pipelines'
  if (Test-Path -LiteralPath $cacheDir) {
    if ((Get-Item -LiteralPath $cacheDir).Attributes -band [IO.FileAttributes]::ReparsePoint) {
      throw "Cannot clear a redirected pipeline cache: $cacheDir"
    }
    Remove-Item -LiteralPath $cacheDir -Recurse -Force
  }
}
New-Item -ItemType Directory -Force -Path $taskOutput | Out-Null
$taskUserRoot = Get-LocalPath UserRoot $UserRoot 'runtime/user'
if($DeveloperMission){
  # A direct level boot can update the guest profile. Give each developer run
  # a fresh XAM content/profile root; never copy or open the campaign saves.
  $taskUserRoot=Join-Path $taskOutput ('developer-user-'+[Guid]::NewGuid().ToString('N'))
  New-Item -ItemType Directory -Path $taskUserRoot|Out-Null
  Write-Output "Developer mission: $DeveloperMission / $($taskMissionCatalog.Mission); isolated user data: $taskUserRoot"
}
$taskInfo=[Diagnostics.ProcessStartInfo]::new()
$taskInfo.FileName=Join-Path $taskRuntime 'IronMan.exe';$taskInfo.WorkingDirectory=$taskRuntime
$taskInfo.UseShellExecute=$false;$taskInfo.CreateNoWindow=$true
$taskRecordStatus = $Wait -and $env:IRONMAN_GRD_MODE -eq 'record'
$taskInfo.RedirectStandardError = $taskRecordStatus
if ($RuntimeRoot) {
  $taskInfo.WorkingDirectory = $taskOutput
  $taskInfo.ArgumentList.Add("--app.config_file=$(Join-Path $taskUserRoot 'IronMan.toml')")
}
$taskInfo.Environment['IRONMAN_VISUAL_SNAPSHOT']=$(if($VisualSnapshot){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_MANUAL_TELEMETRY']='0'
$taskInfo.Environment['IRONMAN_NATIVE_PIPELINE_CACHE']=Join-Path $taskCacheRoot $(if($HDR){'hdr-pipelines'}else{'pipelines'})
$taskInfo.Environment['IRONMAN_RENDER_SCALE']='1.0'
$taskInfo.Environment['IRONMAN_NATIVE_BUFFER_WATCH']='1'
$taskInfo.Environment['IRONMAN_NATIVE_NO_DEPTH']='0'
$taskInfo.Environment['IRONMAN_NATIVE_NO_CULL']='0'
$taskInfo.Environment['IRONMAN_NATIVE_ALIAS_CLEARS']='1'
$taskInfo.Environment['IRONMAN_NATIVE_RESOLVE_POOL_MIB']='128'
$taskInfo.Environment['IRONMAN_NATIVE_GPU_UNTILE']='1'
$taskInfo.Environment['IRONMAN_NATIVE_VERIFY_UNTILE'] = if (
    $env:IRONMAN_NATIVE_VERIFY_UNTILE -eq '1'
) { '1' } else { '0' }
$taskInfo.Environment['IRONMAN_GUEST_PROBE']='0'
$taskInfo.Environment['IRONMAN_SAFE_SIMULATION']='1'
$taskInfo.Environment['IRONMAN_REALTIME_DELTA']='1'
$taskInfo.Environment['IRONMAN_SIM_TRACE']=$(if($Diagnostics){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_HDR']=$(if($HDR){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_COOPERATIVE_GPU_WAIT']='1'
$taskInfo.Environment['IRONMAN_NATIVE_TEXTURE_HEAPS']='1'
$taskInfo.Environment['IRONMAN_PACED_LOADING']='1'
$taskInfo.Environment['IRONMAN_REGISTRATION_PROFILE']='0'
$taskInfo.Environment['IRONMAN_NATIVE_TONE_MAPPING']='1'
$taskInfo.Environment['IRONMAN_NATIVE_GAMMA_MODE']=$TitleGammaMode
$taskInfo.Environment['IRONMAN_TONE_LIFT']=[string]$ShadowLift
$taskInfo.Environment['IRONMAN_TONE_ROLL']=[string]$HighlightRoll
$taskInfo.Environment['IRONMAN_TONE_EXPOSURE']=[string]$Exposure
$taskInfo.Environment['IRONMAN_GUEST_MATERIAL_SCALE']=[string]$GuestMaterialScale
$taskInfo.Environment['IRONMAN_DUMP_DRAWS']=$(if($DumpDraws){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_GPU_PROFILE']=$(if($Diagnostics){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_DEBUG']=$(if($Diagnostics){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_OUTPUT']=$taskOutput
$taskInfo.Environment['IRONMAN_TEST_SECONDS']=[string]$TestSeconds
$taskInfo.Environment['IRONMAN_NATIVE_ASYNC']=$(if($Synchronous){'0'}else{'1'})
$taskInfo.Environment['IRONMAN_NATIVE_METADATA']=$(if($Metadata){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_GUEST_SHADER_DUMP']=$(if($GuestShaderDump){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_AUDIT']=$(if($Metadata){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_TEST_CAMERA_SWEEP']='0'
$taskInfo.Environment['IRONMAN_TEST_COMBAT']='0'
$taskInfo.Environment['IRONMAN_TEST_MOVEMENT_ONLY']=if (
    $env:IRONMAN_GRD_MODE -eq 'record' -and $env:IRONMAN_GRD_FIXTURE -eq '1'
) { '1' } else { '0' }
$taskInfo.Environment['IRONMAN_KEYBOARD_MOUSE']='1'
$taskInfo.Environment['IRONMAN_KEYBOARD_MOUSE_PROBE']='0'
$taskInfo.Environment['IRONMAN_KEYBOARD_MOUSE_PROBE_INJECT']='0'
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE']='0'
$taskInfo.Environment['IRONMAN_NATIVE_CAMERA']='0'
$taskInfo.Environment['IRONMAN_NATIVE_CAMERA_TRACE']='0'
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE_SENSITIVITY']=[string]$MouseSensitivity
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE_TRACE']='0'
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE_TRACE_AXES']='0'
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_STEPS']='0'
$taskInfo.Environment['IRONMAN_FORCE_INPUT_CAPTURE']=$(if($ForceInputCapture){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_CAPTURE_EVERY']=$(if($Capture){'600'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_CAPTURE_FRAME']='0'
$taskInfo.Environment['IRONMAN_NATIVE_HUD03_RADAR_READBACK']=$(if($BriefingReadback){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_UI_READBACK']=$(if($MarkerReadback){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_HUD03_ALIAS_CLEAR']=$(if($MarkerReadback){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_CAMERA_PROBE_FILE']=''
$taskInfo.Environment['IRONMAN_ACTOR_PROBE']='0'
$taskInfo.Environment['IRONMAN_MOUSE_PROBE_FILE']=''
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_CONTINUOUS']='0'
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_RATE']='0'
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_PATTERN']=''
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_DIRECTION']='0'
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_PROFILE']=''
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_SECONDS']='0'
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_STEP']='0'
foreach($taskArg in @(
  '--gpu.driver=null','--gpu.vsync=false','--gpu.frame_limit=0','--ui.window_width=1280','--ui.window_height=720',
  '--ui.video_mode_width=1280','--ui.video_mode_height=720','--ui.video_mode_refresh_rate=60',
  '--title.game_writable=false','--runtime.writable_code_segments=false','--apu.max_queued_frames=32',
  "--title.game_root=$GameRoot",
  "--app.user_root=$taskUserRoot",
  "--app.cache_root=$taskCacheRoot",
  "--app.log_root=$taskOutput",
  "--hid.sdl.mappings_file=$(Join-Path $taskRuntime 'gamecontrollerdb.txt')"
)){$taskInfo.ArgumentList.Add($taskArg)}

# Keyboard+mouse profile (PC control profile is now the only supported option)
$taskProfile=Import-PowerShellDataFile (Join-Path $taskRoot 'config/keyboard-mouse-profile.psd1')
foreach($taskName in $taskProfile.settings.Keys){
  $taskInfo.ArgumentList.Add("--$taskName=$($taskProfile.settings[$taskName])")
}
$taskInfo.ArgumentList.Add("--hid.mnk_sensitivity=$MouseSensitivity")
$taskInfo.ArgumentList.Add("--hid.mnk_invert_y=$(if($InvertMouseY){'true'}else{'false'})")

# PC control profile (now the only supported option)
$taskPC=Import-PowerShellDataFile (Join-Path $PSScriptRoot '../config/native-pc-profile.psd1')
foreach($taskName in $taskPC.defaults.Keys){
  if(!$taskInfo.Environment.ContainsKey($taskName)){
    $taskInfo.Environment[$taskName]=[string]$taskPC.defaults[$taskName]
  }
}
# Disable CSV probes by default
foreach($taskName in $taskPC.csvFlags){$taskInfo.Environment[$taskName]='0'}

# An explicit empty value keeps normal boot on the guest's own menu path,
# even if a developer command line was left in the SDK settings or environment.
$taskInfo.ArgumentList.Add("--kernel.command_line=$TitleArguments")
$taskGame=[Diagnostics.Process]::Start($taskInfo)
Write-Output "Iron Man PID=$($taskGame.Id); one-frame submission worker=$(!$Synchronous); captures/logs: $taskOutput. Close the window to exit."
Write-Output "Keyboard and mouse profile on: WASD move, mouse looks, Space A, Escape B, X, Y, Q/E shoulders, Z/RMB left trigger, C/LMB right trigger, F/G stick presses, arrows D pad, Return start, Tab back. F2 toggles the captured mouse. Inverted Y=$(if($InvertMouseY){'on'}else{'off'})."
try {
  if ($Wait) {
    if ($taskRecordStatus) {
      # A windowed title may have no console stderr. Drain its explicit
      # pipe while waiting so recording progress is visible in PowerShell.
      $taskRunClock = [Diagnostics.Stopwatch]::StartNew()
      $taskHardLimit = if ($TestSeconds) { ($TestSeconds + 20) * 1000 } else { -1 }
      $taskRead = $taskGame.StandardError.ReadLineAsync()
      while ($true) {
        if ($taskRead.Wait(200)) {
          $taskLine = $taskRead.GetAwaiter().GetResult()
          if ($null -eq $taskLine) { break }
          Write-Host $taskLine
          $taskRead = $taskGame.StandardError.ReadLineAsync()
        }
        if ($taskHardLimit -ge 0 -and $taskRunClock.ElapsedMilliseconds -ge $taskHardLimit -and !$taskGame.HasExited) {
          $taskGame.Kill()
          $taskGame.WaitForExit()
          throw "GRD watchdog stopped the unresponsive test process; check $taskOutput."
        }
      }
      $taskRemaining = if ($taskHardLimit -lt 0) { -1 } else { [Math]::Max(0, $taskHardLimit - $taskRunClock.ElapsedMilliseconds) }
      if (!$taskGame.WaitForExit([int]$taskRemaining)) {
        $taskGame.Kill()
        $taskGame.WaitForExit()
        throw "GRD watchdog stopped the unresponsive test process; check $taskOutput."
      }
    } elseif ($env:IRONMAN_GRD_MODE -in 'guest','raw' -and $TestSeconds) {
      if (!$taskGame.WaitForExit(($TestSeconds + 20) * 1000)) {
        $taskGame.Kill()
        $taskGame.WaitForExit()
        throw "GRD watchdog stopped the unresponsive test process; check $taskOutput."
      }
    } else {
      $taskGame.WaitForExit()
    }
    if ($taskGame.ExitCode -ne 0) {
      throw "IronMan.exe exited with code $($taskGame.ExitCode); check $taskOutput."
    }
  }
} finally { $taskGame.Dispose() }
