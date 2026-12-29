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
Filename: "{tmp}\vc_redist.x64.exe"; Parameters: "/install /passive /norestart"; StatusMsg: "Installing Visual C++ x64 Runtime..."; Tasks: vcredist; Flags: waituntilterminated shellexec
Filename: "{tmp}\WindowsAppRuntimeInstall-x64.exe"; Parameters: "--quiet"; StatusMsg: "Installing Windows App Runtime 1.7..."; Tasks: winappruntime; Flags: waituntilterminated shellexec
Filename: "{app}\VSTMic.exe"; Description: "{cm:LaunchProgram,VSTMic}"; Flags: nowait postinstall skipifsilent

[Code]
var
  DownloadPage: TDownloadWizardPage;

function NeedsVCRedist: Boolean;
var
  Installed: Cardinal;
begin
  Result := not (RegQueryDWordValue(HKLM64, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Installed', Installed) and (Installed = 1));
end;

function HasWinAppRuntimeInKey(RootKey: Integer; const SubKey: String): Boolean;
var
  Names: TArrayOfString;
  I: Integer;
  LowerName: String;
begin
  Result := False;
  if RegGetSubkeyNames(RootKey, SubKey, Names) then
  begin
    for I := 0 to GetArrayLength(Names) - 1 do
    begin
      LowerName := Lowercase(Names[I]);
      if (Pos('microsoft.windowsappruntime.1.7_', LowerName) = 1) and (Pos('_x64__', LowerName) > 0) then
      begin
        Result := True;
        Exit;
      end;
    end;
  end;
end;

function NeedsWinAppRuntime: Boolean;
begin
  Result := not (
    HasWinAppRuntimeInKey(HKLM64, 'SOFTWARE\Classes\Local Settings\Software\Microsoft\Windows\CurrentVersion\AppModel\PackageRepository\Packages') or
    HasWinAppRuntimeInKey(HKCU, 'Software\Classes\Local Settings\Software\Microsoft\Windows\CurrentVersion\AppModel\Repository\Packages')
  );
end;

procedure InitializeWizard;
begin
  DownloadPage := CreateDownloadPage(SetupMessage(msgWizardPreparing), SetupMessage(msgPreparingDesc), nil);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = wpReady) and (WizardIsTaskSelected('vcredist') or WizardIsTaskSelected('winappruntime')) then
  begin
    DownloadPage.Clear;
    if WizardIsTaskSelected('vcredist') then
      DownloadPage.Add('https://aka.ms/vs/17/release/vc_redist.x64.exe', 'vc_redist.x64.exe', '');
    if WizardIsTaskSelected('winappruntime') then
      DownloadPage.Add('https://aka.ms/windowsappsdk/1.7/latest/windowsappruntimeinstall-x64.exe', 'WindowsAppRuntimeInstall-x64.exe', '');
    DownloadPage.Show;
    try
      try
        DownloadPage.Download;
      except
        if DownloadPage.AbortedByUser then
          Log('Runtime download aborted by user.')
        else
          SuppressibleMsgBox(AddPeriod(GetExceptionMessage), mbCriticalError, MB_OK, IDOK);
        Result := False;
      end;
    finally
      DownloadPage.Hide;
    end;
  end;
end;
