; Desktop Snow installer: per-user, no admin rights, updates over a running app.
#ifndef AppVersion
  #define AppVersion "1.4.0"
#endif

[Setup]
; A stable AppId keeps upgrades landing in the same place and reusing the same
; uninstall entry.
AppId={{6C3E1B24-8F1A-4D7B-9E52-2A7C0F5B63D1}
AppName=Desktop Snow
AppVersion={#AppVersion}
AppVerName=Desktop Snow {#AppVersion}
DefaultDirName={localappdata}\Programs\DesktopSnow
DefaultGroupName=Desktop Snow
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
OutputDir=..\dist\installer
OutputBaseFilename=DesktopSnow-Setup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\res\snow.ico
UninstallDisplayIcon={app}\DesktopSnow.exe
UninstallDisplayName=Desktop Snow
; Restart Manager closes a running copy. The in-app updater exits on its own,
; so it explicitly requests a relaunch in [Run].
CloseApplications=yes
CloseApplicationsFilter=DesktopSnow.exe
RestartApplications=yes
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "startwithwindows"; Description: "Start with Windows (launch Desktop Snow at sign-in)"; GroupDescription: "Startup:"; Flags: unchecked

[Files]
Source: "..\dist\DesktopSnow.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Desktop Snow"; Filename: "{app}\DesktopSnow.exe"
Name: "{autodesktop}\Desktop Snow"; Filename: "{app}\DesktopSnow.exe"; Tasks: desktopicon

[Registry]
; The same value the app itself writes for its "launch at startup" setting, so
; the two never disagree; uninstalling clears it either way.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "DesktopSnow"; \
    ValueData: """{app}\DesktopSnow.exe"""; Tasks: startwithwindows; Check: KeepStartupOnUpdate
; Also clear startup if it was enabled later from the app settings.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "DesktopSnow"; Flags: uninsdeletevalue

[Run]
Filename: "{app}\DesktopSnow.exe"; Description: "{cm:LaunchProgram,Desktop Snow}"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\DesktopSnow.exe"; Parameters: "--update-relaunch"; WorkingDir: "{app}"; Flags: nowait skipifnotsilent; Check: RelaunchAfterUpdate

[Code]
function RelaunchAfterUpdate: Boolean;
begin
  Result := ExpandConstant('{param:DSNOWRELAUNCH|0}') = '1';
end;

function KeepStartupOnUpdate: Boolean;
begin
  Result := True;
  { Use the actual Run value for a silent in-app update, not a remembered
    installer task. The old v1.3.4 updater only explicitly merged this task
    when it was enabled. If the user disabled startup in the app after the
    original install, Setup must not recreate it. Manual Setup still honors
    the task selected by the person. }
  if WizardSilent and RelaunchAfterUpdate then
    Result := RegValueExists(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'DesktopSnow');
end;
