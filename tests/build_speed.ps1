# SPDX-License-Identifier: GPL-3.0-only
#Requires -Version 7.4
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
foreach ($script in 'Get-Sdk.ps1','Build.ps1','Generate.ps1','Local-Environment.ps1','Preparation-Identity.ps1','Play.ps1') {
    $tokens = $errors = $null
    $ast = [System.Management.Automation.Language.Parser]::ParseFile(
        (Join-Path $root "scripts/$script"), [ref]$tokens, [ref]$errors)
    if ($errors.Count) { throw ($errors -join [Environment]::NewLine) }
}
# Test the exact function from Play without running preparation or changing data.
$fn = $ast.Find({
    param($node)
    $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
        $node.Name -eq 'Get-PreparationJobCount'
}, $false)
if (!$fn) { throw 'Missing preparation job policy.' }
. ([scriptblock]::Create($fn.Extent.Text))
foreach ($case in @(
    @{ Threads = 8;  Bytes = 16GB; Jobs = 0; Expected = 7 }
    @{ Threads = 2;  Bytes = 16GB; Jobs = 0; Expected = 2 }
    @{ Threads = 16; Bytes = 8GB;  Jobs = 0; Expected = 3 }
    @{ Threads = 32; Bytes = 96GB; Jobs = 0; Expected = 16 }
    @{ Threads = 8;  Bytes = 0;    Jobs = 0; Expected = 4 }
    @{ Threads = 8;  Bytes = 16GB; Jobs = 3; Expected = 3 }
    @{ Threads = 1;  Bytes = 2GB;  Jobs = 0; Expected = 1 }
)) {
    $result = Get-PreparationJobCount $case.Jobs $case.Threads $case.Bytes
    if ($result -ne $case.Expected) { throw "Expected $($case.Expected) jobs, got $result." }
}
'PASS: preparation syntax and job limits'

. "$root/scripts/Local-Environment.ps1" -IgnoreLocalSettings
. "$root/scripts/Preparation-Identity.ps1"
Assert-GeneratorRevision '0.16.1.1-dev.gf27e3ff9' 0
Assert-GeneratorRevision "0.16.1.1-dev.g$guestSdkPin" 0
foreach ($bad in @('0.13.0.6-dev.g64cf64ec','0.16.1.1-dev.g64cf64ec','0.16.1.1-dev.gf27e3f','')) {
    $rejected = $false
    try { Assert-GeneratorRevision $bad 0 } catch { $rejected = $true }
    if (!$rejected) { throw "Invalid generator accepted '$bad'." }
}
$rejected = $false
try { Assert-GeneratorRevision '0.16.1.1-dev.gf27e3ff9' 1 } catch { $rejected = $true }
if (!$rejected) { throw 'Generator exit code ignored.' }
'PASS: pinned generator and stale 0.13 install'

$fixture = [IO.Directory]::CreateTempSubdirectory('ironman-copy-')
try {
    foreach ($size in @(0, 17, (4MB + 131))) {
        $source = Join-Path $fixture.FullName "source-$size"
        $dest = Join-Path $fixture.FullName "copy-$size"
        $bytes = [byte[]]::new($size)
        [Random]::new(42).NextBytes($bytes)
        [IO.File]::WriteAllBytes($source, $bytes)
        $digest = Copy-GameFileAndHash $source $dest $size
        if ($digest -cne (Get-PreparationFileHash $source) -or $digest -cne (Get-PreparationFileHash $dest)) {
            throw "Streaming copy mismatch for $size bytes."
        }
        $rejected = $false
        try { Copy-GameFileAndHash $source $dest $size } catch { $rejected = $true }
        if (!$rejected) { throw 'Existing file overwritten.' }
    }
    $rejected = $false
    try { Copy-GameFileAndHash $source "$dest-wrong-size" 1 } catch { $rejected = $true }
    if (!$rejected) { throw 'Changed source length accepted.' }
} finally {
    $fixture.Delete($true)
}
'PASS: first import copies and hashes the same bytes'

# Exercise both import paths using tiny files and no game or SDK.
& {
    function Write-PreparationTiming([string]$Step) {}
    function Assert-FreeSpace([long]$Bytes, [string]$Phase) {
        if ($Bytes -ne (4GB + 7)) { throw "Wrong space reservation $Bytes." }
    }
    function Get-PreparationPath([string]$Path, [switch]$File) { $Path }
    function Get-PreparationFiles([string]$Directory) { Get-ChildItem -LiteralPath $Directory -Recurse -File }
    function Get-SupportedGuestHash([string]$GameRoot) { Get-PreparationFileHash (Join-Path $GameRoot 'Default.xex') }
    $tempDir = [IO.Directory]::CreateTempSubdirectory('ironman-import-')
    try {
        $gameRoot = Join-Path $tempDir.FullName 'input'
        $stage = Join-Path $tempDir.FullName 'stage'
        $gameCache = Join-Path $tempDir.FullName 'cache'
        foreach ($dir in $gameRoot, $stage, $gameCache) { [void][IO.Directory]::CreateDirectory($dir) }
        $expected = [ordered]@{ 'Default.xex' = 3; 'image.pkg' = 4 }
        [IO.File]::WriteAllText((Join-Path $gameRoot 'Default.xex'), 'abc')
        [IO.File]::WriteAllText((Join-Path $gameRoot 'image.pkg'), 'data')
        $cold = Find-OrImportGame $expected
        $warm = Find-OrImportGame $expected
        if (!$cold.Slot -or $cold.Slot -cne $warm.Slot -or $cold.Digest -cne $warm.Digest) {
            throw 'Verified import was not reused.'
        }
        [IO.File]::WriteAllText((Join-Path $gameRoot 'image.pkg'), 'edit')
        $changed = Find-OrImportGame $expected
        if (!$changed.Slot -or $changed.Digest -ceq $cold.Digest) { throw 'Same-size edit missed.' }
        [IO.File]::WriteAllText((Join-Path $gameCache "$($changed.Slot)/image.pkg"), 'oops')
        $repair = Find-OrImportGame $expected
        if ($repair.Slot -ceq $changed.Slot -or $repair.Digest -cne $changed.Digest) {
            throw 'Damaged snapshot was not repaired.'
        }
        # Run the isolated importer with the same fixture helpers as
        # above. Exercise both the worker boundary and receipt selection.
        $helpers = Join-Path $tempDir.FullName 'helpers'
        [void][IO.Directory]::CreateDirectory($helpers)
        Copy-Item -LiteralPath (Join-Path $root 'scripts/Preparation-Identity.ps1') -Destination $helpers
        @'
param([switch]$IgnoreLocalSettings)
function Get-SupportedGuestHash([string]$GameRoot) { Get-PreparationFileHash (Join-Path $GameRoot 'Default.xex') }
'@ | Set-Content -LiteralPath (Join-Path $helpers 'Local-Environment.ps1')
        @'
function Get-PreparationPath([string]$Path, [switch]$File) { $Path }
function Get-PreparationFiles([string]$Directory) { Get-ChildItem -LiteralPath $Directory -Recurse -File }
'@ | Set-Content -LiteralPath (Join-Path $helpers 'Preparation-Paths.ps1')
        $worker = Start-GameImport $helpers $gameRoot $tempDir.FullName $stage $gameCache $expected
        try { $result = Complete-GameImport $worker }
        finally { Close-GameImport $worker }
        if ($result.Slot -cne $repair.Slot -or $result.Digest -cne $repair.Digest) {
            throw 'Worker failed to reuse the verified snapshot.'
        }
        $rootDir = $tempDir.FullName
        $empty = Join-Path $rootDir 'empty-cache'
        [void][IO.Directory]::CreateDirectory($empty)
        if (!(Test-ImportOverlap $null $true 4 $gameCache $rootDir 'fixture') -or
            (Test-ImportOverlap '' $true 3 $gameCache $rootDir 'fixture') -or
            (Test-ImportOverlap '' $false 6 $gameCache $rootDir 'fixture') -or
            (Test-ImportOverlap '0' $true 6 $gameCache $rootDir 'fixture') -or
            (Test-ImportOverlap 'invalid' $true 6 $gameCache $rootDir 'fixture') -or
            (Test-ImportOverlap '' $true 6 $empty $rootDir 'fixture') -or
            !(Test-ImportOverlap '1' $false 2 $empty $rootDir 'fixture')) {
            throw 'Unexpected launcher, job count, snapshot or override policy.'
        }
        $candidate = Join-Path $tempDir.FullName (('C' * 64) + '-0123456789ab')
        [void][IO.Directory]::CreateDirectory($candidate)
        Write-PreparationRecord (Join-Path $candidate 'receipt.json') @{ inputs = @{ source = 'fixture' } }
        if (!(Test-PossibleBuild $tempDir.FullName 'fixture') -or (Test-PossibleBuild $tempDir.FullName 'other')) {
            throw 'Potential runtime cache hit did not suppress speculation correctly.'
        }
        if ((Test-ImportOverlap '' $true 6 $gameCache $rootDir 'fixture') -or
            (Test-ImportOverlap '1' $true 6 $gameCache $rootDir 'fixture') -or
            !(Test-ImportOverlap '' $true 6 $gameCache $rootDir 'other')) {
            throw 'A possible cache hit must take priority over parallel verification.'
        }
        'PASS: automatic parallel verification and overrides'
        [IO.File]::WriteAllText((Join-Path $gameRoot 'image.pkg'), 'bad length')
        $worker = Start-GameImport $helpers $gameRoot $tempDir.FullName $stage $gameCache $expected
        $caught = $false
        try { $null = Complete-GameImport $worker } catch { $caught = $true }
        finally { Close-GameImport $worker }
        if (!$caught) { throw 'Worker accepted changed input size.' }
    } finally {
        $tempDir.Delete($true)
    }
}
'PASS: cold import, warm reuse, changed input and snapshot repair'
'PASS: background verification, cache selection and worker failure'
