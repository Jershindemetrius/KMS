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
- `--san <spec>`       Add a Subject Alternative Name. Repeatable. Format:
                       `dns:<name>` (e.g. `--san dns:kms-server.local`) or
                       `ip:<addr>` (e.g. `--san ip:192.168.1.10`).
                       If omitted, defaults to the machine's hostname plus all
                       of its current non-loopback IPv4 addresses.

The CN should match the hostname clients use to reach the server (e.g. the
server's FQDN or its IP address). Clients verify the certificate hostname
against the host they connect to, checking the certificate's Subject
Alternative Names (SANs). A certificate without a matching SAN will be
rejected even if the CN matches.

## 1a. Fixed IP or hostname in the lab

For a lab deployment, give the server a fixed identity so clients can reach it
reliably and the certificate matches:

1. Assign the server a static IP (e.g. `192.168.1.10`) or a DNS name
   (e.g. `kms-server.lab.local`) via DHCP reservation or DNS.
2. Generate the certificate with that identity as a SAN:

   ```cmd
   kms-certgen.exe --out-cert configs/server.crt --out-key configs/server.key --cn 192.168.1.10 --san dns:kms-server.lab.local --san ip:192.168.1.10
   ```

   Or let certgen default to the machine's hostname and non-loopback IPv4
   addresses (no `--san` needed):

   ```cmd
   kms-certgen.exe --out-cert configs/server.crt --out-key configs/server.key
   ```

3. Configure clients to connect to the fixed address:

   **Console:**
   ```cmd
   set KMS_SERVER_HOST=https://192.168.1.10:8443
   set KMS_SERVER_PORT=8443
   set KMS_TLS_ENABLED=1
   set KMS_TLS_CA=configs/server.crt
   ```

   **Agent:**
   ```cmd
   set KMS_SERVER_HOST=https://192.168.1.10:8443
   set KMS_SERVER_PORT=8443
   set KMS_TLS_ENABLED=1
   set KMS_TLS_CA=configs/server.crt
   ```

   The `https://` scheme in `KMS_SERVER_HOST` enables TLS automatically.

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

#### Distributing the certificate fingerprint (verification aid)

You can distribute the server certificate's SHA-256 fingerprint so client
administrators can verify they received the correct `server.crt` (for example
over email, chat, or a configuration-management tool) before placing it on a
client:

```cmd
openssl x509 -fingerprint -sha256 -noout -in configs/server.crt
```

Compare the printed fingerprint against the one on each client after copying
`configs/server.crt` there. The fingerprint is only a verification aid: the
actual trust anchor established by the client is the `server.crt` file itself
configured via `KMS_TLS_CA`. There is no fingerprint-pinning mode in the
client code; do not substitute a fingerprint for the CA file.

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

## 7. Troubleshooting: the three most likely certificate errors

| Error | Likely cause | Fix |
|-------|--------------|-----|
| `TLS certificate hostname mismatch for <host>` | The client connected to a hostname/IP that is not in the certificate's Subject Alternative Names. | Regenerate the certificate with a matching SAN: `kms-certgen --san dns:<host> --san ip:<ip>`. Or connect using a name that is already in the certificate. |
| `TLS certificate validation failed (verify result=...)` / `tlsv1 alert unknown ca` | The client does not trust the server's self-signed certificate; `KMS_TLS_CA` is not set or points to the wrong file. | Set `KMS_TLS_CA=configs/server.crt` (or the CA bundle containing it) on the client, and `KMS_TLS_ENABLED=1`. |
| `Failed to load TLS certificate from: configs/server.crt` / `Production TLS certificate file not found` | The server cannot read the certificate or key file at the configured path. | Check `KMS_SERVER_TLS_CERT`/`KMS_SERVER_TLS_KEY` (or config `tlsCertPath`/`tlsKeyPath`) point to existing, readable files. On Linux/macOS ensure `server.key` is readable by the server process (`chmod 600`). |

General tips:
- Verify the certificate's SANs with `openssl x509 -in configs/server.crt -text -noout` and look for `Subject Alternative Name`.
- In production mode, the server refuses to start if TLS is disabled, the cert/key are missing, not valid PEM, or the key does not match the certificate.
- Development mode allows plaintext HTTP; production never serves plaintext on `0.0.0.0`.

## What is missing (not yet implemented)

**Client trust of self-signed certificates is already supported.** Both the
console (`KmsApiClient`) and the agent (`AgentConnectionManager`) accept a
self-signed server certificate when `KMS_TLS_CA` points to `server.crt` (or a
CA bundle containing it): they perform `SSL_VERIFY_PEER` plus hostname matching
and fail closed on any mismatch. Nothing needs to be added or disabled for an
admin to make the agent and console trust a self-signed certificate.

The following are non-blocking enhancements, not trust-model gaps:

- **Certificate fingerprint pinning:** Clients currently verify the full
  certificate chain against the provided CA. There is no fingerprint-pinning
  mode. Distributing the server certificate as `KMS_TLS_CA` achieves the same
  trust outcome for self-signed deployments.
- **Automatic certificate distribution:** There is no server-initiated push of
  the CA to clients. Administrators must manually copy `server.crt` to each
  client or distribute it via existing configuration management.
- **OCSP/CRL revocation checking:** Certificate revocation is not checked
  during TLS handshake.
