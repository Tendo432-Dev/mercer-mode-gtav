#requires -Version 5.1
<#
.SYNOPSIS
    Removes the Prototype x GTA V bridge: every file Install.ps1 and the launcher added, and every changed
    settings file put back from its backup (install-manifest.json says which).
#>
[CmdletBinding()]
param([switch]$DryRun)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$manifestPath = Join-Path $root 'install-manifest.json'
if (-not (Test-Path -LiteralPath $manifestPath)) { throw "No install-manifest.json in $($root): nothing to remove." }
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
foreach ($name in 'GTA5', 'PlayGTAV', 'prototypef') {
    if (Get-Process -Name $name -ErrorAction SilentlyContinue) { throw "Close $name before uninstalling." }
}

function Remove-One([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return }
    Write-Host "  removed $path"
    if (-not $DryRun) { Remove-Item -LiteralPath $path -Force }
}

function Read-TextKeep([string]$path) {
    $reader = New-Object System.IO.StreamReader($path, (New-Object System.Text.UTF8Encoding($false)), $true)
    try { $text = $reader.ReadToEnd(); return @{ text = $text; encoding = $reader.CurrentEncoding } } finally { $reader.Close() }
}

$technique = 'ProtoPassthrough@ProtoPassthrough.fx'
function Remove-Technique([string]$text) {
    $text = $text -replace ('(?m)^((?:Techniques|TechniqueSorting)=.*?),' + [regex]::Escape($technique) + '(?=,|\r?$)'), '$1'
    $text -replace ('(?m)^((?:Techniques|TechniqueSorting)=)' + [regex]::Escape($technique) + ',?'), '$1'
}

$kept = @()
foreach ($path in $manifest.added) {
    if (-not (Test-Path -LiteralPath $path)) { continue }
    $leaf = Split-Path -Leaf $path
    # ReShade's headers and a preset the install added stay when other effects now use them.
    if (@('ReShade.fxh', 'ReShadeUI.fxh') -contains $leaf) {
        $others = @(Get-ChildItem -LiteralPath (Split-Path -Parent $path) -Filter '*.fx' -File -Recurse -ErrorAction SilentlyContinue |
                    Where-Object { $_.Name -ne 'ProtoPassthrough.fx' })
        if ($others.Count -gt 0) { Write-Host "  kept $path (other effects use it)"; $kept += $path; continue }
    }
    if ($path -like '*.ini') {
        $read = Read-TextKeep $path
        $listed = foreach ($m in [regex]::Matches($read.text, '(?m)^(?:Techniques|TechniqueSorting)=(.*?)\r?$')) { $m.Groups[1].Value -split ',' }
        $sections = foreach ($m in [regex]::Matches($read.text, '(?m)^\[([^\]]+)\]')) { $m.Groups[1].Value }
        if (@($listed | Where-Object { $_ -and $_ -ne $technique }).Count -gt 0 -or
            @($sections | Where-Object { $_ -ne 'ProtoPassthrough.fx' }).Count -gt 0) {
            Write-Host "  kept $path (it has your other effects; the bridge's taken out)"
            if (-not $DryRun) { [System.IO.File]::WriteAllText($path, (Remove-Technique $read.text), $read.encoding) }
            $kept += $path
            continue
        }
    }
    Remove-One $path
}

# The settings Install.ps1 edited: only its own edit is taken back, so what you changed since stays (putting the old
# file back would undo every GTA setting changed after the install). Its backup then goes.
$undone = @()
foreach ($e in @($manifest.edits)) {
    if ($null -eq $e -or -not (Test-Path -LiteralPath $e.path)) { continue }
    $read = Read-TextKeep $e.path
    $text = $read.text
    $known = @('settings-pauseonfocusloss', 'commandline-nobattleye', 'preset-technique') -contains $e.kind
    if (-not $known) { continue }   # (a `continue` inside the switch below would only leave the switch)
    switch ($e.kind) {
        'settings-pauseonfocusloss' { $text = $text -replace '<PauseOnFocusLoss value="0"', '<PauseOnFocusLoss value="1"' }
        'commandline-nobattleye' {
            $text = $text -replace '(?m)^-nobattleye\r?\n?', ''
            if ($e.newlineAdded -and $text.EndsWith("`r`n")) { $text = $text.Substring(0, $text.Length - 2) }
        }
        'preset-technique' { $text = Remove-Technique $text }
    }
    Write-Host "  undid the bridge's change to $($e.path)"
    if (-not $DryRun) { [System.IO.File]::WriteAllText($e.path, $text, $read.encoding) }
    $undone += $e.path
}
foreach ($b in $manifest.backups) {
    if ($undone -contains $b.original) {
        Remove-One $b.backup
        continue
    }
    if (Test-Path -LiteralPath $b.backup) {
        Write-Host "  restored $($b.original)"
        if (-not $DryRun) { Move-Item -LiteralPath $b.backup -Destination $b.original -Force }
    }
}

# What the launcher puts into Prototype's folder at each start.
$proto = $manifest.prototypePath
Remove-One (Join-Path $proto 'prototype_headless.asi')
Remove-One (Join-Path $proto 'prototype_headless.ini')
Remove-One (Join-Path $proto 'prototype_bridge_session.txt')
# winmm.dll (Ultimate ASI Loader) goes only if the launcher put it there (it is then in the manifest's added files,
# removed above); a winmm.dll it replaced is put back from its backup (with the backups above, or here when the
# launcher could not record it), and a winmm.dll that was yours stays.
$winmmBackup = Join-Path $proto 'winmm.dll.bridge-backup'
if ((Test-Path -LiteralPath $winmmBackup) -and -not (@($manifest.backups | Where-Object { $_.backup -eq $winmmBackup }).Count -gt 0)) {
    Write-Host "  restored $(Join-Path $proto 'winmm.dll')"
    if (-not $DryRun) { Move-Item -LiteralPath $winmmBackup -Destination (Join-Path $proto 'winmm.dll') -Force }
}
$argsBackup = Join-Path $proto 'args.txt.bridge-backup'
if (Test-Path -LiteralPath $argsBackup) {
    Write-Host '  restored your args.txt'
    if (-not $DryRun) {
        if ([string]::IsNullOrWhiteSpace((Get-Content -LiteralPath $argsBackup -Raw))) { Remove-Item -LiteralPath (Join-Path $proto 'args.txt') -Force -ErrorAction SilentlyContinue }
        else { Copy-Item -LiteralPath $argsBackup -Destination (Join-Path $proto 'args.txt') -Force }
        Remove-Item -LiteralPath $argsBackup -Force
    }
}
# The bridge's logs.
foreach ($log in (Join-Path $manifest.gtaPath 'gta_bridge.log'), (Join-Path $manifest.gtaPath 'gta_bridge.log.old'),
                 (Join-Path $manifest.gtaPath 'gta_autostart.log'), (Join-Path $proto 'prototype_headless.log'),
                 (Join-Path $proto 'prototype_headless.log.old'), (Join-Path $proto 'prototype_crash.log'),
                 (Join-Path $proto 'prototype_physdump.log')) { Remove-One $log }
# A log whose rename failed at start goes to a time-stamped name (gta_bridge.HHMMSS.log); the matte dump
# (prototype_mattedump.txt) writes d3d9_*.bmp. Both are the bridge's too (release test, 12-02: left behind).
foreach ($pattern in @(@($manifest.gtaPath, 'gta_bridge.*.log'), @($proto, 'prototype_headless.*.log'), @($proto, 'd3d9_*.bmp'))) {
    if (-not $pattern[0] -or -not (Test-Path -LiteralPath $pattern[0])) { continue }
    foreach ($f in @(Get-ChildItem -LiteralPath $pattern[0] -Filter $pattern[1] -File -ErrorAction SilentlyContinue)) { Remove-One $f.FullName }
}

# Folders the install made (reshade-shaders\Shaders), deepest first, if nothing else is in them now.
$gone = @()
foreach ($dir in @($manifest.folders) | Sort-Object Length -Descending) {
    if (-not $dir -or -not (Test-Path -LiteralPath $dir)) { continue }
    # A dry run removed nothing, so what it would have removed is not counted as left.
    $left = @(Get-ChildItem -LiteralPath $dir -Force | Where-Object {
        -not ($DryRun -and ((($manifest.added -contains $_.FullName) -and -not ($kept -contains $_.FullName)) -or
                            ($gone -contains $_.FullName))) })
    if ($left.Count -gt 0) { Write-Host "  kept $dir (not empty)"; continue }
    Write-Host "  removed $dir"
    $gone += $dir
    if (-not $DryRun) { Remove-Item -LiteralPath $dir -Force }
}

if (-not $DryRun) { Remove-Item -LiteralPath $manifestPath -Force }
Write-Host ''
Write-Host ($(if ($DryRun) { 'Dry run: nothing was removed.' } else { 'The bridge is removed. ScriptHookV and ReShade are yours and stay.' })) -ForegroundColor Green
