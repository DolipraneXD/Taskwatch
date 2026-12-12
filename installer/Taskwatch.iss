; Taskwatch installer (Inno Setup 6). Build with installer\build-installer.ps1 after build.ps1.
; Installs for all users into Program Files. Updates run it silently with /RELAUNCH, which starts
; Taskwatch again once the files are replaced.

#define ExeFile AddBackslash(SourcePath) + "..\build\Taskwatch.exe"
#ifndef AppVersion
  #define AppVersion GetStringFileInfo(ExeFile, "ProductVersion")
#endif

[Setup]
; Fixed AppId: every version installs over the same entry, so an update replaces the old one.
AppId={{6E0B5A4C-6E64-4C1A-9C8E-3D3C5B8E7A21}
AppName=Taskwatch
AppVersion={#AppVersion}
AppVerName=Taskwatch {#AppVersion}
AppPublisher=DolipraneXD
AppPublisherURL=https://github.com/DolipraneXD/Taskwatch-releases
AppUpdatesURL=https://github.com/DolipraneXD/Taskwatch-releases/releases
DefaultDirName={autopf}\Taskwatch
DefaultGroupName=Taskwatch
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir=..\build\installer
OutputBaseFilename=TaskwatchSetup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\Taskwatch.exe
UninstallDisplayName=Taskwatch
VersionInfoVersion={#AppVersion}
VersionInfoProductName=Taskwatch
VersionInfoDescription=Taskwatch installer
; Taskwatch closes itself before an update; anything still holding the files is closed too.
CloseApplications=force
RestartApplications=no

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: unchecked

[Files]
Source: "..\build\Taskwatch.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Taskwatch"; Filename: "{app}\Taskwatch.exe"
Name: "{autodesktop}\Taskwatch"; Filename: "{app}\Taskwatch.exe"; Tasks: desktopicon

[Run]
; Interactive install: offer to start it. Update (silent with /RELAUNCH): start it again automatically.
Filename: "{app}\Taskwatch.exe"; Description: "Start Taskwatch"; Flags: nowait postinstall skipifsilent
Filename: "{app}\Taskwatch.exe"; Flags: nowait; Check: IsRelaunch

[UninstallRun]
; If Ctrl+Shift+Esc was set to open this copy of Taskwatch, give it back to Windows Task Manager.
Filename: "{app}\Taskwatch.exe"; Parameters: "--uninstall-cleanup"; Flags: runhidden waituntilterminated; RunOnceId: "RestoreTaskManager"

; Settings (HKCU\Software\Taskwatch) and data (%LOCALAPPDATA%\Taskwatch) are kept, so a reinstall picks them up.

[Code]
function IsRelaunch: Boolean;
begin
  Result := WizardSilent and (Pos('/RELAUNCH', Uppercase(GetCmdTail)) > 0);
end;

{ Taskwatch exits right after starting an update; give it a few seconds to let go of its files. }
function InitializeSetup: Boolean;
var
  i: Integer;
begin
  i := 0;
  while CheckForMutexes('Local\Taskwatch.SingleInstance') and (i < 20) do
  begin
    Sleep(500);
    i := i + 1;
  end;
  Result := True;
end;
