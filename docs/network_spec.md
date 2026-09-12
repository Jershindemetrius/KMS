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

## Reconnection State Machine
- Exponential backoff retry: 1s, 2s, 4s, up to 10s maximum interval with random jitter.
- Watchdog verifies link vitality every 5 seconds.
- Automatic route re-evaluation on network adapter change events.
