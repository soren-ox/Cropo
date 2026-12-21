#ifndef Payload
  #error Use build-setup.py with a clean Cropo Windows ZIP.
#endif
#define AppVersion GetVersionNumbersString(Payload + "\Cropo.exe")

[Setup]
; Keep the ID and default path stable across releases.
AppId={{18BE0281-7C77-46DA-A78A-BBE44D4955D1}
AppName=Cropo
AppVersion={#AppVersion}
AppVerName=Cropo {#AppVersion}
AppPublisher=soren-ox
AppPublisherURL=https://github.com/soren-ox/Cropo
AppSupportURL=https://github.com/soren-ox/Cropo/issues
AppUpdatesURL=https://soren-ox.github.io/Cropo/
VersionInfoVersion={#AppVersion}
VersionInfoProductVersion={#AppVersion}
VersionInfoDescription=Cropo Setup
VersionInfoProductName=Cropo
SetupIconFile={#Payload}\branding\cropo.ico
UninstallDisplayIcon={app}\Cropo.exe
DefaultDirName={code:DefaultCropoDirectory}
UsePreviousAppDir=yes
DisableDirPage=auto
AppendDefaultDirName=no
DisableProgramGroupPage=yes
UsePreviousTasks=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
WizardStyle=modern
OutputBaseFilename=Cropo-{#AppVersion}-Setup-x64
Compression=lzma2/fast
SolidCompression=yes
CloseApplications=yes
CloseApplicationsFilter=Cropo.exe,*.dll,ffmpeg.exe,*.pyd
RestartApplications=no
Uninstallable=not ExtractOnly
CreateUninstallRegKey=not ExtractOnly
SetupLogging=no
LanguageDetectionMethod=uilanguage
ShowLanguageDialog=auto

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "zhcn"; MessagesFile: "{#ChineseFile}"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Check: not ExtractOnly

[Files]
; Root data is private. Never clean the app directory or record user files in the uninstall log.
Source: "{#Payload}\*"; DestDir: "{app}"; Excludes: "\data\*,\history\*,settings.ini,history.lock"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\Cropo"; Filename: "{app}\Cropo.exe"; WorkingDir: "{app}"; Check: not ExtractOnly
Name: "{userdesktop}\Cropo"; Filename: "{app}\Cropo.exe"; WorkingDir: "{app}"; Tasks: desktopicon; Check: not ExtractOnly

[Run]
Filename: "{app}\Cropo.exe"; WorkingDir: "{app}"; Description: "{cm:LaunchProgram,Cropo}"; Flags: nowait postinstall skipifsilent; Check: not ExtractOnly

[Code]
function ExtractOnly: Boolean;
begin
  { Test unpacking and replacement without shortcuts or uninstall entries. }
  Result := ExpandConstant('{param:EXTRACTONLY|0}') = '1';
end;

function DefaultCropoDirectory(Param: String): String;
var
  Previous, OldVersion: String;
begin
  Result := ExpandConstant('{localappdata}\Programs\Cropo');
  Previous := ExpandConstant('{userdesktop}\Cropo-0.5.9');
  if FileExists(Previous + '\build-info.json') and
     FileExists(Previous + '\Qt6Core.dll') and
     GetVersionNumbersString(Previous + '\Cropo.exe', OldVersion) and
     (Pos('0.5.9.', OldVersion) = 1) then
    Result := Previous;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Existing: String;
  Installed, Incoming: Int64;
begin
  Result := '';
  Existing := ExpandConstant('{app}\Cropo.exe');
  if GetPackedVersion(Existing, Installed) and
     StrToVersion('{#AppVersion}', Incoming) and
     (ComparePackedVersion(Installed, Incoming) > 0) then
  begin
    if ActiveLanguage = 'zhcn' then
      Result := '此文件夹已有较新的 Cropo。请选择其他文件夹。'
    else
      Result := 'This folder contains a newer Cropo version. Choose another folder.';
  end;
end;
