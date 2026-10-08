# KMS Deployment & Operations Guide

## 1. Prerequisites & Build Instructions

### 1.1 Requirements
- **C++ Standard**: C++20 compliant compiler (MSVC 2022/2026, GCC 11+, Clang 13+).
- **Build System**: CMake 3.20+ and Ninja / Visual Studio generators.
- **Dependencies**: OpenSSL 3.x, nlohmann_json, (vcpkg / system packages).

### 1.2 Windows Build
```cmd
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j4
```

### 1.3 Linux / macOS Build
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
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

### 2.2 Configuration Environment Variables
| Variable | Description | Default |
|----------|-------------|---------|
| `KMS_DATABASE_PATH` | Path to persistent database file | `./data/kms_database.json` |
| `KMS_HTTP_PORT` | Port for HTTP/REST and WebSockets | `19230` |
| `KMS_TLS_CERT` | Path to PEM TLS Certificate | (None - Plaintext fallback) |
| `KMS_TLS_KEY` | Path to PEM Private Key | (None) |
| `KMS_BEACON_ENABLED` | Enable UDP LAN discovery beacon | `1` (Enabled) |

---

## 3. Database Migration (JSON to PostgreSQL)

KMS supports migrating from the embedded atomic JSON engine to a dedicated PostgreSQL instance:
1. Initialize the PostgreSQL schema using `database/migrations/001_initial_schema.sql`.
2. Configure database connection string in `kms-server.json`:
   ```json
   {
     "database": {
       "engine": "postgresql",
       "host": "postgres.internal.karunya.edu",
       "port": 5432,
       "dbname": "kms_production",
       "user": "kms_service",
       "password": "SecureDatabasePassword"
     }
   }
   ```
3. Run the export/import sync snapshot API (`/api/v1/sync/snapshot`) to migrate existing classes, users, and device records into PostgreSQL.
