param(
    [string]$GameRoot,
    [string]$SdkInstall,
    [string]$SdkSource
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/Local-Environment.ps1"
$GameRoot = Get-LocalPath GameRoot $GameRoot 'extracted_game'
$game = Join-Path $GameRoot 'Default.xex'
if (!(Test-Path -LiteralPath $game -PathType Leaf)) {
    throw 'Missing Default.xex. Supply your own locally extracted game directory with -GameRoot.'
}
$expected = '3E857D04568EFD02C4F7B1CA4AB42892932FED0C7EEACDD1C4BD59606AF1AAF6'
if ((Get-FileHash -LiteralPath $game).Hash -ne $expected) {
    throw 'Unsupported Default.xex revision. No output was generated.'
}
if ($SdkInstall) {
    $SdkInstall = (Resolve-Path -LiteralPath $SdkInstall).ProviderPath
} else {
    $SdkSource = Get-LocalPath SdkSource $SdkSource '.local/sdk'
    Assert-PinnedSdk $SdkSource
    $SdkInstall = Join-Path $SdkSource 'out/install/win-amd64'
}
$tool = Join-Path $SdkInstall 'bin/rexglue.exe'
if (!(Test-Path -LiteralPath $tool -PathType Leaf)) {
    throw 'Missing ReXGlue code generator. Build the documented exact SDK pin first.'
}
$manifest = Join-Path $workspace '.local/IronMan_manifest.toml'
$output = Join-Path $workspace 'generated/default'
if (Test-Path -LiteralPath $output) { throw 'Move generated/default aside before regenerating to avoid stale guest units.' }
$root = (Resolve-Path -LiteralPath $GameRoot).Path.Replace('\','/')
if ($root -match '["\r\n]') { throw 'Unsupported game path characters.' }
$template = Get-Content -LiteralPath (Join-Path $workspace 'config/IronMan_manifest.toml') -Raw
$template = $template.Replace('../extracted_game', $root).Replace('["src"]', '["../src"]').Replace('"generated/default"', '"../generated/default"')
New-Item -ItemType Directory -Path (Split-Path -Parent $manifest) -Force | Out-Null
Set-Content -LiteralPath $manifest -Value $template -Encoding utf8
& $tool codegen $manifest
if ($LASTEXITCODE -ne 0) { throw "Local code generation failed (exit $LASTEXITCODE)." }
if (!(Test-Path -LiteralPath (Join-Path $output 'sources.cmake'))) { throw 'Generation did not produce sources.cmake.' }
if ((Get-FileHash -LiteralPath $game).Hash -ne $expected) { throw 'Original game executable changed unexpectedly.' }
