#!/usr/bin/env bash
# ==============================================================================
# Karunya Monitoring System (KMS) - Deterministic macOS DMG & Bundle Builder
# Creates isolated, verified distribution with strict role separation:
#   1. KMS Console.app (Native AppKit desktop GUI for faculty/admin)
#   2. Student-Agent/ (Background daemon for student lab workstations)
#   3. Server/ (Central headless server for lab server host)
# ==============================================================================
set -euo pipefail

VERSION="1.0.0"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"

# Default settings
BUILD_DIR=""
OUTPUT_DIR="${ROOT_DIR}/out/installer"
SIGN_IDENTITY="-"
NOTARIZE=0
VERBOSE=0

print_usage() {
    cat << EOF
Usage: $(basename "$0") [OPTIONS]

Options:
  --build-dir <dir>       Path to CMake build directory containing binaries
                          (Default: \${ROOT_DIR}/build-macos-final)
  --output-dir <dir>      Path to directory where .dmg will be written
                          (Default: \${ROOT_DIR}/out/installer)
  --sign-identity <id>    Apple Developer ID identity for codesign (Default: '-' for ad-hoc)
  --notarize              Submit DMG to Apple Notary Service via notarytool
  --verbose               Enable verbose logging
  -h, --help              Show this help message

Exit codes:
  0: Success
  1: Missing inputs / invalid configuration / packaging failure
EOF
}

# Parse command line options
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir)
            BUILD_DIR="$2"
            shift 2
            ;;
        --output-dir)
            OUTPUT_DIR="$2"
            shift 2
            ;;
        --sign-identity)
            SIGN_IDENTITY="$2"
            shift 2
            ;;
        --notarize)
            NOTARIZE=1
            shift
            ;;
        --verbose)
            VERBOSE=1
            shift
            ;;
        -h|--help)
            print_usage
            exit 0
            ;;
        *)
            echo "ERROR: Unknown option '$1'"
            print_usage
            exit 1
            ;;
    esac
done

# If no build directory explicitly passed, use canonical build directory
if [ -z "${BUILD_DIR}" ]; then
    BUILD_DIR="${ROOT_DIR}/build-macos-final"
fi

# Convert to absolute path
BUILD_DIR="$(cd "${BUILD_DIR}" 2>/dev/null && pwd || echo "${BUILD_DIR}")"

echo "======================================================================"
echo " Karunya Monitoring System (KMS) - macOS Distribution Builder v${VERSION}"
echo "======================================================================"
echo " Source Build Directory: ${BUILD_DIR}"
echo " Output Directory:       ${OUTPUT_DIR}"
echo " Codesign Identity:      ${SIGN_IDENTITY}"
echo "======================================================================"

if [ "${SIGN_IDENTITY}" != "-" ]; then
    echo "[*] Validating codesign identity '${SIGN_IDENTITY}' in keychain..."
    if ! security find-identity -v -p codesigning | grep -q "${SIGN_IDENTITY}"; then
        echo "ERROR: Developer ID signing identity '${SIGN_IDENTITY}' was not found in the macOS Keychain!"
        echo "  Available identities:"
        security find-identity -v -p codesigning || true
        exit 1
    fi
    echo "[+] Developer ID identity verified in keychain."
fi

# ------------------------------------------------------------------------------
# STEP 1: VALIDATE BUILD DIRECTORY AND INPUT BINARIES
# ------------------------------------------------------------------------------
if [ ! -d "${BUILD_DIR}" ]; then
    echo "ERROR: Build directory does not exist: ${BUILD_DIR}"
    echo "  Please compile the project first:"
    echo "  cmake -B ${BUILD_DIR} -DCMAKE_BUILD_TYPE=Release"
    echo "  cmake --build ${BUILD_DIR} --target kms-console kms-server kms-agent"
    exit 1
fi

# Console binary can be in app bundle or direct binary
CONSOLE_BIN=""
if [ -f "${BUILD_DIR}/apps/kms-console/kms-console.app/Contents/MacOS/kms-console" ]; then
    CONSOLE_BIN="${BUILD_DIR}/apps/kms-console/kms-console.app/Contents/MacOS/kms-console"
elif [ -f "${BUILD_DIR}/apps/kms-console/kms-console" ]; then
    CONSOLE_BIN="${BUILD_DIR}/apps/kms-console/kms-console"
fi

SERVER_BIN=""
if [ -f "${BUILD_DIR}/apps/kms-server/kms-server" ]; then
    SERVER_BIN="${BUILD_DIR}/apps/kms-server/kms-server"
fi

AGENT_BIN=""
if [ -f "${BUILD_DIR}/apps/kms-agent/kms-agent" ]; then
    AGENT_BIN="${BUILD_DIR}/apps/kms-agent/kms-agent"
fi

MISSING_BINS=0
if [ -z "${CONSOLE_BIN}" ] || [ ! -x "${CONSOLE_BIN}" ]; then
    echo "ERROR: Missing executable kms-console in ${BUILD_DIR}"
    MISSING_BINS=1
fi
if [ -z "${SERVER_BIN}" ] || [ ! -x "${SERVER_BIN}" ]; then
    echo "ERROR: Missing executable kms-server in ${BUILD_DIR}"
    MISSING_BINS=1
fi
if [ -z "${AGENT_BIN}" ] || [ ! -x "${AGENT_BIN}" ]; then
    echo "ERROR: Missing executable kms-agent in ${BUILD_DIR}"
    MISSING_BINS=1
fi

if [ "${MISSING_BINS}" -ne 0 ]; then
    echo "Packaging aborted: All 3 role binaries (console, server, agent) must be built from the same build directory."
    exit 1
fi

# Verify executable types (not shell scripts)
for b in "${CONSOLE_BIN}" "${SERVER_BIN}" "${AGENT_BIN}"; do
    if head -n 1 "$b" | grep -q "^#\!"; then
        echo "ERROR: Binary '$b' is a shell script, not a native Mach-O executable!"
        exit 1
    fi
done

# ------------------------------------------------------------------------------
# STEP 2: ARCHITECTURE INSPECTION & VALIDATION
# ------------------------------------------------------------------------------
echo "[*] Validating binary architectures..."
TARGET_ARCH=""
for b in "${CONSOLE_BIN}" "${SERVER_BIN}" "${AGENT_BIN}"; do
    ARCH_INFO="$(lipo -info "$b" 2>/dev/null || file "$b")"
    echo "  - $(basename "$b"): ${ARCH_INFO}"
    if echo "${ARCH_INFO}" | grep -q "arm64" && echo "${ARCH_INFO}" | grep -q "x86_64"; then
        BIN_ARCH="Universal"
    elif echo "${ARCH_INFO}" | grep -q "arm64"; then
        BIN_ARCH="AppleSilicon"
    elif echo "${ARCH_INFO}" | grep -q "x86_64"; then
        BIN_ARCH="Intel"
    else
        echo "ERROR: Unknown or unsupported architecture for $b: ${ARCH_INFO}"
        exit 1
    fi

    if [ -z "${TARGET_ARCH}" ]; then
        TARGET_ARCH="${BIN_ARCH}"
    elif [ "${TARGET_ARCH}" != "${BIN_ARCH}" ]; then
        echo "ERROR: Architecture mismatch between binaries! Expected ${TARGET_ARCH}, found ${BIN_ARCH} in $b"
        exit 1
    fi
done
echo "[+] All role binaries verified consistent architecture: ${TARGET_ARCH}"

# ------------------------------------------------------------------------------
# STEP 3: PREPARE ISOLATED STAGING DIRECTORY
# ------------------------------------------------------------------------------
mkdir -p "${OUTPUT_DIR}"
DMG_PATH="${OUTPUT_DIR}/KMS-Setup-${VERSION}-macOS-${TARGET_ARCH}.dmg"
rm -f "${DMG_PATH}"

# Staging is placed in a local temporary directory outside iCloud Drive sync
STAGING_DIR="$(mktemp -d /tmp/kms_dmg_staging.XXXXXX)"
trap 'rm -rf "${STAGING_DIR}"' EXIT

APP_BUNDLE="${STAGING_DIR}/KMS Console.app"

# ------------------------------------------------------------------------------
# STEP 4: ASSEMBLE NATIVE "KMS Console.app" BUNDLE
# ------------------------------------------------------------------------------
echo "[*] Assembling native KMS Console.app..."
mkdir -p "${APP_BUNDLE}/Contents/MacOS"
mkdir -p "${APP_BUNDLE}/Contents/Resources"
mkdir -p "${APP_BUNDLE}/Contents/Frameworks"

# Copy native console binary
cp "${CONSOLE_BIN}" "${APP_BUNDLE}/Contents/MacOS/kms-console"
chmod 755 "${APP_BUNDLE}/Contents/MacOS/kms-console"

# Write Info.plist
cp "${SCRIPT_DIR}/Info.plist" "${APP_BUNDLE}/Contents/Info.plist"

# Verify Info.plist CFBundleExecutable points to native binary
PLIST_EXEC="$(plutil -extract CFBundleExecutable raw "${APP_BUNDLE}/Contents/Info.plist" 2>/dev/null || true)"
if [ "${PLIST_EXEC}" != "kms-console" ]; then
    echo "ERROR: Info.plist CFBundleExecutable ('${PLIST_EXEC}') does not match actual binary 'kms-console'!"
    exit 1
fi

# Write PkgInfo
printf "APPLKMSC" > "${APP_BUNDLE}/Contents/PkgInfo"

# Copy resources
if [ -d "${ROOT_DIR}/assets" ]; then
    cp -R "${ROOT_DIR}/assets" "${APP_BUNDLE}/Contents/Resources/" 2>/dev/null || true
    if [ -f "${ROOT_DIR}/assets/kms_logo.png" ]; then
        cp "${ROOT_DIR}/assets/kms_logo.png" "${APP_BUNDLE}/Contents/Resources/"
    fi
fi

# ------------------------------------------------------------------------------
# STEP 5: BUNDLE NON-SYSTEM DEPENDENCIES (OpenSSL / Homebrew libraries)
# ------------------------------------------------------------------------------
echo "[*] Inspecting and bundling runtime dynamic libraries..."

bundle_dylibs_for_binary() {
    local target_bin="$1"
    local frameworks_dir="$2"
    local rpath_ref="$3"

    chmod u+w "${target_bin}" 2>/dev/null || true
    mkdir -p "${frameworks_dir}"
    local otool_output
    otool_output="$(otool -L "${target_bin}")"

    # Search for Homebrew or non-system OpenSSL dylibs
    while IFS= read -r line; do
        local lib_path
        lib_path="$(echo "${line}" | awk '{print $1}')"
        if echo "${lib_path}" | grep -q "/opt/homebrew/" || echo "${lib_path}" | grep -q "/usr/local/opt/"; then
            local lib_name
            lib_name="$(basename "${lib_path}")"
            if [ -f "${lib_path}" ]; then
                cp -f "${lib_path}" "${frameworks_dir}/${lib_name}"
                chmod +w "${frameworks_dir}/${lib_name}"
                
                # Also bundle dependent crypto if libssl
                if otool -L "${lib_path}" | grep -q "libcrypto"; then
                    local crypto_path
                    crypto_path="$(otool -L "${lib_path}" | grep "libcrypto" | awk '{print $1}')"
                    if [ -f "${crypto_path}" ]; then
                        local crypto_name
                        crypto_name="$(basename "${crypto_path}")"
                        cp -f "${crypto_path}" "${frameworks_dir}/${crypto_name}"
                        chmod +w "${frameworks_dir}/${crypto_name}"
                        install_name_tool -id "@rpath/${crypto_name}" "${frameworks_dir}/${crypto_name}" 2>/dev/null || true
                        install_name_tool -change "${crypto_path}" "@rpath/${crypto_name}" "${frameworks_dir}/${lib_name}" 2>/dev/null || true
                    fi
                fi

                install_name_tool -id "@rpath/${lib_name}" "${frameworks_dir}/${lib_name}" 2>/dev/null || true
                install_name_tool -change "${lib_path}" "@rpath/${lib_name}" "${target_bin}" 2>/dev/null || true
            fi
        fi
    done <<< "${otool_output}"

    # Ensure binary has the rpath set
    install_name_tool -add_rpath "${rpath_ref}" "${target_bin}" 2>/dev/null || true
}

# Bundle for Console
bundle_dylibs_for_binary "${APP_BUNDLE}/Contents/MacOS/kms-console" "${APP_BUNDLE}/Contents/Frameworks" "@executable_path/../Frameworks"

# Verify Console has zero unbundled Homebrew references
UNBUNDLED_REFS="$(otool -L "${APP_BUNDLE}/Contents/MacOS/kms-console" | grep -E "(/opt/homebrew|/usr/local/opt)" || true)"
if [ -n "${UNBUNDLED_REFS}" ]; then
    echo "ERROR: Unbundled Homebrew dependencies remain in kms-console:"
    echo "${UNBUNDLED_REFS}"
    exit 1
fi
echo "[+] KMS Console dynamic dependencies bundled cleanly."

# ------------------------------------------------------------------------------
# STEP 6: STAGE STUDENT AGENT ROLE
# ------------------------------------------------------------------------------
echo "[*] Staging Student Agent role..."
AGENT_DIR="${STAGING_DIR}/Student-Agent"
mkdir -p "${AGENT_DIR}/lib"
cp "${AGENT_BIN}" "${AGENT_DIR}/kms-agent"
chmod 755 "${AGENT_DIR}/kms-agent"
bundle_dylibs_for_binary "${AGENT_DIR}/kms-agent" "${AGENT_DIR}/lib" "@executable_path/lib"

cat << 'EOF' > "${AGENT_DIR}/run_agent.command"
#!/usr/bin/env bash
# ==============================================================================
# KMS Student Agent Launcher
# Run this script on student lab workstations to connect to the central server.
# ==============================================================================
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [ -z "${KMS_SERVER_HOST:-}" ]; then
    echo "=================================================================="
    echo " KMS Student Agent - Server Configuration Required"
    echo "=================================================================="
    read -r -p "Enter Central KMS Server Host / IP: " SERVER_IP
    read -r -p "Enter Central KMS Server Port [default 8080]: " SERVER_PORT
    SERVER_PORT="${SERVER_PORT:-8080}"
    export KMS_SERVER_HOST="${SERVER_IP}"
    export KMS_SERVER_PORT="${SERVER_PORT}"
fi

echo "Starting KMS Student Agent pointing to ${KMS_SERVER_HOST}:${KMS_SERVER_PORT}..."
echo "Note: Screen Recording and Accessibility permissions must be granted."
exec "${DIR}/kms-agent" "$@"
EOF
chmod +x "${AGENT_DIR}/run_agent.command"

cat << 'EOF' > "${AGENT_DIR}/README-Agent.txt"
==============================================================================
KMS STUDENT AGENT ROLE
==============================================================================
Target Machine: Student Lab Workstations ONLY.
Do NOT run this agent on the central server machine or faculty machines.

Role Responsibilities:
- Runs in the background as a monitored workstation agent.
- Captures screen frames (via ScreenCaptureKit) for authorized faculty live view.
- Enforces academic policies (locked screens, allowlists).

Prerequisites:
1. macOS 13.0 (Ventura) or newer.
2. Privacy Permissions:
   - System Settings > Privacy & Security > Screen Recording: Enable for kms-agent.
   - System Settings > Privacy & Security > Accessibility: Enable for kms-agent (if remote input takeover is needed).
3. Central Server endpoint:
   - Set via environment variables:
     export KMS_SERVER_HOST="192.168.1.100"
     export KMS_SERVER_PORT="8080"
   - Or run ./run_agent.command to configure interactively.
==============================================================================
EOF

# ------------------------------------------------------------------------------
# STEP 7: STAGE KMS SERVER ROLE
# ------------------------------------------------------------------------------
echo "[*] Staging KMS Server role..."
SERVER_DIR="${STAGING_DIR}/Server"
mkdir -p "${SERVER_DIR}/lib"
cp "${SERVER_BIN}" "${SERVER_DIR}/kms-server"
chmod 755 "${SERVER_DIR}/kms-server"
bundle_dylibs_for_binary "${SERVER_DIR}/kms-server" "${SERVER_DIR}/lib" "@executable_path/lib"

cat << 'EOF' > "${SERVER_DIR}/run_server.command"
#!/usr/bin/env bash
# ==============================================================================
# KMS Central Server Launcher (Headless)
# Run this on the dedicated central server machine only.
# ==============================================================================
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
echo "Starting KMS Central Server..."
exec "${DIR}/kms-server" "$@"
EOF
chmod +x "${SERVER_DIR}/run_server.command"

cat << 'EOF' > "${SERVER_DIR}/README-Server.txt"
==============================================================================
KMS CENTRAL SERVER ROLE
==============================================================================
Target Machine: Central Lab Server Host ONLY.
Do NOT run on individual student workstations or faculty client machines.

Role Responsibilities:
- Authoritative database and user authentication.
- Central device registry and monitoring session coordinator.
- REST API server and WebRTC stream signaling.

Configuration:
- Server configuration file:
  ~/Library/Preferences/KMS/server_config.json
- Database file location:
  ~/Library/Application Support/KMS/data/kms_database.json

Security Notes:
- To enable TLS encryption, place your certificate and private key in configs/
  and configure "enableTls": true with valid "tlsCertificatePath" and
  "tlsPrivateKeyPath".
- Passwords and tokens traverse encrypted when TLS is enabled.
==============================================================================
EOF

# ------------------------------------------------------------------------------
# STEP 8: STAGE DOCUMENTATION & UNINSTALL SCRIPT
# ------------------------------------------------------------------------------
DOCS_DIR="${STAGING_DIR}/Documentation"
mkdir -p "${DOCS_DIR}"

cat << 'EOF' > "${DOCS_DIR}/README-Architecture.txt"
==============================================================================
KARUNYA MONITORING SYSTEM (KMS) - STRICT THREE-ROLE ARCHITECTURE
==============================================================================

KMS operates as three independent, decoupled roles:

[1] KMS Central Server (Server/)
    - Location: Dedicated server host in the laboratory.
    - Runs headless: provides authoritative REST API, database, and auth.
    - Never launches GUI or student agent.

[2] Faculty / Administrator Console (KMS Console.app)
    - Location: Faculty Mac laptops / workstation desktops.
    - Native macOS AppKit desktop GUI.
    - Connects across the network to the central server endpoint.
    - Never spawns local server or student agent.
    - Does NOT require screen recording or accessibility permissions.

[3] Student Workstation Agent (Student-Agent/)
    - Location: Student lab workstations.
    - Background daemon reporting heartbeat, telemetry, and screen capture.
    - Connects across the network to the central server endpoint.
    - Requires Screen Recording permission for ScreenCaptureKit.
==============================================================================
EOF

cp "${SCRIPT_DIR}/uninstall.command" "${STAGING_DIR}/uninstall.command"
chmod +x "${STAGING_DIR}/uninstall.command"

# Applications symlink for drag and drop
ln -sf /Applications "${STAGING_DIR}/Applications"

# ------------------------------------------------------------------------------
# STEP 9: CODE SIGNING & HARDENED RUNTIME VERIFICATION
# ------------------------------------------------------------------------------
echo "[*] Stripping extended attributes to ensure clean code signature..."
xattr -cr "${STAGING_DIR}" 2>/dev/null || true

echo "[*] Applying code signature with hardened runtime (Identity: ${SIGN_IDENTITY})..."
find "${STAGING_DIR}" -name "*.dylib" -exec codesign --force --sign "${SIGN_IDENTITY}" {} +

# Sign Server
codesign --force --sign "${SIGN_IDENTITY}" \
    --options runtime \
    --entitlements "${SCRIPT_DIR}/server.entitlements" \
    "${SERVER_DIR}/kms-server"

# Sign Agent
codesign --force --sign "${SIGN_IDENTITY}" \
    --options runtime \
    --entitlements "${SCRIPT_DIR}/agent.entitlements" \
    "${AGENT_DIR}/kms-agent"

# Sign Console Executable and Bundle
codesign --force --sign "${SIGN_IDENTITY}" \
    --options runtime \
    --entitlements "${SCRIPT_DIR}/console.entitlements" \
    "${APP_BUNDLE}/Contents/MacOS/kms-console"

codesign --force --deep --sign "${SIGN_IDENTITY}" \
    --options runtime \
    --entitlements "${SCRIPT_DIR}/console.entitlements" \
    "${APP_BUNDLE}"

echo "[*] Verifying bundle code signature..."
codesign --verify --deep --strict --verbose=2 "${APP_BUNDLE}"
echo "[+] Code signature verified clean."

# ------------------------------------------------------------------------------
# STEP 10: CREATE APPLE DISK IMAGE (.DMG)
# ------------------------------------------------------------------------------
echo "[*] Building Apple UDZO disk image: ${DMG_PATH}..."
hdiutil create \
    -volname "Karunya Monitoring System" \
    -srcfolder "${STAGING_DIR}" \
    -ov \
    -format UDZO \
    "${DMG_PATH}"

if [ ! -f "${DMG_PATH}" ]; then
    echo "ERROR: DMG creation failed; output file does not exist!"
    rm -rf "${STAGING_DIR}"
    exit 1
fi

DMG_SIZE="$(du -h "${DMG_PATH}" | awk '{print $1}')"
echo "======================================================================"
echo "[SUCCESS] KMS macOS DMG Created Successfully!"
echo "  Artifact:     ${DMG_PATH}"
echo "  Size:         ${DMG_SIZE}"
echo "  Architecture: ${TARGET_ARCH}"
echo "======================================================================"

# Step 11: Notarize if requested
if [ "${NOTARIZE}" -eq 1 ]; then
    echo "[*] Initiating Apple Notarization workflow..."
    "${SCRIPT_DIR}/notarize_release.sh" --dmg "${DMG_PATH}"
fi

# Clean staging directory upon success
rm -rf "${STAGING_DIR}"
exit 0
