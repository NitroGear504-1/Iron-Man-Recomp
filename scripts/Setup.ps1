param([Parameter(Mandatory)][string]$SdkSource)
$ErrorActionPreference='Stop'
$sdk=(Resolve-Path -LiteralPath $SdkSource).Path
$pin='ab174322e988a4f461b5adf0ae8ded366b7a1af9'
if ((git -C $sdk rev-parse HEAD) -ne $pin) { throw 'Check out the exact SDK pin first.' }
$dependencies=@(git -C $sdk submodule status --recursive)
if ($LASTEXITCODE -or $dependencies.Count -ne 16 -or ($dependencies -match '^[-+U]')) {
    throw 'Initialize and verify all 16 recursive SDK pins first.'
}
. "$PSScriptRoot/Enter-Environment.ps1"
$env:REXGLUE_PRESET='win-amd64'
Push-Location $sdk
try {
    Import-Module ./scripts/PSReX/PSReX.psd1
    Invoke-ReXConfigure
    ninja -C out/build/win-amd64 -f build-Release.ninja install
    if ($LASTEXITCODE) { throw 'SDK install failed.' }
} finally { Pop-Location }
