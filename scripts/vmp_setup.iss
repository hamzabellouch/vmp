; Inno Setup installer script for VMP (Video Max Player) on Windows

#define MyAppName "VMP"
#define MyAppVersion "0.0.5-beta"
#define MyAppPublisher "Hamza Bellouch"
#define MyAppURL "https://github.com/hamzabellouch/vmp"
#define MyAppExeName "VMP.exe"

[Setup]
AppId={{8E9B7D4A-4C21-4E93-B5D1-91F4A7C20050}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={autopf}\{#MyAppName}
DisableProgramGroupPage=yes
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SetupIconFile=..\desktop\assets\icons\vmp_app_icon.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
OutputDir=..\dist
OutputBaseFilename=VMP-v{#MyAppVersion}-Windows-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "associatevideo"; Description: "Register VMP for video files (.mp4, .mkv, .avi, .mov, .webm, .flv, .ts, .wmv)"; GroupDescription: "File Associations:"

[Files]
Source: "..\build\desktop\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\desktop\scripts\vmp_yt_resolve.py"; DestDir: "{app}\scripts"; Flags: ignoreversion skipifsourcedoesntexist

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
; Register VMP as a video-only application (never register image formats)
Root: HKA; Subkey: "Software\Classes\VMP.VideoFile"; ValueType: string; ValueName: ""; ValueData: "VMP Video File"; Flags: uninsdeletekey; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\VMP.VideoFile\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#MyAppExeName},0"; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\VMP.VideoFile\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: associatevideo

Root: HKA; Subkey: "Software\Classes\Applications\{#MyAppExeName}"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "VMP"; Flags: uninsdeletekey; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\Applications\{#MyAppExeName}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: associatevideo

Root: HKA; Subkey: "Software\Classes\.mp4\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\.mkv\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\.avi\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\.mov\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\.webm\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\.flv\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\.m4v\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\.ts\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\.wmv\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo
Root: HKA; Subkey: "Software\Classes\.ogv\OpenWithProgids"; ValueType: string; ValueName: "VMP.VideoFile"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatevideo

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
