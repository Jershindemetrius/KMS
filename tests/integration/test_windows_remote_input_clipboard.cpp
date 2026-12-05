#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "platform/windows/WindowsClipboardControl.hpp"
#include "platform/windows/WindowsRemoteInput.hpp"
#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/HttpRequest.hpp"
#include "apps/kms-server/http/HttpResponse.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/StreamSignalingService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "core/logging/Logger.hpp"

#include <iostream>
#include <chrono>
#include <thread>
#include <future>
#include <atomic>
#include <vector>
#include <mutex>
#include <cassert>
#include <cstring>
#include <string>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

namespace kms::tests {

using namespace kms::platform::windows;
using namespace kms::platform;
using namespace kms::server::http;
using namespace kms::server::services;

template <typename F>
static void runWithTimeout(std::string_view testName, F&& func, std::chrono::milliseconds timeout = std::chrono::milliseconds(10000)) {
    std::cout << "[RUN] " << testName << " (timeout: " << timeout.count() << "ms)..." << std::endl;
    std::promise<bool> prom;
    auto fut = prom.get_future();

    std::thread t([&func, &prom]() {
        try {
            func();
            prom.set_value(true);
        } catch (const std::exception& e) {
            std::cerr << "[ERROR] Exception during test: " << e.what() << std::endl;
            prom.set_value(false);
        } catch (...) {
            std::cerr << "[ERROR] Unknown exception during test" << std::endl;
            prom.set_value(false);
        }
    });

    if (fut.wait_for(timeout) == std::future_status::timeout) {
        std::cerr << "[DEADLOCK/TIMEOUT FAILURE] Test '" << testName << "' did not complete within " 
                  << timeout.count() << "ms watchdog limit!" << std::endl;
        t.detach();
        std::exit(1);
    }

    bool res = fut.get();
    t.join();
    KMS_TEST_CHECK(res, "Test completed with success flag");
    std::cout << "[PASS] " << testName << std::endl;
}

// Check if current desktop station allows real Win32 OpenClipboard
static bool hasRealClipboardAccess() {
    if (OpenClipboard(nullptr)) {
        CloseClipboard();
        return true;
    }
    return false;
}

// Check if current desktop station allows real Win32 SendInput and desktop access
static bool hasRealInputDesktopAccess() {
    HDESK hDesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!hDesk) {
        return false;
    }
    CloseDesktop(hDesk);

    // Test whether the current session permits SendInput (not blocked by UIPI or headless sandbox)
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    in.mi.dx = 0;
    in.mi.dy = 0;
    UINT sent = SendInput(1, &in, sizeof(INPUT));
    return (sent == 1);
}

// In-memory simulated clipboard harness for deterministic testing in headless sandbox
struct SimulatedClipboard {
    std::mutex mtx;
    bool opened{false};
    std::vector<uint8_t> data;
    uint32_t lastError{0};

    void bindHooks(ClipboardTestHooks& hooks) {
        hooks.openClipboardHook = [this](void*) -> int {
            std::lock_guard<std::mutex> lock(mtx);
            if (opened) {
                lastError = ERROR_ACCESS_DENIED;
                return 0;
            }
            opened = true;
            return 1;
        };
        hooks.closeClipboardHook = [this]() -> int {
            std::lock_guard<std::mutex> lock(mtx);
            opened = false;
            return 1;
        };
        hooks.emptyClipboardHook = [this]() -> int {
            std::lock_guard<std::mutex> lock(mtx);
            data.clear();
            return 1;
        };
        hooks.setClipboardDataHook = [this](uint32_t format, void* hMem) -> void* {
            std::lock_guard<std::mutex> lock(mtx);
            if (!opened || format != CF_UNICODETEXT || !hMem) return nullptr;
            SIZE_T sz = GlobalSize(static_cast<HGLOBAL>(hMem));
            auto* ptr = static_cast<const uint8_t*>(GlobalLock(static_cast<HGLOBAL>(hMem)));
            if (!ptr) return nullptr;
            data.assign(ptr, ptr + sz);
            GlobalUnlock(static_cast<HGLOBAL>(hMem));
            return hMem;
        };
        hooks.getClipboardDataHook = [this](uint32_t format) -> void* {
            std::lock_guard<std::mutex> lock(mtx);
            if (!opened || format != CF_UNICODETEXT || data.empty()) return nullptr;
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, data.size());
            if (!hMem) return nullptr;
            void* p = GlobalLock(hMem);
            if (!p) { GlobalFree(hMem); return nullptr; }
            std::memcpy(p, data.data(), data.size());
            GlobalUnlock(hMem);
            return hMem;
        };
        hooks.getLastErrorHook = [this]() -> uint32_t {
            return lastError;
        };
    }
};

// In-memory simulated remote input harness for deterministic testing in headless sandbox
struct SimulatedRemoteInput {
    std::mutex mtx;
    bool desktopAccessible{true};
    std::vector<INPUT> receivedInputs;
    uint32_t lastError{0};

    void bindHooks(RemoteInputTestHooks& hooks) {
        hooks.openInputDesktopHook = [this](uint32_t, int, uint32_t) -> void* {
            if (!desktopAccessible) {
                lastError = ERROR_ACCESS_DENIED;
                return nullptr;
            }
            return reinterpret_cast<void*>(0x1234);
        };
        hooks.closeDesktopHook = [](void*) -> int {
            return 1;
        };
        hooks.getSystemMetricsHook = [](int nIndex) -> int {
            if (nIndex == SM_CXSCREEN || nIndex == SM_CXVIRTUALSCREEN) return 1920;
            if (nIndex == SM_CYSCREEN || nIndex == SM_CYVIRTUALSCREEN) return 1080;
            return 0;
        };
        hooks.sendInputHook = [this](uint32_t count, void* pInputs, int) -> uint32_t {
            std::lock_guard<std::mutex> lock(mtx);
            auto* in = static_cast<INPUT*>(pInputs);
            for (uint32_t i = 0; i < count; ++i) {
                receivedInputs.push_back(in[i]);
            }
            return count;
        };
        hooks.getLastErrorHook = [this]() -> uint32_t {
            return lastError;
        };
    }
};

// =========================================================================
// CLIPBOARD TESTS (1 - 8)
// =========================================================================

// 1. Successful Unicode clipboard write and read back
static void testSuccessfulUnicodeClipboardWrite() {
    WindowsClipboardControl ctrl;
    SimulatedClipboard sim;
    ClipboardTestHooks hooks;
    bool realAvailable = hasRealClipboardAccess();
    if (!realAvailable) {
        sim.bindHooks(hooks);
        ctrl.setTestHooks(&hooks);
    }

    std::string text = "Karunya Monitoring System - மாணவர் தேர்வு 🎓 #2026!";
    auto setRes = ctrl.setText(text);
    KMS_TEST_CHECK(setRes.isOk(), "setText with Unicode text should succeed");

    auto getRes = ctrl.getText();
    KMS_TEST_CHECK(getRes.isOk(), "getText should succeed");
    KMS_TEST_CHECK(getRes.value() == text, "getText must return exact Unicode text written");
    KMS_TEST_CHECK(!ctrl.isClipboardLocked(), "Clipboard should not be locked");
}

// 2. Empty clipboard text
static void testEmptyClipboardText() {
    WindowsClipboardControl ctrl;
    SimulatedClipboard sim;
    ClipboardTestHooks hooks;
    if (!hasRealClipboardAccess()) {
        sim.bindHooks(hooks);
        ctrl.setTestHooks(&hooks);
    }

    auto setRes = ctrl.setText("");
    KMS_TEST_CHECK(setRes.isOk(), "Setting empty clipboard text should succeed");

    auto getRes = ctrl.getText();
    KMS_TEST_CHECK(getRes.isOk(), "getText after setting empty string should succeed");
    KMS_TEST_CHECK(getRes.value().empty(), "getText must return empty string");
}

// 3. Clipboard temporarily unavailable (retry with backoff)
static void testClipboardTemporarilyUnavailable() {
    WindowsClipboardControl ctrl;
    ClipboardTestHooks hooks;
    int attempt = 0;
    SimulatedClipboard sim;
    sim.bindHooks(hooks);

    hooks.openClipboardHook = [&attempt, &sim](void* /*hWnd*/) -> int {
        attempt++;
        if (attempt <= 3) {
            sim.lastError = ERROR_ACCESS_DENIED;
            return 0; // Simulate transient lock
        }
        return sim.opened ? 0 : (sim.opened = true, 1);
    };

    ctrl.setTestHooks(&hooks);
    auto setRes = ctrl.setText("Retry Backoff Test Payload");
    KMS_TEST_CHECK(setRes.isOk(), "setText should succeed after bounded backoff retries");
    KMS_TEST_CHECK(attempt >= 4, "OpenClipboard should have been retried multiple times");

    // Test retry exhaustion
    ClipboardTestHooks exhaustHooks;
    exhaustHooks.openClipboardHook = [](void*) -> int {
        return 0; // Permanently unavailable
    };
    exhaustHooks.getLastErrorHook = []() -> uint32_t {
        return ERROR_ACCESS_DENIED;
    };

    ctrl.setTestHooks(&exhaustHooks);
    auto failRes = ctrl.setText("Will Fail");
    KMS_TEST_CHECK(!failRes.isOk(), "setText must fail when clipboard open retries are exhausted");
    KMS_TEST_CHECK(failRes.error().find("Unable to open clipboard") != std::string::npos, "Error must describe failure to open clipboard");
}

// 4. Clipboard access denied
static void testClipboardAccessDenied() {
    WindowsClipboardControl ctrl;
    ClipboardTestHooks hooks;
    hooks.openClipboardHook = [](void*) -> int {
        return 0;
    };
    hooks.getLastErrorHook = []() -> uint32_t {
        return ERROR_ACCESS_DENIED;
    };

    ctrl.setTestHooks(&hooks);
    auto setRes = ctrl.setText("Access Denied Test");
    KMS_TEST_CHECK(!setRes.isOk(), "setText must fail on access denied");
    KMS_TEST_CHECK(setRes.error().find("Access denied") != std::string::npos, "Error must indicate access denied");

    auto getRes = ctrl.getText();
    KMS_TEST_CHECK(!getRes.isOk(), "getText must fail on access denied");

    auto clearRes = ctrl.clearClipboard();
    KMS_TEST_CHECK(!clearRes.isOk(), "clearClipboard must fail on access denied");
}

// 5. Allocation or clipboard API failure
static void testAllocationOrClipboardApiFailure() {
    WindowsClipboardControl ctrl;

    // Test GlobalAlloc failure
    ClipboardTestHooks allocHooks;
    allocHooks.globalAllocHook = [](uint32_t, size_t) -> void* {
        return nullptr;
    };
    ctrl.setTestHooks(&allocHooks);
    auto allocRes = ctrl.setText("Alloc Fail");
    KMS_TEST_CHECK(!allocRes.isOk(), "setText must fail if GlobalAlloc returns null");
    KMS_TEST_CHECK(allocRes.error().find("allocation failure") != std::string::npos, "Error must identify allocation failure");

    // Test EmptyClipboard failure
    ClipboardTestHooks emptyHooks;
    SimulatedClipboard simEmpty;
    simEmpty.bindHooks(emptyHooks);
    std::atomic<bool> memoryFreed{false};
    emptyHooks.emptyClipboardHook = []() -> int {
        return 0; // EmptyClipboard fails
    };
    emptyHooks.getLastErrorHook = []() -> uint32_t {
        return ERROR_CLIPBOARD_NOT_OPEN;
    };
    emptyHooks.globalFreeHook = [&memoryFreed](void* hMem) -> void* {
        memoryFreed = true;
        return GlobalFree(static_cast<HGLOBAL>(hMem));
    };

    ctrl.setTestHooks(&emptyHooks);
    auto emptyRes = ctrl.setText("Empty Fail");
    KMS_TEST_CHECK(!emptyRes.isOk(), "setText must fail if EmptyClipboard fails");
    KMS_TEST_CHECK(memoryFreed.load(), "Global memory must be freed when EmptyClipboard fails");

    // Test SetClipboardData failure
    ClipboardTestHooks setHooks;
    SimulatedClipboard simSet;
    simSet.bindHooks(setHooks);
    std::atomic<bool> setMemoryFreed{false};
    setHooks.setClipboardDataHook = [](uint32_t, void*) -> void* {
        return nullptr; // SetClipboardData fails
    };
    setHooks.getLastErrorHook = []() -> uint32_t {
        return ERROR_INVALID_HANDLE;
    };
    setHooks.globalFreeHook = [&setMemoryFreed](void* hMem) -> void* {
        setMemoryFreed = true;
        return GlobalFree(static_cast<HGLOBAL>(hMem));
    };

    ctrl.setTestHooks(&setHooks);
    auto setFailRes = ctrl.setText("Set Fail");
    KMS_TEST_CHECK(!setFailRes.isOk(), "setText must fail if SetClipboardData fails");
    KMS_TEST_CHECK(setMemoryFreed.load(), "Global memory must be freed when SetClipboardData fails (system does not own memory)");
}

// 6. Oversized payload rejection
static void testOversizedPayloadRejection() {
    WindowsClipboardControl ctrl;
    std::string oversized(WindowsClipboardControl::MAX_CLIPBOARD_TEXT_BYTES + 1024, 'A');
    auto setRes = ctrl.setText(oversized);
    KMS_TEST_CHECK(!setRes.isOk(), "setText must reject oversized payloads exceeding 4 MB");
    KMS_TEST_CHECK(setRes.error().find("exceeds maximum permitted size") != std::string::npos, "Error must indicate size limit violation");
}

// 7. Cleanup after partial failure
static void testCleanupAfterPartialFailure() {
    WindowsClipboardControl ctrl;
    ClipboardTestHooks hooks;
    std::atomic<int> opens{0};
    std::atomic<int> closes{0};
    std::atomic<int> allocs{0};
    std::atomic<int> frees{0};

    hooks.openClipboardHook = [&opens](void*) -> int {
        opens++;
        return 1;
    };
    hooks.closeClipboardHook = [&closes]() -> int {
        closes++;
        return 1;
    };
    hooks.emptyClipboardHook = []() -> int {
        return 1;
    };
    hooks.globalAllocHook = [&allocs](uint32_t flags, size_t bytes) -> void* {
        allocs++;
        return GlobalAlloc(flags, bytes);
    };
    hooks.globalFreeHook = [&frees](void* hMem) -> void* {
        frees++;
        return GlobalFree(static_cast<HGLOBAL>(hMem));
    };
    hooks.setClipboardDataHook = [](uint32_t, void*) -> void* {
        return nullptr; // Simulate failure during set
    };
    hooks.getLastErrorHook = []() -> uint32_t {
        return ERROR_INVALID_PARAMETER;
    };

    ctrl.setTestHooks(&hooks);
    auto res = ctrl.setText("Partial failure cleanup test");
    KMS_TEST_CHECK(!res.isOk(), "setText must fail when SetClipboardData fails");
    KMS_TEST_CHECK(allocs.load() == frees.load(), "All allocated memory must be freed on failure");
    KMS_TEST_CHECK(opens.load() == closes.load(), "Clipboard must be closed on failure");
}

// 8. Stop during clipboard processing (watchdog lifecycle)
static void testStopDuringClipboardProcessing() {
    WindowsClipboardControl ctrl;
    SimulatedClipboard sim;
    ClipboardTestHooks hooks;
    if (!hasRealClipboardAccess()) {
        sim.bindHooks(hooks);
        ctrl.setTestHooks(&hooks);
    }

    auto lockRes = ctrl.lockClipboard();
    KMS_TEST_CHECK(lockRes.isOk(), "lockClipboard should succeed");
    KMS_TEST_CHECK(ctrl.isClipboardLocked(), "Clipboard must be marked as locked");

    // Setting text while locked must fail
    auto setLockedRes = ctrl.setText("Forbidden");
    KMS_TEST_CHECK(!setLockedRes.isOk(), "setText must be blocked when clipboard is locked");

    // Unlock clipboard should cleanly stop watchdog thread
    auto unlockRes = ctrl.unlockClipboard();
    KMS_TEST_CHECK(unlockRes.isOk(), "unlockClipboard should succeed");
    KMS_TEST_CHECK(!ctrl.isClipboardLocked(), "Clipboard must be marked as unlocked");
}

// =========================================================================
// REMOTE INPUT TESTS (9 - 16)
// =========================================================================

// 9. Successful insertion of supported input events
static void testSuccessfulInsertionOfSupportedInputEvents() {
    WindowsRemoteInput input;
    SimulatedRemoteInput sim;
    RemoteInputTestHooks hooks;
    if (!hasRealInputDesktopAccess()) {
        sim.bindHooks(hooks);
        input.setTestHooks(&hooks);
    }

    auto moveRes = input.injectMouseMove(200, 200);
    KMS_TEST_CHECK(moveRes.isOk(), "injectMouseMove should succeed");

    auto btnDownRes = input.injectMouseButton(MouseButton::Left, KeyState::Down, 200, 200);
    KMS_TEST_CHECK(btnDownRes.isOk(), "injectMouseButton Left Down should succeed");

    auto btnUpRes = input.injectMouseButton(MouseButton::Left, KeyState::Up, 200, 200);
    KMS_TEST_CHECK(btnUpRes.isOk(), "injectMouseButton Left Up should succeed");

    auto keyDownRes = input.injectKey(VK_RETURN, KeyState::Down);
    KMS_TEST_CHECK(keyDownRes.isOk(), "injectKey VK_RETURN Down should succeed");

    auto keyUpRes = input.injectKey(VK_RETURN, KeyState::Up);
    KMS_TEST_CHECK(keyUpRes.isOk(), "injectKey VK_RETURN Up should succeed");

    auto scrollRes = input.injectScroll(0, 120, 200, 200);
    KMS_TEST_CHECK(scrollRes.isOk(), "injectScroll should succeed");
}

// 10. Zero events inserted (SendInput returns 0 with UIPI or secure desktop error)
static void testZeroEventsInserted() {
    WindowsRemoteInput input;
    RemoteInputTestHooks hooks;
    hooks.openInputDesktopHook = [](uint32_t, int, uint32_t) -> void* {
        return reinterpret_cast<void*>(0x1234);
    };
    hooks.closeDesktopHook = [](void*) -> int { return 1; };
    hooks.getSystemMetricsHook = [](int) -> int { return 1920; };
    hooks.sendInputHook = [](uint32_t, void*, int) -> uint32_t {
        SetLastError(ERROR_ACCESS_DENIED);
        return 0;
    };
    hooks.getLastErrorHook = []() -> uint32_t {
        return ERROR_ACCESS_DENIED;
    };

    input.setTestHooks(&hooks);
    auto res = input.injectMouseMove(100, 100);
    KMS_TEST_CHECK(!res.isOk(), "injectMouseMove must fail when SendInput inserts 0 events");
    KMS_TEST_CHECK(res.error().find("UIPI or secure desktop") != std::string::npos, "Error must describe UIPI or secure desktop restriction");

    auto keyRes = input.injectKey(VK_SPACE, KeyState::Down);
    KMS_TEST_CHECK(!keyRes.isOk(), "injectKey must fail when SendInput inserts 0 events");
    KMS_TEST_CHECK(keyRes.error().find("UIPI or secure desktop") != std::string::npos, "Error must describe UIPI restriction");
}

// 11. Partial event insertion
static void testPartialEventInsertion() {
    WindowsRemoteInput input;
    RemoteInputTestHooks hooks;
    hooks.openInputDesktopHook = [](uint32_t, int, uint32_t) -> void* {
        return reinterpret_cast<void*>(0x1234);
    };
    hooks.closeDesktopHook = [](void*) -> int { return 1; };
    hooks.sendInputHook = [](uint32_t count, void*, int) -> uint32_t {
        if (count > 1) {
            return count - 1; // Inject fewer events than requested
        }
        return count;
    };

    input.setTestHooks(&hooks);
    auto textRes = input.injectText("X");
    KMS_TEST_CHECK(!textRes.isOk(), "injectText must fail on partial event insertion");
    KMS_TEST_CHECK(textRes.error().find("Partial text injection") != std::string::npos, "Error must report partial text injection");
}

// 12. Target desktop unavailable
static void testTargetDesktopUnavailable() {
    WindowsRemoteInput input;
    RemoteInputTestHooks hooks;
    hooks.openInputDesktopHook = [](uint32_t, int, uint32_t) -> void* {
        SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    };
    hooks.getLastErrorHook = []() -> uint32_t {
        return ERROR_ACCESS_DENIED;
    };

    input.setTestHooks(&hooks);
    auto moveRes = input.injectMouseMove(100, 100);
    KMS_TEST_CHECK(!moveRes.isOk(), "injectMouseMove must fail if target desktop is unavailable");
    KMS_TEST_CHECK(moveRes.error().find("Target desktop unavailable or locked") != std::string::npos, "Error must identify unavailable desktop");

    auto keyRes = input.injectKey(VK_TAB, KeyState::Down);
    KMS_TEST_CHECK(!keyRes.isOk(), "injectKey must fail if target desktop is unavailable");
}

// 13. Invalid input request
static void testInvalidInputRequest() {
    WindowsRemoteInput input;
    SimulatedRemoteInput sim;
    RemoteInputTestHooks hooks;
    if (!hasRealInputDesktopAccess()) {
        sim.bindHooks(hooks);
        input.setTestHooks(&hooks);
    }

    auto key0Res = input.injectKey(0, KeyState::Down);
    KMS_TEST_CHECK(!key0Res.isOk(), "injectKey with VK 0 must be rejected");

    auto keyHighRes = input.injectKey(300, KeyState::Down);
    KMS_TEST_CHECK(!keyHighRes.isOk(), "injectKey with VK > 255 must be rejected");

    auto scrollExcessRes = input.injectScroll(50000, 0, 0, 0);
    KMS_TEST_CHECK(!scrollExcessRes.isOk(), "injectScroll with extreme delta must be rejected");

    // Coordinates clamping verification (should clamp and succeed without overflow)
    auto moveClampRes = input.injectMouseMove(-10000, 999999);
    KMS_TEST_CHECK(moveClampRes.isOk(), "injectMouseMove with out-of-bound coords must clamp safely without crashing");
}

// 14. Cancellation during a multi-event operation
static void testCancellationDuringMultiEventOperation() {
    WindowsRemoteInput input;
    input.cancel();

    auto moveRes = input.injectMouseMove(100, 100);
    KMS_TEST_CHECK(!moveRes.isOk(), "Operation after cancel must fail");
    KMS_TEST_CHECK(moveRes.error().find("cancelled") != std::string::npos, "Error must state operation was cancelled");

    auto textRes = input.injectText("Testing Cancellation");
    KMS_TEST_CHECK(!textRes.isOk(), "injectText after cancel must fail");
}

// 15. Authorization denied (Server-side API validation)
// Phase 2 (KMS-D-006): missing/invalid credentials are 401 Unauthorized;
// 403 is reserved for authenticated-but-insufficient roles.
static void testAuthorizationDenied() {
    HttpRouter router;
    kms::server::api::ApiController::registerRoutes(router);

    // Scenario A: Unauthenticated request to /api/v1/devices/:id/input
    HttpRequest unauthReq;
    unauthReq.method = HttpMethod::Post;
    unauthReq.path = "/api/v1/devices/dev-001/input";
    auto unauthResp = router.route(unauthReq);
    KMS_TEST_CHECK(unauthResp.statusCode == 401, "Unauthenticated input request must be rejected with 401 Unauthorized");

    // Scenario B: Invalid bearer token attempting remote input takeover
    HttpRequest invalidTokenReq;
    invalidTokenReq.method = HttpMethod::Post;
    invalidTokenReq.path = "/api/v1/devices/dev-001/input";
    invalidTokenReq.headers["Authorization"] = "Bearer invalid-or-unauthorized-token-12345";
    auto invalidResp = router.route(invalidTokenReq);
    KMS_TEST_CHECK(invalidResp.statusCode == 401, "Invalid bearer token must be rejected with 401 Unauthorized");

    // Scenario C: Unauthenticated clipboard setting
    HttpRequest unauthClipReq;
    unauthClipReq.method = HttpMethod::Post;
    unauthClipReq.path = "/api/v1/devices/dev-001/clipboard";
    auto unauthClipResp = router.route(unauthClipReq);
    KMS_TEST_CHECK(unauthClipResp.statusCode == 401, "Unauthenticated clipboard request must be rejected with 401 Unauthorized");

    // Scenario D: Invalid token on clipboard setting
    HttpRequest invalidClipReq;
    invalidClipReq.method = HttpMethod::Post;
    invalidClipReq.path = "/api/v1/devices/dev-001/clipboard";
    invalidClipReq.headers["Authorization"] = "Bearer invalid-token-999";
    auto invalidClipResp = router.route(invalidClipReq);
    KMS_TEST_CHECK(invalidClipResp.statusCode == 401, "Invalid bearer token on clipboard route must be rejected with 401 Unauthorized");
}

// 16. Duplicate-request behavior and retry safety (held input reset)
static void testDuplicateRequestBehaviorAndRetrySafety() {
    WindowsRemoteInput input;
    RemoteInputTestHooks hooks;
    std::atomic<int> keyUpCount{0};
    std::atomic<int> mouseUpCount{0};

    hooks.openInputDesktopHook = [](uint32_t, int, uint32_t) -> void* {
        return reinterpret_cast<void*>(0x1234);
    };
    hooks.closeDesktopHook = [](void*) -> int { return 1; };

    hooks.sendInputHook = [&keyUpCount, &mouseUpCount](uint32_t count, void* pInputs, int) -> uint32_t {
        auto* in = static_cast<INPUT*>(pInputs);
        for (uint32_t i = 0; i < count; ++i) {
            if (in[i].type == INPUT_KEYBOARD && (in[i].ki.dwFlags & KEYEVENTF_KEYUP)) {
                keyUpCount++;
            }
            if (in[i].type == INPUT_MOUSE && (in[i].mi.dwFlags & MOUSEEVENTF_LEFTUP)) {
                mouseUpCount++;
            }
        }
        return count;
    };

    input.setTestHooks(&hooks);

    // Dispatch key-down and mouse-down
    (void)input.injectKey(VK_CONTROL, KeyState::Down);
    (void)input.injectMouseButton(MouseButton::Left, KeyState::Down, 100, 100);

    // Calling resetInputState must clean up all held inputs
    auto resetRes = input.resetInputState();
    KMS_TEST_CHECK(resetRes.isOk(), "resetInputState should succeed");
    KMS_TEST_CHECK(keyUpCount.load() >= 1, "Held VK_CONTROL must be released via KEYEVENTF_KEYUP");
    KMS_TEST_CHECK(mouseUpCount.load() >= 1, "Held MouseButton::Left must be released via MOUSEEVENTF_LEFTUP");
}

// =========================================================================
// TEXT INJECTION TESTS (17 - 22)
// =========================================================================

// 17. ASCII text injection
static void testAsciiTextInjection() {
    WindowsRemoteInput input;
    SimulatedRemoteInput sim;
    RemoteInputTestHooks hooks;
    if (!hasRealInputDesktopAccess()) {
        sim.bindHooks(hooks);
        input.setTestHooks(&hooks);
    }

    auto res = input.injectText("The quick brown fox jumps over the lazy dog 1234567890!");
    KMS_TEST_CHECK(res.isOk(), "injectText with standard ASCII string should succeed");
}

// 18. Unicode text, including supplementary characters
static void testUnicodeTextIncludingSupplementaryCharacters() {
    WindowsRemoteInput input;
    RemoteInputTestHooks hooks;
    std::atomic<int> surrogateEventsSent{0};

    hooks.openInputDesktopHook = [](uint32_t, int, uint32_t) -> void* {
        return reinterpret_cast<void*>(0x1234);
    };
    hooks.closeDesktopHook = [](void*) -> int { return 1; };

    hooks.sendInputHook = [&surrogateEventsSent](uint32_t count, void* pInputs, int) -> uint32_t {
        auto* in = static_cast<INPUT*>(pInputs);
        for (uint32_t i = 0; i < count; ++i) {
            if (in[i].type == INPUT_KEYBOARD && (in[i].ki.dwFlags & KEYEVENTF_UNICODE)) {
                wchar_t ch = in[i].ki.wScan;
                if ((ch >= 0xD800 && ch <= 0xDBFF) || (ch >= 0xDC00 && ch <= 0xDFFF)) {
                    surrogateEventsSent++;
                }
            }
        }
        return count;
    };

    input.setTestHooks(&hooks);

    // Text containing BMP Unicode (Tamil / Symbols) and Supplementary plane characters (Emoji)
    std::string unicodeText = "Karunya கலைஞர் 🎓 💻";
    auto res = input.injectText(unicodeText);
    KMS_TEST_CHECK(res.isOk(), "injectText with supplementary characters should succeed");
    KMS_TEST_CHECK(surrogateEventsSent.load() >= 8, "Surrogate pairs for 2 emojis (4 events each) must be properly dispatched");
}

// 19. Empty and oversized strings
static void testEmptyAndOversizedStrings() {
    WindowsRemoteInput input;
    auto emptyRes = input.injectText("");
    KMS_TEST_CHECK(emptyRes.isOk(), "injectText with empty string should immediately succeed");

    std::string oversized(WindowsRemoteInput::MAX_TEXT_INJECTION_BYTES + 50, 'Z');
    auto overRes = input.injectText(oversized);
    KMS_TEST_CHECK(!overRes.isOk(), "injectText with oversized string (> 4096 bytes) must be rejected");
    KMS_TEST_CHECK(overRes.error().find("exceeds maximum limit") != std::string::npos, "Error must describe text size limit violation");
}

// 20. Malformed input (Invalid encodings)
static void testMalformedInput() {
    WindowsRemoteInput input;

    // Invalid UTF-8 byte sequence
    std::string invalidUtf8 = "\xC3\x28"; // Invalid 2-byte sequence
    auto res1 = input.injectText(invalidUtf8);
    KMS_TEST_CHECK(!res1.isOk(), "injectText with invalid UTF-8 sequence must be rejected");
    KMS_TEST_CHECK(res1.error().find("Invalid UTF-8 encoding") != std::string::npos, "Error must indicate invalid UTF-8");

    std::string invalidBytes = "\xFF\xFE\xFD";
    auto res2 = input.injectText(invalidBytes);
    KMS_TEST_CHECK(!res2.isOk(), "injectText with malformed bytes must be rejected");
}

// 21. Partial completion reporting
static void testPartialCompletionReporting() {
    WindowsRemoteInput input;
    RemoteInputTestHooks hooks;
    int eventBatches = 0;

    hooks.openInputDesktopHook = [](uint32_t, int, uint32_t) -> void* {
        return reinterpret_cast<void*>(0x1234);
    };
    hooks.closeDesktopHook = [](void*) -> int { return 1; };

    hooks.sendInputHook = [&eventBatches](uint32_t count, void*, int) -> uint32_t {
        eventBatches++;
        if (eventBatches >= 3) {
            SetLastError(ERROR_ACCESS_DENIED);
            return 0; // Fail on 3rd character
        }
        return count;
    };

    input.setTestHooks(&hooks);
    auto res = input.injectText("ABCDE");
    KMS_TEST_CHECK(!res.isOk(), "injectText must fail when SendInput encounters mid-stream failure");
    KMS_TEST_CHECK(res.error().find("Partial text injection") != std::string::npos, "Error must identify partial text injection");
    KMS_TEST_CHECK(res.error().find("injected 2 of 5") != std::string::npos, "Error must report exact partial completion count");
}

// 22. Shutdown during input
static void testShutdownDuringInput() {
    WindowsRemoteInput input;
    RemoteInputTestHooks hooks;
    int eventCount = 0;

    hooks.openInputDesktopHook = [](uint32_t, int, uint32_t) -> void* {
        return reinterpret_cast<void*>(0x1234);
    };
    hooks.closeDesktopHook = [](void*) -> int { return 1; };

    hooks.sendInputHook = [&input, &eventCount](uint32_t count, void*, int) -> uint32_t {
        eventCount++;
        if (eventCount >= 2) {
            input.cancel(); // Trigger cancellation while injection is active
        }
        return count;
    };

    input.setTestHooks(&hooks);
    auto res = input.injectText("ShutdownTestPayload");
    KMS_TEST_CHECK(!res.isOk(), "injectText must report cancellation when interrupted mid-operation");
    KMS_TEST_CHECK(res.error().find("cancelled during operation") != std::string::npos, "Error must report operation cancellation");
}

// =========================================================================
// RUN ALL 22 WINDOWS REMOTE INPUT & CLIPBOARD TESTS
// =========================================================================

void runWindowsRemoteInputClipboardTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "STARTING KMS PHASE 3 REMOTE INPUT & CLIPBOARD REGRESSION SUITE (22 TESTS)" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    // Clipboard Tests (1 - 8)
    runWithTimeout("testSuccessfulUnicodeClipboardWrite", testSuccessfulUnicodeClipboardWrite);
    runWithTimeout("testEmptyClipboardText", testEmptyClipboardText);
    runWithTimeout("testClipboardTemporarilyUnavailable", testClipboardTemporarilyUnavailable);
    runWithTimeout("testClipboardAccessDenied", testClipboardAccessDenied);
    runWithTimeout("testAllocationOrClipboardApiFailure", testAllocationOrClipboardApiFailure);
    runWithTimeout("testOversizedPayloadRejection", testOversizedPayloadRejection);
    runWithTimeout("testCleanupAfterPartialFailure", testCleanupAfterPartialFailure);
    runWithTimeout("testStopDuringClipboardProcessing", testStopDuringClipboardProcessing);

    // Remote Input Tests (9 - 16)
    runWithTimeout("testSuccessfulInsertionOfSupportedInputEvents", testSuccessfulInsertionOfSupportedInputEvents);
    runWithTimeout("testZeroEventsInserted", testZeroEventsInserted);
    runWithTimeout("testPartialEventInsertion", testPartialEventInsertion);
    runWithTimeout("testTargetDesktopUnavailable", testTargetDesktopUnavailable);
    runWithTimeout("testInvalidInputRequest", testInvalidInputRequest);
    runWithTimeout("testCancellationDuringMultiEventOperation", testCancellationDuringMultiEventOperation);
    runWithTimeout("testAuthorizationDenied", testAuthorizationDenied);
    runWithTimeout("testDuplicateRequestBehaviorAndRetrySafety", testDuplicateRequestBehaviorAndRetrySafety);

    // Text Injection Tests (17 - 22)
    runWithTimeout("testAsciiTextInjection", testAsciiTextInjection);
    runWithTimeout("testUnicodeTextIncludingSupplementaryCharacters", testUnicodeTextIncludingSupplementaryCharacters);
    runWithTimeout("testEmptyAndOversizedStrings", testEmptyAndOversizedStrings);
    runWithTimeout("testMalformedInput", testMalformedInput);
    runWithTimeout("testPartialCompletionReporting", testPartialCompletionReporting);
    runWithTimeout("testShutdownDuringInput", testShutdownDuringInput);

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 22 WINDOWS PHASE 3 REMOTE INPUT & CLIPBOARD TESTS PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests

#endif // _WIN32
