#define PluginName "StreamMedia Engine"
#define PluginId "stream-media-plugin"
#ifndef PluginVersion
  #define PluginVersion "1.4.7"
#endif
#ifndef PluginConfig
  #define PluginConfig "RelWithDebInfo"
#endif

[Setup]
AppId={{9E5A3B71-4D8C-4F2A-A91E-8C72D15B6043}
AppName={#PluginName}
AppVersion={#PluginVersion}
AppVerName={#PluginName} {#PluginVersion}
AppPublisher=StreamMedia
AppPublisherURL=https://github.com/stream-media/stream-media-plugin
AppSupportURL=https://github.com/stream-media/stream-media-plugin
AppUpdatesURL=https://github.com/stream-media/stream-media-plugin
DefaultDirName={commonappdata}\obs-studio\plugins\{#PluginId}
UsePreviousAppDir=yes
UsePreviousTasks=yes
DisableDirPage=yes
DisableProgramGroupPage=yes
Uninstallable=yes
CreateUninstallRegKey=yes
UninstallDisplayName={#PluginName}
UninstallDisplayIcon={app}\bin\64bit\{#PluginId}.dll
OutputDir=..\release
OutputBaseFilename={#PluginId}-{#PluginVersion}-windows-x64-installer
Compression=lzma2/ultra64
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
CloseApplications=yes
CloseApplicationsFilter=*.dll
RestartApplications=no
WizardStyle=modern
VersionInfoProductName={#PluginName}
VersionInfoCompany=StreamMedia
VersionInfoTextVersion={#PluginVersion}
#ifdef SignBuild
SignTool=streammedia
SignedUninstaller=yes
#endif

[Languages]
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "portable"; Description: "Instalar em uma pasta do OBS Portable"; Flags: unchecked

[Files]
; Changelog exibido no assistente durante atualizações
Source: "CHANGELOG.txt"; Flags: dontcopy
Source: "CHANGELOG.en-US.txt"; Flags: dontcopy

; Instalação padrão (ProgramData\obs-studio\plugins\stream-media-plugin ou diretório escolhido)
Source: "..\release\{#PluginConfig}\{#PluginId}\bin\64bit\{#PluginId}.dll"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion; Tasks: not portable
Source: "..\release\{#PluginConfig}\{#PluginId}\data\*"; DestDir: "{app}\data"; Flags: ignoreversion recursesubdirs createallsubdirs; Tasks: not portable
Source: "..\CHANGELOG.md"; DestDir: "{app}"; Flags: ignoreversion; Tasks: not portable

; Instalação OBS Portable
Source: "..\release\{#PluginConfig}\{#PluginId}\bin\64bit\{#PluginId}.dll"; DestDir: "{code:GetPortableObsDir}\obs-plugins\64bit"; Flags: ignoreversion; Tasks: portable
Source: "..\release\{#PluginConfig}\{#PluginId}\data\*"; DestDir: "{code:GetPortableObsDir}\data\obs-plugins\{#PluginId}"; Flags: ignoreversion recursesubdirs createallsubdirs; Tasks: portable

[UninstallDelete]
Type: dirifempty; Name: "{app}\bin\64bit"
Type: dirifempty; Name: "{app}\bin"
Type: dirifempty; Name: "{app}\data\locale"
Type: dirifempty; Name: "{app}\data\templates"
Type: dirifempty; Name: "{app}\data\remote"
Type: dirifempty; Name: "{app}\data"
Type: dirifempty; Name: "{app}"

[Code]
var
  ChangelogPage: TOutputMsgMemoWizardPage;
  PortablePage: TInputDirWizardPage;

function PortableFile(const RelativePath: String): String;
begin
  Result := AddBackslash(PortablePage.Values[0]) + RelativePath;
end;

function PortableObsExe: String;
begin
  Result := PortableFile('bin\64bit\obs64.exe');
  if not FileExists(Result) then
    Result := PortableFile('obs64.exe');
end;

function GetInstalledVersion: String;
var
  UninstallKey: String;
begin
  Result := '';
  UninstallKey := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{9E5A3B71-4D8C-4F2A-A91E-8C72D15B6043}_is1';
  if not RegQueryStringValue(HKLM, UninstallKey, 'DisplayVersion', Result) then
    RegQueryStringValue(HKCU, UninstallKey, 'DisplayVersion', Result);
end;

function IsUpgradeInstall: Boolean;
var
  UninstallKey: String;
begin
  UninstallKey := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{9E5A3B71-4D8C-4F2A-A91E-8C72D15B6043}_is1';
  Result := RegKeyExists(HKLM, UninstallKey) or RegKeyExists(HKCU, UninstallKey) or
    FileExists(ExpandConstant('{commonappdata}\obs-studio\plugins\{#PluginId}\bin\64bit\{#PluginId}.dll'));
end;

function InitializeSetup: Boolean;
begin
  Result := IsWin64;
  if not Result then
    MsgBox('O StreamMedia Engine requer Windows x64.', mbCriticalError, MB_OK);
end;

procedure InitializeWizard;
var
  SavedPortableDir: String;
  InstalledVer: String;
  ChangelogRaw: AnsiString;
  ChangelogCaption: String;
  ChangelogDesc: String;
  ChangelogSub: String;
begin
  InstalledVer := GetInstalledVersion;
  if ActiveLanguage = 'english' then
  begin
    ChangelogCaption := 'What''s New in {#PluginName} {#PluginVersion}';
    if InstalledVer <> '' then
      ChangelogDesc := 'Updating from version ' + InstalledVer + ' to {#PluginVersion}'
    else
      ChangelogDesc := 'Review the changes included in version {#PluginVersion}';
    ChangelogSub := 'Summary of new features, improvements, and fixes in this release:';
  end
  else
  begin
    ChangelogCaption := 'Novidades do {#PluginName} {#PluginVersion}';
    if InstalledVer <> '' then
      ChangelogDesc := 'Atualizando da versão ' + InstalledVer + ' para {#PluginVersion}'
    else
      ChangelogDesc := 'Confira as novidades da versão {#PluginVersion}';
    ChangelogSub := 'Resumo dos novos recursos, melhorias e correções desta atualização:';
  end;

  ChangelogPage := CreateOutputMsgMemoPage(wpWelcome, ChangelogCaption, ChangelogDesc, ChangelogSub, '');
  if ActiveLanguage = 'english' then
  begin
    ExtractTemporaryFile('CHANGELOG.en-US.txt');
    if LoadStringFromFile(ExpandConstant('{tmp}\CHANGELOG.en-US.txt'), ChangelogRaw) then
      ChangelogPage.RichEditViewer.Text := Utf8Decode(ChangelogRaw);
  end
  else
  begin
    ExtractTemporaryFile('CHANGELOG.txt');
    if LoadStringFromFile(ExpandConstant('{tmp}\CHANGELOG.txt'), ChangelogRaw) then
      ChangelogPage.RichEditViewer.Text := Utf8Decode(ChangelogRaw);
  end;

  PortablePage := CreateInputDirPage(wpSelectTasks,
    'OBS Portable',
    'Selecione a pasta principal do OBS Portable',
    'Escolha a pasta que contém obs64.exe e as pastas obs-plugins e data.',
    False,
    '');
  PortablePage.Add('');

  SavedPortableDir := ExpandConstant('{param:PORTABLEDIR|}');
  if Trim(SavedPortableDir) = '' then
    SavedPortableDir := GetPreviousData('PortableDir', '');
  PortablePage.Values[0] := SavedPortableDir;
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  if WizardIsTaskSelected('portable') then
    SetPreviousData(PreviousDataKey, 'PortableDir', PortablePage.Values[0]);
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := False;
  if (PageID = ChangelogPage.ID) and (not IsUpgradeInstall) then
    Result := True
  else if (PageID = wpSelectTasks) and IsUpgradeInstall then
    Result := True
  else if PageID = PortablePage.ID then
    Result := (not WizardIsTaskSelected('portable')) or (IsUpgradeInstall and FileExists(PortableObsExe));
end;

procedure CurPageChanged(CurPageID: Integer);
var
  InstalledVer: String;
begin
  if (CurPageID = wpReady) and IsUpgradeInstall then
  begin
    InstalledVer := GetInstalledVersion;
    if ActiveLanguage = 'english' then
    begin
      WizardForm.PageNameLabel.Caption := 'Ready to Update';
      WizardForm.PageDescriptionLabel.Caption :=
        'A previous installation of {#PluginName} was detected. Click Update to continue.';
      if InstalledVer <> '' then
        WizardForm.ReadyLabel.Caption :=
          '{#PluginName} ' + InstalledVer + ' will be updated to {#PluginVersion} on your computer.'
      else
        WizardForm.ReadyLabel.Caption :=
          '{#PluginName} will be updated to {#PluginVersion} on your computer.';
      WizardForm.NextButton.Caption := '&Update';
    end
    else
    begin
      WizardForm.PageNameLabel.Caption := 'Pronto para Atualizar';
      WizardForm.PageDescriptionLabel.Caption :=
        'Uma instalação existente do {#PluginName} foi detectada. Clique em Atualizar para continuar.';
      if InstalledVer <> '' then
        WizardForm.ReadyLabel.Caption :=
          'O {#PluginName} (' + InstalledVer + ') será atualizado para a versão {#PluginVersion}.'
      else
        WizardForm.ReadyLabel.Caption :=
          'O {#PluginName} será atualizado para a versão {#PluginVersion}.';
      WizardForm.NextButton.Caption := '&Atualizar';
    end;
  end;
end;

function GetPortableObsDir(Param: String): String;
begin
  Result := PortablePage.Values[0];
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = PortablePage.ID) and (Trim(PortablePage.Values[0]) = '') then
  begin
    MsgBox('Selecione a pasta principal do OBS Portable.', mbError, MB_OK);
    Result := False;
  end;

  if Result and (CurPageID = wpReady) then
  begin
    if WizardIsTaskSelected('portable') then
    begin
      if not FileExists(PortableObsExe) then
      begin
        MsgBox('obs64.exe não foi encontrado na pasta selecionada do OBS Portable.', mbError, MB_OK);
        Result := False;
      end;
    end
    else if not FileExists(ExpandConstant('{pf64}\obs-studio\bin\64bit\obs64.exe')) then
    begin
      MsgBox('OBS Studio x64 não foi encontrado em Program Files.', mbError, MB_OK);
      Result := False;
    end;

    if Result and CheckForMutexes('OBSStudio') then
    begin
      MsgBox('Feche o OBS Studio antes de instalar ou atualizar o StreamMedia Engine.', mbError, MB_OK);
      Result := False;
    end;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if CheckForMutexes('OBSStudio') then
    Result := 'Feche o OBS Studio antes de continuar a instalação ou atualização do StreamMedia Engine.';
end;

function InitializeUninstall: Boolean;
begin
  Result := True;
  if CheckForMutexes('OBSStudio') then
  begin
    MsgBox('Feche o OBS Studio antes de desinstalar o StreamMedia Engine.', mbError, MB_OK);
    Result := False;
  end;
end;
