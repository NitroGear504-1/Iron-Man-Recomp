param(
 [string]$SdkSource,
 [string]$ControllerMappings,
 [ValidateRange(1,16)][int]$Jobs=8,
 [switch]$Clean,
 [string]$GameRoot,
 [string]$WorkRoot
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings:([bool]$WorkRoot)
$SdkSource = Get-LocalPath SdkSource $SdkSource 'external/rexglue'
$ControllerMappings = Get-LocalPath ControllerMappings $ControllerMappings
Assert-PinnedSdk $SdkSource
if (!(Test-Path -LiteralPath (Join-Path $SdkSource 'out/install/win-amd64/bin/rexglue.exe') -PathType Leaf)) {
    throw 'Run Setup.ps1 for the selected SDK before building.'
}
$buildRoot = if ($WorkRoot) { $WorkRoot } else { $workspace }
$guestDirectory = Join-Path $buildRoot 'generated/default'
if (!(Test-Path -LiteralPath (Join-Path $guestDirectory 'sources.cmake') -PathType Leaf)) {
    throw 'Run Generate.ps1 before building.'
}
if (!$WorkRoot) { . "$PSScriptRoot/Enter-Environment.ps1" }
. "$PSScriptRoot/Preparation-Sdk.ps1"
$compilerArgs = @(Get-IronManCompilerArgs)
$buildDirectory = Join-Path $buildRoot 'out/native-release'
if ($Clean -and (Test-Path -LiteralPath $buildDirectory)) {
    foreach ($directory in @((Split-Path -Parent $buildDirectory), $buildDirectory)) {
        if ((Get-Item -LiteralPath $directory).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Cannot clean through a redirected directory: $directory"
        }
    }
    # The build folder can also be played from, so it can hold saves and a game.
    foreach ($name in 'game', 'user', 'ps3-files', 'Suits') {
        $kept = Join-Path $buildDirectory "runtime/$name"
        if (Get-ChildItem -LiteralPath $kept -Recurse -File -ErrorAction SilentlyContinue |
            Where-Object Name -ne 'README.txt' | Select-Object -First 1) {
            throw "-Clean would delete your files in '$kept'. Move that folder away first."
        }
    }
    Remove-Item -LiteralPath $buildDirectory -Recurse -Force
}
Assert-IronManCompilerCache `
    -BuildDirectory $buildDirectory `
    -CompilerArgs $compilerArgs

$buildClock = [Diagnostics.Stopwatch]::StartNew()
function Write-BuildStep([string]$Name) {
    if ($WorkRoot) {
        Write-Output "[native] $Name = $([Math]::Round($buildClock.Elapsed.TotalSeconds,2)) s"
        $buildClock.Restart()
    }
}
& "$PSScriptRoot/Prepare-Runtime.ps1" -SdkSource $SdkSource -GameRoot $GameRoot -WorkRoot $WorkRoot
Write-BuildStep 'Prepare runtime sources'
Push-Location $workspace
try {
 if ($WorkRoot) {
    cmake -S $workspace -B $buildDirectory -G Ninja "-DSDK:PATH=$SdkSource" "-DGUEST_DIR:PATH=$guestDirectory" '-DCMAKE_BUILD_TYPE=Release' @compilerArgs
 } else {
    cmake --preset native-local @compilerArgs "-DSDK:PATH=$SdkSource" "-DGUEST_DIR:PATH=$guestDirectory"
 }
 if($LASTEXITCODE){throw 'Runtime configure failed. Use -Clean if switching SDKs or moving the workspace.'}
 Write-BuildStep 'Configure and generate'
 ninja -C $buildDirectory -j $Jobs IronMan
 if($LASTEXITCODE){throw 'Runtime build failed.'}
 Write-BuildStep 'Ninja compile and link'
 & "$PSScriptRoot/Stage-LocalRuntime.ps1" -SdkSource $SdkSource -ControllerMappings $ControllerMappings -WorkRoot $WorkRoot
 Write-BuildStep 'Verify and stage modules'
} finally { Pop-Location }
