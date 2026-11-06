# GUI Offline State Handling

## Overview

The KMS Console GUI can gracefully handle when the server is offline or unreachable. The API client (KmsApiClient) tracks connection status and reports it to the UI layer.

## API Client Connection Tracking

### Public Methods

```cpp
// Check if server is currently reachable
bool KmsApiClient::isServerOnline() const;

// Get the last connection error message
std::string KmsApiClient::getLastConnectionError() const;
```

### Behavior

**Server Online Detection:**
- Set to `true` when any HTTP request receives a valid status code (>0)
- Set to `false` when connection fails:
  - DNS resolution fails
  - Socket connection fails
  - Send fails
  - Receive fails (empty response)

**Error Message Tracking:**
- Updated whenever connection fails
- Contains human-readable error description
- Cleared when connection succeeds

## Implementation in Console

### Example: UI Initialization

```cpp
// Check server health on GUI startup
if (!KmsApiClient::instance().isServerOnline()) {
    // Display "Server Offline" message
    displayOfflineMessage(
        "Cannot connect to KMS server at " + 
        KmsApiClient::instance().getServerHost() + ":" +
        std::to_string(KmsApiClient::instance().getServerPort())
    );
    
    // Show last error if available
    std::string error = KmsApiClient::instance().getLastConnectionError();
    if (!error.empty()) {
        displayErrorDetails(error);
    }
    
    return;  // Skip normal UI initialization
}

// Server is online, proceed with normal startup
loadUsers();
loadDevices();
loadSessions();
```

### Example: Real-time Status Monitoring

```cpp
// In GUI render loop or message handler
void onGuiTick() {
    // Periodically check server health
    auto healthResult = KmsApiClient::instance().checkHealth();
    
    if (KmsApiClient::instance().isServerOnline()) {
        // Update UI with online status
        updateStatusBar("Connected to " + 
            KmsApiClient::instance().getServerHost());
    } else {
        // Update UI with offline status
        updateStatusBar("Disconnected: " + 
            KmsApiClient::instance().getLastConnectionError());
        
        // Disable controls
        disableAllActions();
        
        // Show reconnection UI
        showReconnectButton();
    }
}
```

## Connection Failure Scenarios

### Scenario 1: Server Not Running

**Error:**
```
Failed to connect to server at 192.168.1.10:8080
```

**UI Action:**
- Display "Server Offline" message
- Show server endpoint
- Suggest checking network/server status

### Scenario 2: Network Unreachable

**Error:**
```
Unable to resolve server host: 192.168.1.10
```

**UI Action:**
- Display "Cannot resolve server hostname"
- Check network connectivity
- Verify server endpoint configuration

### Scenario 3: Firewall Blocked

**Error:**
```
Failed to connect to server at 192.168.1.10:8080
```

**UI Action:**
- Same as "Server Not Running"
- May need to check firewall rules

### Scenario 4: Malformed Response

**Error:**
```
Empty response received from server
```

**UI Action:**
- Display "Server returned invalid response"
- Suggest restarting server
- Check for network issues

## Recommended UI Patterns

### Pattern 1: Splash Screen Check

```
┌─────────────────────────────────────┐
│  KMS Console Loading...              │
│                                      │
│  Connecting to 192.168.1.10:8080... │
│  ⟳ Connecting...                    │
└─────────────────────────────────────┘

↓ (if offline)

┌─────────────────────────────────────┐
│  ⚠ Server Offline                    │
│                                      │
│  Could not connect to:               │
│  192.168.1.10:8080                  │
│                                      │
│  Error: Connection refused           │
│                                      │
│  [Retry] [Change Server] [Exit]     │
└─────────────────────────────────────┘
```

### Pattern 2: Status Bar Indicator

```
│ Server: 192.168.1.10 │ Status: ● Online    │
│ Server: 192.168.1.10 │ Status: ● Offline   │
│ Server: 192.168.1.10 │ Status: ⟳ Retrying... │
```

### Pattern 3: Graceful Degradation

```
When offline:
- Disable all "Send Command" buttons
- Show cached data (if available) as read-only
- Display "Last updated: [timestamp]" note
- Show "Reconnecting..." status

When online again:
- Enable all controls
- Refresh data from server
- Remove offline indicators
```

## Thread Safety

**Connection status tracking is thread-safe:**
- All state variables protected by `m_mutex`
- Safe to call from UI thread and network threads
- Safe to poll `isServerOnline()` frequently

```cpp
// Safe to call from any thread
if (KmsApiClient::instance().isServerOnline()) {
    // Safe to proceed
}
```

## Future Enhancements (Phase 1+)

1. **Automatic Reconnection:**
   - Exponential backoff retry mechanism
   - Configurable retry count/interval
   - Automatic reconnect on network recovery

2. **Health Check Interval:**
   - Background health check thread
   - Configurable poll interval (e.g., every 30 seconds)
   - Faster detection of offline/online transitions

3. **Offline Caching:**
   - Cache recent API responses
   - Display cached data when offline
   - Merge updates when reconnected

4. **User Notifications:**
   - Toast notifications on disconnect/reconnect
   - Sound alert for critical offline state
   - Persistent notification until resolved

5. **Configuration Retry UI:**
   - Allow changing server endpoint without restarting
   - Test connection before saving
   - Show connection test results

## Migration Notes

**For Phase 0 console implementations (Windows/Linux/macOS):**

All GUI implementations must:
1. Call `KmsApiClient::instance().isServerOnline()` during initialization
2. Display offline state message if server unreachable
3. Not attempt to render normal UI when offline
4. Show last connection error for troubleshooting
5. Provide mechanism to retry or reconfigure server

**Do not:**
- Silently fail with blank UI
- Start local database fallback
- Assume localhost is always available
- Hide error messages from users
