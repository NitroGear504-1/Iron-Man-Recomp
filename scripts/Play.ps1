# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
#Requires -Version 7.4
[CmdletBinding()]
param(
    [switch]$Prepare,
    [switch]$FromLauncher,
    [string]$GameRoot,
    [string]$SdkSource,
    [string]$PythonExecutable,
    [string]$DataRoot = $env:RECOMPLAUNCHER_DATA,
    [string]$ControllerMappings,
    [ValidateRange(1,16)][int]$Jobs = 4,
    [ValidateRange(0,600)][int]$TestSeconds = 0
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
if ($FromLauncher) {
    $GameRoot = $env:IRONMAN_LAUNCHER_GAME
    $DataRoot = $env:IRONMAN_LAUNCHER_DATA
}
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
if (!$IsWindows -or [Runtime.InteropServices.RuntimeInformation]::ProcessArchitecture -ne 'X64') {
    throw 'Use x64 PowerShell 7 on Windows x64.'
}
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings
. "$PSScriptRoot/Preparation-Paths.ps1"
. "$PSScriptRoot/Preparation-Identity.ps1"
. "$PSScriptRoot/Preparation-Sdk.ps1"

function Get-LocalAbsolutePath([string]$Value, [switch]$File) {
    # Keep relative manual paths, but inspect the original spelling before
    # making them absolute. GetFullPath must not erase traversal.
    if ($Value -match '^[^\\/:]([^:]*$)' -and $Value -notmatch '^[\\/]') {
        $Value = "$((Get-Location -PSProvider FileSystem).ProviderPath)\$Value"
    }
    Get-PreparationPath $Value -File:$File
}

function New-PreparationSlot([string]$Key) {
    "$Key-$([guid]::NewGuid().ToString('N').Substring(0,12))"
}

function Get-PreparationSlots([string]$Directory, [string]$Key) {
    Get-ChildItem -LiteralPath $Directory -Directory -Force |
        Where-Object Name -cmatch ('^' + $Key + '-[0-9a-f]{12}$')
}

function Remove-AbandonedStage([string]$Directory, [string]$Only) {
    # Only process our direct staging slots, never published runtimes or saves.
    foreach ($entry in Get-ChildItem -LiteralPath $Directory -Directory -Force) {
        if ($entry.Name -cnotmatch '^[0-9a-f]{12}$' -or ($Only -and $entry.FullName -ne $Only)) { continue }
        $checked = Get-PreparationPath $entry.FullName
        if ([IO.Path]::GetDirectoryName($checked) -ne $Directory) { throw 'Invalid staging location.' }
        $null = Get-PreparationFiles $checked
        try { [IO.Directory]::Delete($checked, $true) }
        catch [IO.IOException] { Write-Warning "Could not remove stale staging slot '$checked'; using a fresh slot." }
    }
}

function Find-OrImportGame($Expected, $Files, [string]$Key) {
    foreach ($candidate in Get-PreparationSlots $gameCache $Key) {
        $path = Get-PreparationPath $candidate.FullName
        try {
            if ((Get-IdentityHash @(Get-GameFiles $path $Expected -Hash -Snapshot)) -ceq $Key) { return $candidate.Name }
        } catch {
            Write-Host "Ignoring incomplete player-local game snapshot '$($candidate.Name)'."
        }
    }
    # Reserve space for the verified copy and at least 4 GiB for the native
    # build. A managed SDK cold setup has a separate space preflight.
    Assert-FreeSpace ((($Files | ForEach-Object { $_.size } | Measure-Object -Sum).Sum) + 4GB) 'game import and runtime build'
    Write-Host 'progress 0.25 Importing player-local game data'
    $copy = Join-Path $stage 'game'
    $count = 0
    foreach ($file in $Files) {
        $target = Join-Path $copy $file.path
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent $target))
        [IO.File]::Copy((Join-Path $GameRoot $file.path), $target)
        if ((++$count % 25) -eq 0) {
            Write-Host "progress 0.25 Importing player-local game data ($count/$($Files.Count) files)"
        }
    }
    Write-Host 'progress 0.34 Verifying the player-local copy'
    if ((Get-IdentityHash @(Get-GameFiles $copy $Expected -Hash -Snapshot)) -cne $Key) {
        throw 'The copied extraction does not match the verified input. Close programs modifying it and retry.'
    }
    $slot = New-PreparationSlot $Key
    [IO.Directory]::Move($copy, (Join-Path $gameCache $slot))
    $slot
}

function Assert-FreeSpace([long]$Bytes, [string]$Phase) {
    $drive = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($data))
    if ($drive.AvailableFreeSpace -lt $Bytes) {
        throw "Free at least $([math]::Ceiling($Bytes / 1GB)) GiB on $($drive.Name) for $Phase and retry."
    }
}

function Publish-PreparedRuntime([string]$Slot, [string]$Key, [string]$GameSnapshot) {
    $prior = if (Test-Path -LiteralPath $marker -PathType Leaf) {
        try { Get-Content -LiteralPath $marker -Raw | ConvertFrom-Json } catch { $null }
    }
    if ($prior.schema -eq 2 -and $prior.key -ceq $Key -and $prior.slot -ceq $Slot -and
        $prior.gameSnapshot -ceq $GameSnapshot) { return }
    Write-PreparationRecord $marker ([ordered]@{ schema = 2; key = $Key; slot = $Slot; gameSnapshot = $GameSnapshot })
}

try {
    $install = Get-PreparationPath $workspace
    if (!$DataRoot) { $DataRoot = Join-Path $env:LOCALAPPDATA 'IronManRecomp' }
    $data = Get-LocalAbsolutePath $DataRoot
    $sdk = if ($SdkSource -and $Prepare) { Get-LocalAbsolutePath $SdkSource }
    if ($Prepare) {
        Write-Output 'progress 0.02 Validating the selected extraction and directories'
        try {
            if (!$GameRoot) { throw 'Choose your complete extracted Iron Man game folder.' }
            $GameRoot = Get-LocalAbsolutePath $GameRoot
            Assert-PreparationLayout $install $GameRoot $data $sdk
            $expected = Get-Content -LiteralPath (Join-Path $install 'config/extracted-game-files.json') -Raw | ConvertFrom-Json -AsHashtable
            # Validate before touching data or checking host dependencies.
            Get-GameFiles $GameRoot $expected
        } catch {
            Write-Output "wrong-input game $($_.Exception.Message)"
            exit 2
        }
    } else {
        Assert-PreparationLayout $install '' $data ''
        $expected = Get-Content -LiteralPath (Join-Path $install 'config/extracted-game-files.json') -Raw | ConvertFrom-Json -AsHashtable
    }
    $release = Get-ReleaseIdentity $install
    $builds = Get-PreparationPath (Join-Path $data 'builds')
    $marker = Get-PreparationPath (Join-Path $builds 'prepared.json') -File
    $cache = Get-PreparationPath (Join-Path $data 'cache')
    $gameCache = Get-PreparationPath (Join-Path $cache 'game')
    $logs = Get-PreparationPath (Join-Path $data 'logs')
    $user = Get-PreparationPath (Join-Path $data 'user')
    $playCache = Get-PreparationPath (Join-Path $cache 'play')

    if (!$Prepare) {
        if (!(Test-Path -LiteralPath $marker -PathType Leaf)) { throw 'Run preparation before playing.' }
        $active = Get-Content -LiteralPath $marker -Raw | ConvertFrom-Json
        if ($active.schema -ne 2 -or $active.key -cnotmatch '^[A-F0-9]{64}$' -or
            $active.slot -cnotmatch ('^' + $active.key + '-[0-9a-f]{12}$')) {
            throw 'Invalid completion marker. Run preparation again.'
        }
        $build = Get-PreparationPath (Join-Path $builds $active.slot)
        $receipt = Read-PreparedRuntime $build $active.key
        if ($receipt.inputs.source -cne $release -or $receipt.inputs.sdk.revision -cne $guestSdkPin) {
            throw 'This release is not the active prepared build. Run preparation for this release.'
        }
        if ($active.gameSnapshot -cnotmatch ('^' + $receipt.inputs.game + '-[0-9a-f]{12}$')) {
            throw 'Invalid player-local game snapshot in the completion marker. Run preparation again.'
        }
        $snapshot = Get-PreparationPath (Join-Path $gameCache $active.gameSnapshot)
        Get-GameFiles $snapshot $expected -Snapshot
        foreach ($directory in $user, $logs, $playCache) {
            [void][IO.Directory]::CreateDirectory($directory)
            $null = Get-PreparationFiles $directory -RejectHardLinks
        }
        & "$PSScriptRoot/Launch.ps1" -RuntimeRoot (Join-Path $build 'runtime') -GameRoot $snapshot `
            -ControlProfile PC -Wait -TestSeconds $TestSeconds -UserRoot $user -CacheRoot $playCache -CaptureRoot $logs
        return
    }

    [void][IO.Directory]::CreateDirectory($data)
    $lockPath = Get-PreparationPath (Join-Path $data 'prepare.lock') -File
    try { $lock = [IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None') }
    catch { throw 'Cannot acquire the preparation lock. Close the other preparation session or check access to the data directory.' }
    $staging = Get-PreparationPath (Join-Path $data 'stage')
    $sdkRoot = Get-PreparationPath (Join-Path $data 'sdk')
    foreach ($directory in $staging, $sdkRoot, $builds, $gameCache, $logs, $user) {
        [void][IO.Directory]::CreateDirectory($directory)
    }
    Remove-AbandonedStage $staging
    $stage = Join-Path $staging ([guid]::NewGuid().ToString('N').Substring(0,12))
    [void][IO.Directory]::CreateDirectory($stage)
    $log = Join-Path $logs "prepare-$(Split-Path -Leaf $stage).log"
    Write-Output "Preparation log: $log"

    $environment = [Environment]::GetEnvironmentVariables()
    $temp = Join-Path $stage 'tmp'
    [void][IO.Directory]::CreateDirectory($temp)
    $env:TEMP = $env:TMP = $env:TMPDIR = $temp
    $env:GIT_TERMINAL_PROMPT = '0'
    $env:GCM_INTERACTIVE = 'Never'
    foreach ($name in 'CC','CXX','CFLAGS','CXXFLAGS','CPPFLAGS','LDFLAGS','CL','_CL_','LINK','_LINK_',
        'CPATH','C_INCLUDE_PATH','CPLUS_INCLUDE_PATH','LIBRARY_PATH','CCC_OVERRIDE_OPTIONS',
        'CMAKE_TOOLCHAIN_FILE','CMAKE_GENERATOR','CMAKE_GENERATOR_PLATFORM','CMAKE_GENERATOR_TOOLSET','CMAKE_GENERATOR_INSTANCE',
        'CMAKE_PREFIX_PATH','CMAKE_INSTALL_PREFIX','CMAKE_BUILD_TYPE','CMAKE_COLOR_DIAGNOSTICS','CMAKE_CONFIGURATION_TYPES',
        'CMAKE_CXX_COMPILER_LAUNCHER','CMAKE_C_COMPILER_LAUNCHER') {
        [Environment]::SetEnvironmentVariable($name, [NullString]::Value)
    }
    Write-Output 'progress 0.08 Checking Windows build dependencies'
    . "$PSScriptRoot/Enter-Environment.ps1" -NativeOnly:([bool]$sdk)
    $hostTools = Get-HostToolchain
    $sdkIdentity = $null
    if (!$sdk) {
        if ($PythonExecutable) {
            $PythonExecutable = Get-LocalAbsolutePath $PythonExecutable -File
            $python = [ordered]@{path = $PythonExecutable; sha256 = (Get-FileHash -LiteralPath $PythonExecutable).Hash }
        } else {
            $python = Get-ToolIdentity 'python.exe'
        }
        $pythonVersion = & $python.path --version
        if ($LASTEXITCODE -or $pythonVersion -notmatch '^Python 3\.') { throw 'Install Python 3 and put it on PATH or pass -PythonExecutable.' }
        $sdkKey = Get-IdentityHash ([ordered]@{ pin = $guestSdkPin; host = $hostTools; sdkTools = Get-SdkBuildTools; python = $python; version = $pythonVersion; recipe = 1 })
        foreach ($candidate in Get-PreparationSlots $sdkRoot $sdkKey) {
            $provider = Get-PreparationPath $candidate.FullName
            try {
                $metadata = Get-Content -LiteralPath (Get-PreparationPath (Join-Path $provider 'sdk-receipt.json') -File) -Raw | ConvertFrom-Json
                $identity = Get-VerifiedSdkIdentity (Join-Path $provider 'src')
                if ($metadata.schema -eq 1 -and $metadata.key -ceq $sdkKey -and $metadata.digest -ceq (Get-IdentityHash $identity)) {
                    $sdk = Join-Path $provider 'src'
                    $sdkIdentity = $identity
                    break
                }
            } catch { Write-Output "Ignoring incomplete SDK slot '$($candidate.Name)'." }
        }
        if (!$sdk) {
            Assert-FreeSpace 12GB 'managed SDK download and build'
            $pending = Join-Path $stage 'sdk'
            $sdk = Join-Path $pending 'src'
            Write-Output 'progress 0.12 Obtaining the exact SDK source and dependencies'
            & "$PSScriptRoot/Get-Sdk.ps1" -Destination $sdk 2>&1 | Tee-Object -FilePath $log -Append
            Write-Output 'progress 0.18 Compiling and installing the SDK'
            & "$PSScriptRoot/Setup.ps1" -SdkSource $sdk -PythonExecutable $python.path -Jobs $Jobs -PreparedEnvironment 2>&1 |
                Tee-Object -FilePath $log -Append
            $sdkIdentity = Get-VerifiedSdkIdentity $sdk
            Write-PreparationRecord (Join-Path $pending 'sdk-receipt.json') ([ordered]@{
                schema = 1; key = $sdkKey; digest = Get-IdentityHash $sdkIdentity
            })
            $provider = Join-Path $sdkRoot (New-PreparationSlot $sdkKey)
            [IO.Directory]::Move($pending, $provider)
            $sdk = Join-Path $provider 'src'
        }
    } else {
        Write-Output 'progress 0.18 Verifying the prebuilt SDK checkout'
        $sdkIdentity = Get-VerifiedSdkIdentity $sdk
    }

    Write-Output 'progress 0.22 Hashing the game input'
    try { $gameFiles = @(Get-GameFiles $GameRoot $expected -Hash) }
    catch { Write-Output "wrong-input game $($_.Exception.Message)"; exit 2 }
    $gameKey = Get-IdentityHash $gameFiles
    $mappingHash = $null
    if ($ControllerMappings) {
        $mapping = Get-LocalAbsolutePath $ControllerMappings -File
        $ControllerMappings = Join-Path $stage 'gamecontrollerdb.txt'
        [IO.File]::Copy($mapping, $ControllerMappings)
        $mappingHash = (Get-FileHash -LiteralPath $ControllerMappings).Hash
    }
    $inputs = [ordered]@{
        source = $release
        sdk = $sdkIdentity
        host = $hostTools
        game = $gameKey
        options = [ordered]@{ generator = 'Ninja'; configuration = 'Release'; controllerMappings = $mappingHash }
    }
    $key = Get-IdentityHash $inputs
    $gameSlot = Find-OrImportGame $expected $gameFiles $gameKey
    $snapshot = Join-Path $gameCache $gameSlot

    foreach ($candidate in Get-PreparationSlots $builds $key) {
        $path = Get-PreparationPath $candidate.FullName
        try { $receipt = Read-PreparedRuntime $path $key }
        catch { Write-Output "Ignoring incomplete runtime '$($candidate.Name)'."; continue }
        # A repaired snapshot of the same bytes does not require recompilation.
        Publish-PreparedRuntime $candidate.Name $key $gameSlot
        Write-Output 'progress 1 Already built'
        return
    }

    Assert-FreeSpace 4GB 'native runtime build'
    Write-Output 'progress 0.42 Generating guest source locally'
    & "$PSScriptRoot/Generate.ps1" -SdkSource $sdk -GameRoot $snapshot -WorkRoot $stage 2>&1 |
        Tee-Object -FilePath $log -Append
    Write-Output 'progress 0.58 Compiling and linking the native runtime'
    & "$PSScriptRoot/Build.ps1" -SdkSource $sdk -GameRoot $snapshot -WorkRoot $stage -Jobs $Jobs -ControllerMappings $ControllerMappings 2>&1 |
        Tee-Object -FilePath $log -Append
    Write-Output 'progress 0.93 Verifying and publishing the runtime'
    if ((Get-ReleaseIdentity $install) -cne $release -or
        (Get-IdentityHash (Get-VerifiedSdkIdentity $sdk)) -cne (Get-IdentityHash $sdkIdentity)) {
        throw 'Release or SDK files changed during preparation. Retry with stable inputs.'
    }
    $pending = Join-Path $stage 'publish'
    [void][IO.Directory]::CreateDirectory($pending)
    $runtime = Join-Path $pending 'runtime'
    [IO.Directory]::Move((Join-Path $stage 'out/native-release/runtime'), $runtime)
    $guest = Join-Path $stage 'generated/default/ironman-input.json'
    Write-PreparationRecord (Join-Path $pending 'receipt.json') ([ordered]@{
        schema = 2; key = $key; inputs = $inputs; gameSnapshot = $gameSlot
        guestReceipt = (Get-FileHash -LiteralPath $guest).Hash
        files = @(Get-RuntimeHashes $runtime)
    })
    $null = Read-PreparedRuntime $pending $key
    $slot = New-PreparationSlot $key
    [IO.Directory]::Move($pending, (Join-Path $builds $slot))
    Publish-PreparedRuntime $slot $key $gameSlot
    Write-Output 'progress 1 Preparation complete'
} catch {
    if ($log) {
        $_ | Out-String | Add-Content -LiteralPath $log
        [Console]::Error.WriteLine("See preparation log: $log")
    }
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
} finally {
    if ($environment) {
        foreach ($name in [Environment]::GetEnvironmentVariables().Keys) {
            if (!$environment.ContainsKey($name)) { [Environment]::SetEnvironmentVariable($name, [NullString]::Value) }
        }
        foreach ($name in $environment.Keys) { [Environment]::SetEnvironmentVariable($name, $environment[$name]) }
    }
    if ($lock) {
        try {
            if ($stage) { Remove-AbandonedStage $staging $stage }
        } catch { Write-Warning "Staging cleanup deferred until next preparation: $($_.Exception.Message)" }
        finally { $lock.Dispose() }
    }
}
