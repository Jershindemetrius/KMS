# KMS Security & Authentication Model

## Identity & Trust
- **Permanent Device ID**: UUIDv4 generated on first agent execution, paired with an Ed25519 asymmetric cryptographic keypair.
- **Key Storage**:
  - Windows: Windows Data Protection API (DPAPI) / Credential Guard
  - macOS: Apple Keychain
  - Linux: FreeDesktop Secret Service API
- **MAC Address Handling**: Treated as a hardware telemetry attribute; never used as a cryptographic credential due to spoofing risks.

## Cryptography & Hashing
- **Transport Security**: TLS 1.3 / WSS using locally-generated on-premise Root CA.
- **User Passwords**: Argon2id ($m=65536, t=3, p=4$) cryptographic hashing with per-user cryptographic salts.
- **Session Tokens**: Cryptographically random 256-bit JWTs with 30-minute sliding expiration.

## Fail-Safe Emergency Restoration
If the KMS Native Agent crashes or disconnects from the KMS Server, an internal watchdog timer immediately releases all keyboard/mouse hooks, removes screen lock windows, and unblocks restricted applications to ensure students are never trapped in a restricted state.
