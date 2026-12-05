#!/usr/bin/env python3
"""
==============================================================================
Karunya Monitoring System (KMS) - Deterministic macOS DMG & App Bundle Builder
Creates isolated, verified distribution with strict role separation:
  1. KMS Console.app (Native AppKit desktop GUI for faculty/admin)
  2. Student-Agent/ (Background daemon for student lab workstations)
  3. Server/ (Central headless server for lab server host)
==============================================================================
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

VERSION = "1.0.0"

def get_binary_arch(bin_path: Path) -> str:
    res = subprocess.run(["lipo", "-info", str(bin_path)], capture_output=True, text=True)
    if res.returncode == 0:
        out = res.stdout
        if "arm64" in out and "x86_64" in out:
            return "Universal"
        elif "arm64" in out:
            return "AppleSilicon"
        elif "x86_64" in out:
            return "Intel"
    res = subprocess.run(["file", str(bin_path)], capture_output=True, text=True)
    if "arm64" in res.stdout:
        return "AppleSilicon"
    elif "x86_64" in res.stdout:
        return "Intel"
    return "Unknown"

def bundle_dylibs(target_bin: Path, frameworks_dir: Path, rpath_ref: str):
    frameworks_dir.mkdir(parents=True, exist_ok=True)
    res = subprocess.run(["otool", "-L", str(target_bin)], capture_output=True, text=True)
    if res.returncode != 0:
        return

    for line in res.stdout.splitlines():
        parts = line.strip().split()
        if not parts:
            continue
        lib_path = Path(parts[0])
        lib_str = str(lib_path)
        if "/opt/homebrew/" in lib_str or "/usr/local/opt/" in lib_str:
            lib_name = lib_path.name
            if lib_path.exists():
                dst = frameworks_dir / lib_name
                shutil.copy2(lib_path, dst)
                dst.chmod(0o755)

                # Check if libssl depends on libcrypto
                sub_res = subprocess.run(["otool", "-L", str(lib_path)], capture_output=True, text=True)
                for sub_line in sub_res.stdout.splitlines():
                    sub_parts = sub_line.strip().split()
                    if sub_parts and "libcrypto" in sub_parts[0] and ("/opt/homebrew" in sub_parts[0] or "/Cellar/" in sub_parts[0]):
                        crypto_src = Path(sub_parts[0])
                        if crypto_src.exists():
                            crypto_dst = frameworks_dir / crypto_src.name
                            shutil.copy2(crypto_src, crypto_dst)
                            crypto_dst.chmod(0o755)
                            subprocess.run(["install_name_tool", "-id", f"@rpath/{crypto_src.name}", str(crypto_dst)], capture_output=True)
                            subprocess.run(["install_name_tool", "-change", str(crypto_src), f"@rpath/{crypto_src.name}", str(dst)], capture_output=True)

                subprocess.run(["install_name_tool", "-id", f"@rpath/{lib_name}", str(dst)], capture_output=True)
                subprocess.run(["install_name_tool", "-change", lib_str, f"@rpath/{lib_name}", str(target_bin)], capture_output=True)

    subprocess.run(["install_name_tool", "-add_rpath", rpath_ref, str(target_bin)], capture_output=True)

def build_package(build_dir: Path, output_dir: Path, sign_identity: str = "-"):
    print("======================================================================")
    print(f" Karunya Monitoring System (KMS) - macOS Distribution Builder v{VERSION}")
    print("======================================================================")
    print(f" Source Build Directory: {build_dir}")
    print(f" Output Directory:       {output_dir}")
    print(f" Codesign Identity:      {sign_identity}")
    print("======================================================================")

    if sign_identity != "-":
        print(f"[*] Validating codesign identity '{sign_identity}' in keychain...")
        sec_res = subprocess.run(["security", "find-identity", "-v", "-p", "codesigning"], capture_output=True, text=True)
        if sign_identity not in sec_res.stdout:
            sys.exit(f"ERROR: Developer ID signing identity '{sign_identity}' was not found in the macOS Keychain!\nAvailable identities:\n{sec_res.stdout.strip()}")
        print("[+] Developer ID identity verified in keychain.")

    if not build_dir.exists():
        sys.exit(f"ERROR: Build directory does not exist: {build_dir}")

    console_bin = build_dir / "apps" / "kms-console" / "kms-console.app" / "Contents" / "MacOS" / "kms-console"
    if not console_bin.exists():
        console_bin = build_dir / "apps" / "kms-console" / "kms-console"
    server_bin = build_dir / "apps" / "kms-server" / "kms-server"
    agent_bin = build_dir / "apps" / "kms-agent" / "kms-agent"

    missing = []
    if not (console_bin.exists() and os.access(console_bin, os.X_OK)):
        missing.append("kms-console")
    if not (server_bin.exists() and os.access(server_bin, os.X_OK)):
        missing.append("kms-server")
    if not (agent_bin.exists() and os.access(agent_bin, os.X_OK)):
        missing.append("kms-agent")

    if missing:
        sys.exit(f"ERROR: Missing executable binaries in {build_dir}: {', '.join(missing)}\nAll 3 role binaries must exist in the specified build directory.")

    # Validate architectures
    print("[*] Validating binary architectures...")
    c_arch = get_binary_arch(console_bin)
    s_arch = get_binary_arch(server_bin)
    a_arch = get_binary_arch(agent_bin)
    print(f"  - kms-console: {c_arch}")
    print(f"  - kms-server:  {s_arch}")
    print(f"  - kms-agent:   {a_arch}")

    if not (c_arch == s_arch == a_arch):
        sys.exit(f"ERROR: Architecture mismatch across binaries: console={c_arch}, server={s_arch}, agent={a_arch}")
    target_arch = c_arch

    output_dir.mkdir(parents=True, exist_ok=True)
    dmg_path = output_dir / f"KMS-Setup-{VERSION}-macOS-{target_arch}.dmg"
    if dmg_path.exists():
        dmg_path.unlink()

    staging_dir = Path(tempfile.mkdtemp(prefix="kms_dmg_staging_"))
    try:
        # 1. Assemble KMS Console.app
        print("[*] Assembling native KMS Console.app...")
        app_bundle = staging_dir / "KMS Console.app"
        macos_dir = app_bundle / "Contents" / "MacOS"
        res_dir = app_bundle / "Contents" / "Resources"
        frameworks_dir = app_bundle / "Contents" / "Frameworks"
        macos_dir.mkdir(parents=True, exist_ok=True)
        res_dir.mkdir(parents=True, exist_ok=True)

        shutil.copy2(console_bin, macos_dir / "kms-console")
        (macos_dir / "kms-console").chmod(0o755)

        script_dir = Path(__file__).resolve().parent
        repo_root = script_dir.parent.parent
        plist_src = script_dir / "Info.plist"
        if plist_src.exists():
            shutil.copy2(plist_src, app_bundle / "Contents" / "Info.plist")

        with open(app_bundle / "Contents" / "PkgInfo", "wb") as f:
            f.write(b"APPLKMSC")

        logo_src = repo_root / "assets" / "kms_logo.png"
        if logo_src.exists():
            shutil.copy2(logo_src, res_dir / "kms_logo.png")

        bundle_dylibs(macos_dir / "kms-console", frameworks_dir, "@executable_path/../Frameworks")

        # 2. Stage Student Agent
        print("[*] Staging Student Agent role...")
        agent_dir = staging_dir / "Student-Agent"
        agent_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(agent_bin, agent_dir / "kms-agent")
        (agent_dir / "kms-agent").chmod(0o755)
        bundle_dylibs(agent_dir / "kms-agent", agent_dir / "lib", "@executable_path/lib")

        with open(agent_dir / "run_agent.command", "w", encoding="utf-8", newline="\n") as f:
            f.write("""#!/usr/bin/env bash
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ -z "${KMS_SERVER_HOST:-}" ]; then
    read -r -p "Enter Central KMS Server Host / IP: " SERVER_IP
    read -r -p "Enter Central KMS Server Port [default 8080]: " SERVER_PORT
    SERVER_PORT="${SERVER_PORT:-8080}"
    export KMS_SERVER_HOST="${SERVER_IP}"
    export KMS_SERVER_PORT="${SERVER_PORT}"
fi
exec "${DIR}/kms-agent" "$@"
""")
        (agent_dir / "run_agent.command").chmod(0o755)

        with open(agent_dir / "README-Agent.txt", "w", encoding="utf-8") as f:
            f.write("KMS STUDENT AGENT ROLE\nTarget: Student Lab Workstations ONLY.\nRequires Screen Recording permission.\n")

        # 3. Stage KMS Server
        print("[*] Staging KMS Server role...")
        server_dir = staging_dir / "Server"
        server_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(server_bin, server_dir / "kms-server")
        (server_dir / "kms-server").chmod(0o755)
        bundle_dylibs(server_dir / "kms-server", server_dir / "lib", "@executable_path/lib")

        with open(server_dir / "run_server.command", "w", encoding="utf-8", newline="\n") as f:
            f.write("""#!/usr/bin/env bash
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${DIR}/kms-server" "$@"
""")
        (server_dir / "run_server.command").chmod(0o755)

        # 4. Documentation & Uninstaller
        docs_dir = staging_dir / "Documentation"
        docs_dir.mkdir(parents=True, exist_ok=True)
        with open(docs_dir / "README-Architecture.txt", "w", encoding="utf-8") as f:
            f.write("KMS THREE-ROLE ARCHITECTURE:\n1. Server: runs headless on central server host\n2. KMS Console.app: native desktop GUI for faculty\n3. Student Agent: background daemon for student workstations\n")

        uninst_src = script_dir / "uninstall.command"
        if uninst_src.exists():
            shutil.copy2(uninst_src, staging_dir / "uninstall.command")
            (staging_dir / "uninstall.command").chmod(0o755)

        try:
            os.symlink("/Applications", staging_dir / "Applications")
        except Exception:
            pass

        # 5. Sign
        print(f"[*] Applying code signature with hardened runtime (Identity: {sign_identity})...")
        subprocess.run(["xattr", "-cr", str(staging_dir)], capture_output=True)
        for dylib in staging_dir.rglob("*.dylib"):
            subprocess.run(["codesign", "--force", "--sign", sign_identity, str(dylib)], capture_output=True)

        server_ent = script_dir / "server.entitlements"
        agent_ent = script_dir / "agent.entitlements"
        console_ent = script_dir / "console.entitlements"

        subprocess.run(["codesign", "--force", "--sign", sign_identity, "--options", "runtime",
                        "--entitlements", str(server_ent), str(server_dir / "kms-server")], capture_output=True)
        subprocess.run(["codesign", "--force", "--sign", sign_identity, "--options", "runtime",
                        "--entitlements", str(agent_ent), str(agent_dir / "kms-agent")], capture_output=True)
        subprocess.run(["codesign", "--force", "--sign", sign_identity, "--options", "runtime",
                        "--entitlements", str(console_ent), str(macos_dir / "kms-console")], capture_output=True)
        subprocess.run(["codesign", "--force", "--deep", "--sign", sign_identity, "--options", "runtime",
                        "--entitlements", str(console_ent), str(app_bundle)], capture_output=True)

        ver = subprocess.run(["codesign", "--verify", "--deep", "--strict", "--verbose=2", str(app_bundle)], capture_output=True, text=True)
        if ver.returncode == 0:
            print("[+] Code signature verified clean.")
        else:
            print(f"[WARN] Code signature check: {ver.stderr.strip()}")

        # 6. Build DMG
        hdiutil = shutil.which("hdiutil")
        if hdiutil:
            print(f"[*] Building Apple UDZO disk image: {dmg_path}...")
            cmd = ["hdiutil", "create", "-volname", "Karunya Monitoring System", "-srcfolder", str(staging_dir), "-ov", "-format", "UDZO", str(dmg_path)]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0 or not dmg_path.exists():
                sys.exit(f"ERROR: hdiutil failed to create DMG: {res.stderr}")

            dmg_mb = dmg_path.stat().st_size / (1024 * 1024)
            print(f"[SUCCESS] KMS macOS DMG Created: {dmg_path} ({dmg_mb:.2f} MB)")
        else:
            sys.exit("ERROR: hdiutil is required to produce Apple disk images (.dmg).")

    finally:
        shutil.rmtree(staging_dir, ignore_errors=True)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="KMS Deterministic macOS DMG Builder")
    parser.add_argument("--build-dir", type=Path, default=Path(__file__).resolve().parent.parent.parent / "build-macos-final", help="Path to build directory")
    parser.add_argument("--output-dir", type=Path, default=Path(__file__).resolve().parent.parent.parent / "out" / "installer", help="Path to output installer directory")
    parser.add_argument("--sign-identity", type=str, default="-", help="Codesign identity ('-' for ad-hoc)")
    args = parser.parse_args()

    build_package(args.build_dir, args.output_dir, args.sign_identity)
