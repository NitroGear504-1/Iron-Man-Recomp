# Shared paths for the PowerShell entry points. Dot-source from scripts/.
$workspace = Split-Path -Parent $PSScriptRoot
$localSettingsPath = Join-Path $workspace '.local/development.psd1'
$localSettings = if (Test-Path -LiteralPath $localSettingsPath) {
    Import-PowerShellDataFile -LiteralPath $localSettingsPath
} else { @{} }

function Get-LocalPath([string]$Name, [string]$Override, [string]$Default) {
    if ($Override) { return (Resolve-Path -LiteralPath $Override).ProviderPath }
    $path = if ($localSettings[$Name]) { $localSettings[$Name] } else { $Default }
    if (!$path) { return }
    [IO.Path]::GetFullPath($path, $workspace)
}

function Assert-PinnedSdk([string]$Source) {
    $pin = 'ab174322e988a4f461b5adf0ae8ded366b7a1af9'
    $head = git -C $Source rev-parse HEAD
    if ($LASTEXITCODE -or $head -ne $pin) {
        throw "Expected SDK commit $pin at '$Source'."
    }
    $dependencies = @(git -C $Source submodule status --recursive)
    if ($LASTEXITCODE -or $dependencies.Count -ne 16 -or ($dependencies -match '^[-+U]')) {
        throw 'Initialize and verify all 16 recursive SDK pins first.'
    }
}
