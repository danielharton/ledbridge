; Compiled by package.ps1, which passes Arch, Version, Source (the folder to install) and Output.
#if Arch == "x64"
  #define Processors "x64compatible"
#elif Arch == "arm64"
  #define Processors "arm64"
#elif Arch == "x86"
  #define Processors "x86compatible"
#else
  #error Arch must be x64, x86 or arm64
#endif
#define Name "LED Bridge Client"

[Setup]
AppId={{7B0E2C61-3C0F-4E55-9F0E-5D0C8E6B4A17}
AppName={#Name}
AppVersion={#Version}
AppPublisher=LupByte
VersionInfoVersion={#Version}
DefaultDirName={autopf}\{#Name}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed={#Processors}
#if Arch != "x86"
ArchitecturesInstallIn64BitMode={#Processors}
#endif
MinVersion=10.0.15063
OutputDir={#Output}
OutputBaseFilename=LedBridge-{#Version}-windows-{#Arch}-setup
SetupIconFile=..\LedBridgeClient\app.ico
UninstallDisplayIcon={app}\LedBridgeClient.exe
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "ro"; MessagesFile: "compiler:Default.isl,Romanian.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\{#Name}"; Filename: "{app}\LedBridgeClient.exe"
Name: "{autodesktop}\{#Name}"; Filename: "{app}\LedBridgeClient.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\LedBridgeClient.exe"; Description: "{cm:LaunchProgram,{#Name}}"; Flags: nowait postinstall skipifsilent
