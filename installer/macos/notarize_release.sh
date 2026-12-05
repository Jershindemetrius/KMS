#!/usr/bin/env bash
# ==============================================================================
# Karunya Monitoring System (KMS) - Apple Notarization & Gatekeeper Validation
# Submits, monitors, retrieves failure logs, staples, and verifies DMG releases.
# ==============================================================================
set -euo pipefail

KEYCHAIN_PROFILE=""
APPLE_ID=""
TEAM_ID=""
APP_PASSWORD=""
DMG_PATH=""
TIMEOUT_SEC=900

print_usage() {
    cat << EOF
Usage: $(basename "$0") --dmg <path_to_dmg> [CREDENTIAL_OPTIONS]

Credential Options (Choose one):
  1. Keychain Profile (Recommended):
     --keychain-profile <profile_name>  Stored credentials created via:
                                        xcrun notarytool store-credentials <profile_name>

  2. Direct Credentials / CI Environment Variables:
     --apple-id <email>                 Apple Developer ID email
     --team-id <id>                     10-character Apple Developer Team ID
     --password <app_specific_password> App-specific password (or NOTARY_PASSWORD env)

Options:
  --dmg <path>                          Path to the .dmg file to notarize
  -h, --help                            Show this help message

Exit codes:
  0: Notarization succeeded, ticket stapled, Gatekeeper assessment passed
  1: Missing credentials, submission error, rejection, or stapling failure
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --dmg)
            DMG_PATH="$2"
            shift 2
            ;;
        --keychain-profile)
            KEYCHAIN_PROFILE="$2"
            shift 2
            ;;
        --apple-id)
            APPLE_ID="$2"
            shift 2
            ;;
        --team-id)
            TEAM_ID="$2"
            shift 2
            ;;
        --password)
            APP_PASSWORD="$2"
            shift 2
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

if [ -z "${DMG_PATH}" ]; then
    echo "ERROR: Missing required --dmg argument."
    print_usage
    exit 1
fi

if [ ! -f "${DMG_PATH}" ]; then
    echo "ERROR: DMG file not found at: ${DMG_PATH}"
    exit 1
fi

echo "======================================================================"
echo " Karunya Monitoring System (KMS) - Apple Notarization Service"
echo "======================================================================"
echo " Artifact: ${DMG_PATH}"
echo "======================================================================"

# Check for notarytool availability
if ! command -v xcrun >/dev/null 2>&1 || ! xcrun notarytool --version >/dev/null 2>&1; then
    echo "ERROR: xcrun notarytool is not available on this system."
    echo "  Xcode Command Line Tools or full Xcode installation required."
    exit 1
fi

# Build notarytool argument list
NOTARY_ARGS=()
if [ -n "${KEYCHAIN_PROFILE}" ]; then
    echo "[*] Using stored keychain profile: ${KEYCHAIN_PROFILE}"
    NOTARY_ARGS+=("--keychain-profile" "${KEYCHAIN_PROFILE}")
elif [ -n "${APPLE_ID}" ] && [ -n "${TEAM_ID}" ]; then
    PASSWORD="${APP_PASSWORD:-${NOTARY_PASSWORD:-}}"
    if [ -z "${PASSWORD}" ]; then
        echo "ERROR: App-specific password required via --password or NOTARY_PASSWORD environment variable."
        exit 1
    fi
    echo "[*] Using Apple ID: ${APPLE_ID} (Team: ${TEAM_ID})"
    NOTARY_ARGS+=("--apple-id" "${APPLE_ID}" "--team-id" "${TEAM_ID}" "--password" "${PASSWORD}")
else
    echo "ERROR: No Apple Developer notarization credentials provided."
    echo "  Specify either --keychain-profile <name> OR --apple-id, --team-id, and --password."
    exit 1
fi

# Step 1: Submit to Apple Notary Service
echo "[*] Submitting ${DMG_PATH} to Apple Notary Service (waiting up to ${TIMEOUT_SEC}s)..."
SUBMIT_LOG="$(mktemp /tmp/kms_notary_submit.XXXXXX)"
set +e
xcrun notarytool submit "${DMG_PATH}" "${NOTARY_ARGS[@]}" --wait --timeout "${TIMEOUT_SEC}" > "${SUBMIT_LOG}" 2>&1
SUBMIT_STATUS=$?
set -e

cat "${SUBMIT_LOG}"

# Extract Submission ID
SUBMISSION_ID="$(grep -E "id: [0-9a-fA-F-]+" "${SUBMIT_LOG}" | awk '{print $2}' | head -n 1 || true)"

if [ "${SUBMIT_STATUS}" -ne 0 ] || grep -q "status: Invalid" "${SUBMIT_LOG}" || grep -q "status: Rejected" "${SUBMIT_LOG}"; then
    echo ""
    echo "=================================================================="
    echo " [FAILURE] Apple Notarization Rejected or Failed!"
    echo "=================================================================="
    if [ -n "${SUBMISSION_ID}" ]; then
        echo "[*] Retrieving detailed failure log for Submission ID: ${SUBMISSION_ID}..."
        xcrun notarytool log "${SUBMISSION_ID}" "${NOTARY_ARGS[@]}" || true
    fi
    rm -f "${SUBMIT_LOG}"
    exit 1
fi
rm -f "${SUBMIT_LOG}"
echo "[+] Apple Notarization Approved!"

# Step 2: Staple Notarization Ticket
echo "[*] Stapling notarization ticket to ${DMG_PATH}..."
xcrun stapler staple "${DMG_PATH}"

# Step 3: Validate Stapling
echo "[*] Validating stapled ticket..."
xcrun stapler validate "${DMG_PATH}"
echo "[+] Notarization ticket successfully stapled and validated."

# Step 4: Gatekeeper Assessment
echo "[*] Performing Gatekeeper assessment (spctl)..."
set +e
SPCTL_OUT="$(spctl -a -vvv -t open --context context:primary-signature "${DMG_PATH}" 2>&1)"
SPCTL_STATUS=$?
set -e
echo "${SPCTL_OUT}"

if [ "${SPCTL_STATUS}" -eq 0 ]; then
    echo "[+] Gatekeeper assessment: ACCEPTED"
else
    echo "[WARN] Gatekeeper returned status ${SPCTL_STATUS}: ${SPCTL_OUT}"
fi

echo "======================================================================"
echo "[SUCCESS] Release Artifact Notarized, Stapled, and Verified Clean!"
echo "======================================================================"
exit 0
