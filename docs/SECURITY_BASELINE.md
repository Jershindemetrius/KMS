# KMS Phase 0 — Security Baseline Report

> Phase 2 correction note (verified against current source): this document is a
> historical Phase 0 snapshot. As of Phase 2, a fresh database seeds **no**
> default admin (`Fresh database: No default admin seeded` — first-run setup
> via `POST /api/v1/auth/setup-admin` or `KMS_ADMIN_INITIAL_PASSWORD`), and
> password hashing is PBKDF2 (`CryptoUtils::hashPassword`, see Phase 1
> `testPasswordHashing`). The `admin123` rows below describe the old Phase 0
> behavior, not the current code.

## 1. Executive Summary
This document records the security posture, secret handling, credentials, identity management, and cryptographic implementations audited across the KMS repository during Phase 0.

## 2. Development Credentials & Secret Handling Audit Findings

| Source Location | Variable / Constant | Purpose / Audited Content | Risk Classification & Requirement | Target Phase |
| :--- | :--- | :--- | :--- | :--- |
| `AuthService.cpp:48` | Initial Admin Account | Email: `admin@karunya.edu`, Password: `admin123` | **DEVELOPMENT / TEST ONLY**. Initial bootstrap account seeded if DB is empty. **MUST be rotated/removed before production deployment.** | Phase 1 Authentication |
| `DatabaseManager.cpp:148` | DB Master Admin Seed | Password: `admin123` (Hashed via `CryptoUtils::hashPassword`) | **DEVELOPMENT / TEST ONLY**. Salted SHA-256 hash stored in persistent JSON DB file. **MUST be rotated/removed before production deployment.** | Phase 1 Authentication |
| `NativeDesktopApp.cpp:129` | UI Prefill Default | `admin@karunya.edu` / `admin123` | **DEVELOPMENT / TEST ONLY**. Convenience prefill for Win32 GUI testing. Must be cleared before production build. | Phase 3 UI |
| `kms-certgen/main.cpp` | TLS Certificate Generator | Local self-signed X.509 certificate generator | **DEVELOPMENT UTILITY**. Generates local development TLS certificates for test environment. | Phase 1 Transport |

## 3. Cryptographic Implementations
- **Password Hashing**: Implemented in `CryptoUtils::hashPassword` (`core/security/CryptoUtils.cpp`). Uses salted SHA-256 password hashing.
- **Session Tokens**: Implemented in `CryptoUtils::generateSessionToken`. Generates cryptographically safe 64-character hex tokens based on UUIDv4 and epoch timestamps.
- **Permanent Device Identity**: Implemented in `AgentRegistrationService::loadOrCreatePermanentDeviceId()`. Generates a permanent UUIDv4 persisted securely in `test_device_identity.json` or local vault path.
- **Hardware MAC Identity Policy**: MAC addresses are collected for telemetry only; device authentication relies strictly on permanent cryptographic Device UUIDs, preventing MAC spoofing vulnerabilities.

## 4. Mandatory Security Roadmap for Phase 1 & Production
1. **Production Authentication**: Development default credentials (`admin@karunya.edu` / `admin123`) must be disabled in production releases and replaced with a mandatory first-boot password setup or external directory auth (Phase 1).
2. **Network Encryption**: `HttpServer` currently communicates over plaintext HTTP (`recv`/`send` sockets). Phase 1 MUST introduce TLS 1.3 / WSS transport layer wrapper.
3. **Token Validation & Signing**: Replace raw token generation with signed JWTs or HMAC-SHA256 authenticated session tokens (Phase 1).
4. **Secret Storage**: Move initial admin bootstrap credentials out of source files to an environment configuration file (`.env` or system environment variables).
