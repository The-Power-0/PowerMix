; PowerMix desktop alpha, Windows x64. Uses the pinned upstream USB/IP dependency; no first-party driver.
#define AppVersion "0.11.0"
#define DriverVersion "0.9.8.1"
#define DriverFile "USBip-0.9.8.1-x64.exe"
#define DriverUrl "https://github.com/vadimgrn/usbip-win2/releases/download/v.0.9.8.1/USBip-0.9.8.1-x64.exe"
#define DriverSHA "38cad6d4432b52d5bb9409d9ad03b72fdffc4ada4cd3a48fbeca1a2752a8518a"
[Setup]
AppId={{8FBA3D37-080F-42B4-92CD-A86604DAD695}
AppName=PowerMix
AppVersion={#AppVersion}
AppPublisher=The-Power-0
AppPublisherURL=https://github.com/The-Power-0/PowerMix
DefaultDirName={autopf}\PowerMix
DefaultGroupName=PowerMix
UninstallDisplayIcon={app}\PowerMixLocalUI.exe
PrivilegesRequired=admin
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
MinVersion=10.0.18362
WizardStyle=modern
SetupIconFile=..\assets\PowerMix.ico
DisableProgramGroupPage=yes
DisableWelcomePage=no
OutputDir=..\installer-dist
OutputBaseFilename=PowerMix-0.11.0-alpha-Setup-x64
Compression=lzma2
SolidCompression=yes
CloseApplications=yes
RestartApplications=no
SetupLogging=yes
[Files]
Source: "..\setup-input\PowerMixLocalUI.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\setup-input\PowerMix.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\setup-input\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\setup-input\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\setup-input\docs\*"; DestDir: "{app}\docs"; Flags: ignoreversion recursesubdirs
Source: "..\setup-input\virtual-cables\*"; DestDir: "{app}\virtual-cables"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\setup-input\assets\*.svg"; DestDir: "{app}\assets"; Flags: ignoreversion
[Icons]
Name: "{group}\PowerMix"; Filename: "{app}\PowerMixLocalUI.exe"
Name: "{group}\PowerMix Audio Lab"; Filename: "{app}\PowerMix.exe"
Name: "{group}\Uninstall PowerMix"; Filename: "{uninstallexe}"
Name: "{commondesktop}\PowerMix"; Filename: "{app}\PowerMixLocalUI.exe"; Tasks: desktopicon
[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked
[Run]
Filename: "{app}\PowerMixLocalUI.exe"; Description: "Open PowerMix"; Flags: postinstall nowait skipifsilent runasoriginaluser; Check: CanLaunch
[Code]
var
  DriverPage: TInputOptionWizardPage;
  DownloadPage: TDownloadWizardPage;
  DriverRestart: Boolean;
  DriverAttempted: Boolean;

type
  TCodeIntegrityInfo = record
    Length: Cardinal;
    Options: Cardinal;
  end;

function NtQuerySystemInformation(InfoClass: Integer; var Info: TCodeIntegrityInfo;
  Size: Cardinal; var Returned: Cardinal): Integer;
  external 'NtQuerySystemInformation@ntdll.dll stdcall';

function NormalCodeIntegrity: Boolean;
var Info: TCodeIntegrityInfo; Returned: Cardinal;
begin
  Info.Length := SizeOf(Info);
  Info.Options := 0;
  Returned := 0;
  Result := (NtQuerySystemInformation(103, Info, SizeOf(Info), Returned) = 0) and
    ((Info.Options and 1) <> 0) and ((Info.Options and 2) = 0);
end;

function CanLaunch: Boolean;
begin
  Result := not DriverRestart;
end;

function ExistingUSBIP: Boolean;
begin
  Result := FileExists(ExpandConstant('{pf64}\USBip\usbip.exe')) or
    FileExists(ExpandConstant('{pf64}\usbip-win2\usbip.exe'));
end;

{ Return 0 only for one present, working, signed USB/IP UDE device.
  10 = absent; 11/12/13 = unhealthy/ambiguous/unsigned; 20 = query failure. }
function USBIPDriverStatus(): Integer;
var PS, Params: String; ExitCode: Integer;
begin
  PS := '$ErrorActionPreference=''Stop''; try {' +
    '$d=@(Get-CimInstance Win32_PnPEntity | Where-Object { $_.HardwareID -contains ''ROOT\USBIP_WIN2\UDE'' });' +
    'if ($d.Count -eq 0) {exit 10}; if ($d.Count -ne 1) {exit 11};' +
    'if ($d[0].ConfigManagerErrorCode -ne 0 -or $d[0].Present -eq $false) {exit 12};' +
    '$s=@(Get-CimInstance Win32_PnPSignedDriver | Where-Object { $_.DeviceID -eq $d[0].PNPDeviceID });' +
    'if ($s.Count -ne 1 -or $s[0].IsSigned -ne $true) {exit 13}; exit 0' +
    '} catch {exit 20}';
  Params := '-NoLogo -NoProfile -NonInteractive -Command "' + PS + '"';
  Result := 20;
  if Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'), Params, '', SW_HIDE, ewWaitUntilTerminated, ExitCode) then
    Result := ExitCode;
end;

function PSQuote(const S: String): String;
var T: String;
begin
  T := S;
  StringChangeEx(T, '''', '''''', True);
  Result := '''' + T + '''';
end;

procedure InitializeWizard();
begin
  DriverPage := CreateInputOptionPage(wpSelectTasks,
    'Virtual audio dependency', 'USB/IP transport for two virtual audio cables',
    'PowerMix uses an independently distributed USB/IP driver with Windows built-in USB audio. Installation requires administrator approval and may require a reboot. Healthy signed USB/IP installations are preserved; an incomplete installation requires explicit repair approval. PowerMix will not disable Secure Boot or driver signature enforcement.',
    False, False);
  DriverPage.Add('Download and install the pinned USB/IP driver if missing (recommended)');
  DriverPage.Values[0] := True;
  DownloadPage := CreateDownloadPage('Downloading audio dependency',
    'Setup verifies the exact SHA-256 and Windows Authenticode signature before starting the vendor installer.', nil);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  DriverPath, Params, PS: String;
  ExitCode, DriverStatus: Integer;
begin
  Result := '';
  if not DriverPage.Values[0] then begin
    Log('USB/IP dependency explicitly skipped.');
    exit;
  end;
  if DriverAttempted then begin
    exit;
  end;
  if not NormalCodeIntegrity then begin
    Result := 'Normal Windows kernel code integrity could not be confirmed. PowerMix will not install USB/IP with test-signing or disabled signature enforcement.';
    exit;
  end;
  DriverStatus := USBIPDriverStatus();
  Log('Existing USB/IP PnP verification result: ' + IntToStr(DriverStatus));
  if ExistingUSBIP and (DriverStatus = 0) then begin
    Log('Existing USB/IP executable and present, healthy, signed virtual host controller found. Skipping download; preserving existing version.');
    exit;
  end;
  if (DriverStatus <> 0) and (DriverStatus <> 10) and (DriverStatus <> 11) and (DriverStatus <> 12) and (DriverStatus <> 13) then begin
    Result := 'Unable to inspect the USB/IP driver through Windows PnP. Setup cannot distinguish a fresh install from a broken dependency. Repair Windows device management or explicitly skip dependency setup.';
    exit;
  end;
  if ExistingUSBIP or (DriverStatus <> 10) then begin
    { Never silently repair, downgrade or replace a dependency another application might use. }
    if WizardSilent then begin
      Result := 'An incomplete or incompatible USB/IP installation was detected. Use the interactive installer to approve repair.';
      exit;
    end;
    if MsgBox('A USB/IP installation or device was found but the expected executable and a healthy, signed controller could not both be verified.' #13#13
      'Close other USB/IP applications. Do you want to download and run the pinned vendor installer to repair the dependency? This may replace the existing USB/IP version.', mbConfirmation, MB_YESNO) <> IDYES then begin
      Result := 'Repair was declined. Resolve the existing dependency or explicitly skip dependency setup.';
      exit;
    end;
  end;
  DriverPath := ExpandConstant('{tmp}\{#DriverFile}');
  try
    DownloadPage.Clear;
    DownloadPage.Add('{#DriverUrl}', '{#DriverFile}', '{#DriverSHA}');
    DownloadPage.Show;
    try
      DownloadPage.Download;
    finally
      DownloadPage.Hide;
    end;
  except
    Result := 'The USB/IP dependency download or SHA-256 verification failed: ' + GetExceptionMessage;
    exit;
  end;
  { Verify the downloaded executable again with Windows' trust policy.
    The pinned content hash is an independent allowlist; no unknown-signer fallback. }
  PS := '$ErrorActionPreference=''Stop''; $p=' + PSQuote(DriverPath) +
    '; if ((Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash -ne ''{#DriverSHA}'') {exit 3}; ' +
    '$s=Get-AuthenticodeSignature -LiteralPath $p; if ($s.Status -ne ''Valid'') {exit 4}; exit 0';
  Params := '-NoLogo -NoProfile -NonInteractive -Command "' + PS + '"';
  if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'), Params, '', SW_HIDE, ewWaitUntilTerminated, ExitCode) then begin
    Result := 'Windows signature verification could not be started. Driver installation blocked.';
    exit;
  end;
  if ExitCode <> 0 then begin
    Result := 'The USB/IP executable did not pass Windows signature verification. Driver installation blocked.';
    exit;
  end;
  { Vendor setup is Inno; show installation progress; never restart without user consent. }
  if not Exec(DriverPath, '/SILENT /NORESTART /RESTARTEXITCODE=3010 /TYPE=compact /TASKS=vcredist', '', SW_SHOWNORMAL, ewWaitUntilTerminated, ExitCode) then begin
    Result := 'USB/IP installer could not be launched.';
    exit;
  end;
  if (ExitCode <> 0) and (ExitCode <> 3010) then begin
    Result := 'USB/IP setup failed or was cancelled (exit ' + IntToStr(ExitCode) + '). No PowerMix driver readiness is claimed.';
    exit;
  end;
  if not ExistingUSBIP then begin
    Result := 'USB/IP setup returned success but its expected executable was not found. Check the vendor installer log; installation is not verified.';
    exit;
  end;
  DriverAttempted := True;
  { The vendor package declares AlwaysRestart, so conservatively request reboot. }
  DriverRestart := True;
  Log('USB/IP installer completed; reboot and verify actual endpoints in PowerMix.');
  { NeedRestart() reports the restart after PowerMix finishes. }
end;

function NeedRestart(): Boolean;
begin
  Result := DriverRestart;
end;
