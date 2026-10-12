#!/usr/bin/env bash
# ==============================================================================
# KMS macOS Disk Image (.dmg) & App Bundle Builder
# Creates real macOS Application Bundle (KMS.app) and Apple Disk Image (.dmg)
# ==============================================================================
set -e

VERSION="1.0.0"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"
OUT_DIR="${ROOT_DIR}/out/installer"
APP_BUNDLE="${OUT_DIR}/KMS.app"
STAGING_DIR="${OUT_DIR}/dmg_staging"

mkdir -p "${OUT_DIR}"
echo "Building macOS Application Bundle: ${APP_BUNDLE}..."

rm -rf "${APP_BUNDLE}" "${STAGING_DIR}"
mkdir -p "${APP_BUNDLE}/Contents/MacOS"
mkdir -p "${APP_BUNDLE}/Contents/Resources"

# 1. Locate and copy binaries
BIN_COPIED=0
SEARCH_DIRS=(
    "${ROOT_DIR}/build-macos-final"
    "${ROOT_DIR}/out/build/macos-release"
    "${ROOT_DIR}/build-release"
    "${ROOT_DIR}/build-clean"
    "${ROOT_DIR}/out/build/x64-debug"
)

for bdir in "${SEARCH_DIRS[@]}"; do
    if [ -f "${bdir}/apps/kms-server/kms-server" ]; then
        cp "${bdir}/apps/kms-server/kms-server" "${APP_BUNDLE}/Contents/MacOS/"
        [ -f "${bdir}/apps/kms-console/kms-console" ] && cp "${bdir}/apps/kms-console/kms-console" "${APP_BUNDLE}/Contents/MacOS/"
        [ -f "${bdir}/apps/kms-agent/kms-agent" ] && cp "${bdir}/apps/kms-agent/kms-agent" "${APP_BUNDLE}/Contents/MacOS/"
        [ -f "${bdir}/apps/kms-tools/kms-certgen" ] && cp "${bdir}/apps/kms-tools/kms-certgen" "${APP_BUNDLE}/Contents/MacOS/"
        BIN_COPIED=1
        echo "Found binaries in: ${bdir}"
        break
    fi
done

if [ "$BIN_COPIED" -eq 0 ]; then
    echo "ERROR: kms-server binary not found in build directories."
    exit 1
fi

# 2. CFBundleExecutable launcher: create Contents/MacOS/KMS
# Console first (full UI; it talks to the local server below), then server.
cat << 'EOF' > "${APP_BUNDLE}/Contents/MacOS/KMS"
#!/bin/bash
# Karunya Monitoring System (KMS) - Apple macOS Native Launcher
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
    echo "ERROR: KMS binary not found in application bundle."
    exit 1
fi
EOF
chmod +x "${APP_BUNDLE}/Contents/MacOS/KMS"
chmod +x "${APP_BUNDLE}/Contents/MacOS/"* 2>/dev/null || true

# 3. Write PkgInfo & Info.plist
printf "APPLKMS1" > "${APP_BUNDLE}/Contents/PkgInfo"
cp "${SCRIPT_DIR}/Info.plist" "${APP_BUNDLE}/Contents/"
[ -f "${ROOT_DIR}/README.md" ] && cp "${ROOT_DIR}/README.md" "${APP_BUNDLE}/Contents/Resources/"
if [ -d "${ROOT_DIR}/assets" ]; then
    cp -R "${ROOT_DIR}/assets" "${APP_BUNDLE}/Contents/Resources/"
    cp "${ROOT_DIR}/assets/kms_logo.png" "${APP_BUNDLE}/Contents/Resources/" 2>/dev/null || true
fi

# NOTE: Live mutable runtime database is NOT installed inside the app bundle.
# PathManager defaults to ~/Library/Application Support/KMS/data/kms_database.json

# 4. Architecture Verification
SERVER_BIN="${APP_BUNDLE}/Contents/MacOS/kms-server"
ARCH_TAG="macOS"
if command -v lipo >/dev/null 2>&1 && [ -f "$SERVER_BIN" ]; then
    LIPO_OUT="$(lipo -info "$SERVER_BIN" 2>&1 || true)"
    if echo "$LIPO_OUT" | grep -q "x86_64" && echo "$LIPO_OUT" | grep -q "arm64"; then
        ARCH_TAG="macOS-Universal"
    elif echo "$LIPO_OUT" | grep -q "arm64"; then
        ARCH_TAG="macOS-AppleSilicon"
    elif echo "$LIPO_OUT" | grep -q "x86_64"; then
        ARCH_TAG="macOS-Intel"
    fi
    echo "Detected binary architecture: ${ARCH_TAG}"
fi

DMG_NAME="${OUT_DIR}/KMS-Setup-${VERSION}-${ARCH_TAG}.dmg"
rm -f "${DMG_NAME}"

# 5. Build DMG or ZIP package
mkdir -p "${STAGING_DIR}"
cp -R "${APP_BUNDLE}" "${STAGING_DIR}/"

cat << 'EOF' > "${STAGING_DIR}/Install_Instructions.txt"
==============================================================================
Karunya Monitoring System (KMS) - macOS Setup
==============================================================================

To install KMS on your Mac:
1. Drag 'KMS.app' into your 'Applications' folder.
2. Launch 'Karunya Monitoring System' from Applications.
3. Sign in with your Karunya University credentials.

Runtime data directory:
~/Library/Application Support/KMS/

System Requirements:
- macOS 11.0 (Big Sur) or newer
- Apple Silicon (arm64) or Intel (x86_64)
==============================================================================
EOF

if ln -s /Applications "${STAGING_DIR}/Applications" 2>/dev/null; then
    :
fi

if command -v hdiutil >/dev/null 2>&1; then
    echo "Creating native Apple UDZO disk image: ${DMG_NAME}..."
    hdiutil create -volname "Karunya Monitoring System" -srcfolder "${STAGING_DIR}" -ov -format UDZO "${DMG_NAME}"
    echo "[SUCCESS] Native macOS DMG Created: ${DMG_NAME}"
else
    # On non-macOS platforms, produce a .zip archive (never rename .tar.gz to .dmg)
    ZIP_NAME="${OUT_DIR}/KMS-Setup-${VERSION}-${ARCH_TAG}.zip"
    echo "hdiutil not available. Creating standard ZIP archive: ${ZIP_NAME}..."
    (cd "${STAGING_DIR}" && zip -r "${ZIP_NAME}" "KMS.app" "Install_Instructions.txt")
    echo "[SUCCESS] ZIP archive created: ${ZIP_NAME}"
fi

rm -rf "${STAGING_DIR}"
echo "macOS packaging completed successfully."
