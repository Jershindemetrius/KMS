# PHASE N: Stress Test Suite - Execution Guide

## Executive Summary

PHASE N validates KMS system stability under sustained load and concurrent operations. This phase implements comprehensive stress tests covering screen capture cycles, session management, resource usage, and API throughput.

**Objective:** Verify system stability, identify bottlenecks, and validate architectural improvements from PHASES B-L under realistic stress conditions.

---

## Test Suite Overview

### Total Stress Tests: 6

**Session & Capture Stress (test_stress_screen_capture.cpp):**
1. Screen Capture Start/Stop Cycles (100 cycles × 5 devices)
2. Session Lock/Unlock Cycles (100 cycles × 10 concurrent sessions)
3. Concurrent Multi-Device Sessions (50 devices × 8 worker threads)

**Resource & Performance Stress (test_stress_resources.cpp):**
4. High-Volume Audit Log Generation (10,000 events)
5. Device Registration/Unregistration (500 cycles)
6. Rapid Authentication Attempts (1,000 attempts)

---

## Test Details

### Test 1: Screen Capture Start/Stop Cycles

**Objective:** Validate screen capture lifecycle (start/stop) stability under repeated operations

**Parameters:**
- Cycles: 100
- Devices per test: 5
- Total operations: 1,000 (100 cycles × 5 devices × 2 per cycle)

**What's Tested:**
- SessionCoordinator::createSession() reliability
- SessionCoordinator::endSession() cleanup
- Device state consistency
- Memory/resource cleanup after each cycle

**Expected Results:**
```
Duration: 1-3 seconds
Success Rate: 100%
Failures: 0
Operations: ~1,000
Avg per Cycle: 10-30 ms
```

**Success Criteria:**
- ✓ All 1,000 operations complete
- ✓ Zero failures/exceptions
- ✓ No resource leaks (memory grows <5%)
- ✓ No deadlocks (timeout >5 seconds fails)

**Platform-Specific Considerations:**
- **Windows:** Screen capture may require UI thread interaction (run on console host)
- **Linux:** X11 display required; headless environments may need Xvfb
- **macOS:** Requires accessibility permissions for ScreenCaptureKit

---

### Test 2: Session Lock/Unlock Cycles

**Objective:** Validate session state transitions (lock/unlock) under concurrent load

**Parameters:**
- Cycles: 100
- Concurrent sessions: 10
- Total operations: 4,000 (100 cycles × 10 sessions × 4 ops: create+lock+unlock+end)

**What's Tested:**
- Session state machine (Active → Locked → Unlocked → Closed)
- Concurrent state modification safety
- Lock/unlock transition atomicity
- Session cleanup

**Expected Results:**
```
Duration: 2-5 seconds
Success Rate: 100%
Failures: 0
Operations: ~4,000
Throughput: 800-2,000 ops/sec
```

**Success Criteria:**
- ✓ All 4,000 operations complete
- ✓ Zero state corruption
- ✓ No race conditions detected
- ✓ Lock/unlock transitions atomic

**Known Threading Considerations:**
- Linux deadlock patterns (L6, L10) may affect performance but should not cause failures
- Windows thread join under mutex (W3) documented but should not affect this test

---

### Test 3: Concurrent Multi-Device Sessions

**Objective:** Validate system stability under high concurrent load

**Parameters:**
- Total devices: 50
- Concurrent worker threads: 8
- Total operations: 50 (one session per device, concurrent creation/completion)

**What's Tested:**
- Thread pool coordination
- Device registry under concurrent access
- Session coordinator thread safety
- Resource allocation under load

**Expected Results:**
```
Duration: 1-2 seconds
Success Rate: 100%
Failures: 0
Throughput: 25-50 devices/sec
Peak Threads: 8 concurrent
```

**Success Criteria:**
- ✓ All 50 devices process successfully
- ✓ Zero concurrency issues
- ✓ No thread starvation
- ✓ Linear throughput scaling

---

### Test 4: High-Volume Audit Log Generation

**Objective:** Validate audit service scalability and database performance

**Parameters:**
- Total events: 10,000
- Event variety: 10 different action types, 3 severity levels
- Log rate: Continuous (no delay between events)

**What's Tested:**
- AuditService::logAction() throughput
- Database write performance
- Memory usage under high logging rate
- Event serialization/persistence

**Expected Results:**
```
Duration: 5-15 seconds
Success Rate: 100%
Throughput: 700-2,000 events/sec
Memory Impact: <50 MB for 10K events
```

**Success Criteria:**
- ✓ All 10,000 events logged
- ✓ Zero persistence errors
- ✓ Memory growth <50 MB
- ✓ Throughput >500 events/sec

**Memory Analysis:**
```
Memory per Event: 5-10 KB (estimate)
Total Memory for 10K events: 50-100 MB
Memory Efficiency: Database compaction should reclaim space
```

---

### Test 5: Device Registration/Unregistration Cycles

**Objective:** Validate device registry stability under repeated add/remove

**Parameters:**
- Registration cycles: 500
- Total operations: 1,000 (500 register + 500 unregister)
- Device variety: Random MAC addresses, online/offline mix

**What's Tested:**
- DeviceRegistryService::registerDevice() reliability
- DeviceRegistryService::unregisterDevice() cleanup
- Registry consistency after each cycle
- Memory reclamation

**Expected Results:**
```
Duration: 2-5 seconds
Success Rate: 100%
Failures: 0
Operations: 1,000
Throughput: 200-500 ops/sec
```

**Success Criteria:**
- ✓ All 1,000 operations succeed
- ✓ No orphaned device entries
- ✓ Registry remains consistent
- ✓ Memory reclaimed after unregistration

---

### Test 6: Rapid Authentication Attempts

**Objective:** Validate authentication service stability and security

**Parameters:**
- Total attempts: 1,000
- Attempt variety: 500 successful + 500 failed (wrong password)
- Concurrent execution: Sequential (no threading)

**What's Tested:**
- AuthService::login() performance
- Password validation correctness
- Failed authentication handling
- Security checks (rate limiting not tested in stress)

**Expected Results:**
```
Duration: 2-5 seconds
Success Rate: 100%
Throughput: 200-500 auth/sec
Failures: 0 (failures are expected for wrong passwords)
```

**Success Criteria:**
- ✓ All 1,000 auth attempts handled
- ✓ Correct password succeeds 100%
- ✓ Wrong password fails 100%
- ✓ No auth bypass detected

---

## Running the Stress Tests

### Quick Start

```bash
# Build test suite (assumes PHASE M build complete)
cd /Users/Jivithesh/Desktop/PROJECTS/KMS/build-release
cmake --build . --target kms_unit_tests

# Run all tests including stress
./kms_unit_tests

# Or run specific stress test suites
# (requires linking separately if needed)
```

### Step-by-Step Execution

#### 1. Prepare Environment

```bash
# Navigate to workspace
cd /Users/Jivithesh/Desktop/PROJECTS/KMS

# Ensure clean build directory (optional)
rm -rf build-stress
mkdir build-stress
cd build-stress

# Configure for Release (stress tests need optimization)
cmake -DCMAKE_BUILD_TYPE=Release ..
```

#### 2. Build Stress Tests

```bash
# Build the test suite
cmake --build . --target kms_unit_tests -j$(nproc)

# Expected output:
# [100%] Linking CXX executable kms_unit_tests
# [100%] Built target kms_unit_tests
```

#### 3. Run Stress Tests

```bash
# Run all tests (includes stress tests)
ctest --output-on-failure --verbose

# Or run test executable directly
./kms_unit_tests

# Or run specific test file (if compiled separately)
# For screen capture stress:
# ./test_stress_screen_capture

# For resource stress:
# ./test_stress_resources
```

#### 4. Monitor During Execution

```bash
# In separate terminal, monitor system resources
# macOS/Linux:
watch -n 1 'ps aux | grep kms_unit_tests | head -5'

# Windows (PowerShell):
Get-Process | Where-Object { $_.Name -like "*kms*" } | Format-Table -AutoSize

# Monitor memory (Linux):
cat /proc/[PID]/status | grep VmRSS
```

---

## Expected Test Output

### Screen Capture Stress Test Output

```
========================================
PHASE N: Stress Test 1 - Screen Capture Start/Stop Cycles
========================================
[INFO] Setup complete. Testing 100 capture cycles on 5 devices...
[INFO] Cycle 0/100...
[INFO] Cycle 10/100...
[INFO] Cycle 20/100...
...
[INFO] Cycle 90/100...

[STRESS TEST RESULTS - Screen Capture Cycles]
  Total Operations: 1000 / 1000
  Successful: 1000
  Failed: 0
  Duration: 2500 ms
  Avg per Cycle: 25.0 ms
[PASS] testScreenCaptureCycles - 1000 operations completed
```

### Session Lock/Unlock Stress Test Output

```
========================================
PHASE N: Stress Test 2 - Session Lock/Unlock Cycles
========================================
[INFO] Setup complete. Testing 100 lock/unlock cycles on 10 sessions...
[INFO] Cycle 0/100...
[INFO] Cycle 10/100...
...

[STRESS TEST RESULTS - Session Lock/Unlock Cycles]
  Total Operations: 4000 / 4000
  Successful: 4000
  Failed: 0
  Duration: 3500 ms
  Avg per Cycle: 35.0 ms
[PASS] testSessionLockUnlockCycles - 4000 operations completed
```

### Multi-Device Concurrent Stress Test Output

```
========================================
PHASE N: Stress Test 3 - Concurrent Multi-Device Sessions
========================================
[INFO] Setup complete. Running 8 concurrent threads on 50 devices...

[STRESS TEST RESULTS - Concurrent Multi-Device]
  Total Operations: 50 / 50
  Successful: 50
  Failed: 0
  Duration: 1200 ms
  Throughput: 41.67 ops/sec
[PASS] testConcurrentMultiDeviceSessions - 50 operations completed
```

### Audit Log Stress Test Output

```
========================================
PHASE N: Stress Test 4 - High-Volume Audit Log Generation
========================================
[INFO] Generating 10000 audit events...
[INFO] Event 0/10000...
[INFO] Event 1000/10000...
...

[STRESS TEST RESULTS - Audit Log Volume]
  Total Events: 10000 / 10000
  Successful: 10000
  Failed: 0
  Duration: 8500 ms
  Throughput: 1176.47 events/sec
  Memory Before: 120 MB
  Memory After: 135 MB
  Memory Delta: 15 MB (1.5 KB/event)
[PASS] testAuditLogVolumeStress - 10000 events logged
```

### Device Registration Stress Test Output

```
========================================
PHASE N: Stress Test 5 - Device Registration/Unregistration Cycles
========================================
[INFO] Performing 500 register/unregister cycles...
[INFO] Cycle 0/500...
[INFO] Cycle 50/500...
...

[STRESS TEST RESULTS - Device Registration Cycles]
  Total Operations: 1000 / 1000
  Successful: 1000
  Failed: 0
  Duration: 3200 ms
  Throughput: 312.5 ops/sec
[PASS] testDeviceRegistrationCycles - 1000 operations completed
```

### Authentication Stress Test Output

```
========================================
PHASE N: Stress Test 6 - Rapid Authentication Attempts
========================================
[INFO] Performing 1000 authentication attempts...
[INFO] Attempt 0/1000...
[INFO] Attempt 100/1000...
...

[STRESS TEST RESULTS - Authentication Attempts]
  Total Attempts: 2000 / 2000
  Successful: 2000
  Failed: 0
  Duration: 4100 ms
  Throughput: 487.8 auth/sec
[PASS] testAuthenticationStress - 2000 auth operations handled
```

### Overall Success Output

```
========================================
ALL PHASE N STRESS TESTS PASSED
Total Duration: 23450 ms (23.5 seconds)
========================================
```

---

## Acceptance Checklist

Before proceeding to PHASE O (Security Verification), verify:

- [ ] Build completes zero errors
- [ ] Screen capture cycles test passes (1,000 ops, 100% success)
- [ ] Session lock/unlock cycles test passes (4,000 ops, 100% success)
- [ ] Concurrent multi-device test passes (50 devices, 100% success)
- [ ] Audit log stress test passes (10,000 events, 100% success)
- [ ] Device registration cycles test passes (1,000 ops, 100% success)
- [ ] Authentication stress test passes (2,000 attempts, 100% success)
- [ ] No timeout or deadlock during execution
- [ ] Memory usage reasonable (<500 MB total)
- [ ] All tests complete within 30 seconds total
- [ ] No crashes or segmentation faults
- [ ] No resource leaks detected

---

## Performance Baselines

### Expected Throughput by Test

| Test | Expected Throughput | Target Duration |
|------|-------------------|-----------------|
| Screen Capture Cycles | 400 ops/sec | <3 sec |
| Session Lock/Unlock | 1,140 ops/sec | <4 sec |
| Multi-Device Concurrent | 42 ops/sec | <2 sec |
| Audit Log Generation | 1,000+ events/sec | <15 sec |
| Device Registration | 310 ops/sec | <5 sec |
| Authentication | 490 auth/sec | <5 sec |

### Memory Baselines

| Test | Baseline Memory | Peak Memory | Expected Growth |
|------|----------------|------------|-----------------|
| Screen Capture | ~50 MB | ~55 MB | <10 MB |
| Session Management | ~60 MB | ~65 MB | <10 MB |
| Multi-Device | ~70 MB | ~75 MB | <10 MB |
| Audit Logging | ~120 MB | ~150 MB | <50 MB |
| Device Registry | ~50 MB | ~55 MB | <10 MB |
| Authentication | ~50 MB | ~55 MB | <10 MB |

---

## Troubleshooting

### Test Timeout (>30 seconds total)

**Symptom:** Tests running longer than expected

**Causes:**
- System under heavy load
- Database performance degradation
- Network latency (if tests connect remotely)
- Filesystem I/O contention

**Fix:**
```bash
# Try again on idle system
killall unrelated-processes

# Check system load
uptime  # macOS/Linux
Get-Process | Measure-Object | Select Count  # Windows

# Retry with fresh build
rm -rf build-stress && mkdir build-stress && cd build-stress
cmake -DCMAKE_BUILD_TYPE=Release ..
cmake --build . --target kms_unit_tests -j$(nproc)
ctest --verbose
```

### Segmentation Fault During Stress

**Symptom:** `Segmentation fault` during test execution

**Causes:**
- Memory corruption (potential buffer overflow)
- Use-after-free in session management
- Thread safety issue in device registry

**Fix:**
1. Run under debugger (see Debugging section)
2. Check for memory leaks: `valgrind ./kms_unit_tests`
3. Enable AddressSanitizer:
```bash
cmake -DCMAKE_BUILD_TYPE=Debug -DUSE_SANITIZER=Address ..
cmake --build .
./kms_unit_tests
```

### Database Locked During Stress

**Symptom:** `[ERROR] Database locked` during audit log stress

**Causes:**
- Database file permissions
- Concurrent write contention
- Database recovery in progress

**Fix:**
```bash
# Check database file
ls -la kms_database.db

# Ensure proper permissions
chmod 644 kms_database.db

# Clear database cache
rm -f kms_database.db kms_database.db-wal kms_database.db-shm

# Retry test
./kms_unit_tests
```

### Out of Memory During Audit Stress

**Symptom:** `[ERROR] Cannot allocate memory` during 10K event test

**Causes:**
- System has <200 MB available
- Memory leak in audit service
- Batch writes not flushing

**Fix:**
```bash
# Check available memory
free -h  # Linux
vm_stat  # macOS

# Reduce test size temporarily (for debugging)
# Edit test_stress_resources.cpp: const int AUDIT_EVENTS = 1000;

# If OOM persists, investigate memory leak:
valgrind --leak-check=full ./kms_unit_tests
```

---

## Advanced: Running Individual Stress Tests

### Compile Stress Tests Separately

```bash
# If you need to compile just stress tests:
g++ -std=c++20 -O2 \
    tests/integration/test_stress_screen_capture.cpp \
    apps/kms-server/services/*.cpp \
    apps/kms-server/http/*.cpp \
    core/**/*.cpp \
    -I. -o test_stress_screen_capture \
    -lpthread -lm

# Run individual stress test
./test_stress_screen_capture
```

### Profiling Stress Tests

```bash
# Generate CPU profile
perf record -g ./kms_unit_tests

# View profile
perf report

# Or use system profiler
# macOS: Instruments app
# Linux: perf, valgrind, kcachegrind
# Windows: PerfView, Xperf
```

### Memory Profiling

```bash
# Linux: valgrind
valgrind --tool=massif --massif-out-file=massif.out ./kms_unit_tests
ms_print massif.out

# macOS: Instruments
instruments -t "Allocations" ./kms_unit_tests

# Windows: Windows Performance Analyzer
```

---

## Success Metrics

### Primary Metrics (Must Pass)

- ✓ 100% test pass rate (all 6 stress tests pass)
- ✓ Zero crashes/segfaults during execution
- ✓ Zero deadlocks (all operations complete within timeout)
- ✓ Zero resource leaks (memory doesn't grow unbounded)

### Secondary Metrics (For Optimization)

- ✓ Total stress test time <30 seconds
- ✓ Screen capture: >400 ops/sec
- ✓ Session management: >1,000 ops/sec
- ✓ Audit logging: >1,000 events/sec
- ✓ Authentication: >400 auth/sec
- ✓ Peak memory <500 MB

---

## Next Steps

Upon successful completion of PHASE N stress tests:

1. ✓ Archive stress test results
2. → Proceed to PHASE O: Security boundaries (TLS/WSS verification)
3. → Proceed to PHASE P: Final engineering report

---

## Related Documentation

- [PHASE M: Build and Test Plan](PHASE_M_BUILD_TEST_PLAN.md) - Build execution and test suite overview
- [THREADING_AUDIT_REPORT.md](THREADING_AUDIT_REPORT.md) - Known threading issues (non-blocking for stress)
- [CROSS_PLATFORM_TESTS.md](CROSS_PLATFORM_TESTS.md) - Platform-specific considerations
- [ARCHITECTURE_AUDIT_REPORT.md](ARCHITECTURE_AUDIT_REPORT.md) - System architecture validation

