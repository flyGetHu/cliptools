; Inno Setup installer script for cliptools (per-user install, no admin required).
; Build with installer\build-installer.ps1, which injects the application icon
; and JetBrains Mono (SIL OFL 1.1) PE resources into build\cliptools.exe first.

#define AppName "cliptools"
#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef AppVersionQuad
  #define AppVersionQuad "0.1.0.0"
#endif

[Setup]
AppId={{C5FA8838-3C03-4C30-8BE5-DF401EC94BF5}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=flygethu
DefaultDirName={autopf}\cliptools
DefaultGroupName=cliptools
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\build
OutputBaseFilename=cliptools-{#AppVersion}-setup
SetupIconFile=..\platform\win\cliptools.ico
UninstallDisplayIcon={app}\cliptools.exe
UninstallDisplayName={#AppName} {#AppVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no
AllowNoIcons=yes
VersionInfoVersion={#AppVersionQuad}
VersionInfoProductName={#AppName}
VersionInfoDescription={#AppName} Setup
VersionInfoCompany=flygethu

[Languages]
Name: "chinesesimplified"; MessagesFile: "ChineseSimplified.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "..\build\cliptools.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\cliptools"; Filename: "{app}\cliptools.exe"; IconFilename: "{app}\cliptools.exe"
Name: "{autodesktop}\cliptools"; Filename: "{app}\cliptools.exe"; IconFilename: "{app}\cliptools.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\cliptools.exe"; Description: "{cm:LaunchProgram,cliptools}"; Flags: nowait postinstall skipifsilent

[Code]
const
  CT_WM_CLOSE = $0010;

function FindWindowW(lpClassName, lpWindowName: String): HWND;
  external 'FindWindowW@user32.dll stdcall';
function PostMessageW(hWnd: HWND; Msg: UINT; wParam, lParam: LongInt): BOOL;
  external 'PostMessageW@user32.dll stdcall';

// The tray app keeps a hidden top-level window after the panel hides, so ask it
// to exit gracefully (flushing drafts) before install/upgrade/uninstall touches its files.
function CloseRunningWindow(Title: String): Boolean;
var
  Hwnd: HWND;
  Waited: Integer;
  ResultCode: Integer;
begin
  Result := True;
  Hwnd := FindWindowW('BloodUiWindowClass', Title);
  if Hwnd = 0 then Exit;
  Log('Requesting running cliptools to close.');
  PostMessageW(Hwnd, CT_WM_CLOSE, 0, 0);
  Waited := 0;
  while (FindWindowW('BloodUiWindowClass', Title) <> 0) and (Waited < 50) do
  begin
    Sleep(100);
    Waited := Waited + 1;
  end;
  if FindWindowW('BloodUiWindowClass', Title) <> 0 then
  begin
    Log('cliptools did not exit within 5 seconds; terminating process.');
    Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM cliptools.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    Waited := 0;
    while (FindWindowW('BloodUiWindowClass', Title) <> 0) and (Waited < 30) do
    begin
      Sleep(100);
      Waited := Waited + 1;
    end;
    Result := FindWindowW('BloodUiWindowClass', Title) = 0;
  end;
end;

function CloseRunningApp(): Boolean;
begin
  Result := CloseRunningWindow('cliptools') and CloseRunningWindow('cliptools · API');
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then
  begin
    if not CloseRunningApp() then
      Log('Warning: cliptools window is still open.');
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
  begin
    if not CloseRunningApp() then
      Log('Warning: cliptools window is still open.');
    // Remove the per-user autostart entries managed by the settings switch.
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'cliptools');
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run', 'cliptools');
  end;
end;
