#!/bin/bash
# PHASE G: Threading Audit Script
# Searches for dangerous mutex+blocking operation patterns

set -e

WORKSPACE_ROOT="${1:-.}"
REPORT_FILE="${WORKSPACE_ROOT}/THREADING_AUDIT_FINDINGS.txt"

echo "========================================" | tee "$REPORT_FILE"
echo "KMS Threading/Locking Audit Report"
echo "========================================" | tee -a "$REPORT_FILE"
echo "" | tee -a "$REPORT_FILE"

# Colors for output
RED='\033[0;31m'
YELLOW='\033[1;33m'
GREEN='\033[0;32m'
NC='\033[0m' # No Color

# Counter for findings
CRITICAL_COUNT=0
MODERATE_COUNT=0
SAFE_COUNT=0

# ============================================================================
# Pattern 1: Lock Guard / Scoped Lock
# ============================================================================
echo "[PHASE 1] Searching for mutex lock patterns..." | tee -a "$REPORT_FILE"

# Find all files with lock_guard
LOCK_FILES=$(find "$WORKSPACE_ROOT" -type f \( -name "*.cpp" -o -name "*.mm" \) -exec grep -l "lock_guard\|scoped_lock\|unique_lock" {} \; 2>/dev/null || true)

echo "Found $(echo "$LOCK_FILES" | wc -w) files with mutex locks" | tee -a "$REPORT_FILE"
echo "" | tee -a "$REPORT_FILE"

# ============================================================================
# Pattern 2: Thread Join Inside Mutex Scope
# ============================================================================
echo "[PHASE 2] Searching for thread.join() patterns..." | tee -a "$REPORT_FILE"

{
    echo "=== Thread Join Locations ==="
    grep -rn "\.join()" "$WORKSPACE_ROOT" \
        --include="*.cpp" --include="*.mm" \
        --exclude-dir=".git" \
        --exclude-dir="build*" \
        --exclude-dir="tests" 2>/dev/null || true
} | tee -a "$REPORT_FILE"

echo "" | tee -a "$REPORT_FILE"

# ============================================================================
# Pattern 3: waitpid Under Lock
# ============================================================================
echo "[PHASE 3] Searching for waitpid patterns..." | tee -a "$REPORT_FILE"

{
    echo "=== waitpid Locations ==="
    grep -rn "waitpid" "$WORKSPACE_ROOT" \
        --include="*.cpp" --include="*.mm" \
        --exclude-dir=".git" \
        --exclude-dir="build*" 2>/dev/null || true
} | tee -a "$REPORT_FILE"

echo "" | tee -a "$REPORT_FILE"

# ============================================================================
# Pattern 4: popen/system calls Under Lock
# ============================================================================
echo "[PHASE 4] Searching for popen/system patterns..." | tee -a "$REPORT_FILE"

{
    echo "=== popen/system Locations ==="
    grep -rn "popen\|system\(" "$WORKSPACE_ROOT" \
        --include="*.cpp" --include="*.mm" \
        --exclude-dir=".git" \
        --exclude-dir="build*" \
        --exclude-dir="tests" 2>/dev/null || true
} | tee -a "$REPORT_FILE"

echo "" | tee -a "$REPORT_FILE"

# ============================================================================
# Pattern 5: dispatch_async on macOS
# ============================================================================
echo "[PHASE 5] Searching for dispatch_async patterns..." | tee -a "$REPORT_FILE"

{
    echo "=== dispatch_async Locations ==="
    grep -rn "dispatch_async\|dispatch_sync" "$WORKSPACE_ROOT" \
        --include="*.mm" \
        --exclude-dir=".git" \
        --exclude-dir="build*" 2>/dev/null || true
} | tee -a "$REPORT_FILE"

echo "" | tee -a "$REPORT_FILE"

# ============================================================================
# Pattern 6: CVs (Condition Variables) - should be used with blocking ops
# ============================================================================
echo "[PHASE 6] Searching for condition_variable patterns..." | tee -a "$REPORT_FILE"

{
    echo "=== condition_variable Locations ==="
    grep -rn "condition_variable\|notify_all\|notify_one\|wait(" "$WORKSPACE_ROOT" \
        --include="*.cpp" --include="*.mm" \
        --exclude-dir=".git" \
        --exclude-dir="build*" \
        --exclude-dir="tests" 2>/dev/null || true
} | tee -a "$REPORT_FILE"

echo "" | tee -a "$REPORT_FILE"

# ============================================================================
# Pattern 7: Correct thread extraction pattern (to verify)
# ============================================================================
echo "[PHASE 7] Verifying correct thread extraction patterns..." | tee -a "$REPORT_FILE"

{
    echo "=== Correct std::move(thread) Extraction ==="
    grep -rn "std::move.*thread" "$WORKSPACE_ROOT" \
        --include="*.cpp" --include="*.mm" \
        --exclude-dir=".git" \
        --exclude-dir="build*" 2>/dev/null || true
} | tee -a "$REPORT_FILE"

echo "" | tee -a "$REPORT_FILE"

# ============================================================================
# Generate summary
# ============================================================================
echo "========================================" | tee -a "$REPORT_FILE"
echo "Audit Complete"
echo "Report saved to: $REPORT_FILE"
echo "========================================" | tee -a "$REPORT_FILE"

echo ""
echo "Recommendations:"
echo "1. Review findings in $REPORT_FILE"
echo "2. Check Linux platform code (most critical issues found)"
echo "3. Verify Windows session manager curtain thread patterns"
echo "4. Ensure all dispatch_async usage is correct on macOS"
echo ""
echo "Known Critical Issues:"
echo -e "${RED}CRITICAL${NC}: Linux Clipboard::setText - waitpid under mutex"
echo -e "${RED}CRITICAL${NC}: Linux Session::lockScreen - waitpid under mutex"
echo -e "${RED}CRITICAL${NC}: Linux Session::unlockScreen - waitpid under mutex"
echo -e "${YELLOW}MODERATE${NC}: Windows Session::lockScreen - thread join under mutex"
echo ""
