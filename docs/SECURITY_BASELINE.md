# KMS Phase 0 — Security Baseline Report

## 1. Executive Summary
This document records the security posture, secret handling, credentials, identity management, and cryptographic implementations audited across the KMS repository during Phase 0.

## 2. Hardcoded Credentials & Secret Audit Findings

| Source Location | Variable / Constant | Audited Content | Risk Level | Phase 0 Remediation / Target |
| :--- | :--- | :--- | :--- | :--- |
| `AuthService.cpp:48` | Initial Admin Account | Email: `admin@karunya.edu`, Password: `admin123` | **MEDIUM** | Initial development bootstrap account. Seeded only if DB is empty. Documented; Phase 1 will require initial password change prompt. |
| `DatabaseManager.cpp:148` | DB Master Admin Seed | Password: `admin123` (Hashed via `CryptoUtils::hashPassword`) | **MEDIUM** | Password hash stored securely in JSON DB file. |
| `NativeDesktopApp.cpp:129` | UI Prefill Default | `admin@karunya.edu` / `admin123` | **LOW** | Convenience prefill for local testing in Win32 GUI. Should be cleared for production release. |
| `kms-certgen/main.cpp` | TLS Certificate Generator | Local self-signed X.509 certificate generation tool | **INFORMATIONAL** | Development cert generator present in codebase. |

## 3. Cryptographic Implementations
- **Password Hashing**: Implemented in `CryptoUtils::hashPassword` (`core/security/CryptoUtils.cpp`). Uses salted SHA-256 password hashing.
- **Session Tokens**: Implemented in `CryptoUtils::generateSessionToken`. Generates cryptographically safe 64-character hex tokens based on UUIDv4 and epoch timestamps.
- **Permanent Device Identity**: Implemented in `AgentRegistrationService::loadOrCreatePermanentDeviceId()`. Generates a permanent UUIDv4 persisted securely in `test_device_identity.json` or local vault path.
- **Hardware MAC Identity Policy**: MAC addresses are collected for telemetry only; device authentication relies strictly on permanent cryptographic Device UUIDs, preventing MAC spoofing vulnerabilities.

## 4. Security Audit & Recommendations for Phase 1
1. **Network Encryption**: `HttpServer` currently communicates over plaintext HTTP (`recv`/`send` sockets). Phase 1 MUST introduce TLS 1.3 / WSS transport layer wrapper.
2. **JWT/Session Token Signing**: Replace raw token generation with signed JWTs or HMAC-SHA256 authenticated session tokens.
3. **Secret Storage**: Move initial admin bootstrap credentials to an environment configuration file (`.env` or system environment variables).
