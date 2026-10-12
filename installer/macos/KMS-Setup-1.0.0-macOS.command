#!/usr/bin/env bash
# ==============================================================================
# Karunya Monitoring System (KMS) - macOS Double-Click Setup Installer (.command)
# ==============================================================================
set -e

VERSION="1.0.0"
APP_NAME="Karunya Monitoring System"
TARGET_APP="/Applications/KMS.app"

ARCH="$(uname -m)"
echo "===================================================================="
echo "          Karunya Monitoring System (KMS) - macOS Setup v${VERSION}"
if [ "$ARCH" = "arm64" ]; then
    echo "       Native Apple Silicon (M1 / M2 / M3 / M4 - ARM64 Build)"
else
    echo "              Intel x86_64 Architecture"
fi
echo "     Enterprise University Laboratory Management & Security Platform"
echo "===================================================================="
echo ""

echo "Installing KMS Application Bundle to: ${TARGET_APP}..."
rm -rf "${TARGET_APP}"
mkdir -p "${TARGET_APP}/Contents/MacOS"
mkdir -p "${TARGET_APP}/Contents/Resources"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"

# 1. Copy Binaries
COPIED=0
SEARCH_DIRS=(
    "${SCRIPT_DIR}"
    "${SCRIPT_DIR}/bin"
    "${ROOT_DIR}/build-macos-final"
    "${ROOT_DIR}/out/build/macos-release"
    "${ROOT_DIR}/build-release"
    "${ROOT_DIR}/build-clean"
    "${ROOT_DIR}/out/build/x64-debug"
)

for bdir in "${SEARCH_DIRS[@]}"; do
    if [ -f "${bdir}/apps/kms-server/kms-server" ]; then
        cp "${bdir}/apps/kms-server/kms-server" "${TARGET_APP}/Contents/MacOS/"
        [ -f "${bdir}/apps/kms-console/kms-console" ] && cp "${bdir}/apps/kms-console/kms-console" "${TARGET_APP}/Contents/MacOS/"
        [ -f "${bdir}/apps/kms-agent/kms-agent" ] && cp "${bdir}/apps/kms-agent/kms-agent" "${TARGET_APP}/Contents/MacOS/"
        [ -f "${bdir}/apps/kms-tools/kms-certgen" ] && cp "${bdir}/apps/kms-tools/kms-certgen" "${TARGET_APP}/Contents/MacOS/"
        COPIED=1
        break
    elif [ -f "${bdir}/kms-server" ]; then
        cp "${bdir}/kms-server" "${TARGET_APP}/Contents/MacOS/"
        [ -f "${bdir}/kms-console" ] && cp "${bdir}/kms-console" "${TARGET_APP}/Contents/MacOS/"
        [ -f "${bdir}/kms-agent" ] && cp "${bdir}/kms-agent" "${TARGET_APP}/Contents/MacOS/"
        [ -f "${bdir}/kms-certgen" ] && cp "${bdir}/kms-certgen" "${TARGET_APP}/Contents/MacOS/"
        COPIED=1
        break
    fi
done

if [ ! -f "${TARGET_APP}/Contents/MacOS/kms-console" ]; then
    echo "WARNING: kms-console binary not found: bundle will have no GUI."
    echo "Build it on this Mac first: cmake --build out/build/macos-release --target kms-console"
fi

if [ "$COPIED" -eq 0 ]; then
    echo "ERROR: kms-server binary could not be found to install."
    exit 1
fi

# 2. Create CFBundleExecutable Launcher: Contents/MacOS/KMS
# Console first (full UI); starts its server in the background when needed.
cat << 'EOF' > "${TARGET_APP}/Contents/MacOS/KMS"
#!/bin/bash
# Karunya Monitoring System (KMS) - Native Launcher
CURRENT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ -f "$CURRENT_DIR/kms-console" ]; then
    if [ -f "$CURRENT_DIR/kms-server" ]; then
        "$CURRENT_DIR/kms-server" --headless >/dev/null 2>&1 &
    fi
    if [ -f "$CURRENT_DIR/kms-agent" ]; then
        "$CURRENT_DIR/kms-agent" >/dev/null 2>&1 &
    fi
    exec "$CURRENT_DIR/kms-console" "$@"
elif [ -f "$CURRENT_DIR/kms-server" ]; then
    if [ -f "$CURRENT_DIR/kms-agent" ]; then
        "$CURRENT_DIR/kms-agent" >/dev/null 2>&1 &
    fi
    exec "$CURRENT_DIR/kms-server" "$@"
elif [ -f "$CURRENT_DIR/kms-agent" ]; then
    exec "$CURRENT_DIR/kms-agent" "$@"
else
    echo "ERROR: kms-console/kms-server not found."
    exit 1
fi
EOF
chmod +x "${TARGET_APP}/Contents/MacOS/KMS"
chmod +x "${TARGET_APP}/Contents/MacOS/"* 2>/dev/null || true

# 3. Copy Info.plist & Resources
if [ -f "${SCRIPT_DIR}/Info.plist" ]; then
    cp "${SCRIPT_DIR}/Info.plist" "${TARGET_APP}/Contents/"
fi
printf "APPLKMS1" > "${TARGET_APP}/Contents/PkgInfo"
[ -f "${ROOT_DIR}/README.md" ] && cp "${ROOT_DIR}/README.md" "${TARGET_APP}/Contents/Resources/"

# 4. Runtime Database Directory Safety
# Database lives in user's Application Support directory, NOT in the application bundle.
APP_SUPPORT_DIR="${HOME}/Library/Application Support/KMS/data"
mkdir -p "${APP_SUPPORT_DIR}"
# Note: Existing databases are never overwritten.

# 5. Create macOS Uninstaller
cat << 'EOF' > "${TARGET_APP}/Contents/Resources/uninstall.command"
#!/usr/bin/env bash
echo "Uninstalling Karunya Monitoring System from macOS..."
rm -rf "/Applications/KMS.app"
read -r -p "Do you also want to remove local KMS databases and logs? (y/N): " REMOVE_DATA
if [[ "$REMOVE_DATA" =~ ^[Yy]$ ]]; then
    rm -rf "${HOME}/Library/Application Support/KMS"
    rm -rf "${HOME}/Library/Logs/KMS"
    rm -rf "${HOME}/Library/Preferences/KMS"
fi
echo "KMS has been uninstalled."
EOF
chmod +x "${TARGET_APP}/Contents/Resources/uninstall.command"

echo ""
echo "===================================================================="
echo "  [SUCCESS] Karunya Monitoring System Installed in Applications!"
echo "===================================================================="
echo "  Application Bundle: ${TARGET_APP}"
echo "  Runtime Data:       ${APP_SUPPORT_DIR}"
echo "  Uninstaller:        ${TARGET_APP}/Contents/Resources/uninstall.command"
echo "===================================================================="
echo ""

read -r -p "Do you want to launch KMS now? (y/N): " LAUNCH_CHOICE
if [[ "$LAUNCH_CHOICE" =~ ^[Yy]$ ]]; then
    open "${TARGET_APP}" 2>/dev/null || "${TARGET_APP}/Contents/MacOS/KMS"
fi
