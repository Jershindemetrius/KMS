#!/usr/bin/env bash
# ==============================================================================
# Karunya Monitoring System (KMS) - Hardened macOS Safe Uninstaller
# Safely uninstalls KMS components without affecting unrelated applications
# or prematurely terminating separate roles.
# ==============================================================================
set -euo pipefail

DRY_RUN=0
TARGET_ROLE="console"
REMOVE_DATA=0

print_usage() {
    cat << EOF
Usage: $(basename "$0") [OPTIONS]

Options:
  --role <console|agent|server|all>  Specify component to uninstall (default: console)
  --dry-run                          Print actions without deleting files or killing processes
  --remove-data                      Prompt and remove KMS data/databases (default: preserve data)
  -h, --help                         Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --role)
            TARGET_ROLE="$2"
            shift 2
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        --remove-data)
            REMOVE_DATA=1
            shift
            ;;
        -h|--help)
            print_usage
            exit 0
            ;;
        *)
            echo "Unknown option '$1'"
            print_usage
            exit 1
            ;;
    esac
done

echo "=================================================================="
echo " Karunya Monitoring System - Safe Uninstaller"
echo "=================================================================="
if [ "${DRY_RUN}" -eq 1 ]; then
    echo " MODE: DRY RUN (No files will be modified or deleted)"
fi
echo " Target Role: ${TARGET_ROLE}"
echo "=================================================================="

safe_kill() {
    local proc_name="$1"
    if pgrep -x "${proc_name}" >/dev/null 2>&1; then
        if [ "${DRY_RUN}" -eq 1 ]; then
            echo "[DRY-RUN] Would terminate active process: ${proc_name}"
        else
            echo "Stopping active ${proc_name}..."
            pkill -x "${proc_name}" 2>/dev/null || true
            sleep 1
            # Bounded forceful termination if still running
            if pgrep -x "${proc_name}" >/dev/null 2>&1; then
                pkill -9 -x "${proc_name}" 2>/dev/null || true
            fi
        fi
    fi
}

safe_rm() {
    local target_path="$1"
    if [ -e "${target_path}" ] || [ -L "${target_path}" ]; then
        if [ "${DRY_RUN}" -eq 1 ]; then
            echo "[DRY-RUN] Would remove: ${target_path}"
        else
            echo "Removing: ${target_path}"
            if ! rm -rf "${target_path}" 2>/dev/null; then
                echo "[WARN] Could not remove ${target_path} (insufficient permissions; run with sudo if installed system-wide)."
            fi
        fi
    fi
}

# 1. Stop only the specified role's processes
case "${TARGET_ROLE}" in
    console)
        safe_kill "kms-console"
        safe_rm "/Applications/KMS Console.app"
        safe_rm "/Applications/KMS.app"
        ;;
    agent)
        safe_kill "kms-agent"
        # Remove agent instance lock if left behind
        safe_rm "${HOME}/Library/Application Support/KMS/data/kms-agent.instance.lock"
        ;;
    server)
        safe_kill "kms-server"
        # Remove server authority lock
        safe_rm "${HOME}/Library/Application Support/KMS/data/kms-server.authority.lock"
        ;;
    all)
        safe_kill "kms-console"
        safe_kill "kms-agent"
        safe_kill "kms-server"
        safe_rm "/Applications/KMS Console.app"
        safe_rm "/Applications/KMS.app"
        safe_rm "${HOME}/Library/Application Support/KMS/data/kms-agent.instance.lock"
        safe_rm "${HOME}/Library/Application Support/KMS/data/kms-server.authority.lock"
        ;;
    *)
        echo "ERROR: Invalid role '${TARGET_ROLE}'. Valid roles: console, agent, server, all."
        exit 1
        ;;
esac

# 2. Handle data preservation (Preserved by default)
if [ "${REMOVE_DATA}" -eq 1 ]; then
    echo ""
    echo "WARNING: Data removal requested!"
    echo "  This will delete local databases, preferences, and logs."
    read -r -p "Type 'DELETE' to confirm permanent data removal: " CONFIRM
    if [ "${CONFIRM}" = "DELETE" ]; then
        safe_rm "${HOME}/Library/Preferences/KMS"
        safe_rm "${HOME}/Library/Logs/KMS"
        safe_rm "${HOME}/Library/Application Support/KMS"
        echo "[INFO] User data and databases removed."
    else
        echo "[INFO] User data removal aborted. Databases preserved safely."
    fi
else
    echo "[INFO] Databases and user configuration preserved in ~/Library/Application Support/KMS."
fi

echo "=================================================================="
echo " [SUCCESS] Uninstallation completed safely."
echo "=================================================================="
