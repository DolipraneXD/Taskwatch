$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$out = Join-Path $root 'build'
New-Item -ItemType Directory -Force $out | Out-Null

# GCC links default-manifest.o from its search path; naming our resource object that way
# and searching $out first (-B) replaces MinGW's manifest instead of clashing with it.
Push-Location (Join-Path $root 'res')
try { windres app.rc -O coff -o (Join-Path $out 'default-manifest.o') } finally { Pop-Location }
if ($LASTEXITCODE -ne 0) { throw 'windres failed' }

$sources = (Get-ChildItem (Join-Path $root 'src') -Filter *.cpp).FullName
g++ -std=c++20 -O2 -municode -mwindows -Wall -Wextra -static "-B$out\" `
    $sources `
    -o (Join-Path $out 'Taskwatch.exe') `
    -lcomctl32 -lpdh -lpsapi -luxtheme -lgdi32 -lwtsapi32 -lshlwapi -lshell32 -lole32 -luuid -lcomdlg32 -lversion `
    -liphlpapi -ldxgi -lpowrprof -ldwmapi -lgdiplus -ld3d11 -lmfuuid -lwintrust -lcrypt32 -lwevtapi -lsetupapi
if ($LASTEXITCODE -ne 0) { throw 'g++ failed' }
Write-Host "Built $(Join-Path $out 'Taskwatch.exe')"
