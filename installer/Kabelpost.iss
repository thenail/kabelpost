; Per-user installer for Kabelpost: installs into %LOCALAPPDATA%\Programs and
; registers its uninstaller under HKCU, so it needs no admin rights.
;
; Built by build.ps1 -Installer, which passes:
;   /DPlatform=x64|ARM64
;   /DSourceDir=<the build's Kabelpost folder>
;   /DOutputDir=<where the setup exe goes>
;
; Nothing here needs admin: the app is self-contained (the Windows App SDK
; runtime is in its folder) and uses the hybrid CRT (Directory.Build.props).
; WebView2, which shows mail, is part of Windows 11; on a Windows 10 without
; it, its own per-user installer is fetched and run (WebView2Missing below).
; The AI models are never part of the installer (DESIGN.md section 11).

#ifndef Platform
  #define Platform "x64"
#endif
#ifndef SourceDir
  #define SourceDir "..\build\" + Platform + "\Release\Kabelpost"
#endif
#ifndef OutputDir
  #define OutputDir "..\build\installer"
#endif

#define AppName "Kabelpost"
#define AppExe "Kabelpost.exe"
#define AppPublisher "nagel.se"
#define AppUrl "https://kabelpost.nagel.se/"
; Identifies the app to Windows across versions: never change it.
#define AppGuid "5E2C9A47-8B13-4F6D-9C21-7A4E0B3D6F18"
; The notifications' app id (Native\Toasts.h): on the Start menu shortcut.
#define AppUserModelId "nagel.se.Kabelpost"
#define AppVersion GetVersionNumbersString(SourceDir + "\" + AppExe)

#if Platform == "ARM64"
  #define Arch "arm64"
#else
  #define Arch "x64compatible"
#endif

[Setup]
AppId={{{#AppGuid}}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppUrl}
AppSupportURL={#AppUrl}
VersionInfoVersion={#AppVersion}
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\{#AppExe}

PrivilegesRequired=lowest
DefaultDirName={autopf}\{#AppName}
DisableProgramGroupPage=yes
DisableDirPage=auto
DisableReadyPage=yes

ArchitecturesAllowed={#Arch}
ArchitecturesInstallIn64BitMode={#Arch}
MinVersion=10.0.17763

; Kabelpost runs in the tray during an upgrade: StopApp ends it first.
CloseApplications=force
RestartApplications=no

WizardStyle=modern dynamic
SetupIconFile=..\src\Kabelpost\Assets\Kabelpost.ico
ShowLanguageDialog=auto
LanguageDetectionMethod=uilanguage

OutputDir={#OutputDir}
#if Platform == "ARM64"
OutputBaseFilename=Kabelpost-setup-ARM64-{#AppVersion}
#else
OutputBaseFilename=Kabelpost-setup-{#AppVersion}
#endif
Compression=lzma2/max
SolidCompression=yes

; The same languages as the app (src\Kabelpost\Strings).
[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "da"; MessagesFile: "compiler:Languages\Danish.isl"
Name: "de"; MessagesFile: "compiler:Languages\German.isl"
Name: "es"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "fi"; MessagesFile: "compiler:Languages\Finnish.isl"
Name: "fr"; MessagesFile: "compiler:Languages\French.isl"
Name: "it"; MessagesFile: "compiler:Languages\Italian.isl"
Name: "ja"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "ko"; MessagesFile: "compiler:Languages\Korean.isl"
Name: "nb"; MessagesFile: "compiler:Languages\Norwegian.isl"
Name: "nl"; MessagesFile: "compiler:Languages\Dutch.isl"
Name: "pl"; MessagesFile: "compiler:Languages\Polish.isl"
Name: "ptBR"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"
Name: "ptPT"; MessagesFile: "compiler:Languages\Portuguese.isl"
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "sv"; MessagesFile: "compiler:Languages\Swedish.isl"
Name: "tr"; MessagesFile: "compiler:Languages\Turkish.isl"
Name: "zhHans"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
Name: "zhHant"; MessagesFile: "compiler:Languages\ChineseTraditional.isl"

; The app's own "Start with Windows", so the installer and Settings agree.
[CustomMessages]
en.StartWithWindows=Start with Windows
da.StartWithWindows=Start med Windows
de.StartWithWindows=Mit Windows starten
es.StartWithWindows=Iniciar con Windows
fi.StartWithWindows=Käynnistä Windowsin mukana
fr.StartWithWindows=Démarrer avec Windows
it.StartWithWindows=Avvia con Windows
ja.StartWithWindows=Windows と同時に起動
ko.StartWithWindows=Windows 시작 시 실행
nb.StartWithWindows=Start med Windows
nl.StartWithWindows=Starten met Windows
pl.StartWithWindows=Uruchamiaj z systemem Windows
ptBR.StartWithWindows=Iniciar com o Windows
ptPT.StartWithWindows=Iniciar com o Windows
ru.StartWithWindows=Запускать вместе с Windows
sv.StartWithWindows=Starta med Windows
tr.StartWithWindows=Windows ile başlat
zhHans.StartWithWindows=随 Windows 启动
zhHant.StartWithWindows=隨 Windows 啟動
en.WebView2=Getting Microsoft Edge WebView2, which Kabelpost shows mail with...
sv.WebView2=Hämtar Microsoft Edge WebView2, som Kabelpost visar e-post med...

[Tasks]
; On first install only: on an upgrade, what the user has since chosen stands.
Name: "startup"; Description: "{cm:StartWithWindows}"; Check: not IsUpgrade
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs; \
  Excludes: "*.pdb,*.lib,*.exp,*.ilk,\trace.txt,\probe.txt"

[Icons]
; The app id on the shortcut is what lets Windows show its notifications.
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"; AppUserModelID: "{#AppUserModelId}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Registry]
; The same value Settings writes (Native\Shell.cpp), so its switch shows it.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; \
  ValueName: "Kabelpost"; ValueData: """{app}\{#AppExe}"" --background"; Tasks: startup
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; \
  ValueName: "Kabelpost"; Flags: uninsdeletevalue

; Kabelpost as a mail app Windows can offer for email links (Settings >
; Apps > Default apps). Windows lets only the user make it the default.
Root: HKCU; Subkey: "Software\Classes\Kabelpost.mailto"; ValueType: string; ValueData: "URL:MailTo Protocol"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\Kabelpost.mailto"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""
Root: HKCU; Subkey: "Software\Classes\Kabelpost.mailto\DefaultIcon"; ValueType: string; ValueData: """{app}\{#AppExe}"",0"
Root: HKCU; Subkey: "Software\Classes\Kabelpost.mailto\shell\open\command"; ValueType: string; ValueData: """{app}\{#AppExe}"" ""%1"""
Root: HKCU; Subkey: "Software\Clients\Mail\Kabelpost"; ValueType: string; ValueData: "{#AppName}"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Clients\Mail\Kabelpost\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "{#AppName}"
Root: HKCU; Subkey: "Software\Clients\Mail\Kabelpost\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "Email for Windows."
Root: HKCU; Subkey: "Software\Clients\Mail\Kabelpost\Capabilities\URLAssociations"; ValueType: string; ValueName: "mailto"; ValueData: "Kabelpost.mailto"
Root: HKCU; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "Kabelpost"; ValueData: "Software\Clients\Mail\Kabelpost\Capabilities"; Flags: uninsdeletevalue

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; What the app writes beside itself. The mail, settings and models in
; %LOCALAPPDATA% and %APPDATA% are kept: they are the user's.
Type: files; Name: "{app}\trace.txt"
Type: files; Name: "{app}\probe.txt"

[Code]
function IsUpgrade: Boolean;
begin
  Result := RegValueExists(HKCU,
    'Software\Microsoft\Windows\CurrentVersion\Uninstall\{{#AppGuid}}_is1',
    'UninstallString');
end;

// The WebView2 runtime: per machine (Edge's updater) or per user.
function WebView2Missing: Boolean;
var
  Version: String;
begin
  Result := not ((RegQueryStringValue(HKLM, 'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0'))
    or (RegQueryStringValue(HKCU, 'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0')));
end;

// Ends the installed copy - the tray host, its windows, an MCP server or the
// assistant's worker - so its files can be replaced or removed. Matched by
// path, so a development build running from elsewhere is left alone.
procedure StopApp;
var
  Exe: String;
  ResultCode: Integer;
begin
  Exe := ExpandConstant('{app}\{#AppExe}');
  StringChangeEx(Exe, '''', '''''', True);
  Exec(ExpandConstant('{sysnative}\WindowsPowerShell\v1.0\powershell.exe'),
    '-NoProfile -NonInteractive -Command "Get-Process Kabelpost -ErrorAction Ignore | ' +
    'Where-Object Path -eq ''' + Exe + ''' | Stop-Process -Force; ' +
    'Get-Process Kabelpost -ErrorAction Ignore | Where-Object Path -eq ''' + Exe + ''' | Wait-Process"',
    '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode: Integer;
begin
  StopApp;
  Result := '';
  // Windows 10 without WebView2: Microsoft's own bootstrapper installs it
  // for this user. Mail still installs if it cannot; it shows once it is.
  if WebView2Missing then
  begin
    WizardForm.StatusLabel.Caption := CustomMessage('WebView2');
    try
      DownloadTemporaryFile('https://go.microsoft.com/fwlink/p/?LinkId=2124703', 'MicrosoftEdgeWebview2Setup.exe', '', nil);
      Exec(ExpandConstant('{tmp}\MicrosoftEdgeWebview2Setup.exe'), '/silent /install', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    except
      Log('WebView2: ' + GetExceptionMessage);
    end;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
    StopApp;
end;
