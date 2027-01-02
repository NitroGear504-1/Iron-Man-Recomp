# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504

function Get-IdentityHash($Value) {
    $json = ConvertTo-Json -InputObject $Value -Depth 20 -Compress
    [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($json)))
}

function Get-PreparationFileHash([string]$Path) {
    $stream = [IO.FileStream]::new($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read,
        1MB, [IO.FileOptions]::SequentialScan)
    try { [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream)) }
    finally { $stream.Dispose() }
}

function Get-FileInventory([string]$Directory, [string[]]$Skip = @()) {
    Get-PreparationFiles $Directory $Skip | Sort-Object FullName -CaseSensitive | ForEach-Object {
        [ordered]@{
            path   = [IO.Path]::GetRelativePath($Directory, $_.FullName).Replace('\','/')
            size   = $_.Length
            sha256 = Get-PreparationFileHash $_.FullName
        }
    }
}

function Get-ReleaseIdentity([string]$Install) {
    $files = foreach ($directory in 'src', 'renderer', 'scripts', 'config') {
        $root = Get-PreparationPath (Join-Path $Install $directory)
        foreach ($file in Get-FileInventory $root) {
            $file.path = "$directory/$($file.path)"
            $file
        }
    }
    foreach ($name in 'CMakeLists.txt', 'IronManRecomp.cmd', 'recomplauncher.json') {
        $file = Get-Item -LiteralPath (Get-PreparationPath (Join-Path $Install $name) -File)
        $files += [ordered]@{ path = $name; size = $file.Length; sha256 = (Get-FileHash -LiteralPath $file.FullName).Hash }
    }
    Get-IdentityHash @($files)
}

function Get-GameFiles([string]$Directory, $Expected, [switch]$Hash, [switch]$Snapshot) {
    $xex = Get-SupportedGuestHash (Split-Path -Parent (Get-PreparationPath (Join-Path $Directory 'Default.xex') -File))
    if ($Snapshot -and @(Get-PreparationFiles $Directory).Count -ne $Expected.Count) {
        throw 'The player-local game snapshot has an unexpected file count.'
    }
    foreach ($name in $Expected.Keys) {
        $path = Get-PreparationPath (Join-Path $Directory $name) -File
        $file = Get-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
        if (!$file -or $file.PSIsContainer -or $file.Length -ne $Expected[$name]) {
            throw "Missing or incorrect size: $name. Select a complete, unmodified extraction of the supported revision."
        }
        if ($Hash) {
            $digest = if ($name -eq 'Default.xex') { $xex } else { Get-PreparationFileHash $path }
            [ordered]@{ path = $name; size = $file.Length; sha256 = $digest }
        }
    }
}

function Get-RuntimeHashes([string]$Directory) {
    foreach ($name in 'IronMan.exe', 'ironman_native_backend.dll', 'rexgpu-xenos-null.dll') {
        if (!(Test-Path -LiteralPath (Join-Path $Directory $name) -PathType Leaf)) {
            throw "Missing runtime file $name."
        }
    }
    Get-FileInventory $Directory
}

function Read-PreparedRuntime([string]$Directory, [string]$Key) {
    $receipt = Get-PreparationPath (Join-Path $Directory 'receipt.json') -File
    $record = Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json -AsHashtable
    if ($record.schema -ne 2 -or $record.key -cne $Key -or
        (Get-IdentityHash $record.inputs) -cne $Key -or
        $record.inputs.game -cnotmatch '^[A-F0-9]{64}$' -or
        $record.guestReceipt -cnotmatch '^[A-F0-9]{64}$' -or
        $record.gameSnapshot -cnotmatch ('^' + $record.inputs.game + '-[0-9a-f]{12}$') -or
        (Get-IdentityHash $record.files) -cne (Get-IdentityHash @(Get-RuntimeHashes (Get-PreparationPath (Join-Path $Directory 'runtime'))))) {
        throw 'The prepared runtime is incomplete or has changed. Run preparation again.'
    }
    $record
}

function Write-PreparationRecord([string]$Path, $Value) {
    # The temporary file is on the same volume. No partially serialized
    # record is ever visible at the stable name, even after a hard stop.
    $temporary = "$Path.$([guid]::NewGuid().ToString('N')).tmp"
    [IO.File]::WriteAllText($temporary, (ConvertTo-Json -InputObject $Value -Depth 20))
    [IO.File]::Move($temporary, $Path, $true)
}

# On first import, hash the same bytes being copied. The staged files are
# independently read back and verified before the snapshot is published.
function Copy-GameFileAndHash([string]$Source, [string]$Destination, [long]$Size) {
    $reader = $writer = $hash = $sink = $null
    try {
        $reader = [IO.FileStream]::new($Source, [IO.FileMode]::Open, [IO.FileAccess]::Read,
            [IO.FileShare]::Read, 1MB, [IO.FileOptions]::SequentialScan)
        if ($reader.Length -ne $Size) { throw "Changed input size for '$Source'." }
        $writer = [IO.FileStream]::new($Destination, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write,
            [IO.FileShare]::None, 1MB, [IO.FileOptions]::SequentialScan)
        $hash = [Security.Cryptography.SHA256]::Create()
        $sink = [Security.Cryptography.CryptoStream]::new($writer, $hash,
            [Security.Cryptography.CryptoStreamMode]::Write, $true)
        $reader.CopyTo($sink, 4MB)
        $sink.FlushFinalBlock()
        if ($writer.Length -ne $Size) { throw "Short copy for '$Source'." }
        [Convert]::ToHexString($hash.Hash)
    } finally {
        try { if ($sink) { $sink.Dispose() } }
        finally {
            if ($hash) { $hash.Dispose() }
            try { if ($writer) { $writer.Dispose() } }
            finally { if ($reader) { $reader.Dispose() } }
        }
    }
}

function New-PreparationSlot([string]$Key) {
    "$Key-$([guid]::NewGuid().ToString('N').Substring(0,12))"
}

function Get-PreparationSlots([string]$Directory, [string]$Key) {
    Get-ChildItem -LiteralPath $Directory -Directory -Force |
        Where-Object Name -cmatch ('^' + $Key + '-[0-9a-f]{12}$')
}

function Test-GameSnapshotPresent([string]$Directory) {
    $existing = Get-ChildItem -LiteralPath $Directory -Directory -Force |
        Where-Object Name -cmatch '^[A-F0-9]{64}-[0-9a-f]{12}$' | Select-Object -First 1
    return $null -ne $existing
}

# A slot name only affects scheduling. Find-OrImportGame still checks the bytes.
function Test-ImportOverlap([string]$Mode, [bool]$Launcher, [int]$Jobs,
                            [string]$Cache, [string]$BuildDirectory, [string]$SourceDigest) {
    if ($Mode -ne '1') {
        if ($Mode -or !$Launcher -or $Jobs -lt 4) { return $false }
        if (!(Test-GameSnapshotPresent $Cache)) { return $false }
    }
    return !(Test-PossibleBuild $BuildDirectory $SourceDigest)
}

function Find-OrImportGame($Expected) {
    # With existing snapshots, keep the full source and cache checks. A
    # metadata-only match could miss edits to same-size package files.
    $existing = Test-GameSnapshotPresent $gameCache
    $key = $null
    if ($existing) {
        Write-Host 'progress 0.22 Hashing the game input'
        try { $key = Get-IdentityHash @(Get-GameFiles $GameRoot $Expected -Hash) }
        catch { throw "wrong-input game $($_.Exception.Message)" }
        Write-PreparationTiming 'Game hashing'
        foreach ($candidate in Get-PreparationSlots $gameCache $key) {
            $path = Get-PreparationPath $candidate.FullName
            try {
                if ((Get-IdentityHash @(Get-GameFiles $path $Expected -Hash -Snapshot)) -ceq $key) {
                    Write-Host 'progress 0.34 Reusing verified game snapshot'
                    return @{ Slot = $candidate.Name; Digest = $key }
                }
            } catch {
                Write-Host "Ignoring incomplete player-local game snapshot '$($candidate.Name)'."
            }
        }
    }
    Assert-FreeSpace ((($Expected.Values | Measure-Object -Sum).Sum) + 4GB) 'game import and runtime build'
    Write-Host 'progress 0.25 Importing player-local game data'
    $copy = Join-Path $stage 'game'
    $count = 0
    $inventory = foreach ($name in $Expected.Keys) {
        $sourceFile = Get-PreparationPath (Join-Path $GameRoot $name) -File
        $target = Get-PreparationPath (Join-Path $copy $name) -File
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent $target))
        if ($existing) {
            [IO.File]::Copy($sourceFile, $target)
        } else {
            $digest = Copy-GameFileAndHash $sourceFile $target $Expected[$name]
            [ordered]@{ path = $name; size = [long]$Expected[$name]; sha256 = $digest }
        }
        if ((++$count % 25) -eq 0) {
            Write-Host "progress 0.25 Importing player-local game data ($count/$($Expected.Count) files)"
        }
    }
    if (!$existing) { $key = Get-IdentityHash @($inventory) }
    Write-PreparationTiming 'Game copy and input digest'
    Write-Host 'progress 0.34 Verifying the player-local copy'
    if ((Get-IdentityHash @(Get-GameFiles $copy $Expected -Hash -Snapshot)) -cne $key) {
        throw 'The copied extraction does not match the verified input. Close programs modifying it and retry.'
    }
    $slot = New-PreparationSlot $key
    [IO.Directory]::Move($copy, (Join-Path $gameCache $slot))
    @{ Slot = $slot; Digest = $key }
}

function Assert-FreeSpace([long]$Bytes, [string]$Phase) {
    $drive = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($data))
    if ($drive.AvailableFreeSpace -lt $Bytes) {
        throw "Free at least $([math]::Ceiling($Bytes / 1GB)) GiB on $($drive.Name) for $Phase and retry."
    }
}

# A receipt can veto speculative compilation. Only Read-PreparedRuntime
# can authorize a cache hit after all inputs have been verified.
function Test-PossibleBuild([string]$Directory, [string]$SourceDigest) {
    foreach ($slot in Get-ChildItem -LiteralPath $Directory -Directory -Force) {
        if ($slot.Name -cnotmatch '^[A-F0-9]{64}-[0-9a-f]{12}$') { continue }
        try {
            $path = Get-PreparationPath (Join-Path $slot.FullName 'receipt.json') -File
            $receipt = Get-Content -LiteralPath $path -Raw -ErrorAction Stop | ConvertFrom-Json -ErrorAction Stop
            if ($receipt.inputs.source -ceq $SourceDigest) { return $true }
        } catch { return $true }
    }
    return $false
}

# A private PowerShell runspace executes the same import, verification and
# repair code as sequential setup. It never writes the runtime or marker.
function Start-GameImport([string]$Scripts, [string]$GameRoot, [string]$Data, [string]$Stage,
                          [string]$GameCache, $Expected) {
    $work = {
        param($scripts, $gameRoot, $data, $stage, $gameCache, $expected)
        $ErrorActionPreference = 'Stop'
        . "$scripts/Local-Environment.ps1" -IgnoreLocalSettings
        . "$scripts/Preparation-Paths.ps1"
        . "$scripts/Preparation-Identity.ps1"
        $watch = [Diagnostics.Stopwatch]::StartNew()
        $phase = [Diagnostics.Stopwatch]::StartNew()
        function Write-PreparationTiming([string]$Step) {
            Write-Host "[worker] $Step = $([Math]::Round($phase.Elapsed.TotalSeconds,2)) s"
            $phase.Restart()
        }
        $verified = Find-OrImportGame $expected
        Write-PreparationTiming 'Game snapshot verification'
        $verified.Seconds = [Math]::Round($watch.Elapsed.TotalSeconds,2)
        $verified
    }
    $engine = [PowerShell]::Create()
    try {
        $null = $engine.AddScript($work.ToString()).AddArgument($Scripts).AddArgument($GameRoot).AddArgument($Data)
        $null = $engine.AddArgument($Stage).AddArgument($GameCache).AddArgument($Expected)
        $handle = $engine.BeginInvoke()
        @{ Engine = $engine; Handle = $handle }
    } catch {
        $engine.Dispose()
        throw
    }
}

function Complete-GameImport($Worker) {
    try {
        $items = @($Worker.Engine.EndInvoke($Worker.Handle))
    } catch {
        throw "Game import failed. $($_.Exception.GetBaseException().Message)"
    }
    if ($Worker.Engine.HadErrors -or $items.Count -ne 1 -or
        $items[0].Digest -cnotmatch '^[A-F0-9]{64}$' -or
        $items[0].Slot -cnotmatch ('^' + $items[0].Digest + '-[0-9a-f]{12}$')) {
        throw 'The verification worker returned an invalid game snapshot.'
    }
    $items[0]
}

function Close-GameImport($Worker) {
    if (!$Worker) { return }
    try {
        if (!$Worker.Handle.IsCompleted) { $Worker.Engine.Stop() }
    } finally {
        $Worker.Engine.Dispose()
    }
}
