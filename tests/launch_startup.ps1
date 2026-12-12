# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
#Requires -Version 7.0
$ErrorActionPreference = 'Stop'
$source = Split-Path -Parent $PSScriptRoot
$root = (New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) "ironman-startup-$([guid]::NewGuid())")).FullName
try {
    $scripts = New-Item -ItemType Directory -Path (Join-Path $root 'scripts')
    Copy-Item -LiteralPath (Join-Path $source 'scripts/Local-Environment.ps1') -Destination $scripts.FullName
    Copy-Item -LiteralPath (Join-Path $source 'config') -Destination $root -Recurse
    $game = New-Item -ItemType Directory -Path (Join-Path $root 'game')
    $runtime = New-Item -ItemType Directory -Path (Join-Path $root 'out/native-release/runtime') -Force
    $user = Join-Path $root 'player/user'
    $logs = Join-Path $root 'player/logs'
    New-Item -ItemType Directory -Path $user, $logs -Force | Out-Null
    New-Item -ItemType File -Path (Join-Path $runtime.FullName 'IronMan.exe') | Out-Null
    foreach ($name in 'Default.xex', 'CoreGameCode.pkg', 'DVD_FirstFlight.pkg', 'CIS_FirstFlight.pkg') {
        New-Item -ItemType File -Path (Join-Path $game.FullName $name) | Out-Null
    }

    # Run the real launcher logic up to the native process boundary.
    $content = Get-Content -LiteralPath (Join-Path $source 'scripts/Launch.ps1') -Raw
    $boundary = $content.IndexOf('$taskGame=[Diagnostics.Process]::Start($taskInfo)', [StringComparison]::Ordinal)
    if ($boundary -lt 0) { throw 'Launch process boundary changed; update this test.' }
    $launch = Join-Path $scripts.FullName 'Inspect-Launch.ps1'
    Set-Content -LiteralPath $launch -Value ($content.Substring(0, $boundary) + 'return $taskInfo')
    $parameters = @{ GameRoot = $game.FullName; UserRoot = $user; CaptureRoot = $logs }

    $player = & $launch @parameters -ControlProfile PC
    $arguments = @($player.ArgumentList | Where-Object { $_ -like '--kernel.command_line=*' })
    if ($arguments.Count -ne 1 -or $arguments[0] -cne '--kernel.command_line=' -or
        "--app.user_root=$user" -cnotin $player.ArgumentList) {
        throw 'Normal play must boot with no guest arguments and keep the persistent player root.'
    }
    $developer = & $launch @parameters -DeveloperMission FirstFlight | Select-Object -Last 1
    $developerRoot = ($developer.ArgumentList | Where-Object { $_ -like '--app.user_root=*' }) -replace '^--app.user_root='
    $developerRun = Split-Path -Parent $developerRoot
    if ('--kernel.command_line=-level FirstFlight -mission DefaultMission' -cnotin $developer.ArgumentList -or
        (Split-Path -Parent $developerRun) -ne $logs -or
        (Split-Path -Leaf $developerRoot) -notmatch '^developer-user-[0-9a-f]{32}$') {
        throw 'Explicit developer selection must supply the requested mission and an isolated profile.'
    }
    $explicit = & $launch @parameters -TitleArguments '-level Escape -mission DefaultMission'
    if ('--kernel.command_line=-level Escape -mission DefaultMission' -cnotin $explicit.ArgumentList) {
        throw 'Explicit raw guest arguments must still pass through.'
    }
    Write-Output 'PASS normal menu boot, isolated developer mission, and explicit guest arguments'
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force
}
