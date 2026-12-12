# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504

function Get-ToolIdentity([string]$Name) {
    $tool = Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if (!$tool) { throw "Missing $Name. Install the documented Windows build tools and reopen PowerShell." }
    [ordered]@{ path = $tool.Source; sha256 = (Get-FileHash -LiteralPath $tool.Source).Hash }
}

function Get-HostToolchain {
    # Called after initializing the x64 Visual Studio environment. SDK
    # and Windows/MSVC toolset versions are selected by that environment.
    $tools = [ordered]@{}
    foreach ($name in 'git.exe', 'cmake.exe', 'ninja.exe', 'clang.exe', 'clang++.exe', 'lld-link.exe', 'rc.exe', 'mt.exe') {
        $tools[$name] = Get-ToolIdentity $name
    }
    $version = (& cmake.exe --version | Select-Object -First 1)
    if ($LASTEXITCODE -or $version -notmatch '^cmake version (\d+\.\d+)' -or [version]$Matches[1] -lt [version]'3.25') {
        throw 'CMake 3.25 or newer is required.'
    }
    [ordered]@{
        architecture = 'win-x64'
        binaries = $tools
        msvc = $env:VCToolsVersion
        winSdk = $env:WindowsSDKVersion
        include = $env:INCLUDE
        lib = $env:LIB
        libpath = $env:LIBPATH
    }
}

function Get-SdkBuildTools {
    [ordered]@{
        glslc = Get-ToolIdentity 'glslc.exe'
        vulkanHeader = (Get-FileHash -LiteralPath (Join-Path $env:VULKAN_SDK 'Include/vulkan/vulkan_core.h')).Hash
        vulkanImport = (Get-FileHash -LiteralPath (Join-Path $env:VULKAN_SDK 'Lib/vulkan-1.lib')).Hash
        vmaHeader = (Get-FileHash -LiteralPath (Join-Path $env:VULKAN_SDK 'Include/vma/vk_mem_alloc.h')).Hash
    }
}

function Get-VerifiedSdkIdentity([string]$Source) {
    foreach ($path in 'src', 'thirdparty/dxbc', 'thirdparty/renderdoc') {
        $null = Get-PreparationFiles (Get-PreparationPath (Join-Path $Source $path))
    }
    Assert-PinnedSdk $Source
    $changes = @(git -C $Source status --porcelain --untracked-files=all --ignore-submodules=none)
    if ($LASTEXITCODE -or $changes.Count) { throw 'The SDK or a dependency is dirty. Use a clean checkout of the exact SDK pin.' }
    $tag = git -C $Source rev-parse refs/tags/v0.13.0
    if ($LASTEXITCODE -or $tag -cne 'c6a2915b67f2d62103a896cb5f8ff17c50dd185e') {
        throw 'The SDK needs the exact upstream v0.13.0 tag. See the first-time setup in docs/BUILD.md.'
    }
    $install = Get-PreparationPath (Join-Path $Source 'out/install/win-amd64')
    foreach ($required in 'bin/rexglue.exe', 'lib/cmake/rexglue/rexglueConfig.cmake') {
        if (!(Test-Path -LiteralPath (Join-Path $install $required) -PathType Leaf)) {
            throw 'The exact SDK is not built and installed. Run Setup.ps1 on a separate checkout first.'
        }
    }
    $companions = foreach ($name in 'xxhash.lib', 'rexgpu-xenos-base.lib', 'rexgpu.lib', 'rexhid.lib') {
        $file = Get-PreparationPath (Join-Path $Source "out/win-amd64/Release/$name") -File
        [ordered]@{ name = $name; sha256 = (Get-FileHash -LiteralPath $file).Hash }
    }
    [ordered]@{
        revision = $guestSdkPin
        tag = $tag
        dependencies = $guestSdkSubmodules
        install = Get-IdentityHash @(Get-FileInventory $install @('bin/logs'))
        headers = Get-IdentityHash @(Get-FileInventory (Get-PreparationPath (Join-Path $Source 'out/build/win-amd64/include')))
        companionLibraries = @($companions)
    }
}
