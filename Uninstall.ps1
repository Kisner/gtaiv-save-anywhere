# Removes IVSaveAnywhere from GTA IV. Your game saves are not touched.
param([string]$GameDir, [switch]$RemoveRecords)
$ErrorActionPreference = 'Stop'
if (-not $GameDir) {
    $installer = Get-Content (Join-Path $PSScriptRoot 'Install.ps1') -Raw
    $fn = [regex]::Match($installer, '(?s)function Find-GameDir \{.*?\n\}').Value
    Invoke-Expression $fn
    $GameDir = Find-GameDir
}
if (-not $GameDir) { throw 'GTA IV not found. Run again with -GameDir "<folder that has GTAIV.exe>".' }
if (Get-Process GTAIV -ErrorAction SilentlyContinue) { throw 'GTA IV is running. Close it first.' }

$plugins = Join-Path $GameDir 'plugins'
foreach ($f in 'IVSaveAnywhere.asi', 'IVSaveAnywhere.ini', 'IVSaveAnywhere.log', 'IVSaveAnywhere.log.old') {
    $p = Join-Path $plugins $f
    if (Test-Path $p) { Remove-Item $p; Write-Host "Removed $p" }
}
if ($RemoveRecords) {
    $records = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Rockstar Games\GTA IV\IVSaveAnywhere'
    if (Test-Path $records) { Remove-Item $records -Recurse; Write-Host "Removed $records" }
}
