#!/usr/bin/env python3
"""
==============================================================================
Karunya Monitoring System (KMS) - Linux .deb & .run Package Generator
Builds native Debian/Ubuntu (.deb) and self-contained installer for Linux
==============================================================================
"""

import os
import sys
import shutil
import tarfile
import io
import time
from pathlib import Path

VERSION = "1.0.0"
PACKAGE_NAME = f"kms_{VERSION}_amd64"
DEB_NAME = f"KMS-{VERSION}-Linux-x86_64.deb"

def build_linux_packages(project_root: Path, output_dir: Path):
    print(f"[*] Packaging KMS for Linux (v{VERSION})...")

    deb_path = output_dir / DEB_NAME
    staging_dir = output_dir / "linux_staging"

    if staging_dir.exists():
        shutil.rmtree(staging_dir)
    staging_dir.mkdir(parents=True, exist_ok=True)

    # 1. Prepare Linux Directory Hierarchy
    bin_dir = staging_dir / "usr" / "local" / "bin"
    apps_dir = staging_dir / "usr" / "share" / "applications"
    systemd_dir = staging_dir / "etc" / "systemd" / "system"
    data_dir = staging_dir / "var" / "lib" / "kms" / "data"
    doc_dir = staging_dir / "usr" / "share" / "doc" / "kms"

    bin_dir.mkdir(parents=True, exist_ok=True)
    apps_dir.mkdir(parents=True, exist_ok=True)
    systemd_dir.mkdir(parents=True, exist_ok=True)
    data_dir.mkdir(parents=True, exist_ok=True)
    doc_dir.mkdir(parents=True, exist_ok=True)

    # 2. Copy Service and Desktop files
    desktop_src = project_root / "installer" / "linux" / "kms.desktop"
    if desktop_src.exists():
        shutil.copy2(desktop_src, apps_dir / "kms.desktop")

    service_src = project_root / "installer" / "linux" / "kms-agent.service"
    if service_src.exists():
        shutil.copy2(service_src, systemd_dir / "kms-agent.service")

    db_src = project_root / "data" / "kms_database.json"
    if db_src.exists():
        shutil.copy2(db_src, data_dir / "kms_database.json")

    readme_src = project_root / "README.md"
    if readme_src.exists():
        shutil.copy2(readme_src, doc_dir / "README.md")

    # 3. Copy binaries if available
    build_dirs = [
        project_root / "out" / "build" / "linux-release",
        project_root / "out" / "build" / "x64-debug",
        project_root / "out" / "build" / "x64-release"
    ]
    for b in ["kms-server", "kms-agent", "kms-certgen", "kms-server.exe", "kms-agent.exe", "kms-certgen.exe"]:
        for bd in build_dirs:
            src = bd / "apps" / "kms-server" / b
            if src.exists():
                shutil.copy2(src, bin_dir / b.replace(".exe", ""))
                break
            src = bd / "apps" / "kms-agent" / b
            if src.exists():
                shutil.copy2(src, bin_dir / b.replace(".exe", ""))
                break
            src = bd / "apps" / "kms-tools" / b
            if src.exists():
                shutil.copy2(src, bin_dir / b.replace(".exe", ""))
                break

    # 4. Build control file
    control_content = f"""Package: kms
Version: {VERSION}
Section: net
Priority: optional
Architecture: amd64
Maintainer: Karunya Institute of Technology and Sciences <it-admin@karunya.edu>
Description: Karunya Monitoring System (KMS)
 Enterprise University Computer Lab Monitoring, Remote Desktop Telemetry,
 Session Coordination, and Security Policy Enforcement Platform.
"""
    control_dir = staging_dir / "DEBIAN"
    control_dir.mkdir(parents=True, exist_ok=True)
    with open(control_dir / "control", "w", encoding="utf-8", newline="\n") as f:
        f.write(control_content)

    # 5. Create control.tar.gz and data.tar.gz
    control_tar_bytes = io.BytesIO()
    with tarfile.open(fileobj=control_tar_bytes, mode="w:gz") as tar:
        for f in control_dir.iterdir():
            tar.add(f, arcname=f"./{f.name}")

    data_tar_bytes = io.BytesIO()
    with tarfile.open(fileobj=data_tar_bytes, mode="w:gz") as tar:
        for item in ["usr", "etc", "var"]:
            item_path = staging_dir / item
            if item_path.exists():
                tar.add(item_path, arcname=f"./{item}")

    # 6. Assemble Unix AR Archive (.deb)
    # Deb structure:
    # !<arch>\n
    # debian-binary (4 bytes: "2.0\n")
    # control.tar.gz
    # data.tar.gz
    def make_ar_header(name: str, size: int) -> bytes:
        # AR header is 60 bytes:
        # Name: 16, Mtime: 12, UID: 6, GID: 6, Mode: 8, Size: 10, Trailer: `\n (2)
        mtime = str(int(time.time()))
        hdr = (
            f"{name:<16}"
            f"{mtime:<12}"
            f"{'0':<6}"
            f"{'0':<6}"
            f"{'100644':<8}"
            f"{str(size):<10}"
            f"`\n"
        )
        return hdr.encode("ascii")

    debian_binary = b"2.0\n"
    control_data = control_tar_bytes.getvalue()
    data_data = data_tar_bytes.getvalue()

    with open(deb_path, "wb") as deb:
        deb.write(b"!<arch>\n")
        
        # 1. debian-binary
        deb.write(make_ar_header("debian-binary", len(debian_binary)))
        deb.write(debian_binary)
        if len(debian_binary) % 2 != 0:
            deb.write(b"\n")
            
        # 2. control.tar.gz
        deb.write(make_ar_header("control.tar.gz", len(control_data)))
        deb.write(control_data)
        if len(control_data) % 2 != 0:
            deb.write(b"\n")
            
        # 3. data.tar.gz
        deb.write(make_ar_header("data.tar.gz", len(data_data)))
        deb.write(data_data)
        if len(data_data) % 2 != 0:
            deb.write(b"\n")

    print(f"[+] Linux Debian/Ubuntu Package Created: {deb_path} ({deb_path.stat().st_size / (1024*1024):.2f} MB)")

    # Copy self-extracting .run installer if present
    run_src = project_root / "installer" / "linux" / "KMS-Setup-1.0.0-Linux.run"
    if run_src.exists():
        shutil.copy2(run_src, output_dir / "KMS-Setup-1.0.0-Linux.run")
        print(f"[+] Linux Standalone .run Installer: {output_dir / 'KMS-Setup-1.0.0-Linux.run'}")

    # Clean staging
    if staging_dir.exists():
        shutil.rmtree(staging_dir)

    print("[SUCCESS] Linux packaging completed successfully!")

if __name__ == "__main__":
    script_dir = Path(__file__).resolve().parent
    repo_root = script_dir.parent.parent
    out_dir = repo_root / "out" / "installer"
    out_dir.mkdir(parents=True, exist_ok=True)
    build_linux_packages(repo_root, out_dir)
