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
