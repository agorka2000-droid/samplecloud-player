; Inno Setup script of the SampleCloud Player installer for Windows x64.
;
;   iscc /DAppVersion=0.1.3 /DStageDir=<folder> /DOutputDir=<folder> packaging\windows\player.iss
;
; StageDir is the folder the CI "Package" step puts into the Windows zip:
;   SampleCloud Player.clap, SampleCloud Player.vst3\ (bundle folder),
;   SampleCloud Player.exe (the standalone app), LICENSE, THIRD_PARTY_NOTICES.md

#ifndef AppVersion
  #error Pass /DAppVersion=<version>
#endif
#ifndef StageDir
  #error Pass /DStageDir=<folder with the built files>
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif

#define AppName "SampleCloud Player"
#define AppExe "SampleCloud Player.exe"
#define AppPublisher "sample.cloud"
#define AppUrl "https://sample.cloud/player"

[Setup]
; Never change the AppId: upgrades and the uninstaller find the installation by it.
AppId={{0411B0EC-8143-4549-9793-808B30E43D0B}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppUrl}
AppSupportURL=https://github.com/agorka2000-droid/samplecloud-player/issues
AppUpdatesURL={#AppUrl}
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
LicenseFile={#StageDir}\LICENSE
SetupIconFile={#SourcePath}..\..\resources\icon\player.ico
OutputDir={#OutputDir}
OutputBaseFilename=SampleCloud-Player-{#AppVersion}-windows-x64-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; For everyone (C:\Program Files\Common Files, needs admin rights), or for the current user only
; (%LOCALAPPDATA%\Programs\Common\CLAP and VST3, which hosts also scan): {autocf64} follows the choice.
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
MinVersion=10.0
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\{#AppExe}
; A DAW that has the plugin loaded keeps the files open: offer to close it.
CloseApplications=yes
ChangesAssociations=yes

[Types]
Name: "full"; Description: "Plugins and the standalone app"
Name: "custom"; Description: "Choose what to install"; Flags: iscustom

[Components]
Name: "clap"; Description: "CLAP plugin (Common Files\CLAP)"; Types: full custom
Name: "vst3"; Description: "VST3 plugin (Common Files\VST3)"; Types: full custom
Name: "app"; Description: "Standalone app (plays without a DAW)"; Types: full custom

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut for the standalone app"; Components: app; Flags: unchecked
Name: "sfzassoc"; Description: "Open .sfz files with the standalone app"; Components: app; Flags: unchecked

[Files]
Source: "{#StageDir}\SampleCloud Player.clap"; DestDir: "{autocf64}\CLAP"; Components: clap; Flags: ignoreversion
Source: "{#StageDir}\SampleCloud Player.vst3\*"; DestDir: "{autocf64}\VST3\SampleCloud Player.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#StageDir}\{#AppExe}"; DestDir: "{app}"; Components: app; Flags: ignoreversion
Source: "{#StageDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\{#AppExe}"; Components: app
Name: "{group}\Uninstall {#AppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Components: app; Tasks: desktopicon

[Registry]
; .sfz -> the standalone app (HKA: HKLM when installed for everyone, HKCU for the current user)
Root: HKA; Subkey: "Software\Classes\.sfz\OpenWithProgids"; ValueType: string; ValueName: "SampleCloudPlayer.sfz"; ValueData: ""; Flags: uninsdeletevalue; Tasks: sfzassoc
Root: HKA; Subkey: "Software\Classes\SampleCloudPlayer.sfz"; ValueType: string; ValueName: ""; ValueData: "SFZ instrument"; Flags: uninsdeletekey; Tasks: sfzassoc
Root: HKA; Subkey: "Software\Classes\SampleCloudPlayer.sfz\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#AppExe},0"; Tasks: sfzassoc
Root: HKA; Subkey: "Software\Classes\SampleCloudPlayer.sfz\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExe}"" ""%1"""; Tasks: sfzassoc
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExe}\SupportedTypes"; ValueType: string; ValueName: ".sfz"; ValueData: ""; Flags: uninsdeletekey; Components: app

[Run]
Filename: "{app}\{#AppExe}"; Description: "Start {#AppName}"; Components: app; Flags: nowait postinstall skipifsilent unchecked runasoriginaluser
