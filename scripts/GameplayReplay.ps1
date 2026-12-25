# PowerShell 7, developer-only. All profiles, events and results stay under .local.
[CmdletBinding()]
param(
    [Parameter(Mandatory,Position=0)]
    [ValidateSet('Record','Replay','Compare','Inspect','Cancel','Mark','Stop')]
    [string]$Action,
    [Parameter(Mandatory,Position=1)]
    [ValidatePattern('^[a-zA-Z0-9][a-zA-Z0-9_-]{0,63}$')]
    [string]$Name,
    [string]$RuntimeRoot,
    [string]$BaselineRuntime,
    [string]$GameRoot,
    [string]$ProfileRoot,
    [string]$DeveloperMission,
    [switch]$NewTake,
    [ValidateSet('raw','guest')][string]$Mode='raw',
    [ValidatePattern('^(marker|renderer-reject|(marker|frame|tick):[1-9][0-9]{0,9})$')]
    [string]$Until,
    [ValidateRange(0,600)][int]$Seconds=0,
    [string]$MarkerLabel='bug',
    [switch]$InvertMouseY,
    [ValidateSet('Guest','DownAscends')][string]$FlightPitch,
    [switch]$Diagnostic,
    [switch]$CaptureMarkers,
    [ValidatePattern('^[1-9][0-9]{0,8}:([1-9]|[12][0-9]|3[0-2])$')]
    [string]$CaptureWindow,
    [ValidateRange(1,255)][int]$ArenaMiB,
    [switch]$Fixture
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings
$store=Join-Path $workspace '.local/GRD-01'
$descriptiveName=$Name
if($NewTake){
    if($Action -ne 'Record'){throw '-NewTake applies only to Record.'}
    $stamp=[DateTime]::UtcNow.ToString('yyyyMMdd-HHmmssfff')
    $Name=$Name.Substring(0,[Math]::Min(43,$Name.Length))+"-$stamp"
}
if(!$PSBoundParameters.ContainsKey('Seconds')){
    if($Action -in 'Replay','Compare'){ $Seconds=180 }
    if($Action -eq 'Record' -and $Fixture){ $Seconds=75 }
}
if($Action -in 'Replay','Compare' -and !$Seconds){throw 'Replay requires a bounded duration.'}
if(($CaptureMarkers -or $CaptureWindow -or $ArenaMiB) -and $Action -notin 'Replay','Compare'){
    throw 'Capture options and -ArenaMiB apply only to replay or comparison.'
}
$session=Join-Path $store "recordings/$Name"
$manifestPath=Join-Path $session 'recording.json'
$events=Join-Path $session 'events.grd'
$initial=Join-Path $session 'initial-profile'

. (Join-Path $PSScriptRoot 'GameplayReplayProfile.ps1')

function Run-Title([string]$Runtime,[string]$Run,[string]$RunMode,[string]$TitleArgs) {
    $Runtime=(Resolve-Path -LiteralPath $Runtime).ProviderPath
    $backend=[IO.File]::ReadAllBytes((Join-Path $Runtime 'ironman_native_backend.dll'))
    $exports=[Text.Encoding]::ASCII.GetString($backend)
    if(!$exports.Contains("IronManReplayArm`0")){
        throw 'A GRD-enabled runtime is required; the published Alpha 2 runtime cannot be replayed directly.'
    }
    if(($CaptureMarkers -or $ArenaMiB) -and !$exports.Contains("IronManReplayFatal`0")){
        throw 'Marker capture and arena stress require a GRD-02 runtime.'
    }
    if($CaptureWindow -and !$exports.Contains("IRONMAN_NATIVE_CAPTURE_WINDOW`0")){
        throw 'The selected runtime does not support consecutive capture windows.'
    }
    $runFlightPitch=if($FlightPitch){$FlightPitch}elseif($identity.flightPitch){$identity.flightPitch}else{'Guest'}
    if($runFlightPitch -ne 'Guest' -and
       ![Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $Runtime 'IronMan.exe'))).Contains("IRONMAN_PC_FLIGHT_PITCH`0")){
        throw 'The selected runtime does not support the scoped flight pitch option.'
    }
    $bin=@(Inventory $Runtime)
    $null=New-Item -ItemType Directory -Path $Run -Force
    $profile=Join-Path $Run 'profile'
    Copy-Profile $initial $profile
    if((Fingerprint @(Inventory $profile)) -ne $identity.profile){throw 'Working profile copy failed verification.'}
    $cache=New-Item -ItemType Directory -Path (Join-Path $Run 'cache')
    $logs=New-Item -ItemType Directory -Path (Join-Path $Run 'logs')
    $status=Join-Path $Run 'native.json'
    $cancel=Join-Path $Run 'cancel'
    Write-Host "GRD $RunMode | $Run"
    if($RunMode -eq 'record'){
        $limit=if($Seconds){"$Seconds seconds"}else{'unrestricted'}
        $startup=if($TitleArgs){$TitleArgs}else{'normal title menu'}
        Write-Host "Recording: $limit | startup: $startup | F7 mark, F8 save and exit"
    }
    $saved=@(Get-ChildItem Env:IRONMAN_* -ErrorAction SilentlyContinue)
    $gameFailure=$null
    try {
        foreach($e in $saved){[Environment]::SetEnvironmentVariable($e.Name,$null,'Process')}
        $env:IRONMAN_GRD_MODE=$RunMode
        $env:IRONMAN_GRD_EVENTS=$events
        $env:IRONMAN_GRD_SUMMARY=$status
        $env:IRONMAN_GRD_STOP=$Until
        $env:IRONMAN_GRD_CANCEL=$cancel
        $env:IRONMAN_PC_FLIGHT_PITCH=$runFlightPitch
        if($CaptureMarkers){ $env:IRONMAN_GRD_CAPTURE_MARKERS='1' }
        if($CaptureWindow){ $env:IRONMAN_NATIVE_CAPTURE_WINDOW=$CaptureWindow }
        if($ArenaMiB){ $env:IRONMAN_GRD_ARENA_MIB=[string]$ArenaMiB }
        if($Fixture){ $env:IRONMAN_GRD_FIXTURE='1' }
        if($Diagnostic){
            $env:IRONMAN_NATIVE_TEXTURE_PROBE='1'
            $env:IRONMAN_NATIVE_HUD03_PROBE='1'
            $env:IRONMAN_NATIVE_HUD_ALIAS_PROBE='1'
            $env:IRONMAN_NATIVE_HUD03_RADAR_READBACK='1'
            $env:IRONMAN_NATIVE_UI_READBACK='1'
        }
        $opts=@{
            RuntimeRoot=$Runtime; GameRoot=$GameRoot; UserRoot=$profile; CacheRoot=$cache.FullName
            CaptureRoot=$logs.FullName; ControlProfile='PC'; Wait=$true; TestSeconds=$Seconds
            TitleArguments=$TitleArgs
            InvertMouseY=[bool]$identity.invertMouseY
            VisualSnapshot=[bool]$Diagnostic
        }
        & "$PSScriptRoot/Launch.ps1" @opts | Out-Host
    } catch { $gameFailure=$_.Exception.Message }
    finally {
        Get-ChildItem Env:IRONMAN_* -ErrorAction SilentlyContinue | ForEach-Object {
            [Environment]::SetEnvironmentVariable($_.Name,$null,'Process')
        }
        foreach($e in $saved){[Environment]::SetEnvironmentVariable($e.Name,$e.Value,'Process')}
    }
    $native=if(Test-Path -LiteralPath $status){Get-Content -LiteralPath $status -Raw|ConvertFrom-Json}else{$null}
    $reason=if($gameFailure -like 'GRD watchdog*'){'hard_timeout'}elseif($gameFailure){'process_error'}elseif(!$native){'missing_native_summary'}else{$native.reason}
    $summary=[ordered]@{
        schema=1; mode=$RunMode; reason=$reason; native=$native; error=$gameFailure
        runtime=$Runtime; binaries=$bin; run=$Run; sourceProfile=$identity.profile
        arenaMiB=if($ArenaMiB){$ArenaMiB}else{256}; captureMarkers=[bool]$CaptureMarkers
        captureWindow=$CaptureWindow
        flightPitch=$runFlightPitch
    }
    ConvertTo-Json -InputObject $summary -Depth 7 | Set-Content -LiteralPath (Join-Path $Run 'summary.json')
    [pscustomobject]$summary
}

if($Action -in 'Inspect','Cancel','Mark','Stop'){
    $runs=@(Get-ChildItem -LiteralPath (Join-Path $session 'runs') -Directory | Sort-Object Name)
    if($Action -eq 'Inspect'){
        foreach($run in $runs){
            $summary=Join-Path $run.FullName 'summary.json'
            if(Test-Path -LiteralPath $summary){
                $record=Get-Content -LiteralPath $summary -Raw|ConvertFrom-Json
                $markers=Join-Path $run.FullName 'markers.csv'
                if(Test-Path -LiteralPath $markers){
                    $record | Add-Member -NotePropertyName markers -NotePropertyValue @(Import-Csv -LiteralPath $markers)
                }
                $record
            }
        }
    }else{
        $active=@($runs | Where-Object {!(Test-Path -LiteralPath (Join-Path $_.FullName 'summary.json'))})
        if($active.Count -ne 1){throw 'Expected one active run for this recording.'}
        if($Action -in 'Mark','Stop' -and $active[0].Name -ne 'record'){
            throw "$Action only applies to a recording."
        }
        $signal=switch($Action){ 'Mark' {'mark'} 'Stop' {'finish'} 'Cancel' {'cancel'} }
        Set-Content -LiteralPath (Join-Path $active[0].FullName $signal) -Value $signal
    }
    return
}
if(!$RuntimeRoot){$RuntimeRoot=Join-Path $store 'runtime'}
if($Action -eq 'Record' -and !$GameRoot){
    $receipt=Join-Path $workspace '.local/GFX-CORE-01/physical/staged.json'
    if(Test-Path -LiteralPath $receipt){$GameRoot=(Get-Content -LiteralPath $receipt -Raw|ConvertFrom-Json).gameRoot}
}
$sdk=Join-Path $workspace 'external/rexglue'
$sdkHead=git -C $sdk rev-parse HEAD
if($LASTEXITCODE -or $sdkHead -ne $guestSdkPin){throw 'Local SDK checkout does not match the pinned SDK.'}
function Control-Fingerprint([string]$LauncherHash) {
    Fingerprint @(
        foreach($path in 'config/native-pc-profile.psd1','config/keyboard-mouse-profile.psd1'){
            (Get-FileHash -LiteralPath (Join-Path $workspace $path)).Hash
        }
        $LauncherHash
    )
}
$control=Control-Fingerprint (Get-FileHash -LiteralPath (Join-Path $PSScriptRoot 'Launch.ps1')).Hash
# R1 only adds recorder stderr transport to this launcher revision. Keep
# recordings made with the previous transport compatible with the same controls.
$legacyControl=Control-Fingerprint '5803C2D51CFACCC84C3CAF17780B7D2391359C8663A4BCDDE75E09F7F74703D4'
if($Action -eq 'Record'){
    if(!$GameRoot){throw 'Supply the local extracted game with -GameRoot.'}
    $GameRoot=(Resolve-Path -LiteralPath $GameRoot).ProviderPath
    $null=Get-SupportedGuestHash $GameRoot
    if($Fixture -and $DeveloperMission){throw 'The fixture already selects FirstFlight.'}
    if($Fixture){$DeveloperMission='FirstFlight'}
    $titleArgs=''
    if($DeveloperMission){
        $catalog=Import-PowerShellDataFile (Join-Path $workspace 'config/developer-missions.psd1')
        $level=@($catalog.Levels | Where-Object {$_ -eq $DeveloperMission})
        if($level.Count -ne 1){throw "Unknown developer mission: $DeveloperMission"}
        foreach($package in 'CoreGameCode',"DVD_$($level[0])","CIS_$($level[0])"){
            if(!(Test-Path -LiteralPath (Join-Path $GameRoot "$package.pkg") -PathType Leaf)){
                throw "Missing extracted game package: $package.pkg"
            }
        }
        $titleArgs="-level $($level[0]) -mission $($catalog.Mission)"
    }
    if(Test-Path -LiteralPath $session){throw "Recording already exists: $Name. Use -NewTake to preserve it."}
    $null=New-Item -ItemType Directory -Path (Split-Path -Parent $session) -Force
    $null=New-Item -ItemType Directory -Path $session
    $null=New-Item -ItemType Directory -Path (Join-Path $session 'runs')
    Copy-Profile $ProfileRoot $initial
    Write-Host 'Fingerprinting the game files and starting profile before launch.'
    $identity=[ordered]@{
        schema=1; gameRoot=$GameRoot; game=(Fingerprint @(Inventory $GameRoot)); sdk=$sdkHead
        profile=(Fingerprint @(Inventory $initial)); controls=$control
        profileName='PC'; markerLabel=$MarkerLabel; invertMouseY=[bool]$InvertMouseY
        titleArgs=$titleArgs; descriptiveName=$descriptiveName
        flightPitch=if($FlightPitch){$FlightPitch}else{'Guest'}
    }
    $record=Run-Title $RuntimeRoot (Join-Path $session 'runs/record') 'record' $identity.titleArgs
    if(!$record.native -or !(Test-Path -LiteralPath $events) -or $record.reason -notin 'recorded','timeout'){
        throw "Recording did not complete: $($record.reason)"
    }
    $identity.trace=(Get-FileHash -LiteralPath $events).Hash
    $identity.runtime=$record.binaries
    ConvertTo-Json -InputObject $identity -Depth 7 | Set-Content -LiteralPath $manifestPath
    [pscustomobject]@{ name=$Name; sampling=$record.native; manifest=$manifestPath }
    return
}

$identity=Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
if($identity.schema -ne 1 -or $identity.sdk -ne $sdkHead -or $identity.controls -notin $control,$legacyControl){
    throw 'Recording schema, SDK or control profile is incompatible.'
}
if($ProfileRoot -or $InvertMouseY -or $Fixture -or $DeveloperMission){
    throw 'Replay uses the recorded starting profile, mouse setting and launch arguments.'
}
if(!$GameRoot){$GameRoot=$identity.gameRoot}
if((Fingerprint @(Inventory $initial)) -ne $identity.profile -or
   (Get-FileHash -LiteralPath $events).Hash -ne $identity.trace){
    throw 'The recording or starting profile has changed.'
}
Write-Host 'Verifying the recorded game files before replay.'
if((Fingerprint @(Inventory $GameRoot)) -ne $identity.game){throw 'The game files have changed.'}
$runId=[DateTime]::UtcNow.ToString('yyyyMMdd-HHmmssfff')
if($Action -eq 'Compare'){
    if(!$BaselineRuntime){throw 'Supply a GRD-enabled baseline with -BaselineRuntime.'}
    $a=Run-Title $BaselineRuntime (Join-Path $session "runs/$runId-baseline") $Mode $identity.titleArgs
    $b=Run-Title $RuntimeRoot (Join-Path $session "runs/$runId-candidate") $Mode $identity.titleArgs
    $sameStop=($null -ne $a.native -and $null -ne $b.native -and
        $a.reason -eq $b.reason -and $a.native.cursor -eq $b.native.cursor)
    $inputComparable=($sameStop -and $a.reason -in 'completed','marker','checkpoint')
    $actorCheckpointsComparable=($inputComparable -and $a.native.markers -gt 0 -and
        $a.native.markers -eq $b.native.markers -and
        $a.native.actor_checkpoints -eq $a.native.markers -and
        $b.native.actor_checkpoints -eq $b.native.markers)
    [pscustomobject]@{
        baseline=$a; candidate=$b
        sameStop=$sameStop
        inputComparable=$inputComparable
        # Preserve the old name for callers; it has never checked visuals.
        evidenceComparable=$inputComparable
        actorCheckpointsComparable=$actorCheckpointsComparable
        visualAcceptance='not_evaluated'
    }
}else{
    Run-Title $RuntimeRoot (Join-Path $session "runs/$runId") $Mode $identity.titleArgs
}
