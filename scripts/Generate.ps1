param(
    [Parameter(Mandatory)][string]$GameRoot,
    [Parameter(Mandatory)][string]$SdkInstall
)
$ErrorActionPreference = 'Stop'
$game = Join-Path $GameRoot 'Default.xex'
if (!(Test-Path -LiteralPath $game -PathType Leaf)) {
    throw 'Missing Default.xex. Supply your own locally extracted game directory with -GameRoot.'
}
$expected = '3E857D04568EFD02C4F7B1CA4AB42892932FED0C7EEACDD1C4BD59606AF1AAF6'
if ((Get-FileHash -LiteralPath $game).Hash -ne $expected) {
    throw 'Unsupported Default.xex revision. No output was generated.'
}
$tool = Join-Path $SdkInstall 'bin/rexglue.exe'
if (!(Test-Path -LiteralPath $tool -PathType Leaf)) {
    throw 'Missing ReXGlue code generator. Build the documented exact SDK pin first.'
}
$project = Join-Path (Split-Path -Parent $PSScriptRoot) '.'
# Keep the local manifest beside its reviewed counterpart so hook discovery and
# relative generated output paths remain unchanged. Never copy the game.
$manifest = Join-Path $project '.local/IronMan_manifest.toml'
$output = Join-Path $project 'generated/default'
if (Test-Path -LiteralPath $output) { throw 'Use a fresh checkout with no generated/default directory.' }
$root = (Resolve-Path -LiteralPath $GameRoot).Path.Replace('\','/')
if ($root -match '["\r\n]') { throw 'Unsupported game path characters.' }
$template = Get-Content -LiteralPath (Join-Path $project 'config/IronMan_manifest.toml') -Raw
$template = $template.Replace('../extracted_game', $root).Replace('["src"]', '["../src"]').Replace('"generated/default"', '"../generated/default"')
New-Item -ItemType Directory -Path (Split-Path -Parent $manifest) -Force | Out-Null
Set-Content -LiteralPath $manifest -Value $template -Encoding utf8
& $tool codegen $manifest
if ($LASTEXITCODE -ne 0) { throw "Local code generation failed (exit $LASTEXITCODE)." }
if (!(Test-Path -LiteralPath (Join-Path $output 'sources.cmake'))) { throw 'Generation did not produce sources.cmake.' }
if ((Get-FileHash -LiteralPath $game).Hash -ne $expected) { throw 'Original game executable changed unexpectedly.' }
