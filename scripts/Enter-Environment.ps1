# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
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

$taskVulkanCandidates = @(
    [Environment]::GetEnvironmentVariable('VULKAN_SDK', 'User')
    [Environment]::GetEnvironmentVariable('VULKAN_SDK', 'Machine')
    $env:VULKAN_SDK
)
if (Test-Path -LiteralPath 'C:\VulkanSDK') {
    $taskVulkanCandidates += @(Get-ChildItem -LiteralPath 'C:\VulkanSDK' -Directory |
        Sort-Object Name -Descending | Select-Object -ExpandProperty FullName)
}
$taskVulkanRoot = $taskVulkanCandidates | Where-Object {
    $_ -and (Test-Path -LiteralPath (Join-Path $_ 'Include\vulkan\vulkan.h')) -and
    (Test-Path -LiteralPath (Join-Path $_ 'Lib\vulkan-1.lib')) -and
    (Test-Path -LiteralPath (Join-Path $_ 'Bin\glslc.exe'))
} | Select-Object -First 1
if (!$taskVulkanRoot) { throw 'A complete Vulkan SDK was not found. Finish installing it before building.' }
$env:VULKAN_SDK = $taskVulkanRoot
if (!(Test-Path -LiteralPath (Join-Path $taskVulkanRoot 'Include\vma\vk_mem_alloc.h'))) {
    throw 'Vulkan Memory Allocator is missing. Install the SDK component com.lunarg.vulkan.vma.'
}
$env:PATH = "$taskClangBin;$(Join-Path $taskVulkanRoot 'Bin');$env:PATH"
Write-Output "VULKAN_SDK=$env:VULKAN_SDK"
