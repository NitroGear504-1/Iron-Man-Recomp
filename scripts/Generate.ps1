# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param(
    [string]$GameRoot,
    [string]$SdkInstall,
    [string]$SdkSource
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/Local-Environment.ps1"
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
# The modernized SDK prints its licence notice under the version line, so the
# revision is the first line only.
$toolVersion = @(& $tool --version)
$toolVersion = if ($toolVersion.Count) { $toolVersion[0] } else { '' }
if ($LASTEXITCODE -or $toolVersion -notmatch "\.g$($guestSdkPin.Substring(0,8))$") {
    throw 'The installed code generator does not report the pinned SDK revision.'
}
$manifest = Join-Path $workspace '.local/IronMan_manifest.toml'
$output = Join-Path $workspace 'generated/default'
if (Test-Path -LiteralPath $output) { throw 'Move generated/default aside before regenerating to avoid stale guest units.' }
$root = (Resolve-Path -LiteralPath $GameRoot).Path.Replace('\','/')
if ($root -match '["\r\n]') { throw 'Unsupported game path characters.' }
$templatePath = Join-Path $workspace 'config/IronMan_manifest.toml'
$templateHash = (Get-FileHash -LiteralPath $templatePath).Hash
$template = Get-Content -LiteralPath $templatePath -Raw
$template = $template.Replace('../extracted_game', $root).Replace('["src"]', '["../src"]').Replace('"generated/default"', '"../generated/default"')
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
