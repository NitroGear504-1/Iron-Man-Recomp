# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504

# SUBST paths can alias another local drive without a filesystem reparse point.
$preparationSubstDrives = @(& "$env:SystemRoot/System32/subst.exe" | ForEach-Object { $_.Substring(0,2) })

function Get-PreparationPath([string]$Path, [switch]$File) {
    # Reject traversal before normalization; reject Win32 device paths, ADS,
    # drive-relative paths, short-name aliases and ambiguous trailing dots/spaces.
    if (!$Path -or $Path -match '[\x00-\x1f"*?<>|;~]' -or
        $Path -match '(?:^|[\\/])(?:\.{1,2}|[^\\/]*[. ])(?:[\\/]|$)' -or
        $Path -match '(?:^|[\\/])(?:CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?:\.|[\\/]|$)') {
        throw "Unsupported path: '$Path'."
    }
    if ($Path -notmatch '^[A-Za-z]:[\\/]' -or $Path.Substring(2).Contains(':')) {
        throw "Use an absolute local drive path: '$Path'."
    }
    $full = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath($Path))
    $root = [IO.Path]::GetPathRoot($full)
    if ($full -eq $root) { throw "Choose a directory below the drive root: '$Path'." }
    $current = $root
    $drive = Get-PSDrive -Name $root.Substring(0,1) -PSProvider FileSystem -ErrorAction Stop
    if ($drive.Root -ne $root -or $drive.DisplayRoot -or $root.Substring(0,2) -in $preparationSubstDrives) { throw "Use a local filesystem drive: '$Path'." }
    foreach ($part in ($full.Substring($root.Length) -split '\\')) {
        $current = Join-Path $current $part
        try { $attributes = [IO.File]::GetAttributes($current) }
        catch [IO.FileNotFoundException], [IO.DirectoryNotFoundException] { continue }
        if ($attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Redirected path is not allowed: '$current'." }
        if (!($attributes -band [IO.FileAttributes]::Directory) -and (!$File -or $current -ne $full)) {
            throw "Expected a directory: '$current'."
        }
    }
    $full
}

function Test-PreparationOverlap([string]$First, [string]$Second) {
    $comparison = [StringComparison]::OrdinalIgnoreCase
    $firstPrefix = $First.TrimEnd('\') + '\'
    $secondPrefix = $Second.TrimEnd('\') + '\'
    $firstPrefix.StartsWith($secondPrefix, $comparison) -or $secondPrefix.StartsWith($firstPrefix, $comparison)
}

function Assert-PreparationLayout([string]$Install, [string]$Game, [string]$Data, [string]$Sdk) {
    if ((Test-PreparationOverlap $Install $Data) -and $Data -ne (Join-Path $Install 'recompdata')) {
        throw 'Use the exact install/recompdata directory or a separate player data directory.'
    }
    if ($Game -and ((Test-PreparationOverlap $Game $Data) -or (Test-PreparationOverlap $Game $Install))) {
        throw 'Keep the original extraction separate from the installation and player data.'
    }
    if ($Sdk -and ((Test-PreparationOverlap $Sdk $Data) -or
        ($Game -and (Test-PreparationOverlap $Sdk $Game)) -or
        ((Test-PreparationOverlap $Sdk $Install) -and $Sdk -ne (Join-Path $Install 'external/rexglue')))) {
        throw 'Use a separate read-only SDK checkout or the development installation external/rexglue.'
    }
}

function Get-PreparationFiles([string]$Directory, [string[]]$Skip = @(), [switch]$RejectHardLinks) {
    $pending = [Collections.Generic.Stack[string]]::new()
    $pending.Push($Directory)
    while ($pending.Count) {
        foreach ($item in Get-ChildItem -LiteralPath $pending.Pop() -Force) {
            $relative = [IO.Path]::GetRelativePath($Directory, $item.FullName).Replace('\','/')
            if ($relative -in $Skip) { continue }
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Redirected item is not allowed: '$($item.FullName)'."
            }
            if ($RejectHardLinks -and $item.LinkType -eq 'HardLink') {
                throw "Hard-linked player data is not allowed: '$($item.FullName)'."
            }
            if ($item.PSIsContainer) { $pending.Push($item.FullName) } else { $item }
        }
    }
}

function Remove-AbandonedStage([string]$Directory, [string]$Only) {
    $Directory = Get-PreparationPath $Directory

    foreach ($entry in Get-ChildItem -LiteralPath $Directory -Directory -Force) {
        if ($entry.Name -cnotmatch '^[0-9a-f]{12}$' -or
            ($Only -and $entry.FullName -ne $Only)) {
            continue
        }

        try {
            $checked = Get-PreparationPath $entry.FullName

            if ([IO.Path]::GetDirectoryName($checked) -ne $Directory) {
                throw 'Invalid staging location.'
            }

            # Validate the complete tree before changing any attributes.
            # Reject redirected items and hard-linked files.
            $files = @(Get-PreparationFiles $checked -RejectHardLinks)

            foreach ($file in $files) {
                $attributes = [IO.File]::GetAttributes($file.FullName)

                if ($attributes -band [IO.FileAttributes]::ReadOnly) {
                    [IO.File]::SetAttributes(
                        $file.FullName,
                        ($attributes -band (-bnot [IO.FileAttributes]::ReadOnly))
                    )
                }
            }

            [IO.Directory]::Delete($checked, $true)
        } catch {
            Write-Warning (
                "Could not safely remove staging slot " +
                "'$($entry.FullName)': $($_.Exception.Message). " +
                "Leaving it for a later retry."
            )
        }
    }
}
