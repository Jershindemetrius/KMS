#!/usr/bin/env python3
"""
==============================================================================
Karunya Monitoring System (KMS) - macOS DMG & Application Bundle Builder
Creates real macOS Application Bundle (KMS.app) and Apple Disk Image (.dmg)
==============================================================================
"""

import os
import sys
import shutil
import zipfile
import subprocess
from pathlib import Path

VERSION = "1.0.0"
APP_NAME = "KMS"
BUNDLE_NAME = f"{APP_NAME}.app"

def build_macos_app_and_dmg(project_root: Path, output_dir: Path):
    print(f"[*] Packaging KMS for macOS (v{VERSION})...")

    app_dir = output_dir / BUNDLE_NAME
    dmg_root = output_dir / "dmg_staging"

    # Clean old bundles
    if app_dir.exists():
        shutil.rmtree(app_dir)
    if dmg_root.exists():
        shutil.rmtree(dmg_root)

    # 1. Create KMS.app Bundle Structure
    contents_dir = app_dir / "Contents"
    macos_dir = contents_dir / "MacOS"
    resources_dir = contents_dir / "Resources"

    macos_dir.mkdir(parents=True, exist_ok=True)
    resources_dir.mkdir(parents=True, exist_ok=True)

    # 2. Write Contents/PkgInfo
    with open(contents_dir / "PkgInfo", "wb") as f:
        f.write(b"APPLKMS1")

    # 3. Write Contents/Info.plist
    plist_source = project_root / "installer" / "macos" / "Info.plist"
    if plist_source.exists():
        shutil.copy2(plist_source, contents_dir / "Info.plist")
    else:
        info_plist_content = f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleExecutable</key>
    <string>KMS</string>
    <key>CFBundleIconFile</key>
    <string>AppIcon</string>
    <key>CFBundleIdentifier</key>
    <string>com.karunya.kms</string>
    <key>CFBundleName</key>
    <string>Karunya Monitoring System</string>
    <key>CFBundleDisplayName</key>
    <string>Karunya Monitoring System</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>{VERSION}</string>
    <key>CFBundleVersion</key>
    <string>{VERSION}</string>
    <key>LSMinimumSystemVersion</key>
    <string>11.0</string>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>NSHumanReadableCopyright</key>
    <string>Copyright © 2026 Karunya Institute of Technology and Sciences. All rights reserved.</string>
</dict>
</plist>
"""
        with open(contents_dir / "Info.plist", "w", encoding="utf-8") as f:
            f.write(info_plist_content)

    # 4. Create Native Launcher script in MacOS/
    launcher_script = """#!/bin/bash
# Karunya Monitoring System (KMS) - Apple macOS Native Launcher
CURRENT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [ -f "$CURRENT_DIR/kms-server" ]; then
    exec "$CURRENT_DIR/kms-server" "$@"
elif [ -f "$CURRENT_DIR/kms-agent" ]; then
    exec "$CURRENT_DIR/kms-agent" "$@"
else
    echo "ERROR: KMS binary not found in application bundle."
    exit 1
fi
"""
    launcher_path = macos_dir / "KMS"
    with open(launcher_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(launcher_script)
    try:
        os.chmod(launcher_path, 0o755)
    except Exception:
        pass

    # 5. Copy built binaries if available
    build_dirs = [
        project_root / "build-macos-final",
        project_root / "out" / "build" / "macos-release",
        project_root / "build-release",
        project_root / "build-clean",
        project_root / "out" / "build" / "x64-debug"
    ]
    
    binaries = ["kms-server", "kms-agent", "kms-certgen"]
    for b in binaries:
        for bd in build_dirs:
            src = bd / "apps" / "kms-server" / b
            if src.exists():
                shutil.copy2(src, macos_dir / b)
                break
            src = bd / "apps" / "kms-agent" / b
            if src.exists():
                shutil.copy2(src, macos_dir / b)
                break
            src = bd / "apps" / "kms-tools" / b
            if src.exists():
                shutil.copy2(src, macos_dir / b)
                break

    # NOTE: Live mutable runtime database is NOT installed inside the app bundle.
    # PathManager defaults to ~/Library/Application Support/KMS/data/kms_database.json

    readme_source = project_root / "README.md"
    if readme_source.exists():
        shutil.copy2(readme_source, resources_dir / "README.md")

    # Verify Binary Architecture
    server_bin = macos_dir / "kms-server"
    arch_report = "UNKNOWN"
    arch_tag = "macOS"
    if server_bin.exists():
        lipo = shutil.which("lipo")
        if lipo:
            res = subprocess.run([lipo, "-info", str(server_bin)], capture_output=True, text=True)
            if res.returncode == 0:
                if "x86_64" in res.stdout and "arm64" in res.stdout:
                    arch_report = "Universal (x86_64 arm64)"
                    arch_tag = "macOS-Universal"
                elif "arm64" in res.stdout:
                    arch_report = "Apple Silicon (arm64)"
                    arch_tag = "macOS-AppleSilicon"
                elif "x86_64" in res.stdout:
                    arch_report = "Intel (x86_64)"
                    arch_tag = "macOS-Intel"
    print(f"[*] Architecture Verification: {arch_report}")

    dmg_path = output_dir / f"KMS-Setup-{VERSION}-{arch_tag}.dmg"
    if dmg_path.exists():
        dmg_path.unlink()

    print(f"[+] Application Bundle built: {app_dir}")

    # 6. Prepare DMG Staging Folder
    dmg_root.mkdir(parents=True, exist_ok=True)
    shutil.copytree(app_dir, dmg_root / BUNDLE_NAME)

    dmg_readme = """==============================================================================
Karunya Monitoring System (KMS) - macOS Setup
==============================================================================

To install KMS on your Mac:
1. Drag 'KMS.app' into your 'Applications' folder.
2. Launch 'Karunya Monitoring System' from Applications.
3. Sign in with your Karunya University credentials.

Runtime Data Location:
~/Library/Application Support/KMS/

System Requirements:
- macOS 11.0 (Big Sur) or newer
- Apple Silicon (arm64) or Intel (x86_64)
==============================================================================
"""
    with open(dmg_root / "Install_Instructions.txt", "w", encoding="utf-8", newline="\r\n") as f:
        f.write(dmg_readme)

    try:
        os.symlink("/Applications", dmg_root / "Applications")
    except Exception:
        with open(dmg_root / "Drag_To_Applications.url", "w", encoding="utf-8") as f:
            f.write("[InternetShortcut]\nURL=file:///Applications\n")

    # 7. Create .dmg Disk Image or .zip Package
    hdiutil = shutil.which("hdiutil")
    if hdiutil:
        print(f"[*] Running Apple hdiutil to produce native UDZO disk image: {dmg_path}...")
        cmd = [
            "hdiutil", "create",
            "-volname", "Karunya Monitoring System",
            "-srcfolder", str(dmg_root),
            "-ov",
            "-format", "UDZO",
            str(dmg_path)
        ]
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode == 0 and dmg_path.exists():
            print(f"[+] Native macOS DMG Created: {dmg_path} ({dmg_path.stat().st_size / (1024*1024):.2f} MB)")
    
    # If not on macOS or hdiutil not present, produce a .zip archive instead (NEVER rename tar.gz to .dmg)
    if not dmg_path.exists():
        zip_path = output_dir / f"KMS-Setup-{VERSION}-{arch_tag}.zip"
        print(f"[*] Creating ZIP package: {zip_path}...")
        with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
            for root, dirs, files in os.walk(app_dir):
                for file in files:
                    full_file = Path(root) / file
                    arcname = Path(BUNDLE_NAME) / full_file.relative_to(app_dir)
                    zf.write(full_file, arcname)
            zf.write(dmg_root / "Install_Instructions.txt", "Install_Instructions.txt")

        print(f"[+] macOS ZIP Package Created: {zip_path} ({zip_path.stat().st_size / (1024*1024):.2f} MB)")

    # Clean staging directory
    if dmg_root.exists():
        shutil.rmtree(dmg_root)

    print("[SUCCESS] macOS packaging completed successfully!")

if __name__ == "__main__":
    script_dir = Path(__file__).resolve().parent
    repo_root = script_dir.parent.parent
    out_dir = repo_root / "out" / "installer"
    out_dir.mkdir(parents=True, exist_ok=True)
    build_macos_app_and_dmg(repo_root, out_dir)
