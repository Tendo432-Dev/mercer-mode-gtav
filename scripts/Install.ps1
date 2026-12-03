#requires -Version 5.1
<#
.SYNOPSIS
    Installs the Prototype x GTA V bridge into your own copies of both games.

.DESCRIPTION
    Copies the bridge's files into GTA V's and Prototype's folders, adds the settings the bridge runs with,
    and records everything it adds or changes in install-manifest.json, so Uninstall.ps1 can put it all back.
    Nothing in either game's own files is modified; changed settings files are backed up first.

    Needs, installed by you first:
      * GTA V Legacy (Steam) with ScriptHookV (dinput8.dll + ScriptHookV.dll in its folder)
      * ReShade 6.8 or newer "with full add-on support" installed for GTA5.exe (DirectX 10/11/12)
      * Prototype (Steam, the 2009 game)

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\Install.ps1
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\Install.ps1 -GtaPath 'D:\Games\GTAV' -PrototypePath 'D:\Games\Prototype'
#>
[CmdletBinding()]
param(
    [string]$GtaPath,
    [string]$PrototypePath,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$manifestPath = Join-Path $root 'install-manifest.json'

# --- Where the games are -----------------------------------------------------------------------
function Get-SteamLibraries {
    $steam = $null
    foreach ($key in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam') {
        try { $steam = (Get-ItemProperty -Path $key -ErrorAction Stop).SteamPath; if ($steam) { break } } catch {}
        try { $steam = (Get-ItemProperty -Path $key -ErrorAction Stop).InstallPath; if ($steam) { break } } catch {}
    }
    $libraries = @()
    if ($steam) {
        $libraries += $steam
        $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches((Get-Content -LiteralPath $vdf -Raw), '"path"\s+"([^"]+)"')) {
                $libraries += $m.Groups[1].Value -replace '\\\\', '\'
            }
        }
    }
    $libraries += 'C:\Program Files (x86)\Steam'
    $libraries | Select-Object -Unique
}

function Find-Game([string]$folder, [string]$exe) {
    foreach ($library in Get-SteamLibraries) {
        $candidate = Join-Path $library ("steamapps\common\" + $folder)
        if (Test-Path -LiteralPath (Join-Path $candidate $exe)) { return $candidate }
    }
    return $null
}

if (-not $GtaPath) { $GtaPath = Find-Game 'Grand Theft Auto V' 'GTA5.exe' }
if (-not $PrototypePath) { $PrototypePath = Find-Game 'Prototype' 'prototypef.exe' }
if (-not $GtaPath -or -not (Test-Path -LiteralPath (Join-Path $GtaPath 'GTA5.exe'))) {
    throw 'GTA V (GTA5.exe) was not found. Pass its folder: -GtaPath "D:\...\Grand Theft Auto V"'
}
if (-not $PrototypePath -or -not (Test-Path -LiteralPath (Join-Path $PrototypePath 'prototypef.exe'))) {
    throw 'Prototype (prototypef.exe) was not found. Pass its folder: -PrototypePath "D:\...\Prototype"'
}
Write-Host "GTA V:     $GtaPath"
Write-Host "Prototype: $PrototypePath"

# --- What you install first ---------------------------------------------------------------------
$missing = @()
foreach ($file in 'ScriptHookV.dll', 'dinput8.dll') {
    if (-not (Test-Path -LiteralPath (Join-Path $GtaPath $file))) { $missing += "$file (from ScriptHookV, dev-c.com)" }
}
$reshade = foreach ($file in 'ReShade64.asi', 'dxgi.dll', 'd3d11.dll') {
    $path = Join-Path $GtaPath $file
    if ((Test-Path -LiteralPath $path) -and ((Get-Item -LiteralPath $path).VersionInfo.ProductName -eq 'ReShade')) { $file }
}
if (-not $reshade) { $missing += 'ReShade 6.8 or newer with full add-on support (reshade.me), installed for GTA5.exe' }
if ($missing) {
    throw ("Install these first, then run this again:`n  - " + ($missing -join "`n  - "))
}
# The add-on is built against ReShade 6.8's add-on API; an older ReShade turns it away and Mercer never shows.
foreach ($file in @($reshade)) {
    $info = (Get-Item -LiteralPath (Join-Path $GtaPath $file)).VersionInfo
    if ([version]('{0}.{1}' -f $info.FileMajorPart, $info.FileMinorPart) -lt [version]'6.8') {
        Write-Warning ("Your ReShade ($file) is version {0}.{1}.{2}: the bridge needs ReShade 6.8 or newer with full add-on support (reshade.me). Update it, or Mercer will not be drawn." -f $info.FileMajorPart, $info.FileMinorPart, $info.FileBuildPart)
    }
}
foreach ($name in 'GTA5', 'PlayGTAV', 'prototypef') {
    if (-not $DryRun -and (Get-Process -Name $name -ErrorAction SilentlyContinue)) { throw "Close $name before installing." }
}

# --- The record of what is added and changed ----------------------------------------------------
# (A plain string: Get-Content's own string carries PSPath & co., which ConvertTo-Json wrote out as a 20 KB object.)
$manifest = [ordered]@{ version = "$(Get-Content -LiteralPath (Join-Path $root 'VERSION') -ErrorAction SilentlyContinue)".Trim()
                        gtaPath = $GtaPath; prototypePath = $PrototypePath; added = @(); backups = @(); edits = @()
                        folders = @() }
if (Test-Path -LiteralPath $manifestPath) {
    $old = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    $manifest.added = @($old.added); $manifest.backups = @($old.backups)
    if ($old.edits) { $manifest.edits = @($old.edits) }
    if ($old.folders) { $manifest.folders = @($old.folders) }
}

# Written after every change it records, so a run that stops partway (a read-only settings.xml, a bad preset path)
# still leaves Uninstall.ps1 the record of what it had already done.
function Save-Manifest {
    if ($DryRun) { return }
    $manifest | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $manifestPath -Encoding UTF8
}

function Add-File([string]$from, [string]$to, [switch]$IfAbsent) {
    if ($IfAbsent -and (Test-Path -LiteralPath $to)) { Write-Host "  kept your $to"; return }
    $existed = Test-Path -LiteralPath $to
    if ($existed -and -not ($manifest.added -contains $to)) { Backup-File $to }
    Write-Host "  $to"
    if ($DryRun) { return }
    # Folders made here (reshade-shaders\Shaders) are recorded, so Uninstall.ps1 can take them away again if empty.
    $made = @()
    for ($dir = Split-Path -Parent $to; $dir -and -not (Test-Path -LiteralPath $dir); $dir = Split-Path -Parent $dir) { $made += $dir }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
    foreach ($dir in $made) { if (-not ($manifest.folders -contains $dir)) { $manifest.folders += $dir } }
    if ($made) { Save-Manifest }
    Copy-Item -LiteralPath $from -Destination $to -Force
    if (-not $existed -and -not ($manifest.added -contains $to)) { $manifest.added += $to; Save-Manifest }
}

# Settings files are edited in place, in their own encoding (settings.xml is UTF-8 without a BOM; Windows
# PowerShell's Set-Content -Encoding UTF8 would add one), and each edit is recorded so Uninstall.ps1 undoes just it
# - not by putting the old file back, which would also undo every setting you changed since.
function Read-TextKeep([string]$path) {
    $reader = New-Object System.IO.StreamReader($path, (New-Object System.Text.UTF8Encoding($false)), $true)
    try { $text = $reader.ReadToEnd(); return @{ text = $text; encoding = $reader.CurrentEncoding } } finally { $reader.Close() }
}
function Write-TextKeep([string]$path, [string]$text, $encoding) {
    [System.IO.File]::WriteAllText($path, $text, $encoding)
}
function Add-Edit([string]$kind, [string]$path, [bool]$newlineAdded = $false) {
    if (@($manifest.edits | Where-Object { $_.kind -eq $kind -and $_.path -eq $path }).Count -gt 0) { return }
    $manifest.edits += [pscustomobject]@{ kind = $kind; path = $path; newlineAdded = $newlineAdded }
    Save-Manifest
}

function Backup-File([string]$path) {
    if (@($manifest.backups | Where-Object { $_.original -eq $path }).Count -gt 0) { return }
    $backup = "$path.bridge-backup"
    Write-Host "  backed up $path"
    if (-not $DryRun) { Copy-Item -LiteralPath $path -Destination $backup -Force }
    $manifest.backups += [pscustomobject]@{ original = $path; backup = $backup }
    Save-Manifest
}

# A file that already carries the bridge's change, with our .bridge-backup of it from before the change next to it:
# an earlier run made the change and stopped before recording it. Recorded now (backup and edit), so Uninstall.ps1
# still takes it back. $change is a regex the changed file matches and the file before the change did not.
function Register-EarlierEdit([string]$kind, [string]$path, [string]$change) {
    if (@($manifest.edits | Where-Object { $_.kind -eq $kind -and $_.path -eq $path }).Count -gt 0) { return }
    $backup = "$path.bridge-backup"
    if (-not (Test-Path -LiteralPath $backup)) { return }
    $before = (Read-TextKeep $backup).text
    if ($before -match $change) { return }
    Write-Host "  $path (the bridge's change from an earlier run, recorded)"
    if (@($manifest.backups | Where-Object { $_.original -eq $path }).Count -eq 0) {
        $manifest.backups += [pscustomobject]@{ original = $path; backup = $backup }
    }
    $newlineAdded = $kind -eq 'commandline-nobattleye' -and $before.Length -gt 0 -and -not $before.EndsWith("`n")
    Add-Edit $kind $path $newlineAdded
}

# --- GTA V ----------------------------------------------------------------------------------------
Write-Host 'GTA V files:'
Add-File (Join-Path $root 'dist\gta_bridge.asi') (Join-Path $GtaPath 'gta_bridge.asi')
Add-File (Join-Path $root 'dist\ProtoCompositor.asi') (Join-Path $GtaPath 'ProtoCompositor.asi')
$shaders = Join-Path $GtaPath 'reshade-shaders\Shaders'
Add-File (Join-Path $root 'gta_compositor\shaders\ProtoPassthrough.fx') (Join-Path $shaders 'ProtoPassthrough.fx')
# ReShade.fxh (CC0) is the only header the effect includes. ReShadeUI.fxh is not shipped: nothing of ours uses it
# and its repository states no licence (12-03).
Add-File (Join-Path $root 'third_party\ReShade.fxh') (Join-Path $shaders 'ReShade.fxh') -IfAbsent
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $root 'release\baseline\GTA') -Filter '*.txt') {
    Add-File $file.FullName (Join-Path $GtaPath $file.Name) -IfAbsent
}

# ReShade's preset: the bridge's effect switched on, next to whatever you already use.
$preset = Join-Path $GtaPath 'ReShadePreset.ini'
$ini = Join-Path $GtaPath 'ReShade.ini'
if (Test-Path -LiteralPath $ini) {
    $line = Select-String -LiteralPath $ini -Pattern '^PresetPath=(.+)$' | Select-Object -First 1
    if ($line) {
        $presetPath = $line.Matches[0].Groups[1].Value.Trim()
        # ReShade takes a full path as it is, a relative one from GTA's folder.
        $preset = if ([System.IO.Path]::IsPathRooted($presetPath)) { $presetPath } else { Join-Path $GtaPath ($presetPath -replace '^\.\\', '') }
    }
}
$technique = 'ProtoPassthrough@ProtoPassthrough.fx'
if (-not (Test-Path -LiteralPath $preset)) {
    Add-File (Join-Path $root 'release\baseline\GTA\ReShadePreset.ini') $preset
} elseif ((Read-TextKeep $preset).text -match [regex]::Escape($technique)) {
    Register-EarlierEdit 'preset-technique' $preset ([regex]::Escape($technique))
} else {
    Backup-File $preset
    Write-Host "  $preset (the bridge's effect added)"
    if (-not $DryRun) {
        $read = Read-TextKeep $preset
        $newline = if ($read.text -match "`r`n") { "`r`n" } else { "`n" }
        $done = $false
        $lines = foreach ($t in ($read.text -split "`r?`n")) {
            if ($t -match '^(Techniques|TechniqueSorting)=(.*)$') {
                $done = $true
                if ($Matches[2]) { "$($Matches[1])=$($Matches[2]),$technique" } else { "$($Matches[1])=$technique" }
            } else { $t }
        }
        if (-not $done) { $lines = @("Techniques=$technique", "TechniqueSorting=$technique") + $lines }
        Write-TextKeep $preset ($lines -join $newline) $read.encoding
        Add-Edit 'preset-technique' $preset
    }
}

# Story mode with ScriptHookV needs BattlEye off; GTA reads commandline.txt from its folder.
$commandline = Join-Path $GtaPath 'commandline.txt'
if (-not (Test-Path -LiteralPath $commandline)) {
    Write-Host "  $commandline (-nobattleye)"
    if (-not $DryRun) { Set-Content -LiteralPath $commandline -Value '-nobattleye' -Encoding ASCII; $manifest.added += $commandline; Save-Manifest }
} elseif ((Read-TextKeep $commandline).text -match 'nobattleye') {
    if (-not ($manifest.added -contains $commandline)) { Register-EarlierEdit 'commandline-nobattleye' $commandline 'nobattleye' }
} else {
    Backup-File $commandline
    Write-Host "  $commandline (-nobattleye added)"
    if (-not $DryRun) {
        # On a line of its own: appended straight on, it was glued to the last argument when the file had no final newline.
        $read = Read-TextKeep $commandline
        $text = $read.text
        $newlineAdded = $text.Length -gt 0 -and -not $text.EndsWith("`n")
        if ($newlineAdded) { $text += "`r`n" }
        Write-TextKeep $commandline ($text + "-nobattleye`r`n") $read.encoding
        Add-Edit 'commandline-nobattleye' $commandline $newlineAdded
    }
}

# Both games run side by side: GTA must not pause when Prototype has the focus.
$settings = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Rockstar Games\GTA V\settings.xml'
if (Test-Path -LiteralPath $settings) {
    $read = Read-TextKeep $settings
    if ($read.text -match '<PauseOnFocusLoss value="1"') {
        Backup-File $settings
        Write-Host "  $settings (PauseOnFocusLoss off)"
        if (-not $DryRun) {
            Write-TextKeep $settings ($read.text -replace '<PauseOnFocusLoss value="1"', '<PauseOnFocusLoss value="0"') $read.encoding
            Add-Edit 'settings-pauseonfocusloss' $settings
        }
    } elseif ($read.text -match '<PauseOnFocusLoss value="0"') {
        Register-EarlierEdit 'settings-pauseonfocusloss' $settings '<PauseOnFocusLoss value="0"'
    }
} else {
    Write-Warning "GTA's settings.xml was not found: turn off 'Pause Game On Focus Loss' in GTA's settings yourself."
}

# GTA starts Prototype and the bridge by itself once story mode is up.
$autostart = Join-Path $GtaPath 'gta_autostart.txt'
Write-Host "  $autostart"
if (-not $DryRun) {
    if (-not (Test-Path -LiteralPath $autostart) -and -not ($manifest.added -contains $autostart)) { $manifest.added += $autostart; Save-Manifest }
    # UTF-8 without a BOM, as Start-Bridge.ps1 writes it and the GTA plugin reads it: as ASCII a folder name with
    # any other letter became '?' and autostart was silently off.
    [System.IO.File]::WriteAllText($autostart, (Join-Path $root 'scripts\Start-Bridge.ps1'), (New-Object System.Text.UTF8Encoding($false)))
}

# --- Prototype --------------------------------------------------------------------------------------
# The bridge's own files (prototype_headless.asi and, if Prototype has no ASI loader yet, winmm.dll) are
# put there by Start-Bridge.ps1 at each launch, which records the loader here too (a winmm.dll of yours is backed up
# first); Uninstall.ps1 removes them.
Write-Host 'Prototype files:'
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $root 'release\baseline\Prototype') -File) {
    Add-File $file.FullName (Join-Path $PrototypePath $file.Name) -IfAbsent
}

if (-not $DryRun) {
    Save-Manifest
    Write-Host ''
    Write-Host 'Installed. Start GTA V and pick Story Mode: Prototype and the bridge start by themselves.' -ForegroundColor Green
    Write-Host 'To remove everything: close both games and double-click Uninstall.cmd in this folder.'
} else {
    Write-Host ''
    Write-Host 'Dry run: nothing was written.' -ForegroundColor Yellow
}
