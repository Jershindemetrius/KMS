# KMS Deployment & Operations Guide

## 1. Prerequisites & Build Instructions

### 1.1 Requirements
- **C++ Standard**: C++20 compliant compiler (MSVC 2022/2026, GCC 11+, Clang 13+).
- **Build System**: CMake 3.20+ and Ninja / Visual Studio generators.
- **Dependencies**: OpenSSL 3.x, nlohmann_json, (vcpkg / system packages).

### 1.2 Windows Build (Visual Studio presets)
```cmd
cmake --preset x64-release
cmake --build out/build/x64-release --config Release
out\build\x64-release\tests\kms_unit_tests.exe --list-suites
```

### 1.3 Linux / macOS Build
```bash
cmake --preset linux-debug   # or macos-debug
cmake --build out/build/linux-debug
```

---

## 2. Server Deployment

### 2.1 First-Run Administrator Setup
When starting `kms-server` on a clean system, no default credentials exist. The administrator must be provisioned via the setup API or GUI setup wizard:

```http
POST /api/v1/auth/setup-admin
Content-Type: application/json

{
  "fullName": "System Administrator",
  "email": "admin@karunya.edu",
  "password": "StrongPassword#2026!"
}
```

### 2.2 Configuration Environment Variables (Phase 2, KMS-D-013: corrected to actual code)
| Variable | Description | Default |
|----------|-------------|---------|
| `KMS_DATABASE_PATH` | Path to JSON dev database file | platform data dir (`kms_database.json`) |
| `KMS_STORAGE_BACKEND` | `json` (dev) or `postgres` (production) | `json` |
| `KMS_SERVER_HOST` / `KMS_SERVER_PORT` | Bind address / HTTP port | `0.0.0.0` / `8080` |
| `KMS_SERVER_TLS` (or `KMS_TLS_ENABLED=1`) | Enable HTTPS/WSS | off (dev only) |
| `KMS_SERVER_TLS_CERT` / `KMS_SERVER_TLS_KEY` | PEM cert / key paths | `configs/server.crt` / `configs/server.key` |
| `KMS_DB_HOST` / `KMS_DB_PORT` / `KMS_DB_NAME` / `KMS_DB_USER` / `KMS_DB_PASSWORD` | PostgreSQL connection (password via env or DPAPI, never in docs) | `127.0.0.1` / `5432` / `kms_db` / `postgres` / (required in production) |
| `KMS_ADMIN_INITIAL_PASSWORD` | First-start admin bootstrap secret | (none — use setup-admin API) |

> LAN pilot rule: binding a non-loopback address without TLS now logs a
> `SECURITY:` error at startup. For any pilot run `kms-certgen`, then set
> `KMS_SERVER_TLS=1` with the cert/key paths.

---

## 3. Database Migration (JSON to PostgreSQL)

KMS supports migrating from the embedded atomic JSON engine to a dedicated PostgreSQL instance:
1. Initialize the PostgreSQL schema using `database/migrations/001_initial_schema.sql` then `002_soft_delete_unique_partial_indexes.sql`, and apply `database/seeds/001_seed_initial_data.sql` for the pilot classes.
2. Configure the server with the real config schema (`ServerConfig::serialize`: `database.{host,port,dbName,user,sslMode}`, `network.{bindAddress,httpPort,httpsPort,wssPort,enableTls,tlsCertPath,tlsKeyPath}`) — there is no `kms-server.json` `engine` key. The database password is never stored in the file: provide it via the config `password` key (uncommitted local file) or `KMS_DB_PASSWORD`/DPAPI:
   ```json
   {
     "database": {
       "host": "postgres.internal.karunya.edu",
       "port": 5432,
       "dbName": "kms_production",
       "user": "kms_service",
       "sslMode": "verify-full"
     },
     "network": {
       "bindAddress": "0.0.0.0",
       "httpsPort": 8443,
       "enableTls": true,
       "tlsCertPath": "configs/server.crt",
       "tlsKeyPath": "configs/server.key"
     }
   }
   ```
3. Run the export/import sync snapshot API (`/api/v1/sync/snapshot`) to migrate existing classes, users, and device records into PostgreSQL.
