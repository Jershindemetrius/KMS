# Linux Platform Bugs - Detailed Analysis and Fixes

## STATUS TRACKING
- [ ] BUG L1: Capture start state synchronization
- [ ] BUG L2: FPS interval calculation
- [ ] BUG L3: Display failure handling
- [ ] BUG L4: Mouse coordinate sentinel (-1, -1)
- [ ] BUG L5: UTF-8 text input corruption
- [ ] BUG L6: Clipboard waitpid under mutex
- [ ] BUG L7: Pipe FD leaks (fork/pipe)
- [ ] BUG L8: SIGTERM/SIGKILL grace period
- [ ] BUG L9: Process name case normalization
- [ ] BUG L10: Session waitpid under mutex
- [ ] BUG L11: notify-send zombie reaping
- [ ] BUILD: X11 macro namespace pollution

## CRITICAL ISSUES

### BUG L6: CLIPBOARD waitpid UNDER MUTEX (DEADLOCK)

**Pattern:**
```cpp
std::lock_guard<std::mutex> lock(m_mutex);
// ... code ...
waitpid(pid, &status, 0);  // BLOCKING while holding lock!
// Thread may need m_mutex - DEADLOCK
```

**Problem:**
- `waitpid()` blocks indefinitely
- If child process needs mutex, deadlock occurs
- Other threads cannot access clipboard functions

**Fix Pattern:**
```cpp
pid_t pidToWait = 0;
{
    std::lock_guard<std::mutex> lock(m_mutex);
    // ... setup ...
    pidToWait = pid;
}
// Release lock BEFORE blocking on waitpid
int status;
waitpid(pidToWait, &status, 0);
// Reacquire if needed for final state
{
    std::lock_guard<std::mutex> lock(m_mutex);
    // ... cleanup ...
}
```

### BUG L7: PIPE FD LEAKS (RESOURCE LEAK)

**Pattern:**
```cpp
int pipefd[2];
pipe(pipefd);

pid_t pid = fork();
if (pid == 0) {
    // Child - MUST close unused end
    close(pipefd[0]);  // ← MISSING in some code paths
    execl(...);
    // exec fails - MISSING exit()
    // Falls through to parent code!
} else {
    // Parent - MUST close unused end
    close(pipefd[1]);  // ← MISSING in some code paths
    // ... read from pipefd[0] ...
    // MISSING close on both pipe ends if fork fails
}
```

**Impact:**
- File descriptor exhaustion
- Zombie processes
- Resource leaks under error conditions

### BUG L8: SIGTERM/SIGKILL GRACE PERIOD

**Pattern:**
```cpp
kill(pid, SIGTERM);
// Immediately:
kill(pid, SIGKILL);
// No grace period - process can't clean up
```

**Better:**
```cpp
kill(pid, SIGTERM);
// Poll/sleep for bounded time
for (int i = 0; i < 50; ++i) {
    int status;
    pid_t result = waitpid(pid, &status, WNOHANG);
    if (result > 0) return;  // Process exited
    usleep(100000);  // 100ms
}
// Only SIGKILL after grace period
kill(pid, SIGKILL);
waitpid(pid, &status, 0);
```

## MEDIUM PRIORITY ISSUES

### BUG L3: DISPLAY FAILURE HANDLING

**Pattern:**
```cpp
Display* display = XOpenDisplay(nullptr);
if (!display) {
    // WRONG: busy loop or silent failure
    while (true) { /* busy wait */ }
}
```

**Fix:**
```cpp
Display* display = XOpenDisplay(nullptr);
if (!display) {
    m_captureError = "X11 display unavailable";
    std::this_thread::sleep_for(std::chrono::seconds(5));
    return false;  // Fail gracefully
}
```

### BUG L4: MOUSE COORDINATE SENTINEL

**Pattern:**
```cpp
XTestFakeMotionEvent(display, screen, x, y, CurrentTime);
// But x=-1, y=-1 means "invalid" - don't move!
```

**Fix:**
```cpp
if (x == -1 || y == -1) {
    return false;  // Skip motion event
}
XTestFakeMotionEvent(display, screen, x, y, CurrentTime);
```

### BUG L5: UTF-8 TEXT INPUT CORRUPTION

**Pattern:**
```cpp
char utf8Char = text[i];  // UTF-8 multibyte
KeySym keysym = (KeySym)utf8Char;  // WRONG: lossy cast
XTestFakeKeyEvent(display, ..., keysym, ...);
```

**Issue:**
- UTF-8 characters > 127 are multibyte
- Casting to KeySym truncates or corrupts
- Result: wrong character or garbage

**Fix:**
```cpp
// Only support ASCII for now (safe, limited but correct)
if (c < 0 || c > 127) {
    return false;  // Character not supported
}

KeySym keysym = XStringToKeysym(std::string(1, c).c_str());
if (keysym == NoSymbol) {
    return false;
}
XTestFakeKeyEvent(...);
```

### BUG L9: PROCESS NAME CASE NORMALIZATION

**Pattern:**
```cpp
std::string procName = getProcessName(pid);
// Don't normalize case!
if (procName == "Firefox") {
    // Won't match "firefox" or "FIREFOX"
}
```

**Fix:**
```cpp
std::string procName = getProcessName(pid);
std::transform(procName.begin(), procName.end(), procName.begin(), ::tolower);

std::string target = callerName;
std::transform(target.begin(), target.end(), target.begin(), ::tolower);

if (procName == target) {
    // Now matches case-insensitively
}
```

### BUG L11: notify-send ZOMBIES

**Pattern:**
```cpp
pid_t pid = fork();
if (pid == 0) {
    execl("/usr/bin/notify-send", ...);
    exit(1);
}
// Parent - MUST reap child!
// MISSING: waitpid(pid, nullptr, 0);
```

**Result:**
- Zombie process accumulates
- Eventually hits process limit
- System becomes unresponsive

**Fix:**
```cpp
pid_t pid = fork();
if (pid == 0) {
    execl("/usr/bin/notify-send", ...);
    exit(1);
}
// Parent - reap child with timeout
for (int i = 0; i < 50; ++i) {
    int status;
    pid_t result = waitpid(pid, &status, WNOHANG);
    if (result > 0) break;
    usleep(100000);
}
// Final reap (may be zombie, that's ok)
waitpid(pid, nullptr, WNOHANG);
```

## BUILD ISSUES

### X11 MACRO NAMESPACE POLLUTION

**Problem:**
```cpp
#include <X11/Xlib.h>
// Defines macro: #define index(s,c) strchr((s), (c))

// Later in code:
std::string::iterator index = container.begin();  // ERROR!
// 'index' macro replaces this!
```

**Fix:**
```cpp
#include <X11/Xlib.h>

// Immediately after:
#ifdef index
#undef index
#endif
```

Or use proper include guards:
```cpp
#include <string>  // Before X11 to protect std::string::iterator

#include <X11/Xlib.h>
#undef index  // Defensive undefine

#include <algorithm>  // Now safe
```

## SUMMARY TABLE

| Bug | Severity | Type | Status |
|-----|----------|------|--------|
| L1 | HIGH | Sync/Race | Needs audit |
| L2 | MEDIUM | Logic | FPS reading loop |
| L3 | MEDIUM | Error | Busy loop vs fail |
| L4 | MEDIUM | Logic | Sentinel check |
| L5 | MEDIUM | Correctness | UTF-8 limitation |
| L6 | CRITICAL | Deadlock | waitpid under mutex |
| L7 | HIGH | Resource | Pipe leak |
| L8 | MEDIUM | Correctness | SIGTERM grace period |
| L9 | LOW | Completeness | Case normalization |
| L10 | CRITICAL | Deadlock | loginctl under mutex |
| L11 | HIGH | Resource | Zombie reaping |
| BUILD | HIGH | Compile | X11 macro |

## Implementation Priority

**MUST FIX (Deadlock):**
1. L6: Clipboard waitpid under mutex
2. L10: Session loginctl under mutex

**SHOULD FIX (Resource Leaks):**
3. L7: Pipe FD leaks
4. L11: notify-send zombies
5. BUILD: X11 macro pollution

**NICE TO FIX (Correctness):**
6. L3, L4, L8, L9: Error handling and normalization

**DOCUMENT (Design Limitation):**
7. L5: UTF-8 input documented as ASCII-only for Phase 0
