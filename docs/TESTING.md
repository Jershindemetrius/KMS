# KMS Automated Testing & Acceptance Verification

## 1. Test Suite Architecture

The KMS automated test framework tests the entire stack end-to-end without mocking out production networking, authentication, or database components.

```
kms_unit_tests.exe
  ├── 1. Core Unit Tests (Types, Serializers, Uuid, Memory Buffer, Timeouts)
  ├── 2. Server API & Single-Authority Lock Enforcement
  ├── 3. Client Data Consistency (Windows/macOS shared authoritative API)
  ├── 4. Conflict-Free Snapshot Replication (Monotonic revisions & tombstones)
  ├── 5. WebRTC Signaling & Stream Authorization (SDP offer/answer, ICE, class isolation)
  ├── 6. Agent Lifecycle & Security Concurrency Tests
  ├── 7. Cross-Platform Consistency Tests
  ├── 8. API Path & Route Parity Integration Tests
  ├── 9. Offline Database Prevention Tests (Console API boundary validation)
  ├── 10. Security Boundary Tests (RBAC, unauthenticated route rejection)
  ├── 11. Bulk CSV Import (Validation, duplicate detection, cross-class conflict)
  ├── 12. Policy Watchdog & Fail-Safe Integration Tests
  ├── 13. 60-Device Scale Concurrency & Throughput Tests
  ├── 14. Screen Frame Header Contract & HTTP 304 Not Modified Tests
  ├── 15. Reconnect & Server Restart Recovery (Thread lifecycle, socket reconnect)
  ├── 16. Screen Capture & Resource Stress Tests
  ├── 17. TLS Transport Suite (OpenSSL certificate validation & HTTPS)
   └── 18. Class Management Acceptance Suite (Scenarios 1-24)
   ├── 19. Device Hardening 24-Scenario Suite
   ├── 20. API Contract and Authorization Suite (Phase 2)
   └── 21-28. Windows lifecycle/input/clipboard/network/security/readiness/pilot/phase-8 suites
```

Run a subset with kms_unit_tests.exe --suite=name (--list-suites lists 33 suites including apicontract).
```


---

## 2. Running the Full Test Suite

### Windows:
```cmd
cmd.exe /c "build_kms.bat"
out\build\x64-release\tests\kms_unit_tests.exe
```

### Linux / macOS:
```bash
cmake --preset linux-debug # or macos-debug
cmake --build out/build/linux-debug
ctest --test-dir out/build/linux-debug --output-on-failure
```

---

## 3. Acceptance Invariants Verified

- **100% Pass Rate**: All test suites must complete with exit code 0 and zero unhandled exceptions.
- **Server Restart Stability**: Verified that multiple server shutdown/restart cycles execute cleanly with proper thread joining and no `pure virtual method called` crashes.
- **Academic Hierarchy Enforcement**: Scenarios 1–24 verify strict One-Student-One-Class assignment, multi-class faculty support, ownership isolation, CSV preview safety, cascading roster deletions, and sync snapshot reconciliation.
