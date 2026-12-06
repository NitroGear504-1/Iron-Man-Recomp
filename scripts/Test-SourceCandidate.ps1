$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$m=Get-Content -LiteralPath (Join-Path $root 'EXPORT-MANIFEST.json') -Raw | ConvertFrom-Json
$expected=@($m.files.path)+@($m.newFiles)
if (@($expected | Sort-Object -Unique).Count -ne $expected.Count) { throw 'Duplicate allowlist entries.' }
$actual=@(git -C $root ls-files)
if ($LASTEXITCODE) { throw 'Cannot read staged inventory.' }
if (@(Compare-Object ($expected | Sort-Object) ($actual | Sort-Object)).Count) {
    throw 'Git index does not match the explicit allowlist.'
}
$rules=@(
  'gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{30,}|AKIA[A-Z0-9]{16}|-----BEGIN [A-Z ]*PRIVATE KEY-----',
  '(password|client_secret|api_key|access_token)\s*[:=]\s*["''][A-Za-z0-9+/=_.-]{12,}',
  '[a-z]:[/\\](users|games|workspace|documents)[/\\]',
  '[a-z0-9._%+-]+@[a-z0-9.-]+\.[a-z]{2,}'
)
# Runtime scan uses constructed patterns; this file contains the patterns
# themselves, so scan every other allowlisted file by contents.
$hits=0
foreach ($p in $actual) {
    if ($p -match '(^|/)\.\.?(/|$)|\.(xex|iso|pkg|obj|dll|exe|pdb|png|log|csv)$|(^|/)(generated|extracted_game|captures)(/|$)') {
        throw 'Forbidden payload path in the allowlist.'
    }
    $file=Join-Path $root $p
    $bytes=[IO.File]::ReadAllBytes($file)
    if ($bytes -contains 0) { throw 'Binary content in allowlist.' }
    if ($p -ne 'scripts/Test-SourceCandidate.ps1' -and [Text.Encoding]::UTF8.GetString($bytes) -match ($rules -join '|')) {
        $hits++
    }
    $record=$m.files | Where-Object path -eq $p
    if ($record -and (git -C $root hash-object --path=$p $file) -ne $record.sourceBlob) {
        throw "Snapshot provenance mismatch: $p"
    }
}
if ($hits) { throw "Redacted scan flagged $hits file(s); review privately before committing." }
git -C $root diff --cached --check
if ($LASTEXITCODE) { throw 'Staged content check failed.' }
"Verified $($actual.Count) allowlisted text files; zero redacted policy matches."
