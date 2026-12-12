# Builds build\installer\TaskwatchSetup-<version>.exe and its SHA256SUMS.txt from build\Taskwatch.exe.
param(
    # Version to stamp on the installer; defaults to the version inside Taskwatch.exe.
    [string]$Version = ''
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$exe = Join-Path $here '..\build\Taskwatch.exe'
if (-not (Test-Path $exe)) { throw 'build\Taskwatch.exe not found; run build.ps1 first' }
if (-not $Version) { $Version = (Get-Item $exe).VersionInfo.ProductVersion }
$Version = $Version.TrimStart('v')

$iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
          "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw 'Inno Setup 6 (ISCC.exe) not found; install it with: winget install JRSoftware.InnoSetup' }

& $iscc /Q "/DAppVersion=$Version" (Join-Path $here 'Taskwatch.iss')
if ($LASTEXITCODE -ne 0) { throw 'ISCC failed' }

$outDir = Join-Path $here '..\build\installer'
$setup = Join-Path $outDir "TaskwatchSetup-$Version.exe"
$hash = (Get-FileHash $setup -Algorithm SHA256).Hash.ToLower()
# The format sha256sum writes; Taskwatch's updater reads it to check the download.
Set-Content (Join-Path $outDir 'SHA256SUMS.txt') "$hash  TaskwatchSetup-$Version.exe" -Encoding ascii -NoNewline
Write-Host "Built $setup"
Write-Host "SHA-256 $hash"
