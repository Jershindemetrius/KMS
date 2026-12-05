# KMS Configuration Guide

## Overview

The KMS system consists of three main components:
- **kms-server**: Headless HTTP API server (runs on server machine)
- **kms-console**: GUI client (runs on workstation/admin machine)
- **kms-agent**: Workstation monitoring agent (runs on lab workstations)

## Server Configuration

The KMS server accepts configuration through:

1. **Configuration file**: `~/.kms/config/server_config.json`
2. **Environment variables** (highest priority)
3. **Command-line arguments** (for one-time overrides)

### Server Environment Variables

```bash
# Server binding address (default: 0.0.0.0 - listen on all interfaces)
export KMS_SERVER_HOST=192.168.1.10

# Server HTTP port (default: 8080)
export KMS_SERVER_PORT=8080

# Primary server endpoint (for viewer/replica mode)
export KMS_PRIMARY_HOST=192.168.1.10
export KMS_PRIMARY_PORT=8080
```

### Server Command-Line Arguments

```bash
# Run server on specific port
kms-server --port 9000

# Bind to specific address
kms-server --bind 192.168.1.10

# Run as viewer (replica) connecting to primary
kms-server --viewer --primary 192.168.1.10:8080

# Run headless (no GUI attempt)
kms-server --headless
```

## Console Configuration

The KMS console accepts configuration through:

1. **Environment variables** (highest priority)
2. **Configuration file**: `~/.kms/config/console_config.json`
3. **Command-line arguments** (override everything)

### Console Environment Variables

```bash
# Server hostname/IP to connect to (default: 127.0.0.1)
export KMS_SERVER_HOST=192.168.1.10

# Server port (default: 8080)
export KMS_SERVER_PORT=8080
```

### Console Command-Line Arguments

```bash
# Connect to specific server
kms-console --server 192.168.1.10:8080

# Connect to specific host (will try port 8080)
kms-console --host 192.168.1.10

# Connect to specific port on localhost
kms-console --port 9000

# Show help
kms-console --help
```

### Configuration Priority (Lowest to Highest)

1. Configuration file defaults
2. Environment variables
3. Command-line arguments

Example:
```bash
# Config file has: server = 192.168.1.5:8080
# Environment: KMS_SERVER_HOST=192.168.1.10
# Command: kms-console --port 9000

# Result: Connect to 192.168.1.10:9000
```

## Deployment Scenarios

### Scenario 1: Server and Console on Same Machine (Development)

```bash
# Start server
kms-server --port 8080

# In another terminal, start console
kms-console --host 127.0.0.1 --port 8080
```

### Scenario 2: Server on Central Machine, Multiple Consoles

```bash
# On central server (192.168.1.10):
export KMS_SERVER_HOST=192.168.1.10
kms-server --headless

# On each admin workstation:
export KMS_SERVER_HOST=192.168.1.10
kms-console
```

### Scenario 3: Primary + Viewer Replica Setup

```bash
# On primary server (192.168.1.10):
export KMS_SERVER_HOST=192.168.1.10
kms-server --headless

# On viewer/replica (192.168.1.11):
export KMS_PRIMARY_HOST=192.168.1.10
kms-server --viewer --headless

# Console can connect to either:
export KMS_SERVER_HOST=192.168.1.10  # Primary
kms-console
# OR
export KMS_SERVER_HOST=192.168.1.11  # Viewer
kms-console
```

### Scenario 4: Custom Ports

```bash
# Server on port 9443
export KMS_SERVER_HOST=lab.example.edu
export KMS_SERVER_PORT=9443
kms-server --headless

# Console connects to same
export KMS_SERVER_HOST=lab.example.edu
export KMS_SERVER_PORT=9443
kms-console
```

## Important Notes

### No Hardcoded localhost

Both server and console accept configurable endpoints. There are NO hardcoded `127.0.0.1` addresses that force local-only operation.

Default behavior:
- **Server**: Listens on `0.0.0.0` (all interfaces) by default on port 8080
- **Console**: Connects to `127.0.0.1:8080` by default

To enable remote connections, configure the server to bind to a non-loopback address:

```bash
export KMS_SERVER_HOST=192.168.1.10
kms-server --headless
```

Then on remote workstations:

```bash
export KMS_SERVER_HOST=192.168.1.10
kms-console
```

### Network Setup

1. Ensure firewall allows traffic on the configured port
2. For TLS/HTTPS, use port 8443 or set `enableTls` in config
3. Agent discovery uses UDP broadcast on port 5353 (mDNS-like)

## Database Location

- **Server**: Stores database at `~/.kms/data/kms_database.json`
- **Console**: Does NOT create or store any database (API client only)

When the console connects to a server, ALL data comes from the server's database via HTTP API.

## Future Configuration Format

For Phase 1+, configuration files will support JSON format:

```json
{
  "server": {
    "role": "primary",
    "network": {
      "bindAddress": "0.0.0.0",
      "httpPort": 8080,
      "httpsPort": 8443,
      "enableTls": false
    }
  }
}
```

Currently, configuration is programmatic with environment variable overrides.
