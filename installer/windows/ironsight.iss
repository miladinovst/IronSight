#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

[Setup]
AppId={{8D62C1A4-5F93-4A89-9E71-C45A8E91F0B2}
AppName=IronSight
AppVersion={#AppVersion}
AppPublisher=IronSight Open-Source Contributors
AppPublisherURL=https://miladinovst.github.io/IronSight/
DefaultDirName={autopf}\IronSight
DefaultGroupName=IronSight
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir=..\..\dist
OutputBaseFilename=IronSight-Setup-{#AppVersion}-win64
SetupIconFile=..\..\assets\ironsight.ico
Compression=lzma2/ultra64
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile=..\..\LICENSE
WizardStyle=modern

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; GroupDescription: "Additional icons:"

[Files]
Source: "..\..\build\IronSight.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\build\ironsight-cli.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\assets\ironsight.ico"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\assets\ironsight.svg"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\IronSight"; Filename: "{app}\IronSight.exe"; IconFilename: "{app}\ironsight.ico"
Name: "{group}\Uninstall IronSight"; Filename: "{uninstallexe}"
Name: "{autodesktop}\IronSight"; Filename: "{app}\IronSight.exe"; IconFilename: "{app}\ironsight.ico"; Tasks: desktopicon

[Run]
Filename: "{app}\IronSight.exe"; Description: "Launch IronSight"; Flags: nowait postinstall skipifsilent
