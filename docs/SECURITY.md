# KMS Security Architecture & Access Control Specification

## 1. Authentication & Credential Storage

### 1.1 Password Security
- **Algorithm**: Cryptographic salted hash using PBKDF2 with SHA-256 (10,000 iterations).
- **Salt**: 16 bytes of cryptographically secure random bytes per user (`kms::core::security::CryptoUtils::generateSecureRandomBytes(16)`).
- **Plaintext Elimination**: Plaintext passwords, `passwordHash`, and temporary DOB passwords are never stored in memory longer than necessary and are never returned in user query APIs.

### 1.2 Session Management
- **Token Format**: 256-bit cryptographically random bearer token.
- **Expiration & Invalidation**: Tokens expire after 24 hours of inactivity.
- **Cascade Invalidation**: When an administrator resets a user's password or deactivates an account, all active session tokens for that user ID are immediately revoked.

---

## 2. Role-Based Access Control (RBAC) Matrix

| Resource / Endpoint | Admin | Assigned Faculty | Unassigned Faculty | Student | Unauthenticated |
|---------------------|:-----:|:----------------:|:------------------:|:-------:|:---------------:|
| **Admin Setup (`/setup-admin`)** | ❌ (1st run only) | ❌ | ❌ | ❌ | ✅ (1st run only) |
| **User CRUD (`/api/v1/users`)** | ✅ | ❌ | ❌ | ❌ | ❌ (401) |
| **All Classes (`/api/v1/classes`)** | ✅ | ✅ (Own classes) | ❌ (403) | ❌ (403) | ❌ (401) |
| **Class Roster Mutation** | ✅ | ✅ (Own classes) | ❌ (403) | ❌ (403) | ❌ (401) |
| **Device Approval (`/devices/:id/approve`)** | ✅ | ❌ (403) | ❌ (403) | ❌ (403) | ❌ (401) |
| **Start/Stop Stream (`/streams/:id/*`)** | ✅ | ✅ (Own students) | ❌ (403) | ❌ (403) | ❌ (401) |
| **View Live Screen (`/screen`, `/streams`)** | ✅ | ✅ (Own students) | ❌ (403) | ❌ (403) | ❌ (401) |
| **Audit Logs (`/api/v1/audit/logs`)** | ✅ | ❌ (403) | ❌ (403) | ❌ (403) | ❌ (401) |

---

## 3. Network Transport Security

- **Production Target**: TLS 1.3 / HTTPS and WSS (WebSocket Secure).
- **Development Warning**: If TLS certificates are not provided, the server operates in HTTP mode and emits security warnings in logs and console status bars.
- **Constant-Time Comparison**: Cryptographic tokens and password hashes are evaluated using `CryptoUtils::constantTimeCompare` to mitigate side-channel timing attacks.

---

## 4. Tamper-Evident Audit Logging

All administrative, authentication, academic, and device mutations are recorded in an append-only audit log (`kms_database.audit.log`):
- `LOGIN_SUCCESS`, `LOGIN_FAILED`, `LOGOUT`
- `USER_CREATED`, `USER_UPDATED`, `USER_DEACTIVATED`, `USER_DELETED`
- `CLASS_CREATED`, `CLASS_UPDATED`, `CLASS_DELETED`
- `FACULTY_ASSIGNED`, `FACULTY_REMOVED`
- `STUDENT_ASSIGNED_TO_CLASS`, `STUDENT_REMOVED_FROM_CLASS`, `STUDENT_TRANSFERRED`
- `DEVICE_REGISTERED`, `DEVICE_APPROVED`, `DEVICE_REVOKED`
- `SESSION_STARTED`, `SESSION_ENDED`
- `STREAM_STARTED`, `STREAM_STOPPED`
