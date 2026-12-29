; Windows installer for obs-longpipe-background (Inno Setup 6).
; Installs into OBS's per-machine plugin folder, which OBS 28 and later read on start.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\release\RelWithDebInfo"
#endif

[Setup]
AppId={{5E0C1B6E-1F7B-4C1E-9C55-6B7B2F0A8D41}
AppName=Longpipe Background Removal for OBS
AppVersion={#AppVersion}
AppPublisher=RSM Smart Music & Dance Academy
AppPublisherURL=https://github.com/rsm-faculty/obs-longpipe-background
DefaultDirName={commonappdata}\obs-studio\plugins\obs-longpipe-background
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputBaseFilename=obs-longpipe-background-{#AppVersion}-windows-x64-installer
Compression=lzma2/max
SolidCompression=yes
LicenseFile=..\LICENSE
UninstallDisplayName=Longpipe Background Removal for OBS
WizardStyle=modern
CloseApplications=yes
CloseApplicationsFilter=obs64.exe

[Files]
Source: "{#SourceDir}\obs-longpipe-background\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Run]
; Opens OBS again after an update started from inside OBS (the installer closed it).
Filename: "{reg:HKLM\SOFTWARE\OBS Studio,|}\bin\64bit\obs64.exe"; WorkingDir: "{reg:HKLM\SOFTWARE\OBS Studio,|}\bin\64bit"; Description: "Open OBS"; Flags: nowait postinstall skipifdoesntexist runasoriginaluser

[Code]
function InitializeSetup(): Boolean;
begin
  Result := True;
  if CheckForMutexes('OBSStudioCore') then
    MsgBox('Please close OBS before continuing. It needs to restart to pick up the plugin.', mbInformation, MB_OK);
end;
