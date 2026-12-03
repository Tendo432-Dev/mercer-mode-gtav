#requires -Version 5.1
<#
.SYNOPSIS
    Configures and builds the bridge components with the MSVC toolchain.

.DESCRIPTION
    The two artifacts need different bitness:
        gta_bridge.asi         -> x64   (GTA V is 64-bit)
        prototype_headless.dll -> Win32 (Prototype 2009 is 32-bit)

    Because a CMake build tree is single-architecture, this script configures
    and builds two trees under .\build. Outputs land in .\dist.

.PARAMETER Component
    Both (default), GTA, or Prototype.

.PARAMETER Configuration
    Release (default) or Debug.

.PARAMETER Clean
    Remove the relevant build tree(s) before configuring.

.PARAMETER FetchDeps
    Run scripts\fetch-deps.ps1 before building.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -FetchDeps

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Component GTA
#>
[CmdletBinding()]
param(
    [ValidateSet('Both', 'GTA', 'Prototype')]
    [string]$Component = 'Both',
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',
    [switch]$Clean,
    [switch]$FetchDeps
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$buildRoot = Join-Path $root 'build'

function Get-VsInstallPath {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) { return $null }
    $path = & $vswhere -latest -products * `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath
    if ([string]::IsNullOrWhiteSpace($path)) { return $null }
    return $path.Trim()
}

function Invoke-ComponentBuild {
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][string]$BuildDir,
        [Parameter(Mandatory)][string]$Arch,
        [Parameter(Mandatory)][string[]]$CmakeArgs
    )

    if ($Clean -and (Test-Path -LiteralPath $BuildDir)) {
        Write-Host "Cleaning $BuildDir"
        Remove-Item -LiteralPath $BuildDir -Recurse -Force
    }

    Write-Host ''
    Write-Host "=== Configuring $Name ($Arch, $Configuration) ===" -ForegroundColor Cyan
    & cmake -S $root -B $BuildDir -A $Arch @CmakeArgs
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed for $Name ($LASTEXITCODE)." }

    Write-Host "=== Building $Name ===" -ForegroundColor Cyan
    & cmake --build $BuildDir --config $Configuration --parallel
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed for $Name ($LASTEXITCODE)." }
}

if ($FetchDeps) {
    & (Join-Path $PSScriptRoot 'fetch-deps.ps1')
}

$install = Get-VsInstallPath
if (-not $install) {
    throw @"
No Visual Studio C++ toolset found. Install 'Visual Studio Build Tools' with
the 'Desktop development with C++' workload, then re-run this script.
Alternatively open a 'x64 Native Tools Command Prompt' and run CMake manually.
"@
}

# Enter the VS developer environment so cl.exe / msbuild are on PATH.
$devShellModule = Join-Path $install 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll'
if (Test-Path -LiteralPath $devShellModule) {
    Import-Module $devShellModule
    Enter-VsDevShell -VsInstallPath $install -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'
}

if ($Component -in @('Both', 'GTA')) {
    Invoke-ComponentBuild -Name 'gta_bridge.asi' `
        -BuildDir (Join-Path $buildRoot 'gta_x64') `
        -Arch 'x64' `
        -CmakeArgs @('-DBRIDGE_BUILD_PROTOTYPE=OFF')
}

if ($Component -in @('Both', 'Prototype')) {
    Invoke-ComponentBuild -Name 'prototype_headless.dll' `
        -BuildDir (Join-Path $buildRoot 'prototype_x86') `
        -Arch 'Win32' `
        -CmakeArgs @('-DBRIDGE_BUILD_GTA=OFF')
}

Write-Host ''
Write-Host 'Build succeeded. Artifacts in .\dist:' -ForegroundColor Green
Get-ChildItem -LiteralPath (Join-Path $root 'dist') -ErrorAction SilentlyContinue |
    Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
