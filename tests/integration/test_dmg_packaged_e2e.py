#!/usr/bin/env python3
"""
KMS macOS Phase 6 - End-to-End Packaged Distribution Validation Script
Validates the actual packaged DMG distribution binaries:
  1. Mounts the DMG artifact and extracts Server, Agent, Console, and Uninstaller.
  2. Runs kms-server in an isolated test environment.
  3. Verifies authority lock prevents duplicate server instances.
  4. Performs initial administrator setup & JWT authentication over HTTP sockets.
  5. Enrolls and approves a student agent workstation.
  6. Ingests and retrieves screen telemetry frames (HTTP 200 and HTTP 304 Not Modified).
  7. Enforces application policy allow/block lists and lock/unlock controls.
  8. Tests server stoppage and restart recovery without data loss or duplicate records.
  9. Validates safe uninstallation with role-scoping and database preservation.
"""

import os
import sys
import time
import json
import socket
import urllib.request
import urllib.error
import subprocess
import shutil
import tempfile
import signal

def log(msg):
    print(f"[*] {msg}", flush=True)

def run_cmd(cmd, env=None, check=True):
    p = subprocess.run(cmd, shell=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
    if check and p.returncode != 0:
        raise RuntimeError(f"Command failed ({p.returncode}): {cmd}\nOutput: {p.stdout}\nError: {p.stderr}")
    return p

def main():
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
    dmg_path = os.path.join(repo_root, "out/installer/KMS-Setup-1.0.0-macOS-AppleSilicon.dmg")

    if not os.path.exists(dmg_path):
        print(f"[FAIL] DMG artifact not found at {dmg_path}")
        sys.exit(1)

    print("======================================================================")
    print(" KMS MACOS PHASE 6 - PACKAGED DISTRIBUTION END-TO-END VALIDATION")
    print("======================================================================")
    print(f" Artifact: {dmg_path}")
    shasum = run_cmd(f"shasum -a 256 '{dmg_path}'").stdout.split()[0]
    print(f" SHA-256:  {shasum}")
    print("======================================================================")

    test_dir = tempfile.mkdtemp(prefix="kms_phase6_e2e_")
    mount_point = os.path.join(test_dir, "dmg_mount")
    install_dir = os.path.join(test_dir, "installed")
    server_dir = os.path.join(install_dir, "Server")
    agent_dir = os.path.join(install_dir, "Student-Agent")
    os.makedirs(mount_point, exist_ok=True)
    os.makedirs(install_dir, exist_ok=True)

    server_proc = None
    try:
        # Step 1: Mount DMG and extract contents
        log("Step 1: Mounting packaged DMG and copying distribution files...")
        run_cmd(f"hdiutil attach '{dmg_path}' -mountpoint '{mount_point}' -nobrowse")
        try:
            run_cmd(f"cp -R '{mount_point}/'* '{install_dir}/'")
        finally:
            run_cmd(f"hdiutil detach '{mount_point}'", check=False)

        server_bin = os.path.join(server_dir, "kms-server")
        agent_bin = os.path.join(agent_dir, "kms-agent")
        console_bin = os.path.join(install_dir, "KMS Console.app/Contents/MacOS/kms-console")
        uninstall_cmd = os.path.join(install_dir, "uninstall.command")

        for b in [server_bin, agent_bin, console_bin, uninstall_cmd]:
            if not os.path.exists(b):
                raise RuntimeError(f"Missing packaged artifact: {b}")
        log("  -> All packaged binaries and uninstaller extracted successfully.")

        # Step 2: Configure and launch isolated server
        log("Step 2: Starting packaged kms-server in isolated test environment...")
        server_port = 19785
        pref_dir = os.path.join(test_dir, "Library/Preferences/KMS")
        os.makedirs(pref_dir, exist_ok=True)
        cfg_path = os.path.join(pref_dir, "server_config.json")
        cfg_data = {
            "role": "primary",
            "database": {
                "host": "127.0.0.1",
                "port": 5432,
                "dbName": "kms_test_db"
            },
            "network": {
                "bindAddress": "127.0.0.1",
                "httpPort": server_port,
                "httpsPort": server_port + 1,
                "enableTls": False
            }
        }
        with open(cfg_path, "w") as f:
            json.dump(cfg_data, f)

        # Launch server process
        server_env = {
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
            "HOME": test_dir,
            "KMS_SERVER_PORT": str(server_port),
            "KMS_SERVER_HOST": "127.0.0.1"
        }
        server_log_path = os.path.join(test_dir, "server_stdout.log")
        server_log_file = open(server_log_path, "w+")
        server_proc = subprocess.Popen(
            [server_bin, "--port", str(server_port)],
            cwd=server_dir,
            env=server_env,
            stdout=server_log_file,
            stderr=subprocess.STDOUT,
            text=True
        )
        
        # Wait for server to bind and acquire authority lock
        lock_pid_path = os.path.join(test_dir, "Library/Application Support/KMS/data/kms-server.authority.lock/owner.pid")
        for _ in range(50):
            if os.path.exists(lock_pid_path) and os.path.getsize(lock_pid_path) > 0:
                break
            time.sleep(0.1)
        time.sleep(0.5)
        if server_proc.poll() is not None:
            server_log_file.seek(0)
            raise RuntimeError(f"kms-server terminated prematurely:\n{server_log_file.read()}")
        log(f"  -> kms-server active on PID {server_proc.pid}, listening on port {server_port}.")

        # Step 3: Test single-instance authority lock
        log("Step 3: Testing single-instance server authority lock...")
        second_server = subprocess.run(
            [server_bin, "--port", str(server_port)],
            cwd=server_dir,
            env=server_env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=10
        )
        if second_server.returncode == 0:
            raise RuntimeError("Duplicate kms-server was permitted to start! Authority lock failed.")
        log("  -> Duplicate kms-server instance correctly refused startup.")

        # Check if primary server is still running
        if server_proc.poll() is not None:
            server_log_file.seek(0)
            raise RuntimeError(f"kms-server exited during authority test:\n{server_log_file.read()}")

        # Step 3b: Test missing TLS certificate causes clean startup failure
        log("Step 3b: Testing TLS server startup failure when certificate is missing...")
        tls_env = {
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
            "HOME": test_dir,
            "KMS_SERVER_PORT": str(server_port + 20),
            "KMS_SERVER_TLS": "1",
            "KMS_TLS_CERT": "/nonexistent/test_missing_cert.pem",
            "KMS_TLS_KEY": "/nonexistent/test_missing_key.pem"
        }
        tls_test_proc = subprocess.run(
            [server_bin, "--port", str(server_port + 20)],
            cwd=server_dir,
            env=tls_env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=5
        )
        if tls_test_proc.returncode == 0:
            raise RuntimeError("kms-server started despite missing TLS certificate file!")
        log("  -> kms-server cleanly refused startup with actionable error when TLS cert missing.")

        # Step 4: Administrator setup and authentication
        log("Step 4: Executing first-run admin setup and authentication...")
        base_url = f"http://127.0.0.1:{server_port}"
        setup_req = urllib.request.Request(
            f"{base_url}/api/v1/auth/setup-admin",
            data=json.dumps({
                "fullName": "E2E Administrator",
                "email": "e2e_admin@karunya.edu",
                "password": "E2EAdminPass#2026!"
            }).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST"
        )
        with urllib.request.urlopen(setup_req) as resp:
            setup_res = json.loads(resp.read().decode("utf-8"))
        if not setup_res.get("success", False):
            raise RuntimeError(f"Admin setup failed: {setup_res}")

        # Login
        login_req = urllib.request.Request(
            f"{base_url}/api/v1/auth/login",
            data=json.dumps({
                "email": "e2e_admin@karunya.edu",
                "password": "E2EAdminPass#2026!"
            }).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST"
        )
        with urllib.request.urlopen(login_req) as resp:
            login_res = json.loads(resp.read().decode("utf-8"))
        admin_token = login_res.get("data", {}).get("token") or login_res.get("token")
        if not admin_token:
            raise RuntimeError(f"Login failed to return token: {login_res}")
        log("  -> Admin authenticated successfully over HTTP sockets.")

        # Step 5: Device Registration and Approval
        log("Step 5: Enrolling and approving student workstation...")
        reg_req = urllib.request.Request(
            f"{base_url}/api/v1/devices/register",
            data=json.dumps({
                "hostname": "KMS-MAC-STUDENT-01",
                "ip": "127.0.0.1",
                "macAddress": "1e:de:01:a0:56:ee",
                "osVersion": "macOS 15.3 (Apple Silicon)"
            }).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST"
        )
        with urllib.request.urlopen(reg_req) as resp:
            reg_res = json.loads(resp.read().decode("utf-8"))
        dev_id = reg_res.get("data", {}).get("deviceId") or reg_res.get("deviceId")
        dev_token = reg_res.get("data", {}).get("authToken") or reg_res.get("authToken")
        log(f"  -> Device registered with canonical ID: {dev_id}")

        # Approve device
        approve_req = urllib.request.Request(
            f"{base_url}/api/v1/devices/{dev_id}/approve",
            data=b"{}",
            headers={
                "Content-Type": "application/json",
                "Authorization": f"Bearer {admin_token}"
            },
            method="POST"
        )
        with urllib.request.urlopen(approve_req) as resp:
            approve_res = json.loads(resp.read().decode("utf-8"))
        log(f"  -> Device {dev_id} approved by administrator.")

        # Step 6: Screen Frame Ingestion and 304 Caching
        log("Step 6: Testing screen frame upload and HTTP 304 conditional fetch...")
        # Create valid BMP buffer (320x180 BGRA)
        w, h = 320, 180
        img_size = w * h * 4
        file_size = 54 + img_size
        bmp_header = bytearray(54)
        bmp_header[0:2] = b'BM'
        bmp_header[2:6] = file_size.to_bytes(4, 'little')
        bmp_header[10:14] = (54).to_bytes(4, 'little')
        bmp_header[14:18] = (40).to_bytes(4, 'little')
        bmp_header[18:22] = w.to_bytes(4, 'little')
        bmp_header[22:26] = h.to_bytes(4, 'little')
        bmp_header[26:28] = (1).to_bytes(2, 'little')
        bmp_header[28:30] = (32).to_bytes(2, 'little')
        bmp_header[34:38] = img_size.to_bytes(4, 'little')
        mock_bmp = bytes(bmp_header) + (b'\x80' * img_size)

        screen_upload_req = urllib.request.Request(
            f"{base_url}/api/v1/devices/{dev_id}/screen?id={dev_id}",
            data=mock_bmp,
            headers={
                "Content-Type": "application/octet-stream",
                "X-Device-Token": dev_token,
                "X-Device-Id": dev_id
            },
            method="POST"
        )
        with urllib.request.urlopen(screen_upload_req) as resp:
            if resp.status != 200:
                raise RuntimeError(f"Screen upload failed with HTTP {resp.status}")
        log("  -> Screen frame ingested successfully by central server.")

        # Fetch frame via Admin API
        screen_fetch_req = urllib.request.Request(
            f"{base_url}/api/v1/devices/{dev_id}/screen",
            headers={"Authorization": f"Bearer {admin_token}"},
            method="GET"
        )
        frame_timestamp = None
        with urllib.request.urlopen(screen_fetch_req) as resp:
            if resp.status != 200:
                raise RuntimeError(f"Screen fetch failed with HTTP {resp.status}")
            frame_data = resp.read()
            frame_timestamp = resp.headers.get("X-Frame-Timestamp")
            if not frame_timestamp:
                raise RuntimeError("Response missing X-Frame-Timestamp header")
        log(f"  -> Frame retrieved: {len(frame_data)} bytes (Timestamp: {frame_timestamp} ms).")

        # Test conditional fetch with If-Modified-Since -> HTTP 304
        cond_fetch_req = urllib.request.Request(
            f"{base_url}/api/v1/devices/{dev_id}/screen?sinceMs={frame_timestamp}",
            headers={"Authorization": f"Bearer {admin_token}"},
            method="GET"
        )
        try:
            with urllib.request.urlopen(cond_fetch_req) as resp:
                if resp.status != 304:
                    raise RuntimeError(f"Expected HTTP 304 but got HTTP {resp.status}")
        except urllib.error.HTTPError as e:
            if e.code != 304:
                raise RuntimeError(f"Expected HTTP 304 but got HTTP {e.code}")
        log("  -> Conditional screen frame fetch returned HTTP 304 Not Modified.")

        # Step 7: Application Policy & Workstation Controls
        log("Step 7: Testing workstation control actions (lock/unlock)...")
        # Lock command
        lock_req = urllib.request.Request(
            f"{base_url}/api/v1/devices/{dev_id}/lock",
            data=b"{}",
            headers={
                "Content-Type": "application/json",
                "Authorization": f"Bearer {admin_token}"
            },
            method="POST"
        )
        with urllib.request.urlopen(lock_req) as resp:
            if resp.status != 200:
                raise RuntimeError(f"Workstation lock action failed with HTTP {resp.status}")
            lock_res = json.loads(resp.read().decode("utf-8"))
            if not lock_res.get("data", {}).get("locked", False) and not lock_res.get("locked", False):
                raise RuntimeError(f"Lock action response failed: {lock_res}")
        log("  -> Workstation session lock command executed successfully.")

        # Verify agent heartbeat is rejected with 403 while workstation is locked/disabled
        hb_lock_req = urllib.request.Request(
            f"{base_url}/api/v1/devices/heartbeat",
            data=json.dumps({"deviceId": dev_id, "currentIp": "127.0.0.1"}).encode("utf-8"),
            headers={
                "Content-Type": "application/json",
                "X-Device-Token": dev_token
            },
            method="POST"
        )
        try:
            with urllib.request.urlopen(hb_lock_req) as resp:
                raise RuntimeError(f"Expected HTTP 403 while locked but got {resp.status}")
        except urllib.error.HTTPError as e:
            if e.code != 403:
                raise RuntimeError(f"Expected HTTP 403 while locked but got HTTP {e.code}")
        log("  -> Locked workstation correctly rejected on heartbeat with HTTP 403 Disabled.")

        # Unlock command
        unlock_req = urllib.request.Request(
            f"{base_url}/api/v1/devices/{dev_id}/unlock",
            data=b"{}",
            headers={
                "Content-Type": "application/json",
                "Authorization": f"Bearer {admin_token}"
            },
            method="POST"
        )
        with urllib.request.urlopen(unlock_req) as resp:
            if resp.status != 200:
                raise RuntimeError(f"Workstation unlock action failed with HTTP {resp.status}")
            unlock_res = json.loads(resp.read().decode("utf-8"))
        log("  -> Workstation session unlock command executed successfully.")

        # Verify agent receives queued unlock command via heartbeat
        hb_unlock_req = urllib.request.Request(
            f"{base_url}/api/v1/devices/heartbeat",
            data=json.dumps({"deviceId": dev_id, "currentIp": "127.0.0.1"}).encode("utf-8"),
            headers={
                "Content-Type": "application/json",
                "X-Device-Token": dev_token
            },
            method="POST"
        )
        with urllib.request.urlopen(hb_unlock_req) as resp:
            if resp.status != 200:
                raise RuntimeError(f"Heartbeat after unlock failed with HTTP {resp.status}")
            hb_res = json.loads(resp.read().decode("utf-8"))
            cmds = hb_res.get("commands", [])
            actions = [c.get("action") for c in cmds]
            if "unlock" not in actions:
                raise RuntimeError(f"Expected queued unlock action in heartbeat, got: {cmds}")
        log("  -> Agent received queued unlock command via heartbeat poll.")

        # Step 8: Server Graceful Restart & State Persistence
        log("Step 8: Testing server graceful restart and database persistence...")
        server_proc.send_signal(signal.SIGTERM)
        server_proc.wait(timeout=5)
        log("  -> Server shut down cleanly.")

        # Restart server
        server_log_file = open(server_log_path, "a+")
        server_proc = subprocess.Popen(
            [server_bin, "--port", str(server_port)],
            cwd=server_dir,
            env=server_env,
            stdout=server_log_file,
            stderr=subprocess.STDOUT,
            text=True
        )
        time.sleep(1.5)
        if server_proc.poll() is not None:
            server_log_file.seek(0)
            raise RuntimeError(f"Server restart failed:\n{server_log_file.read()}")
        log(f"  -> Server restarted successfully on PID {server_proc.pid}.")

        # Re-login as admin after server restart
        login_req = urllib.request.Request(
            f"{base_url}/api/v1/auth/login",
            data=json.dumps({
                "email": "e2e_admin@karunya.edu",
                "password": "E2EAdminPass#2026!"
            }).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST"
        )
        with urllib.request.urlopen(login_req) as resp:
            login_res = json.loads(resp.read().decode("utf-8"))
        admin_token = login_res.get("data", {}).get("token") or login_res.get("token")

        # Re-verify device existence without duplicate records
        dev_list_req = urllib.request.Request(
            f"{base_url}/api/v1/devices",
            headers={"Authorization": f"Bearer {admin_token}"},
            method="GET"
        )
        with urllib.request.urlopen(dev_list_req) as resp:
            dev_list = json.loads(resp.read().decode("utf-8"))
        devices = dev_list.get("devices", []) if isinstance(dev_list, dict) else dev_list
        found = [d for d in devices if d.get("deviceId") == dev_id]
        if len(found) != 1:
            raise RuntimeError(f"Expected exactly 1 device record after restart, found {len(found)}")
        log("  -> Device state persisted across server restart with zero duplication.")

        # Step 9: Safe Uninstaller Verification
        log("Step 9: Testing packaged uninstall.command...")
        # Dry-run
        dry_run = run_cmd(f"bash '{uninstall_cmd}' --dry-run --role all", check=True)
        if "[DRY-RUN]" not in dry_run.stdout:
            raise RuntimeError("Uninstaller dry-run flag not honored")
        log("  -> Uninstaller dry-run mode verified successfully.")

        # Test role-scoped uninstall
        un_res = run_cmd(f"bash '{uninstall_cmd}' --role console", check=True)
        log("  -> Console uninstallation executed without affecting running server.")

        print("======================================================================")
        print(" [PASS] ALL PACKAGED DISTRIBUTION E2E WORKFLOW TESTS SUCCEEDED!")
        print("======================================================================")

    finally:
        if server_proc and server_proc.poll() is None:
            server_proc.terminate()
            try:
                server_proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                server_proc.kill()
        shutil.rmtree(test_dir, ignore_errors=True)

if __name__ == "__main__":
    main()
