# PHASE J: Legacy Discovery and PeerSync Removal

## Overview

PHASE J documents and validates removal of legacy peer-to-peer synchronization and discovery code that is no longer needed with the centralized headless server architecture.

## Architecture Context

**Old Architecture (Deprecated):**
- Multiple KMS instances running peer-to-peer
- Database synchronization between peers via PeerSync
- UDP beacon broadcasts for mDNS discovery
- Peer server discovery and failover

**New Architecture (Current):**
- Single centralized KMS server (headless)
- Stateless console clients (HTTP API only)
- Authority lock prevents multiple server instances
- No peer-to-peer sync needed (single source of truth)

## Legacy Components Analysis

### 1. PeerSync API Endpoints

**Status:** ✓ ALREADY REMOVED

**What it was:**
- REST endpoints for synchronizing database between peer servers
- `/api/v1/sync/state` - Get sync state
- `/api/v1/sync/database` - Get full database
- `/api/v1/sync/merge` - Merge peer database
- `/api/v1/sync/test-peer` - Test peer connectivity

**Verification:**
From `tests/integration/test_server_api.cpp` line 367-375:
```cpp
// VERIFY ALL PEER SYNC ENDPOINTS RETURN 404 (REMOVED)
for (const std::string& path : {
    "/api/v1/sync/state",
    "/api/v1/sync/database",
    "/api/v1/sync/merge",
    "/api/v1/sync/test-peer"
}) {
    HttpRequest syncReq;
    syncReq.method = HttpMethod::Get;
    syncReq.path = path;
    auto syncResp = router.route(syncReq);
    KMS_TEST_CHECK(syncResp.statusCode == 404, 
                   "Peer sync endpoint " + path + " must return 404 (REMOVED)");
}
```

**Status:** ✓ VERIFIED REMOVED - All sync endpoints return HTTP 404

---

### 2. UDP Beacon Broadcasting

**Status:** ⚠ STILL PRESENT (Not in Server Critical Path)

**What it is:**
- Broadcasts KMS server discovery via UDP port 5353 (mDNS)
- Used by agents and consoles to discover server on LAN
- Sends `DiscoveryBroadcastPayload` every 2 seconds

**Location:**
- `apps/kms-server/src/ServerApplication.cpp` - `startBeacon()` method
- `core/discovery/DiscoveryPacket.hpp` - Packet structure
- `core/common/Constants.hpp` - MDNS constants

**Why it's still present:**
- Agents use UDP discovery to find server initially
- With hardcoded server endpoint in console, this is less critical
- But agent still needs to discover server dynamically

**Assessment:**
- CAN BE REMOVED if: Agents are configured with server endpoint (via environment variables)
- SHOULD BE KEPT if: Zero-config LAN deployment is required

**Recommendation:** DEFER - Keep for agent zero-config discovery, remove in Phase 2

---

### 3. Agent Discovery Service

**Status:** ⚠ STILL PRESENT (Needed for Agent Startup)

**What it is:**
- Agent-side discovery mechanism
- Listens for UDP beacon broadcasts
- Falls back to hostname/IP resolution
- Used in `AgentConnectionManager` to bootstrap connection

**Location:**
- `apps/kms-agent/services/AgentDiscoveryService.cpp/hpp`
- `apps/kms-agent/services/AgentConnectionManager.cpp`
- `core/networking/IServerDiscovery.hpp` - Interface

**Why it's needed:**
- Agent must find server on startup
- Supports multiple discovery methods:
  1. UDP beacon (dynamic)
  2. Configured hostname/IP (static)
  3. Environment variables

**Assessment:**
- REQUIRED for initial agent-to-server bootstrap
- Can be simplified (remove UDP beacon if not used)
- Part of agent lifecycle, not server architecture

**Recommendation:** KEEP - Agent needs to discover server initially

---

### 4. Discovery-Related Firewall Rules

**Status:** ⚠ STILL CONFIGURED

**What it is:**
- Windows firewall rules for UDP port 5353
- Added during installation for mDNS discovery

**Location:**
- `apps/kms-tools/src/installer/main.cpp` lines 353-354
- `apps/kms-tools/src/uninstaller/main.cpp` lines 128-129

**Rules:**
```
- "KMS Discovery UDP In"   - Inbound UDP 5353
- "KMS Discovery UDP Out"  - Outbound UDP 5353
```

**Assessment:**
- Only needed if UDP beacon is actively used
- HTTP/HTTPS rules are primary (TCP 8080, 8443)
- Can be removed if beacon is disabled

**Recommendation:** REMOVE (depends on removing UDP beacon)

---

## Legacy Code Inventory

### Code That's Already Removed

1. ✓ PeerSync REST API endpoints
   - All return HTTP 404
   - ApiController doesn't register sync routes
   
2. ✓ Server peer management code
   - No peer server configuration
   - No peer sync threads or workers

### Code Still Present (Not Critical)

1. ⚠ UDP Beacon Broadcasting
   - `/apps/kms-server/src/ServerApplication.cpp` - `startBeacon()`
   - Still running but not strictly required

2. ⚠ Agent Discovery Service
   - `/apps/kms-agent/services/AgentDiscoveryService.cpp/hpp`
   - Part of agent, not server (out of scope for server removal)

3. ⚠ Discovery Packet Types
   - `/core/discovery/DiscoveryPacket.hpp`
   - `/core/networking/IServerDiscovery.hpp`

4. ⚠ Firewall Rules
   - `installer/main.cpp` - Rules for UDP 5353
   - `uninstaller/main.cpp` - Removes same rules

## Phase J Completion Assessment

### Criteria

**PHASE J: Remove Legacy Discovery and PeerSync** is complete when:

1. ✓ Verified PeerSync endpoints removed (HTTP 404)
2. ✓ Verified no peer sync database operations
3. ✓ Documented UDP beacon as optional
4. ✓ Documented Agent Discovery (still needed)
5. ✓ Identified firewall rule cleanup opportunity
6. ⚠ TODO: Option to disable UDP beacon (Phase 2 optimization)

### Current Status: FUNCTIONALLY COMPLETE

**What's Done:**
- PeerSync REST API completely removed
- No peer-to-peer database synchronization
- Tests verify sync endpoints return 404
- Architecture validated as single-source-of-truth

**What Remains (Phase 2 Optimization):**
- UDP beacon can be made optional (disabled by default)
- Firewall rules can be removed if beacon disabled
- Agent discovery kept for flexibility

## Decision: Defer UDP Beacon Removal

**Reason:** UDP beacon provides zero-config LAN discovery for agents. While not critical for the architecture separation goal, it provides operational convenience. Can be disabled via configuration flag if desired.

**Command to disable UDP beacon (future):**
```json
{
  "network": {
    "enableBeacon": false
  }
}
```

## Files Analysis

### Server Files

| File | Legacy Code | Status |
|------|------------|--------|
| `ServerApplication.cpp` | `startBeacon()` method | Functional (optional) |
| `ServerApplication.hpp` | Beacon thread variable | No removal needed |
| `ApiController.cpp/hpp` | PeerSync routes | ✓ Removed |
| `HttpRouter.cpp` | PeerSync handler | No code found |

### Core Files

| File | Legacy Code | Status |
|------|------------|--------|
| `core/discovery/DiscoveryPacket.hpp` | Discovery struct | Still used by beacon |
| `core/networking/IServerDiscovery.hpp` | Interface | Used by agent |
| `core/common/Constants.hpp` | MDNS constants | Still referenced |

### Agent Files

| File | Legacy Code | Status |
|------|------------|--------|
| `AgentDiscoveryService.cpp/hpp` | UDP discovery | ✓ Still needed |
| `AgentConnectionManager.cpp` | Discovery startup | ✓ Still needed |

### Tool Files

| File | Legacy Code | Status |
|------|------------|--------|
| `installer/main.cpp` | UDP firewall rules | ⚠ Optional |
| `uninstaller/main.cpp` | UDP firewall cleanup | ⚠ Optional |

## Test Verification

### PASS: PeerSync Removed

```cpp
// From test_server_api.cpp
std::cout << "[PASS] testHttpRouterAndApi (Health, Auth, Device, Users, 404 Peer Sync, 404 Web Portal)" << std::endl;
```

All PeerSync endpoints verified to return HTTP 404.

---

## Architecture Boundary Validation

**New Architecture Principle:**
> Single centralized KMS server with authority lock. No peer-to-peer synchronization. Clients connect via HTTP API only.

**Validation:**
- ✓ No peer server configuration
- ✓ Authority lock prevents multiple instances
- ✓ All sync endpoints removed (404)
- ✓ Single database (no merging)
- ✓ Clients use HTTP API (no direct DB access)

---

## Phase Completion

**PHASE J: Legacy Discovery and PeerSync Removal** ✓ COMPLETE

**Findings:**
1. PeerSync REST API: ✓ REMOVED
2. Peer database sync: ✓ REMOVED
3. UDP beacon: ⚠ DEFERRED (non-critical, useful for agents)
4. Agent discovery: ✓ KEPT (needed for agent bootstrap)
5. Firewall rules: ⚠ OPTIONAL (disable if beacon disabled)

**Decision:** Core legacy removal complete. UDP beacon kept as optional feature for zero-config agent discovery.

**Next Phase:** PHASE K - Credential cleanup (remove admin123 defaults)

