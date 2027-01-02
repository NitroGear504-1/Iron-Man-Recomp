# Shared paths for the PowerShell entry points. Dot-source from scripts/.
param([switch]$IgnoreLocalSettings)
$workspace = Split-Path -Parent $PSScriptRoot
$localSettingsPath = Join-Path $workspace '.local/development.psd1'
$localSettings = if (!$IgnoreLocalSettings -and (Test-Path -LiteralPath $localSettingsPath)) {
    Import-PowerShellDataFile -LiteralPath $localSettingsPath
} else { @{} }

function Get-LocalPath([string]$Name, [string]$Override, [string]$Default) {
    if ($Override) { return (Resolve-Path -LiteralPath $Override).ProviderPath }
    $path = if ($localSettings[$Name]) { $localSettings[$Name] } else { $Default }
    if (!$path) { return }
    [IO.Path]::GetFullPath($path, $workspace)
}

# ReXGlue v0.16.1 with Iron Man input and GPU timing support.
$guestSdkPin = 'f27e3ff951d9df08d42bde6bab11c0b0845c989a'

# Exact recursive SDK dependencies.
$guestSdkSubmodules = [ordered]@{
    'thirdparty/FFmpeg' = '0604b464c7cb4ebc94940cf1f324a3b26b87717c'
    'thirdparty/Vulkan-Headers' = '9fbc2a782ee3f8a4db64e7d991e23da75e893f44'
    'thirdparty/VulkanMemoryAllocator' = '0f1a757da579831283413295cc7f3b47eb521c77'
    'thirdparty/catch2' = '88abf9bf325c798c33f54f6b9220ef885b267f4f'
    'thirdparty/cli11' = 'bfffd37e1f804ca4fae1caae106935791696b6a9'
    'thirdparty/excrypt' = '088094585aee1694cdeef9a9330d29d14aef9203'
    'thirdparty/glslang' = 'e1b562a8bed273a02f30b59b66a5d499793cede5'
    'thirdparty/imgui' = '6d910d5487d11ca567b61c7824b0c78c569d62f0'
    'thirdparty/inja' = '7d1b4600b68595085a949743331c2e5673f511ea'
    'thirdparty/libmspack' = '305907723a4e7ab2018e58040059ffb5e77db837'
    'thirdparty/sdl3' = '147a8ee32dbf9ac02f3794964490687b6bbda1bc'
    'thirdparty/simde' = '71fd833d9666141edcd1d3c109a80e228303d8d7'
    'thirdparty/simde/test/munit' = 'da8f73412998e4f1adf1100dc187533a51af77fd'
    'thirdparty/smol-v' = '6303e979b59153ee7007fd14e06d3fed8687b64c'
    'thirdparty/spdlog' = '79524ddd08a4ec981b7fea76afd08ee05f83755d'
    'thirdparty/tlsf' = 'deff9ab509341f264addbd3c8ada533678591905'
    'thirdparty/tomlplusplus' = '30172438cee64926dc41fdd9c11fb3ba5b2ba9de'
    'thirdparty/tracy' = '05cceee0df3b8d7c6fa87e9638af311dbabc63cb'
    'thirdparty/xxHash' = 'e626a72bc2321cd320e953a0ccf1584cad60f363'
    'thirdparty/zstd' = '916e8e70b33317d469a41ee837e47317807815c8'
}

function Assert-PinnedSdk([string]$Source) {
    $pin = $guestSdkPin
    $head = git -c core.longpaths=true -C $Source rev-parse HEAD
    if ($LASTEXITCODE -or $head -ne $pin) {
        throw "Expected SDK commit $pin at '$Source'."
    }
    $dependencies = @(git -c core.longpaths=true -C $Source submodule status --recursive)
    if ($LASTEXITCODE -or $dependencies.Count -ne $guestSdkSubmodules.Count -or ($dependencies -match '^[-+U]')) {
        throw "Initialize and verify all $($guestSdkSubmodules.Count) recursive SDK pins first."
    }
    # Every recursive submodule must be present at its recorded commit, not
    # merely present and in sync with an arbitrary tree.
    $seen = @{}
    foreach ($entry in $dependencies) {
        if ($entry -notmatch '^ (?<sha>[0-9a-f]{40}) (?<path>\S+)(?: \([^\r\n]*\))?$') {
            throw "Unreadable SDK submodule status: $entry"
        }
        $path = $Matches['path']
        $sha = $Matches['sha']
        if (!$guestSdkSubmodules.Contains($path)) {
            throw "Unexpected SDK submodule: $path"
        }
        if ($guestSdkSubmodules[$path] -ne $sha) {
            throw "SDK submodule $path is at $sha, expected $($guestSdkSubmodules[$path])."
        }
        $seen[$path] = $true
    }
    foreach ($path in $guestSdkSubmodules.Keys) {
        if (!$seen.ContainsKey($path)) {
            throw "Missing SDK submodule: $path"
        }
    }
}

function Get-SupportedGuestHash([string]$GameRoot) {
    $game = Join-Path $GameRoot 'Default.xex'
    if (!(Test-Path -LiteralPath $game -PathType Leaf)) {
        throw 'Missing Default.xex. Supply your own locally extracted game directory with -GameRoot.'
    }
    $hash = (Get-FileHash -LiteralPath $game).Hash
    if ($hash -ne '3E857D04568EFD02C4F7B1CA4AB42892932FED0C7EEACDD1C4BD59606AF1AAF6') {
        throw 'Unsupported Default.xex revision.'
    }
    $hash
}

function Get-GuestOutputIdentity([string]$Output, [string]$GameHash, [string]$ToolHash) {
    # SDK codegen.stamp records inputs and output names, not output bytes.
    # Bind the selector's actual inputs to a successful local Generate run.
    $units = Get-ChildItem -LiteralPath $Output -File |
        Where-Object Extension -in '.cpp', '.h', '.cmake' | Sort-Object -Property Name -CaseSensitive |
        ForEach-Object { "$($_.Name) $((Get-FileHash -LiteralPath $_.FullName).Hash)" }
    [ordered]@{
        schema = 1
        game = $GameHash
        sdk = $guestSdkPin
        codegen = $ToolHash
        manifest = (Get-FileHash -LiteralPath (Join-Path $workspace 'config/IronMan_manifest.toml')).Hash
        units = @($units)
    } | ConvertTo-Json -Compress
}

function Assert-GuestOutputIdentity([string]$Output, [string]$GameRoot, [string]$SdkSource) {
    $gameHash = Get-SupportedGuestHash $GameRoot
    $receipt = Join-Path $Output 'ironman-input.json'
    if (!(Test-Path -LiteralPath $receipt -PathType Leaf)) {
        throw 'Missing local guest output identity. Move generated/default aside and run Generate.ps1 with the pinned SDK.'
    }
    $toolHash = (Get-FileHash -LiteralPath (Join-Path $SdkSource 'out/install/win-amd64/bin/rexglue.exe')).Hash
    if ([IO.File]::ReadAllText($receipt) -cne (Get-GuestOutputIdentity $Output $gameHash $toolHash)) {
        throw 'Generated guest inputs or outputs changed. Move generated/default aside and run Generate.ps1 again.'
    }
}

# A correct Git checkout can still have an older installed generator.
function Assert-GeneratorRevision([string]$Version, [int]$ExitCode) {
    $expected = '0.16.1.1-dev.g' + $guestSdkPin.Substring(0, 7)
    if ($ExitCode -ne 0 -or $Version -cnotmatch '^0\.16\.1\.1-dev\.g([0-9a-f]{7,40})$' -or
        !$guestSdkPin.StartsWith($Matches[1], [StringComparison]::Ordinal)) {
        throw "Expected ReXGlue $expected... for $guestSdkPin. Got '$Version' (exit $ExitCode). Rebuild the installed SDK with scripts/Setup.ps1 -SdkSource <checkout> or select a matching SDK."
    }
}

function Get-PinnedGeneratorVersion([string]$Tool) {
    $outputLines = @(& $Tool --version)
    $exitCode = $LASTEXITCODE
    # The version is followed by a licence notice.
    $first = if ($outputLines.Count) { [string]$outputLines[0] } else { '' }
    Assert-GeneratorRevision $first $exitCode
    $first
}
