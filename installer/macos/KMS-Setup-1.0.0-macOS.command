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
    echo "              Intel x86_64 / Universal Architecture"
fi
echo "     Enterprise University Laboratory Management & Security Platform"
echo "===================================================================="
echo ""

echo "Installing KMS Application Bundle to: ${TARGET_APP}..."
mkdir -p "${TARGET_APP}/Contents/MacOS"
mkdir -p "${TARGET_APP}/Contents/Resources"
mkdir -p "${TARGET_APP}/Contents/SharedSupport/data"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"

# Copy Binaries
COPIED=0
if [ -f "${SCRIPT_DIR}/kms-server" ]; then
    cp "${SCRIPT_DIR}/kms-server" "${TARGET_APP}/Contents/MacOS/"
    cp "${SCRIPT_DIR}/kms-agent" "${TARGET_APP}/Contents/MacOS/" 2>/dev/null || true
    cp "${SCRIPT_DIR}/kms-certgen" "${TARGET_APP}/Contents/MacOS/" 2>/dev/null || true
    COPIED=1
elif [ -f "${SCRIPT_DIR}/bin/kms-server" ]; then
    cp "${SCRIPT_DIR}/bin/"* "${TARGET_APP}/Contents/MacOS/"
    COPIED=1
elif [ -f "${ROOT_DIR}/out/build/macos-release/apps/kms-server/kms-server" ]; then
    cp "${ROOT_DIR}/out/build/macos-release/apps/kms-server/kms-server" "${TARGET_APP}/Contents/MacOS/"
    cp "${ROOT_DIR}/out/build/macos-release/apps/kms-agent/kms-agent" "${TARGET_APP}/Contents/MacOS/"
    cp "${ROOT_DIR}/out/build/macos-release/apps/kms-tools/kms-certgen" "${TARGET_APP}/Contents/MacOS/"
    COPIED=1
elif [ -f "${ROOT_DIR}/out/build/x64-debug/apps/kms-server/kms-server" ]; then
    cp "${ROOT_DIR}/out/build/x64-debug/apps/kms-server/kms-server" "${TARGET_APP}/Contents/MacOS/"
    cp "${ROOT_DIR}/out/build/x64-debug/apps/kms-agent/kms-agent" "${TARGET_APP}/Contents/MacOS/"
    cp "${ROOT_DIR}/out/build/x64-debug/apps/kms-tools/kms-certgen" "${TARGET_APP}/Contents/MacOS/"
    COPIED=1
fi

# Ensure executable permissions
chmod +x "${TARGET_APP}/Contents/MacOS/"* 2>/dev/null || true

# Copy Info.plist metadata
if [ -f "${SCRIPT_DIR}/Info.plist" ]; then
    cp "${SCRIPT_DIR}/Info.plist" "${TARGET_APP}/Contents/"
fi

# Initialize clean database seed
cat << 'EOF' > "${TARGET_APP}/Contents/SharedSupport/data/kms_database.json"
{
  "metadata": {
    "format": "kms-database",
    "lastUpdated": "2026-09-12T12:00:00.000Z",
    "version": "1.0.0"
  },
  "users": [
    {
      "assignedClassId": "",
      "assignedClassName": "",
      "courseCoordinator": "",
      "department": "IT Infrastructure & Security",
      "dobPassword": "",
      "email": "admin@karunya.edu",
      "employeeId": "",
      "fullName": "System Administrator",
      "ipOrHostname": "",
      "isActive": true,
      "macAddress": "",
      "passwordHash": "$argon2id$v=19$m=65536,t=3,p=4$142e1797721880415d33f1732a75b815$4f1282c3732abd260e9ffc7c3f40605dd8791f53c50def7293afc3cd835ea945",
      "registrationNumber": "",
      "role": "Admin",
      "userId": "admin-001",
      "username": "admin@karunya.edu"
    }
  ],
  "classes": [],
  "devices": [],
  "auditEvents": []
}
EOF

# Create macOS Uninstaller
cat << 'EOF' > "${TARGET_APP}/Contents/Resources/uninstall.command"
#!/usr/bin/env bash
echo "Uninstalling Karunya Monitoring System from macOS..."
rm -rf "/Applications/KMS.app"
rm -rf "${HOME}/Library/Application Support/KMS"
echo "KMS has been completely uninstalled."
EOF
chmod +x "${TARGET_APP}/Contents/Resources/uninstall.command"

echo ""
echo "===================================================================="
echo "  [SUCCESS] Karunya Monitoring System Installed in Applications!"
echo "===================================================================="
echo "  Application Bundle: ${TARGET_APP}"
echo "  Default Admin:      admin@karunya.edu (Password: admin123)"
echo "  Uninstaller:        ${TARGET_APP}/Contents/Resources/uninstall.command"
echo "===================================================================="
echo ""

read -r -p "Do you want to launch KMS now? (y/N): " LAUNCH_CHOICE
if [[ "$LAUNCH_CHOICE" =~ ^[Yy]$ ]]; then
    open "${TARGET_APP}" 2>/dev/null || "${TARGET_APP}/Contents/MacOS/kms-server"
fi
