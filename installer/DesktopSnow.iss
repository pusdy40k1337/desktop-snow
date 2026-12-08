; Desktop Snow installer: per-user, no admin rights, updates over a running app.
#ifndef AppVersion
  #define AppVersion "1.2.49-pre"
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
; Quietly close the running app (Restart Manager), then bring it back after
; the files are replaced: an in-app update is just the installer running with
; /VERYSILENT /CLOSEAPPLICATIONS /RESTARTAPPLICATIONS.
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
    ValueData: """{app}\DesktopSnow.exe"""; Tasks: startwithwindows; Flags: uninsdeletevalue

[Run]
Filename: "{app}\DesktopSnow.exe"; Description: "{cm:LaunchProgram,Desktop Snow}"; Flags: nowait postinstall skipifsilent
