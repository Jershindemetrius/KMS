; =====================================================================
; Karunya Monitoring System (KMS) - Windows Production Setup Script
; Inno Setup 6.x Definition File (Generates VS Code style Setup EXE)
; =====================================================================

#define MyAppName "Karunya Monitoring System"
#define MyAppShortName "KMS"
#define MyAppVersion "1.0.0"
#define MyAppPublisher "Karunya Institute of Technology and Sciences"
#define MyAppURL "https://www.karunya.edu"
#define MyAppExeName "kms-server.exe"
#define MyAgentExeName "kms-agent.exe"
#define MyCertGenExeName "kms-certgen.exe"

[Setup]
AppId={{C84F392C-38F7-41DA-8BC6-E9F3A961208D}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={autopf}\KMS
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
OutputBaseFilename=KMS-Setup-{#MyAppVersion}-win64
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
OutputDir=..\..\out\installer
SetupIconFile=..\..\assets\kms_logo.ico
UninstallIconFile=..\..\assets\kms_logo.ico

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Types]
Name: "full"; Description: "Full Campus Installation (Server & Native Platform + Agent + Tools)"
Name: "server"; Description: "KMS Lab Server & Faculty/Admin Console"
Name: "agent"; Description: "KMS Student Workstation Background Agent Only"
Name: "custom"; Description: "Custom Component Selection"; Flags: iscustom

[Components]
Name: "server"; Description: "KMS Server & Native Desktop Platform (Admin, Faculty, Student UI)"; Types: full server custom
Name: "agent"; Description: "KMS Lab Station Agent & Policy Watchdog"; Types: full agent custom
Name: "tools"; Description: "KMS Campus Security & Certificate Utilities"; Types: full server custom

[Files]
; Server Binaries & Native UI
Source: "..\..\out\build\x64-release\apps\kms-server\kms-server.exe"; DestDir: "{app}\bin"; Components: server; Flags: ignoreversion

; Workstation Agent
Source: "..\..\out\build\x64-release\apps\kms-agent\kms-agent.exe"; DestDir: "{app}\bin"; Components: agent; Flags: ignoreversion

; Certificate Generation Utility
Source: "..\..\out\build\x64-release\apps\kms-tools\kms-certgen.exe"; DestDir: "{app}\bin"; Components: tools; Flags: ignoreversion

; Initial Database Setup Seed
Source: "..\..\data\kms_database.json"; DestDir: "{app}\data"; Components: server; Flags: onlyifdoesntexist uninsneveruninstall

; Documentation
Source: "..\..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
; Start Menu Shortcuts
Name: "{autoprograms}\{#MyAppName}\{#MyAppName}"; Filename: "{app}\bin\{#MyAppExeName}"; Components: server
Name: "{autoprograms}\{#MyAppName}\KMS Workstation Agent"; Filename: "{app}\bin\{#MyAgentExeName}"; Components: agent
Name: "{autoprograms}\{#MyAppName}\Uninstall KMS"; Filename: "{uninstallexe}"

; Desktop Shortcuts
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\bin\{#MyAppExeName}"; Tasks: desktopicon; Components: server
Name: "{autodesktop}\KMS Workstation Agent"; Filename: "{app}\bin\{#MyAgentExeName}"; Tasks: desktopiconagent; Components: agent

[Tasks]
Name: "desktopicon"; Description: "Create a Desktop shortcut for KMS Server & Native Console"; GroupDescription: "Additional Shortcuts:"; Components: server
Name: "desktopiconagent"; Description: "Create a Desktop shortcut for KMS Workstation Agent"; GroupDescription: "Additional Shortcuts:"; Components: agent; Flags: unchecked
Name: "firewallrules"; Description: "Configure Windows Defender Firewall rules for LAN/Wi-Fi (Ports 8080 & 8081)"; GroupDescription: "Network Configuration:"

[Run]
; Firewall Rules Configuration
Filename: "netsh"; Parameters: "advfirewall firewall add rule name=""KMS Lab Server HTTP/WS"" dir=in action=allow protocol=TCP localport=8080"; Flags: runhidden; Tasks: firewallrules; Components: server
Filename: "netsh"; Parameters: "advfirewall firewall add rule name=""KMS Discovery UDP In"" dir=in action=allow protocol=UDP localport=8081"; Flags: runhidden; Tasks: firewallrules
Filename: "netsh"; Parameters: "advfirewall firewall add rule name=""KMS Discovery UDP Out"" dir=out action=allow protocol=UDP localport=8081"; Flags: runhidden; Tasks: firewallrules

; Post-install launch option
Filename: "{app}\bin\{#MyAppExeName}"; Description: "Launch Karunya Monitoring System now"; Flags: nowait postinstall skipifsilent; Components: server

[UninstallRun]
; Remove Firewall rules on uninstallation
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""KMS Lab Server HTTP/WS"""; Flags: runhidden
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""KMS Discovery UDP In"""; Flags: runhidden
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""KMS Discovery UDP Out"""; Flags: runhidden
