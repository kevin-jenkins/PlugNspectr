; Inno Setup script for the Biltroy Scope Windows installer. Built by
; packaging/make-installer.ps1, which checks the bundles and passes the defines below.
; Not compiled by hand.
;
; Machine-wide, with administrator rights (the plugin folders need them):
;   VST3 (a component)                -> {commoncf64}\VST3\Biltroy Scope.vst3
;   AAX for Pro Tools (a component)   -> {commoncf64}\Avid\Audio\Plug-Ins\Biltroy Scope.aaxplugin
;     (only when AaxDir is passed). Avid's folder for AAX plugins, used whether or not
;     Pro Tools is installed yet, as plugin installers do.
;   The uninstaller and LICENSE.txt   -> {autopf}\Biltroy Scope
; Every component is ticked on a first install; an upgrade keeps what was chosen before.
;
; Upgrades: over a copy installed by hand from a zip (2.0.1 and earlier) or by this
; installer, the bundles at the same paths are written again; files an older build had and
; this one does not are pruned (by the manifests); a component unticked on an upgrade has
; its bundle removed. A host holding a plugin binary refuses the install before anything
; changes. The uninstall removes both bundle paths, whoever put them there; a host holding
; either binary refuses it, nothing touched.

#if VER < EncodeVer(6, 3, 0)
  #error Inno Setup 6.3 or later is needed (x64compatible)
#endif
#ifndef AppVersion
  #error Pass /DAppVersion=x.y.z (packaging/make-installer.ps1 does)
#endif
#ifndef OutputName
  #error Pass /DOutputName=<the setup's file name, without .exe> (packaging/make-installer.ps1 does)
#endif
#ifndef Vst3Dir
  #error Pass /DVst3Dir=<the Biltroy Scope.vst3 bundle>
#endif
#ifndef Vst3Manifest
  #error Pass /DVst3Manifest=<vst3-manifest.txt> (packaging/make-installer.ps1 does)
#endif
#ifdef AaxDir
  #ifndef AaxManifest
    #error Pass /DAaxManifest=<aax-manifest.txt> with AaxDir (packaging/make-installer.ps1 does)
  #endif
#endif
#ifndef OutDir
  #define OutDir "."
#endif

[Setup]
; Never change AppId: it is how Windows and this installer recognize an installed copy for
; upgrades and uninstalls.
AppId={{B8E1D2DE-47ED-48AE-9AA0-03BBAB143900}
AppName=Biltroy Scope
AppVersion={#AppVersion}
AppVerName=Biltroy Scope {#AppVersion}
AppPublisher=Biltroy Audio LLC
AppPublisherURL=https://biltroyaudio.com/
AppSupportURL=https://biltroyaudio.com/scope/manual
AppUpdatesURL=https://biltroyaudio.com/scope
VersionInfoVersion={#AppVersion}
VersionInfoCompany=Biltroy Audio LLC
VersionInfoDescription=Biltroy Scope {#AppVersion} Setup
VersionInfoProductName=Biltroy Scope
DefaultDirName={autopf}\Biltroy Scope
; The plugins' folders are fixed by the hosts: only the uninstaller's folder could be
; chosen, so there is no folder page.
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=no
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#OutDir}
OutputBaseFilename={#OutputName}
UninstallDisplayName=Biltroy Scope
UninstallDisplayIcon={uninstallexe}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; No Restart Manager: a host holding a plugin binary refuses the install before the
; Preparing page (PrepareToInstall), and the message says to close it.
CloseApplications=no
; A log in %TEMP% (Setup Log *.txt) for every install: what support asks for first.
SetupLogging=yes
; A signed uninstaller (unins000.exe) when the release passes a folder for it
; (make-installer.ps1 -SignedUninstallerDir). There is no SignTool here: the first compile
; writes uninst-<version>-<hash>.e32 into the folder and stops; once that file is signed,
; compiling again puts it in the installer.
#ifdef SignedUninstallerDir
SignedUninstaller=yes
SignedUninstallerDir={#SignedUninstallerDir}
#endif

[Types]
; One type: the components page is the checklist alone, everything ticked on a first
; install. An upgrade keeps the previous choice (Inno Setup restores it).
Name: "custom"; Description: "Custom"; Flags: iscustom

[Components]
Name: "vst3"; Description: "VST3 plugin"; Types: custom
#ifdef AaxDir
Name: "aax"; Description: "AAX plugin for Pro Tools"; Types: custom
#endif

[Dirs]
; The hosts' shared folders, made when missing. Inno Setup's uninstaller removes a [Dirs]
; folder only when it is empty AND setup created it, so a folder holding any other plugin
; always stays.
Name: "{commoncf64}\VST3"; Components: vst3
#ifdef AaxDir
Name: "{commoncf64}\Avid\Audio\Plug-Ins"; Components: aax
#endif

[Files]
; The manifests, read by the prune after the install (ExtractTemporaryFile), never installed.
Source: "{#Vst3Manifest}"; DestName: "vst3-manifest.txt"; Flags: dontcopy
#ifdef AaxDir
Source: "{#AaxManifest}"; DestName: "aax-manifest.txt"; Flags: dontcopy
#endif
Source: "{#Vst3Dir}\*"; DestDir: "{commoncf64}\VST3\Biltroy Scope.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs overwritereadonly
#ifdef AaxDir
Source: "{#AaxDir}\*"; DestDir: "{commoncf64}\Avid\Audio\Plug-Ins\Biltroy Scope.aaxplugin"; Components: aax; Flags: ignoreversion recursesubdirs createallsubdirs overwritereadonly
#endif
Source: "{#SourcePath}\..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion

[UninstallDelete]
; Both bundles at our exact paths, whoever put them there (this installer, or a copy from a
; zip): the uninstall leaves no Biltroy Scope behind. The uninstaller never follows a link.
Type: filesandordirs; Name: "{commoncf64}\VST3\Biltroy Scope.vst3"
Type: filesandordirs; Name: "{commoncf64}\Avid\Audio\Plug-Ins\Biltroy Scope.aaxplugin"

[Code]
const
  ReparsePoint = $400;   { FILE_ATTRIBUTE_REPARSE_POINT: a link, never followed }
  { TFileStream modes (SysUtils' values; the script engine does not name them). }
  OpenReadWrite = $0002;
  ShareExclusive = $0010;
  ReadOnlyAttr = $0001;   { FILE_ATTRIBUTE_READONLY }
  { A virus scanner can hold a just-written file for a moment: a binary counts as held
    only when it stays so for this many tries, this far apart. }
  HeldTries = 5;
  HeldRetryMs = 250;
  DawOpen = 'Close your DAW (or any app using Biltroy Scope), then run the installer again.';
  DawOpenUninstall = 'Close your DAW (or any app using Biltroy Scope), then uninstall again.';

var
  { The components chosen by the install this one upgrades ('' = none). }
  PreviousComponents: String;

function Vst3Bundle(): String;
begin
  Result := ExpandConstant('{commoncf64}\VST3\Biltroy Scope.vst3');
end;

function AaxBundle(): String;
begin
  Result := ExpandConstant('{commoncf64}\Avid\Audio\Plug-Ins\Biltroy Scope.aaxplugin');
end;

function AppKey(): String;
begin
  Result := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\'
            + ExpandConstant('{#emit SetupSetting("AppId")}') + '_is1';
end;

function HadComponent(const Name: String): Boolean;
begin
  Result := Pos(',' + Name + ',', ',' + Lowercase(PreviousComponents) + ',') > 0;
end;

function InitializeSetup(): Boolean;
begin
  if not RegQueryStringValue(HKLM64, AppKey(), 'Inno Setup: Selected Components', PreviousComponents) then
    PreviousComponents := '';
  Log('Installed before with: "' + PreviousComponents + '"');
  Result := True;
end;

{ True when Path itself is a link (junction or symbolic link): never pruned or removed
  through, it may point anywhere. }
function IsLink(const Path: String): Boolean;
var
  FindRec: TFindRec;
begin
  Result := False;
  if FindFirst(Path, FindRec) then
  begin
    Result := (FindRec.Attributes and ReparsePoint) <> 0;
    FindClose(FindRec);
  end;
end;

function SetFileAttributes(FileName: String; Attributes: Cardinal): Boolean;
  external 'SetFileAttributesW@kernel32.dll stdcall';

{ True when a file in Dir matching Mask (a plugin binary) cannot be opened for write,
  exclusively: a host has it loaded (a loaded DLL keeps no open handle, only its mapped
  image, which refuses a write open and allows a read open). A read-only binary, from a
  copy by hand, loses that attribute first so it is not taken for a held one; the install
  writes over it anyway. }
function OpensExclusively(const Path: String): Boolean;
var
  Stream: TFileStream;
  Try_: Integer;
begin
  Result := False;
  Try_ := 0;
  while (not Result) and (Try_ < HeldTries) do
  begin
    if Try_ > 0 then
      Sleep(HeldRetryMs);
    Try_ := Try_ + 1;
    try
      Stream := TFileStream.Create(Path, OpenReadWrite or ShareExclusive);
      Stream.Free;
      Result := True;
    except
      Result := False;
    end;
  end;
end;

function BinaryHeld(const Dir, Mask: String): Boolean;
var
  FindRec: TFindRec;
begin
  Result := False;
  if IsLink(Dir) or (not FindFirst(AddBackslash(Dir) + Mask, FindRec)) then
    Exit;
  try
    repeat
      if (FindRec.Attributes and (FILE_ATTRIBUTE_DIRECTORY or ReparsePoint)) = 0 then
      begin
        if (FindRec.Attributes and ReadOnlyAttr) <> 0 then
          SetFileAttributes(AddBackslash(Dir) + FindRec.Name, FindRec.Attributes and (not ReadOnlyAttr));
        if not OpensExclusively(AddBackslash(Dir) + FindRec.Name) then
        begin
          Log('In use (a host has it loaded): ' + AddBackslash(Dir) + FindRec.Name);
          Result := True;
        end;
      end;
    until Result or (not FindNext(FindRec));
  finally
    FindClose(FindRec);
  end;
end;

function Vst3Held(): Boolean;
begin
  Result := BinaryHeld(Vst3Bundle() + '\Contents\x86_64-win', '*.vst3');
end;

function AaxHeld(): Boolean;
begin
  Result := BinaryHeld(AaxBundle() + '\Contents\x64', '*.aaxplugin');
end;

{ True when this install writes or removes the component's bundle: chosen now, or chosen
  before and unticked now (SettleBundle removes it). }
function TouchesComponent(const Name: String): Boolean;
begin
  Result := WizardIsComponentSelected(Name) or HadComponent(Name);
end;

{ Before anything changes: a plugin binary this install replaces or removes, held by a
  host, refuses the install with nothing touched, silent or not. }
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Held: Boolean;
begin
  Result := '';
  Held := TouchesComponent('vst3') and Vst3Held();
#ifdef AaxDir
  Held := Held or (TouchesComponent('aax') and AaxHeld());
#endif
  if Held then
  begin
    Log('Refused: a plugin binary is in use. Nothing was changed.');
    Result := DawOpen;
  end;
end;

{ --- The bundles after the install ------------------------------------------------------ }

{ True when a kept path lies under the folder Rel (inside the bundle). }
function KeepsUnder(Keep: TStringList; const Rel: String): Boolean;
var
  I: Integer;
  Prefix: String;
begin
  Result := False;
  Prefix := Lowercase(Rel) + '\';
  for I := 0 to Keep.Count - 1 do
    if Copy(Keep[I], 1, Length(Prefix)) = Prefix then
    begin
      Result := True;
      Exit;
    end;
end;

{ Delete what is under Root\Rel and not kept; then the folders left empty that hold
  nothing kept. Stays inside Root: links are never followed. }
procedure PruneDir(const Root, Rel: String; Keep: TStringList);
var
  FindRec: TFindRec;
  Dir, Sub: String;
begin
  if Rel = '' then Dir := Root else Dir := Root + '\' + Rel;
  if not FindFirst(Dir + '\*', FindRec) then
    Exit;
  try
    repeat
      if (FindRec.Name <> '.') and (FindRec.Name <> '..') then
      begin
        if Rel = '' then Sub := FindRec.Name else Sub := Rel + '\' + FindRec.Name;
        if (FindRec.Attributes and ReparsePoint) <> 0 then
          Log('Prune: a link inside the bundle, left as it is: ' + Root + '\' + Sub)
        else if (FindRec.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
        begin
          PruneDir(Root, Sub, Keep);
          if not KeepsUnder(Keep, Sub) then
            RemoveDir(Root + '\' + Sub);   { only when empty }
        end
        else if Keep.IndexOf(Lowercase(Sub)) < 0 then
        begin
          if DeleteFile(Root + '\' + Sub) then
            Log('Prune: not in this build, deleted: ' + Root + '\' + Sub)
          else
            Log('Prune: not in this build, could not delete: ' + Root + '\' + Sub);
        end;
      end;
    until not FindNext(FindRec);
  finally
    FindClose(FindRec);
  end;
end;

{ The files an older build left in Bundle that this one does not ship, by the manifest. No
  manifest, an empty one, or a bundle that is a link: nothing is pruned. }
procedure PruneBundle(const Bundle, Manifest: String);
var
  Lines: TArrayOfString;
  Keep: TStringList;
  I: Integer;
begin
  if IsLink(Bundle) then
  begin
    Log('Prune: the bundle is a link, nothing pruned: ' + Bundle);
    Exit;
  end;
  ExtractTemporaryFile(Manifest);
  if (not LoadStringsFromFile(ExpandConstant('{tmp}\' + Manifest), Lines))
     or (GetArrayLength(Lines) = 0) then
  begin
    Log('Prune: no manifest ' + Manifest + ', nothing pruned in ' + Bundle);
    Exit;
  end;
  Keep := TStringList.Create;
  try
    for I := 0 to GetArrayLength(Lines) - 1 do
      if Trim(Lines[I]) <> '' then
        Keep.Add(Lowercase(Trim(Lines[I])));
    if Keep.Count > 0 then
      PruneDir(Bundle, '', Keep);
  finally
    Keep.Free;
  end;
end;

{ A component unticked on an upgrade: its bundle (our exact path) goes. Held by a host, it
  stays and the log says so; the install has succeeded either way. }
procedure RemoveBundle(const Bundle: String);
begin
  if not DirExists(Bundle) then
    Exit;
  if IsLink(Bundle) then
  begin
    Log('Unticked on this upgrade, a link, left as it is: ' + Bundle);
    Exit;
  end;
  DelTree(Bundle, True, True, True);
  if DirExists(Bundle) then
    Log('Unticked on this upgrade, in use, left in place: ' + Bundle)
  else
    Log('Unticked on this upgrade, removed: ' + Bundle);
end;

{ Each component after the install: chosen, its bundle is pruned to this build's files;
  unticked on an upgrade, its bundle goes. }
procedure SettleBundle(const Component, Bundle, Manifest: String);
begin
  if WizardIsComponentSelected(Component) then
    PruneBundle(Bundle, Manifest)
  else if HadComponent(Component) then
    RemoveBundle(Bundle);
end;

{ The uninstall removes both bundles: a host holding either binary refuses it with
  nothing touched, so no half-deleted bundle is left without an uninstaller. }
function InitializeUninstall(): Boolean;
begin
  Result := not (Vst3Held() or AaxHeld());
  if not Result then
  begin
    Log('Uninstall refused: a plugin binary is in use. Nothing was changed.');
    if not UninstallSilent() then
      MsgBox(DawOpenUninstall, mbError, MB_OK);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep <> ssPostInstall then
    Exit;
  SettleBundle('vst3', Vst3Bundle(), 'vst3-manifest.txt');
#ifdef AaxDir
  SettleBundle('aax', AaxBundle(), 'aax-manifest.txt');
#else
  if DirExists(AaxBundle()) then
    Log('No AAX in this build: the installed AAX is left as it is: ' + AaxBundle());
#endif
end;
