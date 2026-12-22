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

; Faculty & Administrator Native Console
Source: "..\..\out\build\x64-release\apps\kms-console\kms-console.exe"; DestDir: "{app}\bin"; Components: server; Flags: ignoreversion

; Workstation Agent
Source: "..\..\out\build\x64-release\apps\kms-agent\kms-agent.exe"; DestDir: "{app}\bin"; Components: agent; Flags: ignoreversion

; Certificate Generation Utility
Source: "..\..\out\build\x64-release\apps\kms-tools\kms-certgen.exe"; DestDir: "{app}\bin"; Components: tools; Flags: ignoreversion

; Initial Database: intentionally NOT shipped (Phase 2, KMS-D-013).
; data/kms_database.json does not exist in the repo and must never be baked
; into the installer. The server initializes its database on first start;
; the administrator account is created via POST /api/v1/auth/setup-admin
; (or KMS_ADMIN_INITIAL_PASSWORD). PostgreSQL deployments run migrations
; 001 + 002 and the seeds in database/seeds/.

; Assets & Migrations
Source: "..\..\assets\*"; DestDir: "{app}\assets"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\..\database\migrations\*"; DestDir: "{app}\database\migrations"; Flags: ignoreversion recursesubdirs createallsubdirs

; Documentation
Source: "..\..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
; Start Menu Shortcuts
Name: "{autoprograms}\{#MyAppName}\KMS Server"; Filename: "{app}\bin\{#MyAppExeName}"; WorkingDir: "{app}\bin"; IconFilename: "{app}\assets\kms_logo.ico"; Components: server
Name: "{autoprograms}\{#MyAppName}\KMS Faculty Console"; Filename: "{app}\bin\kms-console.exe"; WorkingDir: "{app}\bin"; IconFilename: "{app}\assets\kms_logo.ico"; Components: server
Name: "{autoprograms}\{#MyAppName}\KMS Workstation Agent"; Filename: "{app}\bin\{#MyAgentExeName}"; WorkingDir: "{app}\bin"; IconFilename: "{app}\assets\kms_logo.ico"; Components: agent
Name: "{autoprograms}\{#MyAppName}\Uninstall KMS"; Filename: "{uninstallexe}"

; Desktop Shortcuts
Name: "{autodesktop}\KMS Server"; Filename: "{app}\bin\{#MyAppExeName}"; WorkingDir: "{app}\bin"; IconFilename: "{app}\assets\kms_logo.ico"; Tasks: desktopicon; Components: server
Name: "{autodesktop}\KMS Faculty Console"; Filename: "{app}\bin\kms-console.exe"; WorkingDir: "{app}\bin"; IconFilename: "{app}\assets\kms_logo.ico"; Tasks: desktopicon; Components: server
Name: "{autodesktop}\KMS Workstation Agent"; Filename: "{app}\bin\{#MyAgentExeName}"; WorkingDir: "{app}\bin"; IconFilename: "{app}\assets\kms_logo.ico"; Tasks: desktopiconagent; Components: agent

[Tasks]
Name: "desktopicon"; Description: "Create Desktop shortcuts for KMS Server & Faculty Console"; GroupDescription: "Additional Shortcuts:"; Components: server
Name: "desktopiconagent"; Description: "Create Desktop shortcut for KMS Workstation Agent"; GroupDescription: "Additional Shortcuts:"; Components: agent; Flags: unchecked
Name: "firewallrules"; Description: "Configure Windows Defender Firewall rules for Lab LAN (Ports TCP 8080, 8443, 8444, 8555 & UDP 5353)"; GroupDescription: "Network Configuration:"

[Run]
; Firewall Rules Configuration
Filename: "netsh"; Parameters: "advfirewall firewall add rule name=""KMS Server API (TCP)"" dir=in action=allow protocol=TCP localport=8080,8443,8444"; Flags: runhidden; Tasks: firewallrules; Components: server
Filename: "netsh"; Parameters: "advfirewall firewall add rule name=""KMS Discovery Beacon (UDP)"" dir=in action=allow protocol=UDP localport=5353"; Flags: runhidden; Tasks: firewallrules
Filename: "netsh"; Parameters: "advfirewall firewall add rule name=""KMS Discovery Beacon (UDP Out)"" dir=out action=allow protocol=UDP localport=5353"; Flags: runhidden; Tasks: firewallrules
Filename: "netsh"; Parameters: "advfirewall firewall add rule name=""KMS Direct Screen Stream (TCP)"" dir=in action=allow protocol=TCP localport=8555"; Flags: runhidden; Tasks: firewallrules; Components: server agent

; Post-install launch option
Filename: "{app}\bin\{#MyAppExeName}"; Description: "Launch Karunya Monitoring System Server now"; Flags: nowait postinstall skipifsilent; Components: server

[UninstallRun]
; Remove Firewall rules on uninstallation
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""KMS Server API (TCP)"""; Flags: runhidden
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""KMS Discovery Beacon (UDP)"""; Flags: runhidden
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""KMS Discovery Beacon (UDP Out)"""; Flags: runhidden
Filename: "netsh"; Parameters: "advfirewall firewall delete rule name=""KMS Direct Screen Stream (TCP)"""; Flags: runhidden
