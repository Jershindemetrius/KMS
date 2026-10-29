# TLS / HTTPS Setup for KMS

This guide describes how to enable encrypted HTTPS for the KMS Server, and how
to configure the KMS Agent and KMS Console to trust the server's certificate.

## 1. Generate a server certificate and key

The `kms-certgen` tool (built as part of `apps/kms-tools`) generates a
self-signed X.509 certificate and RSA private key:

```cmd
kms-certgen.exe --out-cert configs/server.crt --out-key configs/server.key --cn kms-server.local --days 365
```

Options:
- `--out-cert <path>`  Output certificate path (default: `configs/server.crt`)
- `--out-key <path>`   Output private key path (default: `configs/server.key`)
- `--cn <name>`        Certificate Common Name (default: `kms-server.local`)
- `--days <n>`         Validity in days (default: 365)

The CN should match the hostname clients use to reach the server (e.g. the
server's FQDN or its IP address). Clients verify the certificate hostname
against the host they connect to.

## 2. Install the certificate on the server

Place the generated files where the server can read them:

```
configs/server.crt   # Server certificate (public)
configs/server.key   # Server private key (keep secret, chmod 600)
```

On Linux/macOS, restrict key permissions:

```bash
chmod 600 configs/server.key
chmod 644 configs/server.crt
```

## 3. Configure the server for production (TLS required)

Set the following environment variables before starting `kms-server`:

```cmd
set KMS_ENV=production
set KMS_SERVER_TLS=1
set KMS_SERVER_TLS_CERT=configs/server.crt
set KMS_SERVER_TLS_KEY=configs/server.key
```

Or use a `configs/server_config.json`:

```json
{
  "network": {
    "enableTls": true,
    "tlsCertPath": "configs/server.crt",
    "tlsKeyPath": "configs/server.key",
    "httpsPort": 8443
  },
  "database": {
    "storageBackend": "postgres",
    "sslMode": "verify-full",
    "sslRootCert": "configs/ca.crt"
  }
}
```

In production mode the server **refuses to start** if:
- TLS is not enabled (`KMS_SERVER_TLS=1`)
- The certificate or key file is missing
- The certificate or key is not a valid PEM file
- `KMS_ALLOW_INSECURE_DEV` is set
- JSON storage backend is used
- Remote PostgreSQL is used without verified TLS (`verify-ca` or `verify-full`)

Development mode (`KMS_ENV` unset or not `production`) continues to allow
plaintext HTTP for local testing.

## 4. Distribute the certificate to agents and consoles

Clients must trust the server's certificate. Since `kms-certgen` generates a
self-signed certificate, it is not signed by a public CA. You have two options:

### Option A: Distribute the server certificate as a trusted CA

Copy `configs/server.crt` to every client machine and configure the client to
use it as the trust anchor:

**Console** (`configs/console_config.json` or environment):

```cmd
set KMS_TLS_CA=configs/server.crt
set KMS_TLS_ENABLED=1
```

**Agent** (environment):

```cmd
set KMS_TLS_CA=configs/server.crt
set KMS_TLS_ENABLED=1
```

When `KMS_TLS_CA` points to the server's certificate (or a CA bundle containing
it), clients perform full certificate verification (`SSL_VERIFY_PEER`) and
reject connections if the certificate is untrusted or the hostname does not
match.

### Option B: Development-only bypass (NOT for production)

For development only, set `KMS_ALLOW_INSECURE_DEV=1` to skip certificate
verification. This is **forbidden in production** and will cause the server and
clients to fail closed.

## 5. Configure the console and agent to use HTTPS

### Console

Set the server endpoint with an `https://` scheme, or enable TLS via config:

```cmd
set KMS_SERVER_HOST=https://kms-server.local:8443
set KMS_SERVER_PORT=8443
set KMS_TLS_ENABLED=1
set KMS_TLS_CA=configs/server.crt
```

The console parses the `https://` scheme from `KMS_SERVER_HOST` automatically.
If only the hostname is given, set `KMS_TLS_ENABLED=1` to use TLS.

### Agent

Set the server endpoint and TLS:

```cmd
set KMS_SERVER_HOST=kms-server.local
set KMS_SERVER_PORT=8443
set KMS_TLS_ENABLED=1
set KMS_TLS_CA=configs/server.crt
```

Or via `configs/agent_config.json`:

```json
{
  "serverHost": "kms-server.local",
  "serverPort": 8443,
  "useTls": true
}
```

The agent performs certificate verification (`SSL_VERIFY_PEER`) and hostname
matching by default. A certificate mismatch (wrong CA or wrong hostname) causes
the connection to fail with a clear error; the agent does **not** silently fall
back to plaintext HTTP.

## 6. Verify the deployment

Start the server and confirm it logs `HTTPS/TLS`:

```
KMS SERVER STARTING [PRIMARY MODE]
...
API: 0.0.0.0:8443
...
REST API Server successfully listening on 0.0.0.0:8443 (HTTPS/TLS)
TLS active: HTTPS=8443 HTTP=8080 WSS=8444 UDP-Beacon=34567
```

From a console or agent, connect to the server. The health endpoint should
respond over HTTPS:

```
GET https://kms-server.local:8443/api/v1/health
```

If the certificate is untrusted or the hostname mismatches, the client reports
a clear error and refuses the connection.

## What is missing (not yet implemented)

- **Certificate fingerprint pinning:** Clients currently verify the full
  certificate chain against the provided CA. There is no fingerprint-pinning
  mode. Distributing the server certificate as `KMS_TLS_CA` achieves the same
  trust outcome for self-signed deployments.
- **Automatic certificate distribution:** There is no server-initiated push of
  the CA to clients. Administrators must manually copy `server.crt` to each
  client or distribute it via existing configuration management.
- **OCSP/CRL revocation checking:** Certificate revocation is not checked
  during TLS handshake.
