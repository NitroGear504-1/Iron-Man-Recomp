# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
# Standalone tests for the Vulkan diagnostic helpers in Preparation-Sdk.ps1.
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/../scripts/Preparation-Sdk.ps1"

$failures = @()
$passed = @()

function New-VulkanFixture {
    param(
        [switch]$IncludeVulkanHeader,
        [switch]$IncludeVulkanImport,
        [switch]$IncludeGlslc,
        [switch]$IncludeVma
    )
    $root = Join-Path ([IO.Path]::GetTempPath()) ('ironman-vulkan-test-' + [guid]::NewGuid().ToString('N'))
    $null = New-Item -ItemType Directory -Path $root -Force
    if ($IncludeVulkanHeader) {
        $d = Join-Path $root 'Include\vulkan'; $null = New-Item -ItemType Directory -Path $d -Force
        Set-Content -LiteralPath (Join-Path $d 'vulkan.h') -Value '// test' -Encoding utf8
    }
    if ($IncludeVulkanImport) {
        $d = Join-Path $root 'Lib'; $null = New-Item -ItemType Directory -Path $d -Force
        Set-Content -LiteralPath (Join-Path $d 'vulkan-1.lib') -Value 'test' -Encoding utf8
    }
    if ($IncludeGlslc) {
        $d = Join-Path $root 'Bin'; $null = New-Item -ItemType Directory -Path $d -Force
        Set-Content -LiteralPath (Join-Path $d 'glslc.exe') -Value 'test' -Encoding utf8
    }
    if ($IncludeVma) {
        $d = Join-Path $root 'Include\vma'; $null = New-Item -ItemType Directory -Path $d -Force
        Set-Content -LiteralPath (Join-Path $d 'vk_mem_alloc.h') -Value '// test' -Encoding utf8
    }
    return $root
}

function Assert-Throws {
    param([string]$Name, [scriptblock]$Action, [string]$Pattern)
    try {
        & $Action
        $script:failures += "$Name — expected throw, none raised"
    } catch {
        if ($_.Exception.Message -match $Pattern) { $script:passed += $Name }
        else { $script:failures += "$Name — message '$($_.Exception.Message)' did not match '$Pattern'" }
    }
}

function Assert-Equals {
    param([string]$Name, $Expected, $Actual)
    if ($Expected -eq $Actual) { $script:passed += $Name }
    else { $script:failures += "$Name — expected '$Expected', got '$Actual'" }
}

$tempDirs = @()
function Get-NoSuchPath { Join-Path ([IO.Path]::GetTempPath()) ('ironman-no-such-' + [guid]::NewGuid().ToString('N')) }

try {
    # 1. No candidates
    Assert-Throws -Name 'No candidates' -Pattern 'No Vulkan SDK candidate locations' -Action {
        Select-IronManVulkanSdk -UserSdk '' -MachineSdk '' -ProcessSdk '' -InstallRoot (Get-NoSuchPath)
    }

    # 2. Invalid SDK path
    Assert-Throws -Name 'Invalid SDK path' -Pattern 'directory does not exist' -Action {
        Select-IronManVulkanSdk -UserSdk '' -MachineSdk '' -ProcessSdk 'C:\definitely\no\such\sdk\path' -InstallRoot (Get-NoSuchPath)
    }

    # 3. Missing vulkan.h
    $r = New-VulkanFixture -IncludeVulkanImport -IncludeGlslc; $tempDirs += $r
    Assert-Throws -Name 'Missing vulkan.h' -Pattern 'Include\\vulkan\\vulkan\.h' -Action {
        Select-IronManVulkanSdk -ProcessSdk $r -InstallRoot (Get-NoSuchPath)
    }

    # 4. Missing vulkan-1.lib
    $r = New-VulkanFixture -IncludeVulkanHeader -IncludeGlslc; $tempDirs += $r
    Assert-Throws -Name 'Missing vulkan-1.lib' -Pattern 'Lib\\vulkan-1\.lib' -Action {
        Select-IronManVulkanSdk -ProcessSdk $r -InstallRoot (Get-NoSuchPath)
    }

    # 5. Missing glslc.exe
    $r = New-VulkanFixture -IncludeVulkanHeader -IncludeVulkanImport; $tempDirs += $r
    Assert-Throws -Name 'Missing glslc.exe' -Pattern 'Bin\\glslc\.exe' -Action {
        Select-IronManVulkanSdk -ProcessSdk $r -InstallRoot (Get-NoSuchPath)
    }

    # 6. Missing VMA — separate message
    $r = New-VulkanFixture -IncludeVulkanHeader -IncludeVulkanImport -IncludeGlslc; $tempDirs += $r
    Assert-Throws -Name 'Missing VMA (separate message)' -Pattern 'com\.lunarg\.vulkan\.vma' -Action {
        Assert-IronManVulkanVma -Root $r
    }

    # 7. Valid ProcessSdk path
    $r = New-VulkanFixture -IncludeVulkanHeader -IncludeVulkanImport -IncludeGlslc -IncludeVma; $tempDirs += $r
    $selected = Select-IronManVulkanSdk -ProcessSdk $r -InstallRoot (Get-NoSuchPath)
    Assert-Equals -Name 'Valid ProcessSdk' -Expected $r -Actual $selected

    # 8. Valid install root
    $fakeRoot = Join-Path ([IO.Path]::GetTempPath()) ('ironman-install-' + [guid]::NewGuid().ToString('N'))
    $tempDirs += $fakeRoot
    $sub = Join-Path $fakeRoot '1.4.309.0'
    $null = New-Item -ItemType Directory -Path (Join-Path $sub 'Include\vulkan') -Force
    $null = New-Item -ItemType Directory -Path (Join-Path $sub 'Lib') -Force
    $null = New-Item -ItemType Directory -Path (Join-Path $sub 'Bin') -Force
    Set-Content -LiteralPath (Join-Path $sub 'Include\vulkan\vulkan.h') -Value '// test' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $sub 'Lib\vulkan-1.lib') -Value 'test' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $sub 'Bin\glslc.exe') -Value 'test' -Encoding utf8
    $selected = Select-IronManVulkanSdk -UserSdk '' -MachineSdk '' -ProcessSdk '' -InstallRoot $fakeRoot
    Assert-Equals -Name 'Valid install root' -Expected $sub -Actual $selected

    # 9. Multiple candidates: incomplete newer install skipped, complete older selected
    $fakeRoot = Join-Path ([IO.Path]::GetTempPath()) ('ironman-install-' + [guid]::NewGuid().ToString('N'))
    $tempDirs += $fakeRoot
    $complete = Join-Path $fakeRoot '1.3.0'
    $incomplete = Join-Path $fakeRoot '1.4.0'
    $null = New-Item -ItemType Directory -Path (Join-Path $complete 'Include\vulkan') -Force
    $null = New-Item -ItemType Directory -Path (Join-Path $complete 'Lib') -Force
    $null = New-Item -ItemType Directory -Path (Join-Path $complete 'Bin') -Force
    Set-Content -LiteralPath (Join-Path $complete 'Include\vulkan\vulkan.h') -Value '// test' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $complete 'Lib\vulkan-1.lib') -Value 'test' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $complete 'Bin\glslc.exe') -Value 'test' -Encoding utf8
    $null = New-Item -ItemType Directory -Path $incomplete -Force   # empty → incomplete
    $selected = Select-IronManVulkanSdk -UserSdk '' -MachineSdk '' -ProcessSdk '' -InstallRoot $fakeRoot
    Assert-Equals -Name 'Multiple candidates: incomplete newer skipped' -Expected $complete -Actual $selected

    # Bonus: user env path takes precedence over install root
    $envRoot = New-VulkanFixture -IncludeVulkanHeader -IncludeVulkanImport -IncludeGlslc -IncludeVma
    $tempDirs += $envRoot
    $selected = Select-IronManVulkanSdk -UserSdk $envRoot -InstallRoot $fakeRoot
    Assert-Equals -Name 'User env beats install root' -Expected $envRoot -Actual $selected
} finally {
    foreach ($d in $tempDirs) {
        if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
    }
}

Write-Host ''
Write-Host "Passed: $($passed.Count)"
$passed | ForEach-Object { Write-Host "  PASS  $_" }
Write-Host "Failed: $($failures.Count)"
$failures | ForEach-Object { Write-Host "  FAIL  $_" -ForegroundColor Red }
if ($failures.Count -gt 0) { exit 1 }