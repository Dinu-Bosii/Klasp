#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif

[Setup]
AppId={{8E2B4B2A-6C4E-4B1B-9F7A-2D8F5E3A1C09}
AppName=VSTMic
AppVersion={#AppVersion}
AppPublisher=VSTMic
AppPublisherURL=https://github.com/Dinu-Bosii/VSTMic
AppSupportURL=https://github.com/Dinu-Bosii/VSTMic/issues
DefaultDirName={localappdata}\VSTMic
DefaultGroupName=VSTMic
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\assets\VSTMic.ico
UninstallDisplayIcon={app}\VSTMic.exe
OutputDir=..\build
OutputBaseFilename=VSTMic-Setup-x64
AppMutex=Local\VSTMic.Tray
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "vcredist"; Description: "Download and install Visual C++ x64 Runtime"; GroupDescription: "Missing prerequisites:"; Check: NeedsVCRedist
Name: "winappruntime"; Description: "Download and install Windows App Runtime 1.7 (x64)"; GroupDescription: "Missing prerequisites:"; Check: NeedsWinAppRuntime

[Files]
Source: "..\build\windows\bin\Release\VSTMic.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\windows\bin\Release\VSTMic.UI.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\windows\bin\Release\VSTMic.Engine.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\windows\bin\Release\VSTMic.Plugin.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\windows\bin\Release\Microsoft.WindowsAppRuntime.Bootstrap.dll"; DestDir: "{app}"; Flags: ignoreversion
; Preserve existing user settings on upgrade.
Source: "..\src\config\defaults.json"; DestDir: "{app}"; DestName: "VSTMic.json"; Flags: onlyifdoesntexist
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\build\windows\_deps\steinberg-src\LICENSE.txt"; DestDir: "{app}"; DestName: "VST3-LICENSE.txt"; Flags: ignoreversion
Source: "..\build\winui\license.txt"; DestDir: "{app}"; DestName: "WinAppSDK-LICENSE.txt"; Flags: ignoreversion
Source: "..\build\winui\NOTICE.txt"; DestDir: "{app}"; DestName: "WinAppSDK-NOTICE.txt"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\VSTMic"; Filename: "{app}\VSTMic.exe"
Name: "{autodesktop}\VSTMic"; Filename: "{app}\VSTMic.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\VSTMic.exe"; Description: "{cm:LaunchProgram,VSTMic}"; Flags: nowait postinstall skipifsilent

[Code]
const
  VCKey = 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64';
  PackagesKey = 'Software\Classes\Local Settings\Software\Microsoft\Windows\CurrentVersion\AppModel\Repository\Packages';
  VCFile = 'vc_redist.x64.exe';
  RuntimeFile = 'WindowsAppRuntimeInstall-x64.exe';

var
  DownloadPage: TDownloadWizardPage;
  RuntimeNeedsRestart: Boolean;

function NeedsVCRedist: Boolean;
var
  Installed, Major, Minor: Cardinal;
begin
  Result := not (
    RegQueryDWordValue(HKLM64, VCKey, 'Installed', Installed) and (Installed = 1) and
    RegQueryDWordValue(HKLM64, VCKey, 'Major', Major) and
    ((Major > 14) or ((Major = 14) and
      RegQueryDWordValue(HKLM64, VCKey, 'Minor', Minor) and (Minor >= 40))));
end;

function NeedsWinAppRuntime: Boolean;
var
  Names: TArrayOfString;
  I: Integer;
  LowerName: String;
begin
  Result := True;
  if RegGetSubkeyNames(HKCU, PackagesKey, Names) then
    for I := 0 to GetArrayLength(Names) - 1 do
    begin
      LowerName := Lowercase(Names[I]);
      if (Pos('microsoft.windowsappruntime.1.7_', LowerName) = 1) and (Pos('_x64__', LowerName) > 0) then
      begin
        Result := False;
        Exit;
      end;
    end;
end;

procedure InitializeWizard;
begin
  DownloadPage := CreateDownloadPage(SetupMessage(msgWizardPreparing), SetupMessage(msgPreparingDesc), nil);
end;

function InstallRuntime(const FileName, Params: String): String;
var
  Code: Integer;
begin
  Result := '';
  if not ShellExec('', ExpandConstant('{tmp}\') + FileName, Params, '', SW_SHOWNORMAL, ewWaitUntilTerminated, Code) then
    Result := Format('Could not start %s. %s (error %d).', [FileName, SysErrorMessage(Code), Code])
  else if Code = 3010 then
    RuntimeNeedsRestart := True
  else if (Code = 1638) and (FileName = VCFile) then
  begin
    if NeedsVCRedist then
      Result := Format('%s reported another installed version (exit code 1638), but Visual C++ x64 14.40+ is still missing. Install the runtime manually and retry setup.', [FileName]);
  end
  else if Code <> 0 then
    Result := Format('%s failed with exit code %d. Install the runtime manually and retry setup.', [FileName, Code]);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  InstallVC, InstallWinApp: Boolean;
begin
  Result := '';
  InstallVC := NeedsVCRedist and WizardIsTaskSelected('vcredist');
  InstallWinApp := NeedsWinAppRuntime and WizardIsTaskSelected('winappruntime');
  if not (InstallVC or InstallWinApp) then
    Exit;

  DownloadPage.Clear;
  if InstallVC then
    DownloadPage.Add('https://aka.ms/vs/17/release/vc_redist.x64.exe', VCFile, '');
  if InstallWinApp then
    DownloadPage.Add('https://aka.ms/windowsappsdk/1.7/latest/windowsappruntimeinstall-x64.exe', RuntimeFile, '');
  if not WizardSilent then
    DownloadPage.Show;
  try
    try
      DownloadPage.Download;
    except
      if DownloadPage.AbortedByUser then
        Result := 'Runtime download cancelled. Retry setup to install the missing prerequisites.'
      else
        Result := 'Runtime download failed. ' + GetExceptionMessage;
      Exit;
    end;
  finally
    if not WizardSilent then
      DownloadPage.Hide;
  end;

  if InstallVC then
  begin
    if WizardSilent then
      Result := InstallRuntime(VCFile, '/install /quiet /norestart')
    else
      Result := InstallRuntime(VCFile, '/install /passive /norestart');
  end;
  if (Result = '') and InstallWinApp then
    Result := InstallRuntime(RuntimeFile, '--quiet');
end;

function NeedRestart: Boolean;
begin
  Result := RuntimeNeedsRestart;
end;
