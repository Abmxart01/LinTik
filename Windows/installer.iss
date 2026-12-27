; LinTik - Simple 1-Click Installer for OBS Studio 33 (Windows 64-bit)
; Installs directly to C:\ProgramData\obs-studio\plugins\lintik\

#ifndef MyAppVersion
  #define MyAppVersion "2.0.0"
#endif
#ifndef ObsTag
  #define ObsTag "OBS33"
#endif
#ifndef ObsRangeLabel
  #define ObsRangeLabel "OBS Studio 33"
#endif
#ifndef ObsMinMajor
  #define ObsMinMajor 33
#endif
#ifndef PluginStageDir
  #define PluginStageDir "dist\lintik"
#endif

#define MyAppName "LinTik - TikTok Live for OBS Studio"
#define MyAppShortName "LinTik"
#define MyAppPublisher "LinTik (based on TikLite by sergioregar)"
#define MyAppURL "https://github.com/sergioregar/TikLite"

[Setup]
AppId={{8F6C2B54-9D3E-4A2C-B7C1-5E1A94D3F101}
AppMutex=LinTikSetupSingleInstanceMutex
AppName={#MyAppName}
AppVersion={#MyAppVersion}
VersionInfoVersion={#MyAppVersion}.0
AppVerName={#MyAppShortName} {#MyAppVersion} ({#ObsRangeLabel})
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}/issues
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={commonappdata}\obs-studio\plugins\lintik
UsePreviousAppDir=no
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
DisableWelcomePage=no
WizardStyle=modern
PrivilegesRequired=admin
UsedUserAreasWarning=no
#if VER >= EncodeVer(7, 0, 0)
SetupArchitecture=x64
#endif
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
Compression=lzma2/max
SolidCompression=yes
CloseApplications=yes
RestartApplications=no
OutputDir=dist
OutputBaseFilename=LinTik-{#MyAppVersion}-{#ObsTag}-Setup
UninstallDisplayName={#MyAppName}
UninstallFilesDir={app}\uninstall

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Messages]
WelcomeLabel1=Install LinTik for {#ObsRangeLabel}
WelcomeLabel2=This will automatically install the LinTik plugin into OBS Studio.%n%nPlease close OBS Studio before continuing.
FinishedHeadingLabel=LinTik Installed!
FinishedLabel=LinTik has been installed into OBS Studio.%n%nHow to use:%n1. Open {#ObsRangeLabel}%n2. Go to Settings -> Stream -> Service -> select "TikTok Live"%n3. Click "Connect Account" and press OK%n4. Press "Start Streaming" to go live on TikTok!

[InstallDelete]
; Remove TikLite (LinTik replaces it and refuses to load next to it) and any per-user duplicate.
; Settings live in plugin_config and are not touched.
Type: filesandordirs; Name: "{userappdata}\obs-studio\plugins\tiklite"
Type: filesandordirs; Name: "{userappdata}\obs-studio\plugins\lintik"
Type: filesandordirs; Name: "{commonappdata}\obs-studio\plugins\tiklite"

[Files]
Source: "{#PluginStageDir}\bin\64bit\lintik.dll"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion
Source: "{#PluginStageDir}\data\locale\en-US.ini"; DestDir: "{app}\data\locale"; Flags: ignoreversion

[Code]
function IsObsRunning(): Boolean;
var
  WbemLocator, WMIService, Processes: Variant;
  ResultCode: Integer;
begin
  Result := False;
  try
    WbemLocator := CreateOleObject('WbemScripting.SWbemLocator');
    WMIService := WbemLocator.ConnectServer('.', 'root\cimv2');
    Processes := WMIService.ExecQuery('SELECT ProcessId FROM Win32_Process WHERE Name = ''obs64.exe''');
    Result := (Processes.Count > 0);
  except
    // Fallback only if WMI service is disabled on stripped Windows builds
    if Exec(ExpandConstant('{cmd}'), '/C tasklist /NH /FI "IMAGENAME eq obs64.exe" | find /I "obs64.exe" >nul', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    begin
      Result := (ResultCode = 0);
    end;
  end;
end;

function FindInstalledObsExe(): String;
var
  ObsDir, Candidate: String;
begin
  Result := '';
  if RegQueryStringValue(HKLM64, 'SOFTWARE\OBS Studio', '', ObsDir) or
     RegQueryStringValue(HKLM32, 'SOFTWARE\OBS Studio', '', ObsDir) then
  begin
    Candidate := AddBackslash(ObsDir) + 'bin\64bit\obs64.exe';
    if FileExists(Candidate) then
    begin
      Result := Candidate;
      Exit;
    end;
  end;
  Candidate := ExpandConstant('{autopf64}\obs-studio\bin\64bit\obs64.exe');
  if FileExists(Candidate) then
  begin
    Result := Candidate;
  end;
end;

function HasVcRuntimeX64(ObsExe: String): Boolean;
var
  InstalledVal: Cardinal;
begin
  Result := False;

  // 1. Check real 64-bit System32\vcruntime140_1.dll
#if VER >= EncodeVer(7, 0, 0)
  // Native 64-bit Setup (SetupArchitecture=x64): {sys} resolves directly to 64-bit System32
  if FileExists(ExpandConstant('{sys}\vcruntime140_1.dll')) then
  begin
    Result := True;
    Exit;
  end;
#else
  // 32-bit Setup (Inno Setup 6): use Sysnative to bypass WOW64 redirection
  if FileExists(ExpandConstant('{win}\Sysnative\vcruntime140_1.dll')) then
  begin
    Result := True;
    Exit;
  end;
#endif

  // 2. Check Visual C++ 2015-2022 Redistributable (x64) registry key
  if (RegQueryDWordValue(HKLM64, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Installed', InstalledVal) and (InstalledVal = 1)) or
     (RegQueryDWordValue(HKLM32, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Installed', InstalledVal) and (InstalledVal = 1)) then
  begin
    Result := True;
    Exit;
  end;

  // 3. Fallback: portable OBS build with VC++ runtime colocated next to obs64.exe
  if (ObsExe <> '') and FileExists(AddBackslash(ExtractFileDir(ObsExe)) + 'vcruntime140_1.dll') then
  begin
    Result := True;
  end;
end;

function InitializeSetup(): Boolean;
var
  Resp: Integer;
  ObsExe: String;
  MS, LS, Major, Minor: Cardinal;
begin
  Result := True;

  while IsObsRunning() do
  begin
    Resp := MsgBox(
      'OBS Studio is currently running.' + #13#10 + #13#10 +
      'Please close OBS Studio first, then click Retry to continue installing LinTik.',
      mbInformation, MB_RETRYCANCEL);
    if Resp = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
  end;

  // Warn if installed OBS Studio is older than target minimum major version (ABI mismatch)
  ObsExe := FindInstalledObsExe();
  if (ObsExe <> '') and GetVersionNumbers(ObsExe, MS, LS) then
  begin
    Major := MS shr 16;
    Minor := MS and $FFFF;
    if Major < {#ObsMinMajor} then
    begin
      Resp := MsgBox(
        'OBS Studio ' + IntToStr(Major) + '.' + IntToStr(Minor) + ' was detected, ' +
        'but this build of LinTik requires OBS Studio {#ObsMinMajor}.0 or newer.' + #13#10 + #13#10 +
        'LinTik may fail to load on older OBS versions. Continue installing anyway?',
        mbInformation, MB_YESNO);
      if Resp = IDNO then
      begin
        Result := False;
        Exit;
      end;
    end;
  end;

  // Check Visual C++ 2015-2022 Redistributable (x64) runtime required by lintik.dll
  if not HasVcRuntimeX64(ObsExe) then
  begin
    Resp := MsgBox(
      'Microsoft Visual C++ 2015-2022 Redistributable (x64) (vcruntime140_1.dll) was not found.' + #13#10 + #13#10 +
      'LinTik requires this runtime to load in OBS Studio. Continue installing anyway?',
      mbInformation, MB_YESNO);
    if Resp = IDNO then
    begin
      Result := False;
      Exit;
    end;
  end;
end;

function InitializeUninstall(): Boolean;
var
  Resp: Integer;
begin
  Result := True;
  while IsObsRunning() do
  begin
    Resp := MsgBox(
      'OBS Studio is currently running.' + #13#10 + #13#10 +
      'Please close OBS Studio first, then click Retry to uninstall LinTik.',
      mbInformation, MB_RETRYCANCEL);
    if Resp = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
  end;
end;
