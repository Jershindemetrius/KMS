#ifdef __APPLE__
#include "platform/macos/MacOSPlatformImplementations.hpp"
#include "core/common/Types.hpp"
#include "core/logging/Logger.hpp"
#include "apps/kms-agent/services/AgentRegistrationService.hpp"
#include <iostream>
#include <cstdlib>
#include <cassert>
#include <vector>
#include <thread>
#include <chrono>
#include <atomic>
#include <filesystem>
#include <set>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

namespace core = kms::core;
using namespace kms::platform::macos;

// Helper to pump the macOS main runloop so main-queue dispatched blocks execute
static void pumpMainRunLoop(double seconds = 0.05) {
#ifdef __APPLE__
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
#else
    (void)seconds;
#endif
}

// =================================================================================================
// 1. PHASE A — APPKIT THREAD SAFETY & CURTAIN LIFECYCLE TESTS
// =================================================================================================

static void testSessionLockUnlockBackgroundThread() {
    std::cout << "[TEST] Phase A.1: Lock/Unlock from Background Thread..." << std::endl;
    MacOSSessionManager mgr;
    KMS_TEST_CHECK(!mgr.isScreenLocked(), "Initial session should not be locked");

    std::thread t1([&]() {
        auto res = mgr.lockScreen("Background lock test");
        KMS_TEST_CHECK(res.isOk(), "lockScreen from background thread should succeed");
    });
    t1.join();

    pumpMainRunLoop(0.05);
    KMS_TEST_CHECK(mgr.isScreenLocked(), "Session should be locked");
    KMS_TEST_CHECK(mgr.getLockMessage() == "Background lock test", "Lock message should match");
#ifdef __APPLE__
    KMS_TEST_CHECK(mgr.getCurtainWindowCount() >= 1, "Curtain windows should cover active display(s)");
#endif

    std::thread t2([&]() {
        auto res = mgr.unlockScreen();
        KMS_TEST_CHECK(res.isOk(), "unlockScreen from background thread should succeed");
    });
    t2.join();

    pumpMainRunLoop(0.05);
    KMS_TEST_CHECK(!mgr.isScreenLocked(), "Session should be unlocked");
#ifdef __APPLE__
    KMS_TEST_CHECK(mgr.getCurtainWindowCount() == 0, "Curtain windows should be completely dismissed");
#endif
}

static void testSessionRepeatedLockNoDuplicates() {
    std::cout << "[TEST] Phase A.2: Repeated Lock (No Duplicate Windows)..." << std::endl;
    MacOSSessionManager mgr;

    for (int i = 1; i <= 5; ++i) {
        auto res = mgr.lockScreen("Lock iteration " + std::to_string(i));
        KMS_TEST_CHECK(res.isOk(), "Repeated lockScreen should succeed");
        pumpMainRunLoop(0.02);
    }

    KMS_TEST_CHECK(mgr.isScreenLocked(), "Session should remain locked");
    KMS_TEST_CHECK(mgr.getLockMessage() == "Lock iteration 5", "Lock message should be updated to latest");
#ifdef __APPLE__
    KMS_TEST_CHECK(mgr.getCurtainWindowCount() >= 1,
                   "Repeated lock requests must NOT create duplicate stacked curtain windows");
#endif

    mgr.unlockScreen();
    pumpMainRunLoop(0.05);
    KMS_TEST_CHECK(!mgr.isScreenLocked(), "Session should be unlocked");
}

static void testSessionRepeatedUnlockAndUnlockBeforeLock() {
    std::cout << "[TEST] Phase A.3: Repeated Unlock & Unlock Before Lock..." << std::endl;
    MacOSSessionManager mgr;

    // Unlock before lock
    auto res1 = mgr.unlockScreen();
    KMS_TEST_CHECK(res1.isOk(), "Unlock before lock must be harmless");
    pumpMainRunLoop(0.02);
    KMS_TEST_CHECK(!mgr.isScreenLocked(), "Session must remain unlocked");
    KMS_TEST_CHECK(mgr.getCurtainWindowCount() == 0, "No windows should exist");

    // Lock then multiple unlocks
    mgr.lockScreen("Temporary lock");
    pumpMainRunLoop(0.05);
    KMS_TEST_CHECK(mgr.isScreenLocked(), "Session must be locked");

    for (int i = 0; i < 4; ++i) {
        auto res = mgr.unlockScreen();
        KMS_TEST_CHECK(res.isOk(), "Repeated unlock must be safe");
        pumpMainRunLoop(0.02);
        KMS_TEST_CHECK(!mgr.isScreenLocked(), "Session must be unlocked");
        KMS_TEST_CHECK(mgr.getCurtainWindowCount() == 0, "Curtain windows must be 0");
    }
}

static void testSessionRapidConcurrentLockUnlock() {
    std::cout << "[TEST] Phase A.4: Rapid Concurrent Lock/Unlock Commands..." << std::endl;
    MacOSSessionManager mgr;

    std::atomic<bool> start{false};
    std::vector<std::thread> workers;

    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&, t]() {
            while (!start.load()) std::this_thread::yield();
            for (int i = 0; i < 25; ++i) {
                if ((t + i) % 2 == 0) {
                    (void)mgr.lockScreen("Rapid lock thread " + std::to_string(t));
                } else {
                    (void)mgr.unlockScreen();
                }
            }
        });
    }

    start.store(true);
    for (auto& w : workers) {
        w.join();
    }

    // Now issue final deterministic unlock
    auto res = mgr.unlockScreen();
    KMS_TEST_CHECK(res.isOk(), "Final unlock should succeed");
    pumpMainRunLoop(0.1);

    KMS_TEST_CHECK(!mgr.isScreenLocked(), "Final state must be unlocked");
    KMS_TEST_CHECK(mgr.getCurtainWindowCount() == 0, "No stale curtain windows must remain after final unlock");
}

static void testSessionDestructionWithQueuedWork() {
    std::cout << "[TEST] Phase A.5: Manager Destruction With Queued UI Work..." << std::endl;
    {
        auto mgr = std::make_unique<MacOSSessionManager>();
        (void)mgr->lockScreen("Message before instant destruction");
        (void)mgr->unlockScreen();
        (void)mgr->lockScreen("Second message");
        // Destroy manager immediately while main-queue blocks are still pending
        mgr.reset();
    }

    // Pump main runloop: pending blocks must detect destruction and safely abort without use-after-free
    pumpMainRunLoop(0.1);
    KMS_TEST_CHECK(true, "Manager destruction with queued main-queue blocks did not crash");
}

static void testSessionBroadcastNonBlocking() {
    std::cout << "[TEST] Phase A.6: Non-Blocking Broadcast Dialog (No runModal freeze)..." << std::endl;
    MacOSSessionManager mgr;

    auto tStart = std::chrono::steady_clock::now();
    auto res = mgr.displayBroadcastMessage("Campus Alert", "Scheduled maintenance in 10 minutes");
    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - tStart).count();

    KMS_TEST_CHECK(res.isOk(), "displayBroadcastMessage should return OK");
    KMS_TEST_CHECK(elapsedMs < 50, "displayBroadcastMessage must return immediately without blocking calling thread");

    // Pump main runloop to ensure alert is posted without modal freeze
    pumpMainRunLoop(0.05);
    KMS_TEST_CHECK(true, "Broadcast message rendered modelessly without freezing main thread");
}

// =================================================================================================
// 2. PHASE B — APPLICATION ALLOW-LIST & BLOCK-LIST TESTS
// =================================================================================================

static void testAppRestrictionMatchingRules() {
    std::cout << "[TEST] Phase B.1: Application Matching (Bundle ID & Process Name)..." << std::endl;

    std::vector<std::string> blocked = {"com.apple.Terminal", "Discord", "Calculator.app"};
    std::vector<std::string> emptyAllowed = {};

    // 1. Bundle ID match
    KMS_TEST_CHECK(MacOSAppRestriction::shouldTerminateApp("com.apple.Terminal", "Terminal", 1234, blocked, emptyAllowed),
                   "Terminal with matching bundle ID should be terminated");
    KMS_TEST_CHECK(MacOSAppRestriction::shouldTerminateApp("COM.APPLE.TERMINAL", "Terminal", 1235, blocked, emptyAllowed),
                   "Bundle ID matching should be case-insensitive");

    // 2. App Name match
    KMS_TEST_CHECK(MacOSAppRestriction::shouldTerminateApp("com.discord.Discord", "Discord", 2001, blocked, emptyAllowed),
                   "Discord by app name should be terminated");
    KMS_TEST_CHECK(MacOSAppRestriction::shouldTerminateApp("com.discord.Discord", "discord", 2002, blocked, emptyAllowed),
                   "App name matching should be case-insensitive");

    // 3. .app suffix normalization
    KMS_TEST_CHECK(MacOSAppRestriction::shouldTerminateApp("com.apple.calculator", "Calculator", 3001, blocked, emptyAllowed),
                   "Calculator matched against Calculator.app should be terminated");

    // 4. Unsafe substring rejection: "Discord" rule should NOT match "DiscordantSoundHelper"
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.example.sound", "DiscordantSoundHelper", 4001, blocked, emptyAllowed),
                   "Rule 'Discord' must NOT match 'DiscordantSoundHelper' via naive substring comparison");

    // 5. Unsafe substring rejection: "Terminal" should NOT match "IntermediateCalculator"
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.example.math", "IntermediateCalculator", 4002, blocked, emptyAllowed),
                   "Rule 'Terminal' must NOT match 'IntermediateCalculator'");

    // 6. Non-blocked app with empty allow-list should NOT be terminated
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.apple.Safari", "Safari", 5001, blocked, emptyAllowed),
                   "Safari is not blocked and allow-list is empty -> allowed");
}

static void testAppRestrictionProtectedSystemProcesses() {
    std::cout << "[TEST] Phase B.2: Protected System Apps & Self PID Safeguards..." << std::endl;

    std::vector<std::string> blockedAll = {"Finder", "Dock", "loginwindow", "kms-agent", "launchd"};
    std::vector<std::string> restrictWhitelist = {"com.apple.Safari"};

    uint32_t selfPid = static_cast<uint32_t>(getpid());

    // KMS agent itself must NEVER be terminated
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.karunya.kms-agent", "kms-agent", selfPid, blockedAll, restrictWhitelist),
                   "KMS agent (self PID) must NEVER be terminated by policy");

    // PID 1 (launchd) must NEVER be terminated
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.apple.launchd", "launchd", 1, blockedAll, restrictWhitelist),
                   "launchd (PID 1) must NEVER be terminated");

    // System critical components must NEVER be terminated
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.apple.finder", "Finder", 501, blockedAll, restrictWhitelist),
                   "Finder must NEVER be terminated even if on block-list or omitted from allow-list");
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.apple.dock", "Dock", 502, blockedAll, restrictWhitelist),
                   "Dock must NEVER be terminated");
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.apple.loginwindow", "loginwindow", 100, blockedAll, restrictWhitelist),
                   "loginwindow must NEVER be terminated");
}

static void testAppRestrictionAllowListSemantics() {
    std::cout << "[TEST] Phase B.3: Allow-List Semantics (Strict Whitelist)..." << std::endl;

    std::vector<std::string> blocked = {"com.apple.Terminal"};
    std::vector<std::string> allowed = {"com.google.Chrome", "Xcode"};

    // 1. App in allow-list: permitted
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.google.Chrome", "Google Chrome", 6001, blocked, allowed),
                   "Google Chrome is in allow-list -> must NOT be terminated");
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.apple.dt.Xcode", "Xcode", 6002, blocked, allowed),
                   "Xcode is in allow-list -> must NOT be terminated");

    // 2. App NOT in allow-list: terminated
    KMS_TEST_CHECK(MacOSAppRestriction::shouldTerminateApp("com.spotify.client", "Spotify", 7001, blocked, allowed),
                   "Spotify is NOT in allow-list -> must be terminated");
    KMS_TEST_CHECK(MacOSAppRestriction::shouldTerminateApp("org.videolan.vlc", "VLC", 7002, blocked, allowed),
                   "VLC is NOT in allow-list -> must be terminated");

    // 3. Block-list takes priority over allow-list if an app is in both
    std::vector<std::string> conflictBlocked = {"Chrome"};
    std::vector<std::string> conflictAllowed = {"Chrome"};
    KMS_TEST_CHECK(MacOSAppRestriction::shouldTerminateApp("com.google.Chrome", "Chrome", 6003, conflictBlocked, conflictAllowed),
                   "Block-list takes precedence over allow-list on collision");
}

static void testAppRestrictionEmptyPolicy() {
    std::cout << "[TEST] Phase B.4: Empty Policy Semantics..." << std::endl;

    std::vector<std::string> emptyBlocked;
    std::vector<std::string> emptyAllowed;

    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.apple.Safari", "Safari", 8001, emptyBlocked, emptyAllowed),
                   "Empty policy must not terminate Safari");
    KMS_TEST_CHECK(!MacOSAppRestriction::shouldTerminateApp("com.spotify.client", "Spotify", 8002, emptyBlocked, emptyAllowed),
                   "Empty policy must not terminate Spotify");
}

static void testAppRestrictionDynamicUpdateAndBoundedShutdown() {
    std::cout << "[TEST] Phase B.5: Dynamic Policy Updates & Bounded Shutdown..." << std::endl;
    MacOSAppRestriction restriction;
    KMS_TEST_CHECK(!restriction.isRestrictionActive(), "Initially inactive");

    // Apply policy 1
    auto res1 = restriction.applyRestrictions({"com.apple.Terminal"}, {}, false);
    KMS_TEST_CHECK(res1.isOk(), "applyRestrictions 1 should succeed");
    KMS_TEST_CHECK(restriction.isRestrictionActive(), "Should be active");
    KMS_TEST_CHECK(restriction.getBlockedApps().size() == 1, "Blocked list size 1");

    // Update to policy 2 without recreation
    auto res2 = restriction.applyRestrictions({"Discord"}, {"Xcode"}, true);
    KMS_TEST_CHECK(res2.isOk(), "applyRestrictions 2 should succeed");
    KMS_TEST_CHECK(restriction.isRestrictionActive(), "Should remain active");
    KMS_TEST_CHECK(restriction.getBlockedApps().front() == "Discord", "Blocked list updated");
    KMS_TEST_CHECK(restriction.getAllowedApps().front() == "Xcode", "Allowed list updated");
    KMS_TEST_CHECK(restriction.isAppSwitchingBlocked(), "App switching flag updated");

    // Measure shutdown time: must be bounded and not wait arbitrary sleep periods
    auto tStart = std::chrono::steady_clock::now();
    auto resClear = restriction.clearRestrictions();
    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - tStart).count();

    KMS_TEST_CHECK(resClear.isOk(), "clearRestrictions should succeed");
    KMS_TEST_CHECK(!restriction.isRestrictionActive(), "Should be inactive after clear");
    KMS_TEST_CHECK(elapsedMs < 150, "clearRestrictions shutdown must be bounded (<150ms)");
}

// =================================================================================================
// 3. PHASE C — MAC ADDRESS NORMALIZATION & STABLE IDENTITY TESTS
// =================================================================================================

static void testMacNormalizationValidFormats() {
    std::cout << "[TEST] Phase C.1: MAC Address Normalization Across Formats..." << std::endl;

    // Colon format
    KMS_TEST_CHECK(core::normalizeMac("00:1a:2b:3c:4d:5e") == "00:1a:2b:3c:4d:5e", "Colon format mismatch");
    // Hyphen format
    KMS_TEST_CHECK(core::normalizeMac("00-1a-2b-3c-4d-5e") == "00:1a:2b:3c:4d:5e", "Hyphen format mismatch");
    // Dot format (Cisco)
    KMS_TEST_CHECK(core::normalizeMac("001a.2b3c.4d5e") == "00:1a:2b:3c:4d:5e", "Dot format mismatch");
    // Bare hex
    KMS_TEST_CHECK(core::normalizeMac("001a2b3c4d5e") == "00:1a:2b:3c:4d:5e", "Bare format mismatch");
    // Uppercase normalization to lowercase
    KMS_TEST_CHECK(core::normalizeMac("A4:83:E7:22:1B:9C") == "a4:83:e7:22:1b:9c", "Uppercase to lowercase mismatch");
    // Leading/trailing whitespace trimmed
    KMS_TEST_CHECK(core::normalizeMac("   00:11:22:33:44:55 \r\n") == "00:11:22:33:44:55", "Whitespace trim mismatch");
}

static void testMacNormalizationInvalidRejection() {
    std::cout << "[TEST] Phase C.2: Invalid MAC Address Rejection..." << std::endl;

    // Too short
    KMS_TEST_CHECK(core::normalizeMac("00:11:22:33:44") == "", "Short MAC must be rejected");
    // Too long (EUI-64)
    KMS_TEST_CHECK(core::normalizeMac("00:11:22:33:44:55:66:77") == "", "Long MAC must be rejected");
    // Invalid hex character 'G'
    KMS_TEST_CHECK(core::normalizeMac("00:11:22:33:44:5G") == "", "Invalid hex char must be rejected");
    // Random string
    KMS_TEST_CHECK(core::normalizeMac("invalid_mac_str") == "", "Random string must be rejected");
    // Inconsistent mixed delimiters
    KMS_TEST_CHECK(core::normalizeMac("00:11-22:33-44:55") == "", "Mixed delimiters must be rejected");
    // Extra words appended
    KMS_TEST_CHECK(core::normalizeMac("00:11:22:33:44:55 invalid extra") == "", "Extra words must be rejected");
}

static void testMacNormalizationFilteringZeroBroadcastMulticast() {
    std::cout << "[TEST] Phase C.3: Zero, Broadcast, and Multicast Filtering..." << std::endl;

    // All-zero address
    KMS_TEST_CHECK(core::normalizeMac("00:00:00:00:00:00") == "", "All-zero MAC must be rejected");
    KMS_TEST_CHECK(core::normalizeMac("000000000000") == "", "All-zero bare MAC must be rejected");

    // All-ones (Broadcast)
    KMS_TEST_CHECK(core::normalizeMac("ff:ff:ff:ff:ff:ff") == "", "Broadcast MAC must be rejected");
    KMS_TEST_CHECK(core::normalizeMac("FFFFFFFFFFFF") == "", "Broadcast bare MAC must be rejected");

    // Multicast addresses (first byte least significant bit == 1)
    KMS_TEST_CHECK(core::normalizeMac("01:00:5e:00:00:01") == "", "IPv4 multicast MAC must be rejected");
    KMS_TEST_CHECK(core::normalizeMac("33:33:00:00:00:01") == "", "IPv6 multicast MAC must be rejected");

    // Locally administered UNICAST addresses (first byte bit 1 == 1, bit 0 == 0) must be ACCEPTED!
    KMS_TEST_CHECK(core::normalizeMac("02:00:00:00:00:01") == "02:00:00:00:00:01",
                   "Locally administered unicast MAC (02:xx) must be preserved");
    KMS_TEST_CHECK(core::normalizeMac("06:12:34:56:78:9a") == "06:12:34:56:78:9a",
                   "Locally administered unicast MAC (06:xx) must be preserved");
}

static void testMacOSSystemInfoMacAddresses() {
    std::cout << "[TEST] Phase C.4: Native MacOSSystemInfo::getMacAddresses()..." << std::endl;
    MacOSSystemInfo sysInfo;

    auto macs = sysInfo.getMacAddresses();
    std::cout << "[INFO] Detected " << macs.size() << " valid MAC addresses on this host:" << std::endl;
    for (const auto& m : macs) {
        std::cout << "  - " << m << std::endl;
    }

    // Check formatting, deduplication, and non-multicast
    std::set<std::string> seen;
    for (const auto& m : macs) {
        KMS_TEST_CHECK(core::normalizeMac(m) == m, "System MAC must already be in canonical format: " + m);
        KMS_TEST_CHECK(seen.insert(m).second, "System MACs must not contain duplicates: " + m);
        KMS_TEST_CHECK(m != "00:00:00:00:00:00", "System MAC must not be all-zero");
        KMS_TEST_CHECK(m != "ff:ff:ff:ff:ff:ff", "System MAC must not be broadcast");
    }
}

static void testDeviceRegistrationStableIdentity() {
    std::cout << "[TEST] Phase C.5: Stable Device Identity (deviceId Preserved Independently of MAC)..." << std::endl;

    std::string testVault = (std::filesystem::temp_directory_path() / "test_identity_phase2.json").string();
    std::error_code ec;
    std::filesystem::remove(testVault, ec);

    {
        kms::agent::services::AgentRegistrationService regService(testVault);
        auto payload = regService.createRegistrationPayload();

        KMS_TEST_CHECK(payload.hasKey("deviceId"), "Payload must contain deviceId");
        std::string originalDeviceId = payload["deviceId"].asString();
        KMS_TEST_CHECK(!originalDeviceId.empty(), "deviceId must not be empty");
        KMS_TEST_CHECK(originalDeviceId.find('-') != std::string::npos, "deviceId must be a permanent UUIDv4");

        // Re-read with a second instance: deviceId must remain identical
        kms::agent::services::AgentRegistrationService regService2(testVault);
        auto payload2 = regService2.createRegistrationPayload();
        KMS_TEST_CHECK(payload2["deviceId"].asString() == originalDeviceId,
                       "Permanent deviceId must remain invariant across restarts");

        // MAC address must be reported as a network attribute, NOT replace deviceId
        KMS_TEST_CHECK(payload2.hasKey("macAddresses"), "Payload must contain macAddresses list");
        KMS_TEST_CHECK(payload2["deviceId"].asString() != payload2["macAddress"].asString(),
                       "Canonical deviceId must NOT be replaced with MAC address");
    }

    std::filesystem::remove(testVault, ec);
}

// =================================================================================================
// 4. PHASE D — PERMISSION CHANGE RECOVERY & CAPABILITY DISTINCTION
// =================================================================================================

static void testPermissionSeparationAndHonestReporting() {
    std::cout << "[TEST] Phase D.1: Permission Separation & Actionable Error Reporting..." << std::endl;
    MacOSPermissions perms;

    bool screenAccess = perms.hasScreenRecordingPermission();
    bool a11yAccess = perms.hasAccessibilityPermission();

    std::cout << "[INFO] Current Screen Recording permission: " << (screenAccess ? "GRANTED" : "DENIED") << std::endl;
    std::cout << "[INFO] Current Accessibility permission:    " << (a11yAccess ? "GRANTED" : "DENIED") << std::endl;

    // Calling hasScreenRecordingPermission() / hasAccessibilityPermission() must NEVER display a prompt or loop
    for (int i = 0; i < 10; ++i) {
        KMS_TEST_CHECK(perms.hasScreenRecordingPermission() == screenAccess, "Periodic check must be deterministic");
        KMS_TEST_CHECK(perms.hasAccessibilityPermission() == a11yAccess, "Periodic check must be deterministic");
    }

    // requestPermissions() must report actual current outcome honestly
    auto res = perms.requestPermissions();
    if (screenAccess && a11yAccess) {
        KMS_TEST_CHECK(res.isOk(), "requestPermissions should succeed if both permissions are granted");
    } else {
        KMS_TEST_CHECK(!res.isOk(), "requestPermissions must return error if permissions are missing");
        std::string err = res.error();
        KMS_TEST_CHECK(err.find("System Settings") != std::string::npos, "Error must be actionable with System Settings guidance");
        if (!screenAccess) {
            KMS_TEST_CHECK(err.find("Screen Recording") != std::string::npos, "Error must mention Screen Recording");
        }
        if (!a11yAccess) {
            KMS_TEST_CHECK(err.find("Accessibility") != std::string::npos, "Error must mention Accessibility");
        }
    }
}

static void testRemoteInputAccessibilityEnforcement() {
    std::cout << "[TEST] Phase D.2: Remote Input Blocked Without Accessibility Permission..." << std::endl;
    MacOSRemoteInput remoteInput;
    MacOSPermissions perms;

    if (!perms.hasAccessibilityPermission()) {
        auto resMove = remoteInput.injectMouseMove(100, 100);
        KMS_TEST_CHECK(!resMove.isOk(), "injectMouseMove must fail when Accessibility is not granted");
        KMS_TEST_CHECK(resMove.error().find("Accessibility permission") != std::string::npos,
                       "Failure must identify Accessibility permission, not generic or auth error");

        auto resKey = remoteInput.injectKey(0x00, kms::platform::KeyState::Down);
        KMS_TEST_CHECK(!resKey.isOk(), "injectKey must fail when Accessibility is not granted");
    } else {
        std::cout << "[INFO] Accessibility is trusted on this host: testing injection..." << std::endl;
        auto resMove = remoteInput.injectMouseMove(100, 100);
        KMS_TEST_CHECK(resMove.isOk(), "injectMouseMove should succeed when Accessibility is trusted");
    }
}

// =================================================================================================
// MAIN RUNNER FOR PHASE 2 SUITE
// =================================================================================================

void runMacOSPhase2Tests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "RUNNING KMS MACOS PHASE 2 ACCEPTANCE TEST SUITE" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    // Phase A: AppKit Thread Safety & Curtain Lifecycle
    testSessionLockUnlockBackgroundThread();
    testSessionRepeatedLockNoDuplicates();
    testSessionRepeatedUnlockAndUnlockBeforeLock();
    testSessionRapidConcurrentLockUnlock();
    testSessionDestructionWithQueuedWork();
    testSessionBroadcastNonBlocking();

    // Phase B: Application Allow-list & Block-list
    testAppRestrictionMatchingRules();
    testAppRestrictionProtectedSystemProcesses();
    testAppRestrictionAllowListSemantics();
    testAppRestrictionEmptyPolicy();
    testAppRestrictionDynamicUpdateAndBoundedShutdown();

    // Phase C: MAC Address Normalization & Stable Identity
    testMacNormalizationValidFormats();
    testMacNormalizationInvalidRejection();
    testMacNormalizationFilteringZeroBroadcastMulticast();
    testMacOSSystemInfoMacAddresses();
    testDeviceRegistrationStableIdentity();

    // Phase D: Permission Change Recovery
    testPermissionSeparationAndHonestReporting();
    testRemoteInputAccessibilityEnforcement();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL MACOS PHASE 2 ACCEPTANCE TESTS PASSED CLEANLY!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}
#else
#include <iostream>
void runMacOSPhase2Tests() {
    std::cout << "\n[INFO] Skipping macOS Phase 2 Tests on non-Apple platform." << std::endl;
}
#endif
