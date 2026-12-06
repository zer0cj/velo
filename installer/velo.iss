; Velo installer (Inno Setup 6). Built by build.ps1 -Installer, which passes
; AppVersion from CMakeLists.txt.
;
; Machine-wide installation to Program Files\Velo; administrator approval required.
; Registers Velo as an app that can open its image types; Windows only lets
; the user make it the default, which Velo offers to help with after install.

#ifndef AppVersion
  #error AppVersion must be defined, e.g. ISCC /DAppVersion=0.1.0 velo.iss
#endif

#ifndef BinaryDir
  #define BinaryDir "..\build\x64\Release"
#endif

[Setup]
; Never change AppId: it's how upgrades and uninstall find this app.
AppId={{C01A54BA-AAC9-43A3-AF55-F4882A4FC260}
AppName=Velo
AppVersion={#AppVersion}
AppVerName=Velo {#AppVersion}
AppPublisher=BirdsWithPants
VersionInfoVersion={#AppVersion}
DefaultDirName={commonpf64}\Velo
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UsePreviousAppDir=no
OutputDir=..\build\installer
OutputBaseFilename=VeloSetup-{#AppVersion}
SetupIconFile=..\src\viewer\velo.ico
UninstallDisplayIcon={app}\Velo.exe
UninstallDisplayName=Velo
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
ChangesAssociations=yes
; Close a running Velo before replacing it (Windows Restart Manager). Velo saves
; a pending rotation and its window position when asked to close this way.
CloseApplications=yes
RestartApplications=no

[Tasks]
Name: "foldermenu"; Description: "Add ""Browse with Velo"" when right-clicking a folder"
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked

[Files]
; Package the freshly verified x64 viewer and editor together. Windows on ARM
; can run this x64 build through its compatibility layer.
Source: "{#BinaryDir}\Velo.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BinaryDir}\VeloEdit.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Velo"; Filename: "{app}\Velo.exe"
Name: "{autodesktop}\Velo"; Filename: "{app}\Velo.exe"; Tasks: desktopicon

[Registry]
; Where Velo is installed. The app only registers itself, and only offers to
; become the default, when it runs from here.
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo"; Flags: uninsdeletekey
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo"; ValueType: string; ValueName: "InstallDir"; ValueData: "{app}"
Root: HKLM; Subkey: "Software\BirdsWithPants"; Flags: uninsdeletekeyifempty

; The file type Velo opens.
Root: HKLM; Subkey: "Software\Classes\Velo.Image"; ValueType: string; ValueName: ""; ValueData: "Velo image"; Flags: uninsdeletekey
Root: HKLM; Subkey: "Software\Classes\Velo.Image\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\Velo.exe"",0"
Root: HKLM; Subkey: "Software\Classes\Velo.Image\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\Velo.exe"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\Velo.Image\Application"; ValueType: string; ValueName: "ApplicationName"; ValueData: "Velo"

; Velo in Open with.
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "Velo"; Flags: uninsdeletekey
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\Velo.exe"" ""%1"""

; Velo in Settings > Default apps.
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "Velo"
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "Fast image viewer"
Root: HKLM; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "Velo"; ValueData: "Software\BirdsWithPants\Velo\Capabilities"; Flags: uninsdeletevalue

; Each supported extension: Open with entry, supported type, default-app capability.
; (generated list: keep in sync with kExtensions in src/core/folder.cpp)
Root: HKLM; Subkey: "Software\Classes\.jpg\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".jpg"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".jpg"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.jpeg\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".jpeg"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".jpeg"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.jpe\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".jpe"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".jpe"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.jfif\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".jfif"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".jfif"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.png\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".png"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".png"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.gif\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".gif"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".gif"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.bmp\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".bmp"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".bmp"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.tif\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".tif"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".tif"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.tiff\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".tiff"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".tiff"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.webp\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".webp"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".webp"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.heic\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".heic"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".heic"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.heif\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".heif"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".heif"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.avif\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".avif"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".avif"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.tga\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".tga"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".tga"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.psd\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".psd"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".psd"; ValueData: "Velo.Image"
; RAW support requires a compatible Windows codec.
Root: HKLM; Subkey: "Software\Classes\.dng\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".dng"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".dng"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.cr2\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".cr2"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".cr2"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.cr3\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".cr3"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".cr3"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.nef\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".nef"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".nef"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.nrw\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".nrw"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".nrw"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.arw\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".arw"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".arw"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.sr2\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".sr2"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".sr2"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.srf\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".srf"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".srf"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.orf\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".orf"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".orf"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.rw2\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".rw2"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".rw2"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.raf\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".raf"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".raf"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.pef\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".pef"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".pef"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.srw\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".srw"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".srw"; ValueData: "Velo.Image"
Root: HKLM; Subkey: "Software\Classes\.raw\OpenWithProgids"; ValueType: string; ValueName: "Velo.Image"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Classes\Applications\Velo.exe\SupportedTypes"; ValueType: string; ValueName: ".raw"; ValueData: ""
Root: HKLM; Subkey: "Software\BirdsWithPants\Velo\Capabilities\FileAssociations"; ValueType: string; ValueName: ".raw"; ValueData: "Velo.Image"

; Remove the folder menu if it was unticked on an upgrade.
Root: HKLM; Subkey: "Software\Classes\Directory\shell\Velo"; Flags: deletekey; Tasks: not foldermenu
Root: HKLM; Subkey: "Software\Classes\Directory\Background\shell\Velo"; Flags: deletekey; Tasks: not foldermenu

; Browse with Velo, on folders and on a folder's background. On Windows 11
; these appear under "Show more options".
Root: HKLM; Subkey: "Software\Classes\Directory\shell\Velo"; ValueType: string; ValueName: ""; ValueData: "Browse with Velo"; Tasks: foldermenu; Flags: uninsdeletekey
Root: HKLM; Subkey: "Software\Classes\Directory\shell\Velo"; ValueType: string; ValueName: "Icon"; ValueData: """{app}\Velo.exe"",0"; Tasks: foldermenu
Root: HKLM; Subkey: "Software\Classes\Directory\shell\Velo\command"; ValueType: string; ValueName: ""; ValueData: """{app}\Velo.exe"" ""%1"""; Tasks: foldermenu
Root: HKLM; Subkey: "Software\Classes\Directory\Background\shell\Velo"; ValueType: string; ValueName: ""; ValueData: "Browse with Velo"; Tasks: foldermenu; Flags: uninsdeletekey
Root: HKLM; Subkey: "Software\Classes\Directory\Background\shell\Velo"; ValueType: string; ValueName: "Icon"; ValueData: """{app}\Velo.exe"",0"; Tasks: foldermenu
Root: HKLM; Subkey: "Software\Classes\Directory\Background\shell\Velo\command"; ValueType: string; ValueName: ""; ValueData: """{app}\Velo.exe"" ""%V"""; Tasks: foldermenu

[Run]
Filename: "{app}\Velo.exe"; Description: "Open Velo"; Flags: nowait postinstall skipifsilent runasoriginaluser

; Settings in %APPDATA%\Velo are kept on uninstall, so a reinstall remembers them.

[Code]
function InitializeSetup(): Boolean;
var
  LegacyKey: String;
begin
  LegacyKey := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{C01A54BA-AAC9-43A3-AF55-F4882A4FC260}_is1';
  Result := not (RegKeyExists(HKCU64, LegacyKey) or RegKeyExists(HKCU32, LegacyKey));
  if not Result then
    SuppressibleMsgBox('An earlier per-user installation of Velo is installed for this account.' + #13#10 + #13#10 +
      'Uninstall Velo from Windows Settings > Apps > Installed apps, then run this installer again.' + #13#10 + #13#10 +
      'Your Velo settings are kept. This version installs for all users in Program Files\Velo.',
      mbInformation, MB_OK, IDOK);
end;
