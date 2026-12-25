; BloodKnob Inno Setup script (per-user, no admin).
#define MyAppName "BloodKnob"
#define MyAppVersion "0.3.0"
[Setup]
AppId={{7B8E2E10-4C6A-4E5B-9A21-BLOODKNOB01}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher=Leomar Salazar
DefaultDirName={localappdata}\Programs\BloodKnob
DefaultGroupName=BloodKnob
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
OutputDir=..\dist
OutputBaseFilename=BloodKnob-Setup-{#MyAppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\BloodKnob.exe

[Languages]
Name: "es"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "autostart"; Description: "Iniciar BloodKnob con Windows"; GroupDescription: "Arranque:"

[Files]
Source: "..\dist\BloodKnob.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\themes\*.json"; DestDir: "{userappdata}\BloodKnob\themes"; Flags: ignoreversion
Source: "..\assets\bloodknob.ico"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\BloodKnob"; Filename: "{app}\BloodKnob.exe"; IconFilename: "{app}\bloodknob.ico"
Name: "{group}\Configuracion de BloodKnob"; Filename: "{app}\BloodKnob.exe"; Parameters: "--config"
Name: "{autodesktop}\BloodKnob"; Filename: "{app}\BloodKnob.exe"; IconFilename: "{app}\bloodknob.ico"

[Run]
Filename: "{app}\BloodKnob.exe"; Description: "Iniciar BloodKnob ahora"; Flags: nowait postinstall skipifsilent; Tasks: autostart

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "BloodKnob"; ValueData: """{app}\BloodKnob.exe"""; Flags: uninsdeletevalue; Tasks: autostart