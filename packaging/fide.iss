; The Windows installer, made with Inno Setup 6:
;   ISCC /DVersion=2.0.0 /DStage=<folder with app\bin and browser\bin> /DOutput=<folder> fide.iss
[Setup]
AppId={{6E0D8E4B-52C5-4C0B-9A53-0F6B1D8B7F21}
AppName=Fide
AppVersion={#Version}
AppPublisher=nahnah
AppPublisherURL=https://fide.blatfiron.com
AppSupportURL=https://github.com/Nandanrmenon/fide/issues
AppUpdatesURL=https://fide.blatfiron.com
; For the current user, so no administrator is needed. The installer offers "all users" too.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog commandline
DefaultDirName={autopf}\Fide
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\fide.exe
UninstallDisplayName=Fide
SetupIconFile=fide.ico
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; The first Windows with a pseudoconsole, for the terminal.
MinVersion=10.0.17763
OutputDir={#Output}
OutputBaseFilename=fide-{#Version}-windows-x64-setup

[Types]
Name: "simple"; Description: "Fide"
Name: "full"; Description: "Fide with the built-in browser"
Name: "custom"; Description: "Custom"; Flags: iscustom

[Components]
Name: "app"; Description: "Fide"; Types: simple full custom; Flags: fixed
Name: "browser"; Description: "Built-in browser, to preview web apps inside Fide"; Types: full

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[Files]
Source: "{#Stage}\app\bin\*"; DestDir: "{app}"; Components: app; Flags: ignoreversion recursesubdirs
Source: "{#Stage}\browser\bin\*"; DestDir: "{app}"; Components: browser; Flags: ignoreversion recursesubdirs
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "THIRD-PARTY.txt"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Fide"; Filename: "{app}\fide.exe"
Name: "{autodesktop}\Fide"; Filename: "{app}\fide.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\fide.exe"; Description: "{cm:LaunchProgram,Fide}"; Flags: nowait postinstall skipifsilent
; Fide itself runs the installer with /SILENT /UPDATE=1, see src/updates.cpp.
Filename: "{app}\fide.exe"; Flags: nowait runasoriginaluser skipifnotsilent; Check: IsUpdate

[Code]
function IsUpdate: Boolean;
begin
  Result := ExpandConstant('{param:UPDATE|0}') = '1';
end;
