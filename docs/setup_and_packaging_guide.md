# Karunya Monitoring System (KMS) — Multi-Platform Setup & Packaging Guide

This guide describes how to build, package, and generate **VS Code-style Setup Installers** for Windows, Linux, and macOS.

---

## 1. Windows Setup File (EXE / MSI / ZIP)

### Option A: Inno Setup 6 (VS Code-style GUI Setup Wizard)
1. Install [Inno Setup 6](https://jrsoftware.org/isdl.php).
2. Build the KMS project:
   ```cmd
   cmake --build out/build/x64-debug --config Release
   ```
3. Compile the setup script:
   ```cmd
   "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" installer\windows\kms_installer.iss
   ```
4. Output installer generated at:
   `out/installer/KMS-Setup-1.0.0-win64.exe`

**Features included:**
- Modern wizard with custom directory selector.
- Automatically installs `kms-server.exe` (Native Platform Console), `kms-agent.exe`, and `kms-certgen.exe`.
- Creates Start Menu and Desktop shortcuts.
- Configures Windows Defender Firewall rules for TCP 8080 (Lab Server) and UDP 8081 (Campus Discovery).
- Clean uninstallation and firewall cleanup.

### Option B: CMake CPack (NSIS / ZIP)
```cmd
cd out/build/x64-debug
cpack -G NSIS
cpack -G ZIP
```
Produces: `KMS-1.0.0-win64.exe` and `KMS-1.0.0-win64.zip`.

---

## 2. Linux Setup Files (DEB / RPM / Tarball)

### Option A: Debian / Ubuntu Package (.deb)
```bash
# Build binaries
cmake -B out/build/linux-release -DCMAKE_BUILD_TYPE=Release
cmake --build out/build/linux-release

# Generate .deb package
chmod +x installer/linux/build_deb.sh
./installer/linux/build_deb.sh
```
Output: `out/installer/KMS_1.0.0_amd64.deb`
- Installs binaries to `/opt/kms/bin/`.
- Installs `kms.desktop` application shortcut to `/usr/share/applications/`.
- Installs `kms-agent.service` systemd unit to `/etc/systemd/system/`.

Install on target machines via:
```bash
sudo dpkg -i KMS_1.0.0_amd64.deb
sudo apt-get install -f
```

### Option B: RedHat / Fedora / CentOS (.rpm)
```bash
cd out/build/linux-release
cpack -G RPM
```
Produces: `KMS-1.0.0-Linux.rpm`

### Option C: Portable Tarball (.tar.gz)
```bash
chmod +x installer/linux/build_tarball.sh
./installer/linux/build_tarball.sh
```
Produces: `out/installer/KMS-1.0.0-linux-x64.tar.gz`

---

## 3. macOS Setup File (DMG / App Bundle)

### Generate .app Bundle & .dmg Disk Image (Like VS Code for Mac)
```bash
# Build binaries on macOS
cmake -B out/build/macos-release -DCMAKE_BUILD_TYPE=Release
cmake --build out/build/macos-release

# Build macOS DMG
chmod +x installer/macos/build_dmg.sh
./installer/macos/build_dmg.sh
```
Output: `out/installer/KMS-Setup-1.0.0-macOS.dmg`
- Bundles `KMS.app` containing `Info.plist`, `kms-server`, `kms-agent`, `kms-certgen`, and initial `data/kms_database.json`.
- Users drag `KMS.app` directly into `/Applications`.

---

## 4. Platform Cross-Compilation Matrix

| Component | Windows | Linux | macOS |
|---|---|---|---|
| **Core Engine (`kms_core`)** | ✅ 100% C++20 | ✅ 100% C++20 | ✅ 100% C++20 |
| **Database (`kms_database`)** | ✅ 100% Persistent JSON | ✅ 100% Persistent JSON | ✅ 100% Persistent JSON |
| **Server Application** | ✅ Native Win32 GUI | ✅ Daemon / Headless | ✅ App Bundle / Daemon |
| **REST API Server** | ✅ Embedded Multi-threaded | ✅ Embedded Multi-threaded | ✅ Embedded Multi-threaded |
| **Agent Watchdog** | ✅ Win32 Hook Engine | ✅ Modular Linux Hook | ✅ Modular macOS Hook |
| **Installers** | ✅ Setup EXE / NSIS / ZIP | ✅ DEB / RPM / Tarball | ✅ DMG / App Bundle |
