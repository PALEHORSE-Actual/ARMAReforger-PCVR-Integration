; PCVR Setup: installs PCVR Control and PCVR Viewer, and OpenTrack if it is missing.
; Build with Inno Setup 6.7 or later: ISCC.exe installer\pcvr.iss   (after build.bat / build.sh)
;
; - Our own part needs no administrator rights: it goes into the user's own programs folder.
; - OpenTrack is not part of this file. Its official setup is downloaded from OpenTrack's GitHub page, and only started if its
;   SHA-256 fingerprint is the one below.
; - Somebody who has OpenTrack already keeps it: nothing is downloaded, no second copy, and their own profiles stay as they are.

#define AppVer "0.7.4"
#define OtVer "2026.1.0"
#ifndef OtUrl
  #define OtUrl "https://github.com/opentrack/opentrack/releases/download/opentrack-" + OtVer + "/opentrack-" + OtVer + "-win32-setup.exe"
#endif
#define OtSha "9ec2b9f45bbcc190c92187d15f91c59c6c0bf1be8b2fafb7fa38b78a2588fd5d"

[Setup]
AppId={{7B0C2A52-6E43-4C0B-9E0D-5B3C6C1B9A08}
AppName=PALEHORSE PCVR
AppVersion={#AppVer}
AppVerName=PALEHORSE PCVR {#AppVer}
AppPublisher=PALEHORSE
AppComments=Arma Reforger in a PC VR headset
VersionInfoVersion={#AppVer}
VersionInfoDescription=PALEHORSE PCVR Setup
PrivilegesRequired=lowest
MinVersion=10.0.15063
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DefaultDirName={autopf}\PALEHORSE PCVR
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
WizardStyle=modern
WizardSmallImageFile=small-58.png,small-71.png,small-87.png,small-116.png,small-147.png
WizardImageFile=side-164.png,side-246.png,side-328.png
SetupIconFile=..\src\pcvr.ico
UninstallDisplayIcon={app}\PCVR_Control.exe
UninstallDisplayName=PALEHORSE PCVR
AppMutex=PALEHORSE_PCVR_Control
SetupMutex=PALEHORSE_PCVR_Setup
OutputDir=..\out
OutputBaseFilename=PCVR Setup
Compression=lzma2/max
SolidCompression=yes

[Messages]
SetupAppTitle=PCVR Setup
SetupWindowTitle=PCVR Setup
WizardSelectTasks=Ready to install
SelectTasksDesc=Arma Reforger in your VR headset, in 3D and with head movement.
SelectTasksLabel2=Leave everything ticked if you are not sure, then press Install.
FinishedHeadingLabel=PCVR is installed

[Tasks]
Name: opentrack; Description: "Download and install OpenTrack {#OtVer} (needed for head movement, 200 MB, free)"; Check: not HasOpenTrack
Name: setup; Description: "{code:SetUpText}"
Name: desktop; Description: "Put PCVR Control on the desktop"

[Files]
Source: "..\out\PCVR_Control.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\out\PCVR_Viewer.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\package\README.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\package\LICENCE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\package\THIRD_PARTY_NOTICES.txt"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\PCVR Control"; Filename: "{app}\PCVR_Control.exe"; WorkingDir: "{app}"; Comment: "Arma Reforger in your VR headset"
Name: "{autodesktop}\PCVR Control"; Filename: "{app}\PCVR_Control.exe"; WorkingDir: "{app}"; Comment: "Arma Reforger in your VR headset"; Tasks: desktop

[Run]
Filename: "{app}\PCVR_Control.exe"; WorkingDir: "{app}"; Description: "Open PCVR Control now"; Flags: postinstall nowait skipifsilent

[UninstallDelete]
Type: files; Name: "{app}\PCVR_Control.ini"
Type: files; Name: "{app}\PCVR_Viewer.ini"
Type: files; Name: "{app}\PCVR_Viewer.log"
Type: files; Name: "{app}\PCVR_Screen.log"

[Code]
const
  OtKey = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{63F53541-A29E-4B53-825A-9B6F876A2BD6}_is1';

var
  DownloadPage: TDownloadWizardPage;
  Downloaded: Boolean;
  OwnOpenTrack: String; // the player's own copy, if they showed where it is

function InstalledAt(Root: Integer): Boolean;
var
  Dir: String;
begin
  Result := RegQueryStringValue(Root, OtKey, 'InstallLocation', Dir) and (Dir <> '') and FileExists(AddBackslash(Dir) + 'opentrack.exe');
end;

// An earlier PCVR was told where it is
function KnownToPcvr: Boolean;
var
  Lines: TArrayOfString;
  I: Integer;
begin
  Result := False;
  if LoadStringsFromFile(AddBackslash(WizardDirValue) + 'PCVR_Control.ini', Lines) then
    for I := 0 to GetArrayLength(Lines) - 1 do
      if Pos('opentrack_exe=', Lines[I]) = 1 then
        Result := FileExists(Trim(Copy(Lines[I], 15, Length(Lines[I]))));
end;

function HasOpenTrack: Boolean;
begin
  Result := (OwnOpenTrack <> '') or FileExists(ExpandConstant('{commonpf32}\opentrack\opentrack.exe')) or
    FileExists(ExpandConstant('{commonpf64}\opentrack\opentrack.exe')) or InstalledAt(HKLM32) or InstalledAt(HKLM64) or InstalledAt(HKCU) or KnownToPcvr;
end;

// Its settings are there but the program is not: unpacked into a folder of the player's own, or removed
function UsedOpenTrack: Boolean;
begin
  Result := RegKeyExists(HKCU, 'Software\opentrack-2.3\OrganizationDefaults') or DirExists(ExpandConstant('{userdocs}\opentrack-2.3'));
end;

function SetUpText(Param: String): String;
begin
  if HasOpenTrack then
    Result := 'Use the OpenTrack you already have for Arma Reforger (your own profiles stay as they are)'
  else
    Result := 'Set up OpenTrack, so head movement starts together with Arma Reforger';
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Exe: String;
begin
  Result := True;
  if (CurPageID <> wpSelectTasks) or not WizardIsTaskSelected('opentrack') or HasOpenTrack or not UsedOpenTrack then Exit;
  case SuppressibleMsgBox('OpenTrack was used on this PC before, but it is not in one of the usual folders.' + #13#10#13#10 +
    'Do you still have it? With Yes you show where opentrack.exe is, and nothing is downloaded. With No it is downloaded and installed.',
    mbConfirmation, MB_YESNOCANCEL, IDNO) of
    IDYES:
      begin
        Exe := '';
        Result := GetOpenFileName('Where is opentrack.exe?', Exe, '', 'opentrack.exe|opentrack.exe', 'exe') and (CompareText(ExtractFileName(Exe), 'opentrack.exe') = 0);
        if Result then OwnOpenTrack := Exe;
      end;
    IDCANCEL: Result := False;
  end;
end;

procedure InitializeWizard;
begin
  DownloadPage := CreateDownloadPage('Downloading OpenTrack', 'OpenTrack passes your head movement to the game. This is its official setup, from github.com/opentrack.', nil);
  DownloadPage.ShowBaseNameInsteadOfUrl := True;
end;

procedure DownloadOpenTrack;
var
  Again: Boolean;
  Why: String;
begin
  repeat
    Again := False;
    DownloadPage.Clear;
    DownloadPage.Add('{#OtUrl}', 'opentrack-setup.exe', '{#OtSha}');
    DownloadPage.Show;
    try
      try
        DownloadPage.Download;
        Downloaded := True;
      except
        if DownloadPage.AbortedByUser then Why := 'The download was stopped.' else Why := AddPeriod(GetExceptionMessage);
        Log('OpenTrack download: ' + Why);
        Again := SuppressibleMsgBox('OpenTrack could not be downloaded.' + #13#10#13#10 + Why + #13#10#13#10 +
          'Try again? With No, PCVR is installed without it. You can add it later: PCVR Control has a button for it.', mbError, MB_YESNO, IDNO) = IDYES;
      end;
    finally
      DownloadPage.Hide;
    end;
  until not Again;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if WizardIsTaskSelected('opentrack') and not HasOpenTrack and not Downloaded then
    DownloadOpenTrack;
end;

procedure InstallOpenTrack;
var
  Code: Integer;
begin
  WizardForm.StatusLabel.Caption := 'Installing OpenTrack. Windows asks for permission first...';
  WizardForm.FilenameLabel.Caption := '';
  if not ShellExec('', ExpandConstant('{tmp}\opentrack-setup.exe'), '/SILENT /SUPPRESSMSGBOXES /NORESTART', '', SW_SHOWNORMAL, ewWaitUntilTerminated, Code) then
    Log('OpenTrack setup not started: ' + SysErrorMessage(Code))
  else
    Log('OpenTrack setup ended with ' + IntToStr(Code));
end;

procedure SetUpOpenTrack;
var
  Code: Integer;
  Again: Boolean;
  Replace: String;
begin
  WizardForm.StatusLabel.Caption := 'Setting up OpenTrack...';
  Replace := '';
  repeat
    Again := False;
    if not Exec(ExpandConstant('{app}\PCVR_Control.exe'), '--set-up-opentrack' + Replace, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, Code) then
      Code := 1;
    Log('OpenTrack set-up result: ' + IntToStr(Code));
    if Code = 2 then
      Again := SuppressibleMsgBox('OpenTrack is open. Close it, then press OK.' + #13#10#13#10 +
        'With Cancel this step is left out. PCVR Control has a button for it.', mbInformation, MB_OKCANCEL, IDCANCEL) = IDOK
    else if Code = 4 then
    begin
      Again := SuppressibleMsgBox('OpenTrack already has a profile of your own for Arma Reforger.' + #13#10#13#10 +
        'For VR the head movement has to come from the headset. Use the profile "PALEHORSE VR" for Arma Reforger from now on? Your own one is not changed, and you can choose it again in OpenTrack.' + #13#10#13#10 +
        'With No everything stays as it is. PCVR Control has a button for it.', mbConfirmation, MB_YESNO, IDNO) = IDYES;
      Replace := ' --replace';
    end
    else if Code = 1 then
      SuppressibleMsgBox('OpenTrack could not be set up. PCVR Control has a button to try it again.', mbError, MB_OK, IDOK);
  until not Again;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
begin
  if CurStep = ssPostInstall then
  begin
    if OwnOpenTrack <> '' then
      Exec(ExpandConstant('{app}\PCVR_Control.exe'), '"--opentrack=' + OwnOpenTrack + '"', ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, Code);
    if Downloaded and not HasOpenTrack then InstallOpenTrack;
    if WizardIsTaskSelected('setup') and HasOpenTrack then SetUpOpenTrack;
  end;
end;

procedure CurPageChanged(CurPageID: Integer);
var
  Text: String;
begin
  if CurPageID = wpSelectTasks then
    WizardForm.NextButton.Caption := SetupMessage(msgButtonInstall);
  if CurPageID = wpFinished then
  begin
    Text := 'To play:' + #13#10 +
      '1.  Start your headset''s own software.' + #13#10 +
      '2.  Open PCVR Control and press START.' + #13#10 +
      '3.  In the game, press F6 for 3D.' + #13#10#13#10 +
      'The mod PALEHORSE - VR MOD downloads by itself when you join a server that uses it.' + #13#10#13#10 +
      'BattlEye has not approved this program. It passed one test with BattlEye on, but that is no promise. On servers with BattlEye you use it at your own risk: a kick or a ban would hit your account.';
    if not HasOpenTrack then
      Text := Text + #13#10#13#10 + 'OpenTrack is still missing, so the view will not follow your head yet. Press "Get it" in PCVR Control.';
    WizardForm.FinishedLabel.Caption := Text;
    WizardForm.AdjustLabelHeight(WizardForm.FinishedLabel);
    WizardForm.RunList.Top := WizardForm.FinishedLabel.Top + WizardForm.FinishedLabel.Height + ScaleY(12);
  end;
end;
