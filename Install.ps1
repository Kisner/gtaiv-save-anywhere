# Installs IVSaveAnywhere into GTA IV: GTAIV\plugins\IVSaveAnywhere.asi (+ .ini the first time).
# Safe to run again at any time, for example after a game update or after Steam "Verify integrity of game files".
param([string]$GameDir)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

function Find-GameDir {
    $candidates = @()
    # Steam libraries
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    if ($steam) {
        $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
        $libs = @($steam)
        if (Test-Path $vdf) {
            $libs += Select-String -Path $vdf -Pattern '"path"\s+"([^"]+)"' | ForEach-Object { $_.Matches[0].Groups[1].Value -replace '\\\\', '\' }
        }
        foreach ($l in $libs) { $candidates += Join-Path $l 'steamapps\common\Grand Theft Auto IV\GTAIV' }
    }
    # Rockstar Games Launcher
    foreach ($k in 'HKLM:\SOFTWARE\WOW6432Node\Rockstar Games\Grand Theft Auto IV', 'HKLM:\SOFTWARE\Rockstar Games\Grand Theft Auto IV') {
        $p = (Get-ItemProperty $k -ErrorAction SilentlyContinue).InstallFolder
        if ($p) { $candidates += $p; $candidates += Join-Path $p 'GTAIV' }
    }
    foreach ($c in $candidates) { if ($c -and (Test-Path (Join-Path $c 'GTAIV.exe'))) { return (Resolve-Path $c).Path } }
    return $null
}

if (-not $GameDir) { $GameDir = Find-GameDir }
if (-not $GameDir -or -not (Test-Path (Join-Path $GameDir 'GTAIV.exe'))) {
    throw 'GTA IV not found. Run again with -GameDir "<folder that has GTAIV.exe>".'
}
$exe = Join-Path $GameDir 'GTAIV.exe'
$version = (Get-Item $exe).VersionInfo.FileVersion
Write-Host "GTA IV $version in $GameDir"
if ($version -notlike '1.2.*') {
    Write-Warning "IVSaveAnywhere is made for the Complete Edition (1.2.0.x). On $version it may switch itself off; see the log."
}

# An ASI loader must be present (FusionFix ships Ultimate ASI Loader as dinput8.dll)
$loaders = 'dinput8.dll', 'd3d9.dll', 'xlive.dll', 'winmm.dll', 'version.dll', 'dsound.dll' | Where-Object { Test-Path (Join-Path $GameDir $_) }
if (-not $loaders) {
    Write-Warning 'No ASI loader found next to GTAIV.exe. Install FusionFix (or Ultimate ASI Loader), otherwise the mod will not load.'
}

# Build if needed
$asi = Join-Path $root 'build\IVSaveAnywhere.asi'
$src = Join-Path $root 'src\IVSaveAnywhere.cpp'
if (-not (Test-Path $asi) -or (Get-Item $src).LastWriteTime -gt (Get-Item $asi).LastWriteTime) {
    & (Join-Path $root 'build.ps1')
}

if (Get-Process GTAIV -ErrorAction SilentlyContinue) { throw 'GTA IV is running. Close it, then run the installer again.' }

$plugins = Join-Path $GameDir 'plugins'
New-Item -ItemType Directory -Force $plugins | Out-Null
Copy-Item $asi (Join-Path $plugins 'IVSaveAnywhere.asi') -Force
$ini = Join-Path $plugins 'IVSaveAnywhere.ini'
if (-not (Test-Path $ini)) { Copy-Item (Join-Path $root 'IVSaveAnywhere.ini') $ini }

$want = (Get-FileHash $asi).Hash
$have = (Get-FileHash (Join-Path $plugins 'IVSaveAnywhere.asi')).Hash
if ($want -ne $have) { throw 'Copy check failed.' }

Write-Host ''
Write-Host "Installed: $plugins\IVSaveAnywhere.asi"
Write-Host "Settings:  $ini"
Write-Host "Log:       $plugins\IVSaveAnywhere.log"
