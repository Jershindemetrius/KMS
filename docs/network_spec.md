# KMS Network Transport & Discovery Specification

## Transport Independence
KMS treats the network strictly as an IP transport channel. It makes no assumptions regarding:
- Network adapter names (e.g. `eth0`, `wlan0`, `Ethernet 2`)
- Connection medium (Gigabit Ethernet, 802.11ac/ax Wi-Fi, bonded NICs)
- Static versus DHCP IP assignments

## Three-Tier Server Discovery
1. **Tier 1 (mDNS / DNS-SD Multicast)**:
   - Service: `_kms._tcp.local` on `224.0.0.251:5353` / `[FF02::FB]:5353`.
   - Zero-conf: Agent discovers the server automatically upon joining the LAN or Wi-Fi.
2. **Tier 2 (Campus Unicast DNS)**:
   - Hostname: `kms-server.lab.karunya.edu` / `kms-server.local`.
3. **Tier 3 (Configured Private IP)**:
   - Direct fallback: e.g. `192.168.10.10:8443`.
4. **Tier 4 (UDP Broadcast Beacon)**:
   - Port: 34567 (configurable via `KMS_UDP_BEACON_PORT`, range 34000-35000).
   - The KMS Server broadcasts JSON beacon frames to the local subnet broadcast address.
   - Agents listen on this port with `SO_REUSEADDR` (and `SO_REUSEPORT` on Linux/macOS) for automatic discovery.

## Reconnection State Machine
- Exponential backoff retry: 1s, 2s, 4s, up to 10s maximum interval with random jitter.
- Watchdog verifies link vitality every 5 seconds.
- Automatic route re-evaluation on network adapter change events.
