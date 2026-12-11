# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504

function Get-PreparationPath([string]$Path, [int]$LinkDepth = 0) {
    if ($LinkDepth -ge 40) { throw "Too many linked directories in '$Path'." }
    $full = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath($Path))
    $root = [IO.Path]::GetPathRoot($full)
    $resolved = $root
    foreach ($part in ($full.Substring($root.Length) -split '\\')) {
        if (!$part) { continue }
        $resolved = Join-Path $resolved $part
        $item = Get-Item -LiteralPath $resolved -Force -ErrorAction Ignore
        if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            $target = $item.ResolveLinkTarget($false)
            if (!$target) { throw "Cannot resolve linked directory '$resolved'." }
            $resolved = Get-PreparationPath $target.FullName ($LinkDepth + 1)
        }
    }
    $resolved
}

function Test-PreparationOverlap([string]$First, [string]$Second) {
    $comparison = [StringComparison]::OrdinalIgnoreCase
    $firstPrefix = $First.TrimEnd('\') + '\'
    $secondPrefix = $Second.TrimEnd('\') + '\'
    $firstPrefix.StartsWith($secondPrefix, $comparison) -or $secondPrefix.StartsWith($firstPrefix, $comparison)
}

function Assert-PreparationLayout([string]$Install, [string]$Game, [string]$Data, [string]$Sdk) {
    $Install = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath($Install))
    $Game = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath($Game))
    $Data = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath($Data))
    if ($Sdk) { $Sdk = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath($Sdk)) }

    # Check both the named locations and their targets so a junction cannot
    # hide an overlap or turn the managed SDK exception into a different path.
    foreach ($resolveLinks in $false, $true) {
        $installPath = $Install
        $gamePath = $Game
        $dataPath = $Data
        $sdkPath = $Sdk
        $installDirs = @('.local', 'generated', 'out' | ForEach-Object { Join-Path $Install $_ })
        $dataDirs = @('user', 'cache', 'logs' | ForEach-Object { Join-Path $Data $_ })
        if ($resolveLinks) {
            $installPath = Get-PreparationPath $Install
            $gamePath = Get-PreparationPath $Game
            $dataPath = Get-PreparationPath $Data
            if ($Sdk) { $sdkPath = Get-PreparationPath $Sdk }
            $installDirs = @($installDirs | ForEach-Object { Get-PreparationPath $_ })
            $dataDirs = @($dataDirs | ForEach-Object { Get-PreparationPath $_ })
        }
        if (Test-PreparationOverlap $installPath $dataPath) {
            throw 'Choose a player data directory separate from the installation.'
        }
        foreach ($directory in @($installPath, $dataPath) + $installDirs + $dataDirs) {
            if (Test-PreparationOverlap $gamePath $directory) {
                throw 'Keep the game extraction separate from the installation and player data.'
            }
        }
        foreach ($directory in $installDirs) {
            if (Test-PreparationOverlap $dataPath $directory) {
                throw 'Keep installation output separate from player data.'
            }
        }
        if (!$Sdk) { continue }

        $sdkInData = $sdkPath -eq (Join-Path $dataPath 'sdk')
        $sdkInInstall = $sdkPath -eq (Join-Path $installPath '.local/sdk')
        if ((Test-PreparationOverlap $sdkPath $gamePath) -or
            (!$sdkInData -and (Test-PreparationOverlap $sdkPath $dataPath)) -or
            (!$sdkInInstall -and (Test-PreparationOverlap $sdkPath $installPath))) {
            throw 'Use a separate SDK checkout, the player data sdk folder, or the installation .local/sdk folder.'
        }
        # These are never SDK destinations, even when redirected by a junction.
        foreach ($directory in $dataDirs + $installDirs[1..2]) {
            if (Test-PreparationOverlap $sdkPath $directory) {
                throw 'Keep the SDK separate from saves, settings, caches, logs and installation output.'
            }
        }
        if (!$sdkInInstall -and (Test-PreparationOverlap $sdkPath $installDirs[0])) {
            throw 'Keep the SDK separate from installation state.'
        }
    }
}
