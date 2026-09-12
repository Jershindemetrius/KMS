# KMS Architecture & Design Specification

## Overview
KMS (Karunya Monitoring System) is an on-premise, offline-first computer laboratory monitoring and management platform designed for universities.

## System Topology
```
[Admin / Faculty / Student Browser Portals]
                 |
                 | HTTPS / WSS
                 v
           [KMS Server] <====> [PostgreSQL 16 Database]
                 ^
                 | TLS 1.3 / WSS (Ethernet / Wi-Fi IP Transport)
                 v
   [KMS Native Agent on Student PCs]
                 |
   [Platform Abstraction Layer (PAL)]
   - Windows (DXGI / Win32 / DPAPI)
   - macOS (ScreenCaptureKit / Quartz / Keychain)
   - Linux (PipeWire / X11 / Secret Service)
```

## Key Invariants
1. **Air-Gapped Operation**: Absolutely zero external internet connectivity is required.
2. **Network Medium Independence**: KMS communicates strictly over standard IP sockets. Ethernet and Wi-Fi are fully supported with identical transport logic.
3. **Cryptographic Identity**: Devices use permanent UUIDv4 + asymmetric keypairs for authentication. MAC addresses are used only for inventory.
4. **Server-Enforced Authorization**: Every monitoring or restriction command is authenticated and authorized on the KMS Server.
