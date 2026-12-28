# Dot-source to configure the current PowerShell process for ReXGlue.
param([switch]$NativeOnly)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/Preparation-Sdk.ps1"

$taskOriginalLlvm = @(
    Get-Command clang.exe, clang++.exe -All `
        -CommandType Application -ErrorAction SilentlyContinue |
        ForEach-Object { Split-Path -Parent $_.Source }
)
$taskVswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $taskVswhere)) { throw 'Visual Studio Installer vswhere.exe was not found.' }
$taskVsRoot = & $taskVswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$taskVsRoot) { throw 'Visual Studio x64 C++ tools were not found.' }
& (Join-Path $taskVsRoot 'Common7\Tools\Launch-VsDevShell.ps1') -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
$taskBundledLlvm = Join-Path $taskVsRoot 'VC\Tools\Llvm\x64\bin'

# Prefer the CMake and Ninja that ship with Visual Studio over any older copy
# another tool (Strawberry Perl, devkitPro, ...) put earlier on PATH.
foreach ($taskTool in 'CMake\bin', 'Ninja') {
    $taskToolDirectory = Join-Path $taskVsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\$taskTool"
    if (Test-Path -LiteralPath $taskToolDirectory -PathType Container) {
        $env:PATH = "$taskToolDirectory;$env:PATH"
    }
}

$taskCurrentLlvm = @(
    Get-Command clang.exe, clang++.exe -All `
        -CommandType Application -ErrorAction SilentlyContinue |
        ForEach-Object { Split-Path -Parent $_.Source }
)

$taskLlvm = Select-IronManLlvm `
    -Bundled $taskBundledLlvm `
    -PathCandidates ($taskOriginalLlvm + $taskCurrentLlvm) `
    -Override $env:IRONMAN_LLVM_BIN

$taskClangBin = $taskLlvm.Directory
$env:PATH = "$taskClangBin;$env:PATH"

Write-Output "LLVM version: $($taskLlvm.Version)"
Write-Output "LLVM directory: $taskClangBin"
if ($NativeOnly) { return }

# The pinned SDK compiles against its own Vulkan-Headers and
# VulkanMemoryAllocator submodules and loads Vulkan at run time, so a LunarG
# SDK is used when one is installed but is not needed to build on Windows.
try {
    $taskVulkanRoot = Select-IronManVulkanSdk `
        -UserSdk    ([Environment]::GetEnvironmentVariable('VULKAN_SDK', 'User')) `
        -MachineSdk ([Environment]::GetEnvironmentVariable('VULKAN_SDK', 'Machine')) `
        -ProcessSdk $env:VULKAN_SDK
} catch {
    Write-Output 'No complete Vulkan SDK found; continuing with the headers bundled in the pinned SDK.'
    return
}

$env:VULKAN_SDK = $taskVulkanRoot
$env:PATH = "$taskClangBin;$(Join-Path $taskVulkanRoot 'Bin');$env:PATH"
Write-Output "VULKAN_SDK=$env:VULKAN_SDK"
