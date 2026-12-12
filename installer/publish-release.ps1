# Builds Taskwatch at the given version and publishes its installer to the public DolipraneXD/Taskwatch-releases
# repository, where Taskwatch's updater looks. Uses your own `gh` login. CI does the same on version tags when
# the RELEASES_TOKEN secret is set; this script is for publishing from this PC.
param(
    [Parameter(Mandatory)][string]$Version,
    # Release notes shown in Taskwatch's update window and on the release page (Markdown).
    [Parameter(Mandatory)][string]$NotesFile
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$Version = $Version.TrimStart('v')
if (-not (Test-Path $NotesFile)) { throw "Notes file not found: $NotesFile" }

& (Join-Path $root 'build.ps1') -Version $Version
& (Join-Path $root 'installer\build-installer.ps1') -Version $Version

$dir = Join-Path $root 'build\installer'
$setup = Join-Path $dir "TaskwatchSetup-$Version.exe"
$sums = Join-Path $dir 'SHA256SUMS.txt'
# Taskwatch's update window shows this file; uploaded with the installer so it is never briefly missing.
$notes = Join-Path $dir 'RELEASE_NOTES.md'
Copy-Item $NotesFile $notes -Force
gh release create "v$Version" --repo DolipraneXD/Taskwatch-releases --title "Taskwatch $Version" --notes-file $NotesFile $setup $sums $notes
if ($LASTEXITCODE -ne 0) { throw 'gh release create failed' }
Write-Host "Published Taskwatch $Version to https://github.com/DolipraneXD/Taskwatch-releases/releases/tag/v$Version"
