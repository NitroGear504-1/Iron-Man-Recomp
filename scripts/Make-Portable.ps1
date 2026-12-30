# SPDX-FileCopyrightText: Copyright (C) 2026 NitroGear504
# SPDX-License-Identifier: GPL-3.0-only

# Puts the finished build into one folder that runs without this project. Run it
# again after a new build: it replaces the program files and leaves game, user,
# ps3-files, Suits, cache, logs and disc_path.txt alone.
# -InPlace adds what is missing to the folder of the build itself. Build-All.ps1
# does that after every build.
param([string]$Destination, [switch]$InPlace)
$ErrorActionPreference = 'Stop'
$workspace = Split-Path -Parent $PSScriptRoot
if (!$Destination) { $Destination = 'dist/IronMan-Portable' }
$Destination = [IO.Path]::GetFullPath($Destination, $workspace)
$runtime = [IO.Path]::GetFullPath('out/native-release/runtime', $workspace)
if ($InPlace) { $Destination = $runtime }
$program = Join-Path $runtime 'IronMan.exe'

try {
    if (!(Test-Path -LiteralPath $program -PathType Leaf)) { throw 'Run Build.bat first.' }
    $bytes = [IO.File]::ReadAllBytes($program)
    # Part of a message in src/portable.cpp. An older build cannot start alone.
    if (![Text.Encoding]::Latin1.GetString($bytes).Contains('The game files are missing.', [StringComparison]::Ordinal)) {
        throw 'This build is from before the portable version. Run Build.bat first.'
    }
    $target = Join-Path $Destination 'IronMan.exe'
    $running = Get-Process IronMan -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $target }
    if ($running) { throw 'Close the game first.' }

    foreach ($folder in '', 'game', 'user', 'ps3-files', 'Suits', 'licenses') {
        $null = New-Item -ItemType Directory -Force -Path (Join-Path $Destination $folder)
    }
    if (!$InPlace) {
        Get-ChildItem -LiteralPath $runtime -File |
            Where-Object { $_.Extension -eq '.dll' -or $_.Name -eq 'gamecontrollerdb.txt' } |
            Copy-Item -Destination $Destination -Force
    }

    # The build is a console program, which would open a black window when it is
    # started directly. It is marked as a windowed program instead.
    $header = [BitConverter]::ToInt32($bytes, 0x3C)
    if ([BitConverter]::ToUInt32($bytes, $header) -ne 0x4550) { throw 'IronMan.exe is damaged.' }
    $windowed = $bytes[$header + 0x5C] -eq 2 -and $bytes[$header + 0x5D] -eq 0
    if (!$InPlace -or !$windowed) {
        $bytes[$header + 0x5C] = 2
        $bytes[$header + 0x5D] = 0
        [IO.File]::WriteAllBytes($target, $bytes)
    }

    # The Visual C++ runtime, so it does not have to be installed on the PC.
    $names = 'msvcp140.dll', 'msvcp140_atomic_wait.dll', 'vcruntime140.dll', 'vcruntime140_1.dll'
    $sources = @()
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        foreach ($studio in @(& $vswhere -latest -products '*' -property installationPath)) {
            $sources += @(Get-ChildItem -Path (Join-Path $studio 'VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT') -Directory -ErrorAction SilentlyContinue |
                Sort-Object FullName -Descending | ForEach-Object FullName)
        }
    }
    $sources += Join-Path $env:SystemRoot 'System32'
    $source = $sources | Where-Object {
        $folder = $_
        !($names | Where-Object { !(Test-Path -LiteralPath (Join-Path $folder $_) -PathType Leaf) })
    } | Select-Object -First 1
    if ($source) {
        foreach ($name in $names) { Copy-Item -LiteralPath (Join-Path $source $name) -Destination $Destination -Force }
    } else {
        Write-Warning 'The Visual C++ runtime was not found, so other PCs need the Visual C++ Redistributable (x64).'
    }

    & (Join-Path $PSScriptRoot 'Launch.ps1') -PortableFile (Join-Path $Destination 'IronMan.launch')

    # The player may change this one, so it is only written when it is missing.
    $discPath = Join-Path $Destination 'disc_path.txt'
    if (!(Test-Path -LiteralPath $discPath)) {
        @'
# The folder with your extracted game, the one that contains Default.xex.
# A path without a drive starts at the folder of IronMan.exe, so it keeps
# working when you move everything together. A full path works too.
game
'@ | Set-Content -LiteralPath $discPath -Encoding utf8NoBOM
    }

    Copy-Item -LiteralPath (Join-Path $workspace 'ps3-files/README.txt') -Destination (Join-Path $Destination 'ps3-files') -Force
    Copy-Item -LiteralPath (Join-Path $workspace 'Suits/README.txt') -Destination (Join-Path $Destination 'Suits') -Force
    foreach ($name in 'LICENSE', 'THIRD-PARTY-NOTICES.md') {
        Copy-Item -LiteralPath (Join-Path $workspace $name) -Destination (Join-Path $Destination 'licenses') -Force
    }
    Copy-Item -Path (Join-Path $workspace 'LICENSES/*') -Destination (Join-Path $Destination 'licenses') -Recurse -Force
    @'
Iron Man Recomp - portable version
==================================

1. Copy your own extracted Xbox 360 game into the game folder, so that
   game\Default.xex exists.
2. Start IronMan.exe.

IronMan.exe     the game program. It needs every .dll and IronMan.launch.
disc_path.txt   where the game files are. It says game, the folder below. You can
                write another folder there.
game            your game files. They are never changed.
user            your saves and settings. Copy this folder to back them up.
ps3-files       optional, for the Ultimate suit. See the README inside.
Suits           optional, for suits of your own. See the README inside.
cache           made by the game. It can be deleted at any time.
logs            made by the game: the latest run and the one before it.

Keep the folder somewhere you can write to, so not in Program Files.
Needs Windows 10 or 11 x64 and a graphics card with DirectX 12.
'@ | Set-Content -LiteralPath (Join-Path $Destination 'README.txt') -Encoding utf8NoBOM

    Write-Host "Done: $Destination" -ForegroundColor Green
    Write-Host 'With your extracted game in the folder that disc_path.txt names, IronMan.exe starts on its own.'
} catch {
    Write-Host "FAILED: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
