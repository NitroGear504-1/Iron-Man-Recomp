# SPDX-License-Identifier: GPL-3.0-only
# One-step local build: SDK source check, SDK build, guest generation, title
# build. Each stage is skipped or incremental when its result is still valid.
#Requires -Version 7.4
[CmdletBinding()]
param(
    [string]$GameRoot,
    [ValidateRange(0,16)][int]$Jobs = 0,
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
. "$PSScriptRoot/Local-Environment.ps1"

$logs = Join-Path $workspace '.local/logs'
[void][IO.Directory]::CreateDirectory($logs)
$log = Join-Path $logs "build-$(Get-Date -Format 'yyyyMMdd-HHmmss').log"
$status = Join-Path $logs 'last-result.txt'
[IO.File]::WriteAllText($status, "RUNNING $log")
$clock = [Diagnostics.Stopwatch]::StartNew()

function Write-Step([string]$Text) {
    $line = "[$($clock.Elapsed.ToString('hh\:mm\:ss'))] $Text"
    Write-Host "`n$line" -ForegroundColor Cyan
    Add-Content -LiteralPath $log -Value "`n$line"
}

# Every stage gets its own process, so the Visual Studio environment of one
# stage never stacks on top of another's.
function Invoke-Stage([string]$Script, [string[]]$Arguments = @()) {
    & pwsh.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass `
        -File (Join-Path $PSScriptRoot $Script) @Arguments 2>&1 |
        ForEach-Object { "$_" } | Tee-Object -FilePath $log -Append | Out-Host
    if ($LASTEXITCODE) { throw "$Script failed (exit $LASTEXITCODE)." }
}

function Find-Python {
    $found = @(Get-Command python.exe -All -CommandType Application -ErrorAction SilentlyContinue |
        ForEach-Object { $_.Source } | Where-Object { $_ -notmatch '\\WindowsApps\\' })
    $found += @(Get-ChildItem -Path (Join-Path $env:LOCALAPPDATA 'Programs/Python/Python3*/python.exe'),
        (Join-Path $env:ProgramFiles 'Python3*/python.exe') -ErrorAction SilentlyContinue |
        ForEach-Object { $_.FullName })
    foreach ($candidate in $found) {
        $version = "$(& $candidate --version 2>&1)"
        if ($LASTEXITCODE -eq 0 -and $version -match '^Python 3\.') { return $candidate }
    }
    throw 'Python 3 was not found. Install it from python.org and run the build again.'
}

function Test-SdkSource([string]$Source) {
    try { Assert-PinnedSdk $Source } catch { return $false }
    # A plain submodule clone lacks this tag, and without it the SDK reports
    # the wrong version number.
    $tag = git -C $Source rev-parse --verify --quiet 'refs/tags/v0.16.1' 2>$null
    "$tag" -ceq '62ca06cdb403dcd7c3b87407d8295d6ec90d5e60'
}

try {
    # Flags left over from other toolchains would leak into this build.
    foreach ($name in 'CC','CXX','CFLAGS','CXXFLAGS','CPPFLAGS','LDFLAGS','CL','_CL_','LINK','_LINK_',
        'CPATH','C_INCLUDE_PATH','CPLUS_INCLUDE_PATH','LIBRARY_PATH','CMAKE_TOOLCHAIN_FILE','CMAKE_GENERATOR',
        'CMAKE_GENERATOR_PLATFORM','CMAKE_GENERATOR_TOOLSET','CMAKE_GENERATOR_INSTANCE','CMAKE_PREFIX_PATH',
        'CMAKE_INSTALL_PREFIX','CMAKE_BUILD_TYPE','CMAKE_CONFIGURATION_TYPES') {
        Remove-Item -LiteralPath "Env:$name" -ErrorAction SilentlyContinue
    }
    # The SDK compiles itself with -Werror and is tested with Clang 20. Newer
    # Clang releases add warnings; report them instead of stopping the build.
    # Only this process tree is affected and the pinned SDK is not edited.
    $env:CCC_OVERRIDE_OPTIONS = '#x-Werror'

    if (!$Jobs) {
        $memory = [GC]::GetGCMemoryInfo().TotalAvailableMemoryBytes / 1GB
        $Jobs = [int][Math]::Max(1, [Math]::Min(16, [Math]::Min([Environment]::ProcessorCount, [Math]::Floor($memory / 2))))
    }

    Write-Step 'Checking the game files'
    $GameRoot = Get-LocalPath GameRoot $GameRoot 'extracted_game'
    $null = Get-SupportedGuestHash $GameRoot
    $expected = Get-Content -LiteralPath (Join-Path $workspace 'config/extracted-game-files.json') -Raw |
        ConvertFrom-Json -AsHashtable
    $bad = @($expected.Keys | Where-Object {
        $file = Get-Item -LiteralPath (Join-Path $GameRoot $_) -ErrorAction SilentlyContinue
        !$file -or $file.Length -ne $expected[$_]
    })
    if ($bad.Count) { throw "Missing or wrong-sized game files in '$GameRoot': $($bad -join ', ')" }
    Write-Host "$($expected.Count) files OK in $GameRoot. Using $Jobs parallel jobs."

    $sdk = Get-LocalPath SdkSource '' 'external/rexglue'
    Write-Step 'Step 1 of 4: SDK source'
    if (!(Test-SdkSource $sdk)) {
        Invoke-Stage 'Get-Sdk.ps1' @('-Destination', $sdk)
        if (!(Test-SdkSource $sdk)) { throw 'The SDK checkout is still not at the pinned revision.' }
    }

    Write-Step 'Step 2 of 4: building the SDK (the slow part, first time only)'
    $stamp = Join-Path $sdk 'out/ironman-sdk-ready.txt'
    $tool = Join-Path $sdk 'out/install/win-amd64/bin/rexglue.exe'
    if ((Test-Path -LiteralPath $stamp) -and (Test-Path -LiteralPath $tool) -and
        (Get-Content -LiteralPath $stamp -Raw).Trim() -ceq $guestSdkPin) {
        Write-Host 'Already built.'
    } else {
        Invoke-Stage 'Setup.ps1' @('-SdkSource', $sdk, '-PythonExecutable', (Find-Python), '-Jobs', "$Jobs")
        [IO.File]::WriteAllText($stamp, $guestSdkPin)
    }

    Write-Step 'Step 3 of 4: translating the game code'
    $guest = Join-Path $workspace 'generated/default'
    $current = $false
    if (Test-Path -LiteralPath $guest) {
        try { Assert-GuestOutputIdentity $guest $GameRoot $sdk; $current = $true }
        catch {
            $aside = "$guest.old-$(Get-Date -Format 'yyyyMMdd-HHmmss')"
            Write-Host "Existing output is out of date; moving it to $aside"
            Move-Item -LiteralPath $guest -Destination $aside
        }
    }
    if ($current) { Write-Host 'Already generated.' }
    else { Invoke-Stage 'Generate.ps1' @('-GameRoot', $GameRoot, '-SdkSource', $sdk) }

    Write-Step 'Step 4 of 4: building Iron Man'
    $arguments = @('-SdkSource', $sdk, '-GameRoot', $GameRoot, '-Jobs', "$Jobs")
    if ($Clean) { $arguments += '-Clean' }
    Invoke-Stage 'Build.ps1' $arguments
    # Play.bat does not need this part, so a problem with it is no failed build.
    try { Invoke-Stage 'Make-Portable.ps1' @('-InPlace') }
    catch { Write-Warning "The build is fine, but IronMan.exe cannot be started directly yet: $($_.Exception.Message)" }

    $exe = Join-Path $workspace 'out/native-release/runtime/IronMan.exe'
    Write-Step "BUILD SUCCEEDED: $exe"
    [IO.File]::WriteAllText($status, "OK $log")
} catch {
    Write-Step "BUILD FAILED: $($_.Exception.Message)"
    Write-Host "Full log: $log" -ForegroundColor Yellow
    [IO.File]::WriteAllText($status, "FAILED $log`n$($_.Exception.Message)")
    exit 1
}
