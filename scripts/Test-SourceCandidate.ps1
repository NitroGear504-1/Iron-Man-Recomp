# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$m=Get-Content -LiteralPath (Join-Path $root 'EXPORT-MANIFEST.json') -Raw | ConvertFrom-Json
$expected=@($m.files.path)+@($m.newFiles)
if (@($expected | Sort-Object -Unique).Count -ne $expected.Count) { throw 'Duplicate allowlist entries.' }
$actual=@(git -C $root ls-files)
if ($LASTEXITCODE) { throw 'Cannot read staged inventory.' }
if (@(git -C $root ls-files --stage | Where-Object { $_ -notmatch '^100(644|755) [0-9a-f]+ 0\s' }).Count) {
    throw 'Expected only regular files in the source candidate.'
}
git -C $root diff --quiet --
if ($LASTEXITCODE) { throw 'Stage the reviewed source files before running the policy check.' }
if (@(Compare-Object ($expected | Sort-Object) ($actual | Sort-Object)).Count) {
    throw 'Git index does not match the explicit allowlist.'
}
# No binary asset exception is in force: the manifest must record no approved
# binary asset, and every published file must be text. Every binary, raster or
# archive path stays forbidden.
$binaryRecords=@($m.binaryAssets)
if ($binaryRecords.Count -ne 0) { throw 'Expected no approved binary asset record.' }
$rules=@(
  'gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{30,}|AKIA[A-Z0-9]{16}|-----BEGIN [A-Z ]*PRIVATE KEY-----',
  '(password|client_secret|api_key|access_token)\s*[:=]\s*["''][A-Za-z0-9+/=_.-]{12,}',
  '[a-z]:[/\\](users|games|workspace|documents)[/\\]',
  '[a-z0-9._%+-]+@[a-z0-9.-]+\.[a-z]{2,}'
)
# Runtime scan uses constructed patterns; this file contains the patterns
# themselves, so scan every other allowlisted file by contents.
#
# Disclosed exemption: the upstream BSD-3-Clause notice in
# THIRD-PARTY-NOTICES.md reproduces the upstream copyright notice verbatim,
# including the copyright holder's e-mail address. That single literal is an
# upstream notice element, not a leak, so it is removed from the text of that
# one file before the scan. Every other pattern, every other file and every
# other e-mail address in that file are scanned unchanged.
$upstreamNoticeFile='THIRD-PARTY-NOTICES.md'
$upstreamNoticeAddress='tomc@tctechstuff.com'
$hits=0
foreach ($p in $actual) {
    if ($p -match '(^|/)\.\.?(/|$)|\.(xex|iso|pkg|obj|dll|exe|pdb|png|log|csv|zip|7z|rar|bin)$|(^|/)(\.local|generated|extracted_game|captures|out)(/|$)|^runtime/') {
        throw 'Forbidden payload path in the allowlist.'
    }
    $file=Join-Path $root $p
    $bytes=[IO.File]::ReadAllBytes($file)
    if ($bytes -contains 0) { throw 'Binary content in allowlist.' }
    $text=[Text.Encoding]::UTF8.GetString($bytes)
    if ($p -eq $upstreamNoticeFile) { $text=$text.Replace($upstreamNoticeAddress,'') }
    if ($p -ne 'scripts/Test-SourceCandidate.ps1' -and $text -match ($rules -join '|')) {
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
$textCount=@($actual).Count
"Verified $textCount allowlisted text files and no binary asset; zero redacted policy matches."
