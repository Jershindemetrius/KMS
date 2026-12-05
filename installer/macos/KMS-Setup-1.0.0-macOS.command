#!/usr/bin/env bash
# ==============================================================================
# Karunya Monitoring System (KMS) - macOS Double-Click Setup Installer (.command)
# Installs KMS Console to /Applications/KMS Console.app without multi-role launchers.
# ==============================================================================
set -euo pipefail

VERSION="1.0.0"
APP_NAME="KMS Console"
TARGET_APP="/Applications/${APP_NAME}.app"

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

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." 2>/dev/null && pwd || echo "${SCRIPT_DIR}")"

# 1. Locate Console Binary
CONSOLE_SRC=""
if [ -f "${SCRIPT_DIR}/KMS Console.app/Contents/MacOS/kms-console" ]; then
    CONSOLE_SRC="${SCRIPT_DIR}/KMS Console.app/Contents/MacOS/kms-console"
elif [ -f "${ROOT_DIR}/build-macos-final/apps/kms-console/kms-console.app/Contents/MacOS/kms-console" ]; then
    CONSOLE_SRC="${ROOT_DIR}/build-macos-final/apps/kms-console/kms-console.app/Contents/MacOS/kms-console"
elif [ -f "${SCRIPT_DIR}/kms-console" ]; then
    CONSOLE_SRC="${SCRIPT_DIR}/kms-console"
fi

if [ -z "${CONSOLE_SRC}" ] || [ ! -x "${CONSOLE_SRC}" ]; then
    echo "ERROR: Native kms-console executable not found."
    echo "Please build the project first or run from the distributed DMG volume."
    exit 1
fi

echo "Installing ${APP_NAME} to: ${TARGET_APP}..."
rm -rf "${TARGET_APP}"
mkdir -p "${TARGET_APP}/Contents/MacOS"
mkdir -p "${TARGET_APP}/Contents/Resources"
mkdir -p "${TARGET_APP}/Contents/Frameworks"

# Copy native binary
cp "${CONSOLE_SRC}" "${TARGET_APP}/Contents/MacOS/kms-console"
chmod +x "${TARGET_APP}/Contents/MacOS/kms-console"

# Copy Info.plist
if [ -f "${SCRIPT_DIR}/Info.plist" ]; then
    cp "${SCRIPT_DIR}/Info.plist" "${TARGET_APP}/Contents/Info.plist"
elif [ -f "${SCRIPT_DIR}/KMS Console.app/Contents/Info.plist" ]; then
    cp "${SCRIPT_DIR}/KMS Console.app/Contents/Info.plist" "${TARGET_APP}/Contents/Info.plist"
fi

# Copy Frameworks if present
if [ -d "${SCRIPT_DIR}/KMS Console.app/Contents/Frameworks" ]; then
    cp -R "${SCRIPT_DIR}/KMS Console.app/Contents/Frameworks/"* "${TARGET_APP}/Contents/Frameworks/" 2>/dev/null || true
fi

# Write PkgInfo
printf "APPLKMSC" > "${TARGET_APP}/Contents/PkgInfo"

# Ad-hoc sign
codesign --force --deep --sign - "${TARGET_APP}" 2>/dev/null || true

echo ""
echo "===================================================================="
echo "  [SUCCESS] ${APP_NAME} Installed in /Applications!"
echo "===================================================================="
echo "  Application Bundle: ${TARGET_APP}"
echo "  Executable:         ${TARGET_APP}/Contents/MacOS/kms-console"
echo "===================================================================="
echo ""
echo "Note: Launching KMS Console connects to your central KMS server."
echo "Configure server endpoint in Preferences or via environment variables."
echo ""
