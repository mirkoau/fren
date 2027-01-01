; fren installer (Inno Setup 6). Built by `cmake --build build --config Release --target installer`,
; which passes AppVersion and BinDir; both have defaults so ISCC can also be run by hand.

#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif
#ifndef BinDir
  #define BinDir AddBackslash(SourcePath) + "..\build\Release"
#endif

[Setup]
AppId={{6F1E2B8C-3D4A-4C5E-9B7F-2A8D1C0E5F43}
AppName=fren
AppVersion={#AppVersion}
AppPublisherURL=https://github.com/mirkoau/fren
DefaultDirName={autopf}\fren
; Per-user install: no admin prompt, lands in %LOCALAPPDATA%\Programs\fren by default.
PrivilegesRequired=lowest
DisableWelcomePage=yes
DisableDirPage=no
DisableProgramGroupPage=yes
DisableReadyPage=yes
WizardStyle=modern
SetupIconFile=..\res\fren.ico
UninstallDisplayIcon={app}\fren.exe
UninstallDisplayName=fren
OutputBaseFilename=fren-setup
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; fren is closed by the [Code] below instead of the Restart Manager prompt.
CloseApplications=no

[Tasks]
Name: startup; Description: "Open fren when Windows starts"

[Files]
Source: "{#BinDir}\fren.exe"; DestDir: "{app}"; Flags: ignoreversion
#if FileExists(BinDir + "\fren_svc.exe")
Source: "{#BinDir}\fren_svc.exe"; DestDir: "{app}"; Flags: ignoreversion
#endif

[Icons]
Name: "{autoprograms}\fren"; Filename: "{app}\fren.exe"

[Registry]
; fren reads this entry at launch to decide whether startup is on, so unticking the box
; on an upgrade also has to remove an entry left by an earlier install.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "fren"; ValueData: """{app}\fren.exe"""; Tasks: startup; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "fren"; Tasks: not startup; Flags: deletevalue uninsdeletevalue

[Run]
Filename: "{app}\fren.exe"; Description: "Open fren now"; Flags: nowait postinstall skipifsilent

[Code]
procedure CloseFren;
var
  Code: Integer;
begin
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM fren.exe', '', SW_HIDE, ewWaitUntilTerminated, Code);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  CloseFren;
  Result := '';
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Code: Integer;
begin
  if CurUninstallStep = usUninstall then begin
    CloseFren;
    { The optional indexing service lives under Program Files; fren.exe removes it
      (asking for admin permission) while it is still here to do so. }
    if RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\fren-indexer') then
      Exec(ExpandConstant('{app}\fren.exe'), '--uninstall-service', '', SW_SHOW, ewWaitUntilTerminated, Code);
  end;
end;
