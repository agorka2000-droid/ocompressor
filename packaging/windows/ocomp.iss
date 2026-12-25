; Inno Setup script of the OCompressor installer for Windows x64.
;
;   iscc /DAppVersion=1.0.0 /DStageDir=<folder> /DOutputDir=<folder> packaging\windows\ocomp.iss
;
; StageDir holds what packaging/windows/stage.ps1 copies there:
;   OCompressor.clap, OCompressor.vst3\ (bundle folder), LICENSE, THIRD_PARTY_NOTICES.md,
;   TRADEMARKS.md, licenses\

#ifndef AppVersion
  #error Pass /DAppVersion=<version>
#endif
#ifndef StageDir
  #error Pass /DStageDir=<folder with the built files>
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif

#define AppName "OCompressor"
#define AppPublisher "Oleg Sharonov"
#define AppUrl "https://sample.cloud/ocompressor"

[Setup]
; Never change the AppId: upgrades and the uninstaller find the installation by it.
AppId={{CBA5D16D-5904-473B-81EB-684703A335B2}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppUrl}
AppSupportURL=https://github.com/agorka2000-droid/ocompressor/issues
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\{#AppName}
DisableProgramGroupPage=yes
; {app} holds the licenses and the uninstaller; the plug-ins go where hosts look for them.
DisableDirPage=yes
LicenseFile={#StageDir}\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename=OCompressor-{#AppVersion}-windows-x64-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupIconFile={#SourcePath}..\..\resources\icon\ocomp.ico
; For everyone (C:\Program Files\Common Files, needs admin rights), or for the current user only
; (%LOCALAPPDATA%\Programs\Common\CLAP and VST3, which hosts also scan): {autocf64} follows the choice.
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
MinVersion=10.0
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\ocomp.ico
; A DAW that has the plugin loaded keeps the files open: offer to close it.
CloseApplications=yes

[Types]
Name: "full"; Description: "Both plug-in formats"
Name: "custom"; Description: "Choose what to install"; Flags: iscustom

[Components]
Name: "clap"; Description: "CLAP plugin (Common Files\CLAP)"; Types: full custom
Name: "vst3"; Description: "VST3 plugin (Common Files\VST3)"; Types: full custom

[Files]
Source: "{#StageDir}\OCompressor.clap"; DestDir: "{autocf64}\CLAP"; Components: clap; Flags: ignoreversion
Source: "{#StageDir}\OCompressor.vst3\*"; DestDir: "{autocf64}\VST3\OCompressor.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SourcePath}..\..\resources\icon\ocomp.ico"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\TRADEMARKS.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\licenses\*"; DestDir: "{app}\licenses"; Flags: ignoreversion recursesubdirs
