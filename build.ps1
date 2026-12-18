# Builds build\IVSaveAnywhere.asi (32-bit, like the game) with LLVM-MinGW.
# Install the compiler once with:  winget install MartinStorsjo.LLVM-MinGW.UCRT
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

$cxx = Get-Command i686-w64-mingw32-clang++ -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source
if (-not $cxx) {
    $cxx = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter 'i686-w64-mingw32-clang++.exe' -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty FullName
}
if (-not $cxx) { throw 'i686-w64-mingw32-clang++ not found. Run: winget install MartinStorsjo.LLVM-MinGW.UCRT' }

New-Item -ItemType Directory -Force "$root\build" | Out-Null
$ErrorActionPreference = 'Continue'  # compiler warnings go to stderr
& $cxx -std=c++20 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers `
    -shared -static -static-libgcc -static-libstdc++ -s `
    -o "$root\build\IVSaveAnywhere.asi" "$root\src\IVSaveAnywhere.cpp" `
    -lshell32 -luser32
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
Write-Host "Built $root\build\IVSaveAnywhere.asi"
