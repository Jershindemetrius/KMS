# Karunya Monitoring System (KMS) — Multi-Platform Setup & Packaging Guide

This guide describes how to build, package, and generate **VS Code-style Setup Installers** for Windows, Linux, and macOS.

---

## 1. Windows Setup Installer (`KMS-Setup-1.0.0-Windows.exe`)

KMS provides a native self-contained Windows C++20 Setup Wizard (`kms-setup.exe`) that embeds all server, agent, certgen, and uninstaller binaries into a single executable installer.

### Automated 1-Click Windows Setup Build
```powershell
# Using PowerShell
powershell -ExecutionPolicy Bypass -File installer\windows\build_installer.ps1 -BuildType Release

# Or using Batch
installer\windows\build_installer.bat
```

### Manual CMake & Ninja Build
```cmd
call "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" -arch=x64
cmake -B out/build/x64-release -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C out/build/x64-release kms-server kms-agent kms-certgen kms-uninstall kms-setup
copy out\build\x64-release\apps\kms-tools\kms-setup.exe out\installer\KMS-Setup-1.0.0-Windows.exe
```

**Output Package**: `out/installer/KMS-Setup-1.0.0-Windows.exe` (~2.37 MB)

**Features included:**
- Modern GUI Wizard with custom installation directory selector (`C:\Program Files\KMS`).
- Embedded payloads extracted at install time (`kms-server.exe`, `kms-agent.exe`, `kms-certgen.exe`, `uninstall.exe`).
- Initializes master database with admin account (`admin@karunya.edu` / `admin123`).
- Creates Start Menu and Desktop shortcuts with official Karunya shield logo.
- Automatically configures Windows Defender Firewall rules for TCP 8080 (Lab Server) and UDP 8081 (Campus Discovery).
- Registers in Windows Settings / Control Panel Add & Remove Programs with silent uninstall support (`uninstall.exe /S`).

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

### Generate .app Bundle & .dmg Disk Image
```bash
# Build binaries on macOS
cmake -B out/build/macos-release -DCMAKE_BUILD_TYPE=Release
cmake --build out/build/macos-release

# Package into .dmg
chmod +x installer/macos/build_dmg.sh
./installer/macos/build_dmg.sh
```
Output: `out/installer/KMS-1.0.0-macOS.dmg`
- Bundles `KMS.app` containing `Info.plist`, `kms-server`, `kms-agent`, `kms-certgen`, and initial `data/kms_database.json`.
- Drag-and-drop installer to `/Applications`.
