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
    # Optional: the pinned SDK builds from its own Vulkan and VMA submodules.
    $tools = [ordered]@{}
    if (!$env:VULKAN_SDK) { return $tools }
    foreach ($relative in 'Bin/glslc.exe', 'Include/vulkan/vulkan_core.h', 'Lib/vulkan-1.lib') {
        $file = Join-Path $env:VULKAN_SDK $relative
        if (Test-Path -LiteralPath $file -PathType Leaf) {
            $tools[$relative] = (Get-FileHash -LiteralPath $file).Hash
        }
    }
    $tools
}

function Get-VerifiedSdkIdentity([string]$Source) {
    foreach ($path in 'src', 'thirdparty/dxbc', 'thirdparty/renderdoc') {
        $null = Get-PreparationFiles (Get-PreparationPath (Join-Path $Source $path))
    }
    Assert-PinnedSdk $Source
    $changes = @(git -c core.longpaths=true -C $Source status --porcelain --untracked-files=all --ignore-submodules=none)
    if ($LASTEXITCODE -or $changes.Count) { throw 'The SDK or a dependency is dirty. Use a clean checkout of the exact SDK pin.' }
    $tag = git -c core.longpaths=true -C $Source rev-parse refs/tags/v0.16.1
    if ($LASTEXITCODE -or $tag -cne '62ca06cdb403dcd7c3b87407d8295d6ec90d5e60') {
        throw 'The SDK needs the exact upstream v0.16.1 tag. See the first-time setup in docs/BUILD.md.'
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

function Get-IronManLlvmCandidate([string]$Directory) {
    if (!$Directory) { throw 'Missing LLVM directory.' }

    $Directory = (Resolve-Path -LiteralPath $Directory).ProviderPath
    $versions = @{}

    foreach ($name in 'clang.exe', 'clang++.exe', 'lld-link.exe') {
        $path = Join-Path $Directory $name

        if (!(Test-Path -LiteralPath $path -PathType Leaf)) {
            throw "Missing $name in $Directory"
        }

        $output = (& $path --version 2>&1 | Out-String)

        if ($LASTEXITCODE) {
            throw "Cannot execute $path"
        }

        $pattern = if ($name -eq 'lld-link.exe') {
            '(?im)\bLLD\s+(\d+\.\d+(?:\.\d+)?)'
        } else {
            '(?im)\bclang version\s+(\d+\.\d+(?:\.\d+)?)'
        }

        if ($output -notmatch $pattern) {
            throw "Cannot identify the version of $path"
        }

        $versions[$name] = [version]$Matches[1]

        if ($versions[$name].Major -lt 20) {
            throw "$name is too old: $($versions[$name])"
        }
    }

    if ($versions['clang.exe'] -ne $versions['clang++.exe'] -or
        $versions['clang.exe'].Major -ne $versions['lld-link.exe'].Major) {
        throw "Mixed LLVM toolchain versions in $Directory"
    }

    [pscustomobject]@{
        Directory = $Directory
        Version   = $versions['clang++.exe']
        C         = Join-Path $Directory 'clang.exe'
        Cxx       = Join-Path $Directory 'clang++.exe'
        Linker    = Join-Path $Directory 'lld-link.exe'
    }
}

function Select-IronManLlvm {
    param(
        [string]$Bundled,
        [string[]]$PathCandidates,
        [string]$Override
    )

    if ($Override) {
        return Get-IronManLlvmCandidate $Override
    }

    $candidates = @(
        $Bundled
        (Join-Path $env:ProgramFiles 'LLVM/bin')
    ) + @($PathCandidates)

    $failures = @()

    foreach ($directory in ($candidates |
        Where-Object { $_ } | Select-Object -Unique)) {

        try {
            return Get-IronManLlvmCandidate $directory
        } catch {
            $failures += "$directory : $($_.Exception.Message)"
        }
    }

    throw (
        "No compatible LLVM installation found. " +
        "Install Clang 20 or newer with LLD, or set " +
        "IRONMAN_LLVM_BIN to its bin directory.`n" +
        ($failures -join "`n")
    )
}

function Get-IronManCompilerArgs {
    $compiler = Get-Command clang++.exe `
        -CommandType Application -ErrorAction Stop |
        Select-Object -First 1

    $llvm = Get-IronManLlvmCandidate (
        Split-Path -Parent $compiler.Source
    )

    foreach ($name in 'clang.exe', 'lld-link.exe') {
        $tool = Get-Command $name `
            -CommandType Application -ErrorAction Stop |
            Select-Object -First 1

        if ((Split-Path -Parent $tool.Source) -ne $llvm.Directory) {
            throw "Inconsistent LLVM environment: $name"
        }
    }

    "-DCMAKE_C_COMPILER:FILEPATH=$($llvm.C)"
    "-DCMAKE_CXX_COMPILER:FILEPATH=$($llvm.Cxx)"
    "-DCMAKE_LINKER:FILEPATH=$($llvm.Linker)"
}

function Assert-IronManCompilerCache {
    param(
        [string]$BuildDirectory,
        [string[]]$CompilerArgs
    )

    $cache = Join-Path $BuildDirectory 'CMakeCache.txt'

    if (!(Test-Path -LiteralPath $cache -PathType Leaf)) {
        return
    }

    $expected = @{}

    foreach ($argument in $CompilerArgs) {
        if ($argument -match '^-D(CMAKE_(?:C_COMPILER|CXX_COMPILER|LINKER)):FILEPATH=(.+)$') {
            $expected[$Matches[1]] = [IO.Path]::GetFullPath($Matches[2])
        }
    }

    foreach ($line in Get-Content -LiteralPath $cache) {
        if ($line -match '^(CMAKE_(?:C_COMPILER|CXX_COMPILER|LINKER)):[^=]+=(.+)$') {
            $name = $Matches[1]
            $value = $Matches[2]

            if (!$expected.ContainsKey($name)) { continue }

            if (![IO.Path]::IsPathFullyQualified($value) -or
                [IO.Path]::GetFullPath($value) -ine $expected[$name]) {

                throw (
                    "Stale CMake toolchain in '$BuildDirectory'. " +
                    "$name cached='$value', selected='$($expected[$name])'. " +
                    "Use a fresh build directory, or Build.ps1 -Clean " +
                    "for a title rebuild. Do not delete player saves."
                )
            }
        }
    }
}

function Get-IronManVulkanCandidates {
    param(
        [string]$UserSdk,
        [string]$MachineSdk,
        [string]$ProcessSdk,
        [string]$InstallRoot = 'C:\VulkanSDK'
    )
    $candidates = @()
    foreach ($pair in @(
        @{ Source = 'User environment'; Value = $UserSdk }
        @{ Source = 'Machine environment'; Value = $MachineSdk }
        @{ Source = 'Process environment'; Value = $ProcessSdk }
    )) {
        if ($pair.Value) {
            $candidates += [pscustomobject]@{
                Source = $pair.Source
                Path   = $pair.Value
            }
        }
    }
    if ($InstallRoot -and (Test-Path -LiteralPath $InstallRoot -PathType Container)) {
        $installs = @(Get-ChildItem -LiteralPath $InstallRoot -Directory |
            Sort-Object Name -Descending | Select-Object -ExpandProperty FullName)
        foreach ($install in $installs) {
            $candidates += [pscustomobject]@{
                Source = "Install root ($InstallRoot)"
                Path   = $install
            }
        }
    }
    return $candidates
}

function Test-IronManVulkanRoot {
    param([string]$Path)
    $exists = [bool]$Path -and (Test-Path -LiteralPath $Path -PathType Container)
    $missing = @()
    foreach ($rel in 'Include\vulkan\vulkan.h', 'Lib\vulkan-1.lib', 'Bin\glslc.exe') {
        if (!$exists -or !(Test-Path -LiteralPath (Join-Path $Path $rel) -PathType Leaf)) {
            $missing += $rel
        }
    }
    [pscustomobject]@{
        Path     = $Path
        Exists   = $exists
        Missing  = $missing
        Complete = ($exists -and $missing.Count -eq 0)
    }
}

function Select-IronManVulkanSdk {
    param(
        [string]$UserSdk,
        [string]$MachineSdk,
        [string]$ProcessSdk,
        [string]$InstallRoot = 'C:\VulkanSDK'
    )
    $candidates = @(Get-IronManVulkanCandidates `
        -UserSdk $UserSdk -MachineSdk $MachineSdk `
        -ProcessSdk $ProcessSdk -InstallRoot $InstallRoot)

    if ($candidates.Count -eq 0) {
        throw (
            "No Vulkan SDK candidate locations were found. " +
            "Install the LunarG Vulkan SDK, ensure Bin\glslc.exe is present, " +
            "select the com.lunarg.vulkan.vma component, and completely " +
            "close and reopen RecompLauncher before retrying."
        )
    }

    $diagnostics = @()
    foreach ($candidate in $candidates) {
        $result = Test-IronManVulkanRoot -Path $candidate.Path
        if ($result.Complete) { return $candidate.Path }
        $detail = if (!$result.Exists) { 'directory does not exist' }
                  elseif ($result.Missing.Count -eq 0) { 'incomplete' }
                  else { 'missing: ' + ($result.Missing -join ', ') }
        $diagnostics += "  [$($candidate.Source)] $($candidate.Path) | $detail"
    }

    throw (
        "No complete Vulkan SDK was found. Checked candidate roots:`n" +
        ($diagnostics -join "`n") + "`n" +
        "Install the LunarG Vulkan SDK, ensure Bin\glslc.exe is present, " +
        "select the com.lunarg.vulkan.vma component, and completely " +
        "close and reopen RecompLauncher before retrying."
    )
}

function Assert-IronManVulkanVma {
    param([string]$Root)
    if (!$Root) { throw 'Vulkan SDK root is required before the VMA check.' }
    $header = Join-Path $Root 'Include\vma\vk_mem_alloc.h'
    if (!(Test-Path -LiteralPath $header -PathType Leaf)) {
        throw (
            "Vulkan Memory Allocator is missing from '$Root'. " +
            "Install the SDK component com.lunarg.vulkan.vma. " +
            "After installing the component, completely close and reopen " +
            "RecompLauncher before retrying."
        )
    }
}
