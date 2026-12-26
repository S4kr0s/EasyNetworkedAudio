; The setup: for one person, without an administrator. build.ps1 passes Version, Files and Out.
#define App "EasyNetworkedAudio"

[Setup]
AppId={{6A2B1D0E-7C35-4E0B-9D0B-5B0E6C1F4A21}
AppName={#App}
AppVersion={#Version}
AppPublisher=Sakros
AppPublisherURL=https://github.com/S4kr0s/EasyNetworkedAudio
VersionInfoVersion={#Version}
PrivilegesRequired=lowest
DefaultDirName={localappdata}\Programs\{#App}
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
ShowLanguageDialog=no
WizardStyle=modern dynamic
SetupIconFile=App\app.ico
WizardImageFile=setup-side.png
WizardImageFileDynamicDark=setup-side.png
WizardSmallImageFile=setup-icon.png
WizardSmallImageFileDynamicDark=setup-icon.png
UninstallDisplayIcon={app}\{#App}.exe
UninstallDisplayName={#App}
CloseApplications=no
Compression=lzma2/ultra64
SolidCompression=yes
OutputDir={#Out}
OutputBaseFilename={#App}-{#Version}-Setup

[Languages]
Name: en; MessagesFile: compiler:Default.isl
Name: de; MessagesFile: compiler:Languages\German.isl

[CustomMessages]
en.Rule=Also remove the permission in the Windows firewall? Windows will ask you once.%n%nYour settings and connected computers stay on this computer either way.
de.Rule=Auch die Erlaubnis in der Windows-Firewall entfernen? Windows fragt dich einmal.%n%nDeine Einstellungen und verbundenen Computer bleiben so oder so auf diesem Computer.
en.Running={#App} could not be closed. Quit it and try again.
de.Running={#App} ließ sich nicht schließen. Beende es und versuche es noch einmal.

[InstallDelete]
; A newer Windows App SDK may no longer have some of the old files.
Type: files; Name: {app}\*.dll
Type: files; Name: {app}\*.winmd

[Files]
Source: {#Files}\*; DestDir: {app}; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: {autoprograms}\{#App}; Filename: {app}\{#App}.exe

[Registry]
; What the app itself writes: its switch for updates and "Start with Windows".
Root: HKCU; Subkey: Software\{#App}; Flags: dontcreatekey uninsdeletekey
Root: HKCU; Subkey: Software\Microsoft\Windows\CurrentVersion\Run; ValueName: {#App}; Flags: dontcreatekey uninsdeletevalue
Root: HKCU; Subkey: Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run; ValueName: {#App}; Flags: dontcreatekey uninsdeletevalue

[Run]
Filename: {app}\{#App}.exe; Description: {cm:LaunchProgram,{#App}}; Flags: nowait postinstall skipifsilent
Filename: {app}\{#App}.exe; Flags: nowait; Check: Updating

[Code]
function Updating: Boolean;
begin
  Result := ExpandConstant('{param:UPDATE|0}') = '1';
end;

{ Asks the running app to end, which also takes its icon out of the taskbar. }
function Quit: Boolean;
var Code: Integer; App: String;
begin
  App := ExpandConstant('{app}\{#App}.exe');
  Result := not FileExists(App) or (Exec(App, '--quit', '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0));
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  if not Quit then Result := CustomMessage('Running');
end;

function InitializeUninstall: Boolean;
begin
  Result := Quit;
  if not Result then SuppressibleMsgBox(CustomMessage('Running'), mbError, MB_OK, IDOK);
end;

function HasRule: Boolean;
var Names: TArrayOfString; Key, Rule: String; I: Integer;
begin
  Key := 'SYSTEM\CurrentControlSet\Services\SharedAccess\Parameters\FirewallPolicy\FirewallRules'; Result := False;
  if RegGetValueNames(HKLM, Key, Names) then
    for I := 0 to GetArrayLength(Names) - 1 do
      if RegQueryStringValue(HKLM, Key, Names[I], Rule) and (Pos(Lowercase('|App=' + ExpandConstant('{app}\{#App}.exe') + '|'), Lowercase(Rule)) > 0) then begin Result := True; Exit; end;
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
var Code: Integer;
begin
  if (Step = usPostUninstall) and not UninstallSilent and HasRule and (MsgBox(CustomMessage('Rule'), mbConfirmation, MB_YESNO) = IDYES) then
    ShellExec('runas', ExpandConstant('{sys}\netsh.exe'), 'advfirewall firewall delete rule name=all dir=in program="' + ExpandConstant('{app}\{#App}.exe') + '"', '', SW_HIDE, ewWaitUntilTerminated, Code);
end;
