# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param(
    [string]$GameRoot,
    [string]$SdkInstall,
    [string]$SdkSource,
    [string]$WorkRoot
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings:([bool]$WorkRoot)
$managed = [bool]$WorkRoot
if (!$WorkRoot) { $WorkRoot = $workspace }
$GameRoot = Get-LocalPath GameRoot $GameRoot 'extracted_game'
$gameHash = Get-SupportedGuestHash $GameRoot
$SdkSource = Get-LocalPath SdkSource $SdkSource '.local/sdk'
Assert-PinnedSdk $SdkSource
$pinnedInstall = Join-Path $SdkSource 'out/install/win-amd64'
if ($SdkInstall) {
    $SdkInstall = (Resolve-Path -LiteralPath $SdkInstall).ProviderPath
} else {
    $SdkInstall = $pinnedInstall
}
$tool = Join-Path $SdkInstall 'bin/rexglue.exe'
if (!(Test-Path -LiteralPath $tool -PathType Leaf)) {
    throw 'Missing ReXGlue code generator. Build the documented exact SDK pin first.'
}
$toolHash = (Get-FileHash -LiteralPath $tool).Hash
if ($toolHash -ne (Get-FileHash -LiteralPath (Join-Path $pinnedInstall 'bin/rexglue.exe')).Hash) {
    throw 'The selected code generator does not match the pinned SDK install.'
}
if ($managed) {
    # The generator writes beside its executable. Run a disposable copy so
    # installed SDK files and logs are never touched by title generation.
    $codegen = Join-Path $WorkRoot '.local/codegen'
    [void][IO.Directory]::CreateDirectory($codegen)
    Get-ChildItem -LiteralPath (Split-Path -Parent $tool) -File | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $codegen
    }
    $tool = Join-Path $codegen 'rexglue.exe'
}
# The modernized SDK prints its licence notice under the version line, so the
# revision is the first line only.
$toolVersion = @(& $tool --version)
$toolVersion = if ($toolVersion.Count) { $toolVersion[0] } else { '' }
if ($LASTEXITCODE -or $toolVersion -notmatch "\.g$($guestSdkPin.Substring(0,8))$") {
    throw 'The installed code generator does not report the pinned SDK revision.'
}
$manifest = Join-Path $WorkRoot '.local/IronMan_manifest.toml'
$output = Join-Path $WorkRoot 'generated/default'
if (Test-Path -LiteralPath $output) { throw 'Move generated/default aside before regenerating to avoid stale guest units.' }
$root = (Resolve-Path -LiteralPath $GameRoot).Path.Replace('\','/')
if ($root -match '["\r\n]') { throw 'Unsupported game path characters.' }
$templatePath = Join-Path $workspace 'config/IronMan_manifest.toml'
$templateHash = (Get-FileHash -LiteralPath $templatePath).Hash
$template = Get-Content -LiteralPath $templatePath -Raw
$hookSources = if ($WorkRoot -eq $workspace) { '../src' } else { "$($workspace.Replace('\','/'))/src" }
$template = $template.Replace('../extracted_game', $root).Replace('["src"]', ('["' + $hookSources + '"]')).Replace('"generated/default"', '"../generated/default"')
New-Item -ItemType Directory -Path (Split-Path -Parent $manifest) -Force | Out-Null
Set-Content -LiteralPath $manifest -Value $template -Encoding utf8
& $tool codegen $manifest
if ($LASTEXITCODE -ne 0) { throw "Local code generation failed (exit $LASTEXITCODE)." }
if (!(Test-Path -LiteralPath (Join-Path $output 'sources.cmake'))) { throw 'Generation did not produce sources.cmake.' }
if ((Get-SupportedGuestHash $GameRoot) -ne $gameHash -or
    (Get-FileHash -LiteralPath $tool).Hash -ne $toolHash -or
    (Get-FileHash -LiteralPath $templatePath).Hash -ne $templateHash) {
    throw 'Game, manifest or code generator changed during generation.'
}
[IO.File]::WriteAllText((Join-Path $output 'ironman-input.json'), (Get-GuestOutputIdentity $output $gameHash $toolHash))
