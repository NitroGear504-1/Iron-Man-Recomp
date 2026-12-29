param([ValidateSet('auto','on','off','tone')][string]$TitleGammaMode='auto',[ValidateRange(0,600)][int]$TestSeconds=0,[string]$TitleArguments,[switch]$Synchronous,[switch]$Metadata,[switch]$Capture,[switch]$Diagnostics,[switch]$OriginalTone,[switch]$HDR,[switch]$Telemetry,[switch]$VisualSnapshot,[double]$ShadowLift=0.72,[double]$HighlightRoll=0.42,[double]$Exposure=1.16,[ValidateRange(0.1,2.0)][double]$GuestMaterialScale=1.0,[switch]$DumpDraws,[switch]$GuestShaderDump,[switch]$ClearCache,[switch]$KeyboardMouse,[ValidateRange(0.01,100.0)][double]$MouseSensitivity=1.0,[switch]$InvertMouseY,[switch]$MouseProbe,[switch]$MouseProbeInject,[switch]$RawMouse,[switch]$MouseSteps,[switch]$MouseTrace,[switch]$MouseAxisTrace,[switch]$CameraProbe,[switch]$ActorProbe,[switch]$NativeCamera,[switch]$AxisMouse,[switch]$CameraTrace,[switch]$InputProbe,[switch]$ContinuousMouse,[ValidateSet('horizontal','vertical','diagonal','circle','eight','reverse','alternating','small')][string]$MousePattern='horizontal',[ValidateRange(-1,7)][int]$MouseDirection=-1,[ValidateSet('constant','ramp','sinus')][string]$MouseProfile='constant',[ValidateRange(1,4000)][int]$MouseRate=500,[ValidateRange(1,300)][int]$MouseSeconds=10,[ValidateRange(0.1,64.0)][double]$MouseStep=2.0,[switch]$ForceInputCapture,[string]$DeveloperMission,[switch]$ListDeveloperMissions,[string]$GameRoot,[switch]$Wait,[ValidateSet("Legacy","PC")][string]$ControlProfile="PC",[string]$RuntimeRoot,[string]$UserRoot,[string]$CacheRoot,[string]$CaptureRoot,[switch]$BriefingReadback,[switch]$MarkerReadback,[string]$PortableFile)
$ErrorActionPreference='Stop'
if($HDR){throw 'Custom HDR was removed; this build uses the original color path.'}
if($Telemetry -and ($Diagnostics -or $Metadata -or $Capture -or $TestSeconds)) {throw '-Telemetry uses real controls with no debug layer, captures, metadata dump or automatic exit. Press F6 in gameplay.'}
if($ControlProfile -eq 'PC'){
  if($AxisMouse){throw '-AxisMouse is only available with the legacy control profile'}
  $KeyboardMouse=$RawMouse=$NativeCamera=$ActorProbe=$true
}
if($RawMouse -and !$KeyboardMouse){throw '-RawMouse requires -KeyboardMouse'}
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings:([bool]$RuntimeRoot)
$taskRoot=$workspace
# -PortableFile starts nothing. It writes the settings below to that file for the
# portable build, whose executable reads them itself. {app} is its own folder and
# {game} is the folder that its disc_path.txt names.
if ($PortableFile) {
  if ($DeveloperMission -or $ListDeveloperMissions -or $RuntimeRoot -or $UserRoot -or $CacheRoot -or $CaptureRoot -or $GameRoot) {
    throw '-PortableFile uses its own folders and starts the normal game.'
  }
  $GameRoot = '{game}'
} elseif (!$ListDeveloperMissions) {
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
if(!$PortableFile -and (Get-Process IronMan,ironman_recomp,ironman_native_stage* -ErrorAction SilentlyContinue)){throw 'Close the running title first'}
if (!(Test-Path -LiteralPath (Join-Path $taskRuntime 'IronMan.exe') -PathType Leaf)) {
  throw 'Run Build.ps1 before launching.'
}
if ($PortableFile) {
  $taskRuntime = '{app}'
  $taskCacheRoot = '{app}\cache'
  $taskOutput = '{app}\logs\latest'
  $taskUserRoot = '{app}\user'
  $taskPs3Files = '{app}\ps3-files'
} else {
  $taskCacheRoot = Get-LocalPath CacheRoot $CacheRoot 'out/cache'
  $taskCaptureRoot = Get-LocalPath CaptureRoot $CaptureRoot 'captures'
  $taskOutput = Join-Path $taskCaptureRoot (Get-Date -Format 'yyyyMMdd-HHmmss-fff')
  $taskUserRoot = Get-LocalPath UserRoot $UserRoot 'runtime/user'
  $taskPs3Files = Get-LocalPath Ps3Files '' 'ps3-files'
}
if ($ClearCache -and !$PortableFile) {
  $cacheDir = Join-Path $taskCacheRoot 'pipelines'
  if (Test-Path -LiteralPath $cacheDir) {
    if ((Get-Item -LiteralPath $cacheDir).Attributes -band [IO.FileAttributes]::ReparsePoint) {
      throw "Cannot clear a redirected pipeline cache: $cacheDir"
    }
    Remove-Item -LiteralPath $cacheDir -Recurse -Force
  }
}
if (!$PortableFile) { New-Item -ItemType Directory -Force -Path $taskOutput | Out-Null }
# Settings changed in the game's menus. Kept out of the build tree, which a clean
# build deletes, and shared with developer mission runs, which isolate saves only.
$taskConfigFile = Join-Path $taskUserRoot 'IronMan.toml'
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
}
if ($PortableFile) {
  # Only what this script sets goes into the file, not what this window has set.
  foreach ($taskName in @($taskInfo.Environment.Keys | Where-Object { $_ -like 'IRONMAN_*' })) {
    $null = $taskInfo.Environment.Remove($taskName)
  }
}
$taskInfo.ArgumentList.Add("--app.config_file=$taskConfigFile")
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
# The Ultimate suit, from the player's own PlayStation 3 file in ps3-files. The
# game converts it into the cache. The game folder itself is never changed.
$taskInfo.Environment['IRONMAN_PS3_FILES']=$taskPs3Files
$taskInfo.Environment['IRONMAN_GAME_FILES']=$GameRoot
$taskInfo.Environment['IRONMAN_ADDED_FILES']=Join-Path $taskCacheRoot 'converted-suits'
$taskInfo.Environment['IRONMAN_KEYBOARD_MOUSE_PROBE']='0'
$taskInfo.Environment['IRONMAN_KEYBOARD_MOUSE_PROBE_INJECT']='0'
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE']='1'
$taskInfo.Environment['IRONMAN_NATIVE_CAMERA']='1'
$taskInfo.Environment['IRONMAN_NATIVE_CAMERA_TRACE']='1'
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE_SENSITIVITY']=[string]$MouseSensitivity
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE_TRACE']='0'
$taskInfo.Environment['IRONMAN_NATIVE_MOUSE_TRACE_AXES']='0'
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_STEPS']='0'
$taskInfo.Environment['IRONMAN_FORCE_INPUT_CAPTURE']=$(if($ForceInputCapture){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_CAPTURE_EVERY']=$(if($Capture){'600'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_CAPTURE_FRAME']='0'
$taskInfo.Environment['IRONMAN_NATIVE_HUD03_RADAR_READBACK']=$(if($BriefingReadback){'1'}else{'0'})
$taskInfo.Environment['IRONMAN_NATIVE_UI_READBACK']=$(if($MarkerReadback){'1'}else{'0'})
# Keep the radar clear enabled independently of UI readback. An explicit 0 opts out.
if (!$taskInfo.Environment.ContainsKey('IRONMAN_NATIVE_HUD03_ALIAS_CLEAR')) {
  $taskInfo.Environment['IRONMAN_NATIVE_HUD03_ALIAS_CLEAR']='1'
}
$taskInfo.Environment['IRONMAN_CAMERA_PROBE_FILE']=''
$taskInfo.Environment['IRONMAN_ACTOR_PROBE']='1'
$taskInfo.Environment['IRONMAN_MOUSE_PROBE_FILE']=''
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_CONTINUOUS']='0'
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_RATE']=[string]$MouseRate
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_PATTERN']=$MousePattern
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_DIRECTION']=[string]$MouseDirection
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_PROFILE']=$MouseProfile
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_SECONDS']=[string]$MouseSeconds
$taskInfo.Environment['IRONMAN_MOUSE_INJECT_STEP']=[string]$MouseStep
foreach($taskArg in @(
 '--gpu.driver=null','--gpu.vsync=false','--gpu.frame_limit=0',
 '--ui.video_mode_width=1280','--ui.video_mode_height=720','--ui.video_mode_refresh_rate=60',
 '--title.game_writable=false','--runtime.writable_code_segments=false','--apu.max_queued_frames=32',
 "--title.game_root=$GameRoot",
 "--app.user_root=$taskUserRoot",
 "--app.cache_root=$taskCacheRoot",
 "--app.log_root=$taskOutput",
 "--hid.sdl.mappings_file=$(Join-Path $taskRuntime 'gamecontrollerdb.txt')"
)){$taskInfo.ArgumentList.Add($taskArg)}
# The SDK stops the title at the 480 MiB of the console. Larger shadow maps and
# the added suits need more, and the title only prints how much is free.
$taskInfo.ArgumentList.Add('--runtime.title_memory_mb=0')
# Keyboard+mouse profile (PC control profile is the only supported option)
$taskProfile=Import-PowerShellDataFile (Join-Path $taskRoot 'config/keyboard-mouse-profile.psd1')
foreach($taskName in $taskProfile.settings.Keys){
  $taskInfo.ArgumentList.Add("--$taskName=$($taskProfile.settings[$taskName])")
}
$taskInfo.ArgumentList.Add("--hid.mnk_sensitivity=$MouseSensitivity")
$taskInfo.ArgumentList.Add("--hid.mnk_invert_y=$(if($InvertMouseY){'true'}else{'false'})")

# PC control profile (the only supported option)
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
if ($PortableFile) {
  $taskLines = @('# Written by scripts/Make-Portable.ps1. {app} is the folder of IronMan.exe, {game} the one in disc_path.txt.')
  $taskLines += $taskInfo.Environment.Keys | Where-Object { $_ -like 'IRONMAN_*' } | Sort-Object |
    ForEach-Object { "env $_=$($taskInfo.Environment[$_])" }
  $taskLines += $taskInfo.ArgumentList | ForEach-Object { "arg $_" }
  Set-Content -LiteralPath $PortableFile -Value $taskLines -Encoding utf8NoBOM
  return
}
if($Telemetry){
 $taskMonitor=[Diagnostics.ProcessStartInfo]::new()
 $taskMonitor.FileName=Join-Path $PSHOME 'pwsh.exe'
 $taskMonitor.UseShellExecute=$false;$taskMonitor.CreateNoWindow=$true
 foreach($taskArg in @('-NoProfile','-File',(Join-Path $PSScriptRoot 'Watch-Telemetry.ps1'),'-GameProcessId',[string]$taskGame.Id,'-OutputDirectory',$taskOutput)){$taskMonitor.ArgumentList.Add($taskArg)}
 $taskCollector=[Diagnostics.Process]::Start($taskMonitor);$taskCollector.Dispose()
 Write-Output 'Manual telemetry armed. In gameplay press F6 for 30 seconds; F7 marks AI anomalies, F8 unprovoked barrel explosions, F9 shot/hit barrel explosions. The game stays open afterward.'
}
# An explicit empty value keeps normal boot on the guest's own menu path,
# even if a developer command line was left in the SDK settings or environment.
$taskGame=[Diagnostics.Process]::Start($taskInfo)
Write-Output "Iron Man PID=$($taskGame.Id); one-frame submission worker=$(!$Synchronous); captures/logs: $taskOutput. Close the window to exit."
Write-Output "Keyboard and mouse profile on: WASD move, mouse looks, Space A, Escape B, X, Y, Q/E shoulders, Z/RMB left trigger, C/LMB right trigger, F/G stick presses, arrows D pad, Return start, Tab back. F2 toggles the captured mouse. Inverted Y=$(if($InvertMouseY){'on'}else{'off'})."
Write-Output "Native mouse camera on: the mouse distance drives the camera at a fixed rate, the guest stick deadzone no longer discards small moves, and the mouse never reaches the title stick, so the camera never turns twice."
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
