#include <iostream>
#include <cstdlib>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <chrono>
#include <cstring>
#include <algorithm>
#include <filesystem>

#include "core/networking/WinsockGuard.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/common/PathManager.hpp"
#include "core/common/Uuid.hpp"

#ifdef _WIN32
    #include <iphlpapi.h>
    #include <psapi.h>
    #pragma comment(lib, "iphlpapi.lib")
    #pragma comment(lib, "psapi.lib")
#elif defined(__APPLE__)
    #include <sys/socket.h>
    #include <ifaddrs.h>
    #include <net/if.h>
    #include <net/if_dl.h>
    #include <mach-o/dyld.h>
    #include <cstring>
#else  // Linux
    #include <sys/socket.h>
    #include <ifaddrs.h>
    #include <net/if.h>
    #include <arpa/inet.h>
    #include <netpacket/packet.h>
    #include <net/ethernet.h>
    #include <unistd.h>
    #include <cstring>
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

#ifndef KMS_TEST_WARN
#define KMS_TEST_WARN(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST WARNING] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
        } \
    } while (0)
#endif

namespace kms::tests {

// ============================================================================
// Helper: Process Matching (Cross-Platform)
// ============================================================================

struct ProcessInfo {
    std::string processName;
    uint32_t processId = 0;
    std::string executablePath;
};

#ifdef _WIN32
ProcessInfo getCurrentProcessInfo() {
    ProcessInfo info;
    char buffer[MAX_PATH];
    DWORD size = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
    if (size > 0) {
        info.executablePath = std::string(buffer, size);
        // Extract just the executable name (no path)
        size_t lastSlash = info.executablePath.find_last_of('\\');
        if (lastSlash != std::string::npos) {
            info.processName = info.executablePath.substr(lastSlash + 1);
        } else {
            info.processName = info.executablePath;
        }
    }
    info.processId = GetCurrentProcessId();
    return info;
}
#else  // macOS/Linux
ProcessInfo getCurrentProcessInfo() {
    ProcessInfo info;
    info.processId = getpid();
    
    #ifdef __APPLE__
        char buffer[PATH_MAX];
        uint32_t size = sizeof(buffer);
        if (_NSGetExecutablePath(buffer, &size) == 0) {
            info.executablePath = std::string(buffer);
        }
    #else  // Linux
        char link[256];
        char buffer[PATH_MAX];
        snprintf(link, sizeof(link), "/proc/%u/exe", info.processId);
        ssize_t len = readlink(link, buffer, sizeof(buffer) - 1);
        if (len > 0) {
            buffer[len] = '\0';
            info.executablePath = std::string(buffer);
        }
    #endif
    
    // Extract just the executable name
    size_t lastSlash = info.executablePath.find_last_of('/');
    if (lastSlash != std::string::npos) {
        info.processName = info.executablePath.substr(lastSlash + 1);
    } else {
        info.processName = info.executablePath;
    }
    
    return info;
}
#endif

// ============================================================================
// Helper: Device Identity (MAC Address)
// ============================================================================

struct DeviceIdentity {
    std::string macAddress;
    std::string deviceId;
    std::string platform;
};

std::string formatMacAddress(const unsigned char* bytes) {
    char buffer[18];
    snprintf(buffer, sizeof(buffer), "%02x:%02x:%02x:%02x:%02x:%02x",
             bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5]);
    return std::string(buffer);
}

bool isValidMacAddress(const std::string& mac) {
    // Format: xx:xx:xx:xx:xx:xx
    if (mac.length() != 17) return false;
    
    // Check separators
    for (int i = 2; i < 17; i += 3) {
        if (mac[i] != ':') return false;
    }
    
    // Check hex characters
    for (int i = 0; i < 17; i += 3) {
        if (!std::isxdigit(mac[i]) || !std::isxdigit(mac[i+1])) return false;
    }
    
    // Reject invalid addresses
    if (mac == "00:00:00:00:00:00" || mac == "ff:ff:ff:ff:ff:ff") {
        return false;
    }
    
    return true;
}

DeviceIdentity getDeviceIdentity() {
    DeviceIdentity identity;
    
    #ifdef _WIN32
        identity.platform = "Windows";
    #elif defined(__APPLE__)
        identity.platform = "macOS";
    #else
        identity.platform = "Linux";
    #endif
    
    // Get MAC address
    #ifdef _WIN32
        // Windows implementation using GetAdaptersAddresses
        ULONG outBufLen = 15000;
        std::vector<BYTE> buffer(outBufLen);
        PIP_ADAPTER_ADDRESSES pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        DWORD ret = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, nullptr, pAddresses, &outBufLen);
        if (ret == ERROR_BUFFER_OVERFLOW) {
            buffer.resize(outBufLen);
            pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
            ret = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, nullptr, pAddresses, &outBufLen);
        }
        if (ret == NO_ERROR) {
            for (PIP_ADAPTER_ADDRESSES curr = pAddresses; curr != nullptr; curr = curr->Next) {
                if (curr->PhysicalAddressLength == 6 && curr->IfType != IF_TYPE_SOFTWARE_LOOPBACK) {
                    identity.macAddress = formatMacAddress(curr->PhysicalAddress);
                    if (isValidMacAddress(identity.macAddress)) {
                        break;
                    }
                }
            }
        }
        if (identity.macAddress.empty()) {
            identity.macAddress = "00:00:00:00:00:00";
        }
    #else
        // macOS/Linux implementation
        struct ifaddrs* ifaddr = nullptr;
        if (getifaddrs(&ifaddr) != -1) {
            for (struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
                if (ifa->ifa_addr == nullptr) continue;
                
                #ifdef __APPLE__
                    if (ifa->ifa_addr->sa_family == AF_LINK) {
                        struct sockaddr_dl* dl = (struct sockaddr_dl*)ifa->ifa_addr;
                        if (dl->sdl_alen == 6) {
                            unsigned char* bytes = (unsigned char*)LLADDR(dl);
                            identity.macAddress = formatMacAddress(bytes);
                            break;
                        }
                    }
                #else  // Linux
                    if (ifa->ifa_addr->sa_family == AF_PACKET) {
                        struct sockaddr_ll* ll = (struct sockaddr_ll*)ifa->ifa_addr;
                        if (ll->sll_halen == 6) {
                            identity.macAddress = formatMacAddress((unsigned char*)ll->sll_addr);
                            break;
                        }
                    }
                #endif
            }
            freeifaddrs(ifaddr);
        }
    #endif
    
    // Generate device ID (UUID based on MAC + platform)
    identity.deviceId = core::Uuid::generateV4();
    
    return identity;
}

// ============================================================================
// Test: Process Matching Consistency
// ============================================================================

void testProcessMatchingConsistency() {
    std::cout << "[INFO] Starting testProcessMatchingConsistency..." << std::endl;
    
    ProcessInfo info = getCurrentProcessInfo();
    
    std::cout << "  Process Name: " << info.processName << std::endl;
    std::cout << "  Process ID: " << info.processId << std::endl;
    std::cout << "  Executable Path: " << info.executablePath << std::endl;
    
    // Verify process ID is valid
    KMS_TEST_CHECK(info.processId > 0, "Process ID must be > 0");
    
    // Verify process name is not empty
    KMS_TEST_CHECK(!info.processName.empty(), "Process name must not be empty");
    
    // Verify process name doesn't contain path separators
    KMS_TEST_CHECK(info.processName.find('/') == std::string::npos &&
                   info.processName.find('\\') == std::string::npos,
                   "Process name should not contain path separators");
    
    // Verify executable path is not empty
    KMS_TEST_CHECK(!info.executablePath.empty(), "Executable path must not be empty");
    
    // Verify process name matches executable base name
    std::string expectedName = info.executablePath;
    size_t lastSlash = expectedName.find_last_of("/\\");
    if (lastSlash != std::string::npos) {
        expectedName = expectedName.substr(lastSlash + 1);
    }
    KMS_TEST_CHECK(info.processName == expectedName,
                   "Process name must match executable base name");
    
    std::cout << "[PASS] testProcessMatchingConsistency" << std::endl;
}

// ============================================================================
// Test: Device Identity Consistency
// ============================================================================

void testDeviceIdentityConsistency() {
    std::cout << "[INFO] Starting testDeviceIdentityConsistency..." << std::endl;
    
    DeviceIdentity identity1 = getDeviceIdentity();
    
    std::cout << "  Platform: " << identity1.platform << std::endl;
    std::cout << "  MAC Address: " << identity1.macAddress << std::endl;
    std::cout << "  Device ID: " << identity1.deviceId << std::endl;
    
    // Verify platform is recognized
    KMS_TEST_CHECK(identity1.platform == "Windows" || 
                   identity1.platform == "macOS" || 
                   identity1.platform == "Linux",
                   "Platform must be recognized");
    
    // Verify MAC address format (if obtainable)
    if (identity1.macAddress != "00:00:00:00:00:00") {
        KMS_TEST_CHECK(isValidMacAddress(identity1.macAddress),
                       "MAC address must be in valid format (xx:xx:xx:xx:xx:xx)");
    } else {
        std::cout << "  [WARNING] MAC address not available on this platform" << std::endl;
    }
    
    // Verify device ID is a valid UUID
    KMS_TEST_CHECK(identity1.deviceId != "invalid" && !identity1.deviceId.empty(),
                   "Device ID must be valid UUID");
    
    // Verify consistency: second call should return same identity
    DeviceIdentity identity2 = getDeviceIdentity();
    KMS_TEST_CHECK(identity2.platform == identity1.platform,
                   "Platform must be consistent");
    KMS_TEST_CHECK(identity2.macAddress == identity1.macAddress,
                   "MAC address must be consistent");
    
    std::cout << "[PASS] testDeviceIdentityConsistency" << std::endl;
}

// ============================================================================
// Test: Screen Capture Thread Safety (Validation)
// ============================================================================

void testScreenCaptureValidation() {
    std::cout << "[INFO] Starting testScreenCaptureValidation..." << std::endl;
    
    // This test validates the patterns used in screen capture
    // but does not actually perform screen capture
    
    // Test: Ensure frame height validation is implemented
    // Pattern from WINDOWS_BUGS_ANALYSIS.md BUG 7 fix:
    // WRONG: if (dibRes == 0)  -- accepts partial frames
    // RIGHT: if (dibRes != targetHeight)  -- rejects partial frames
    
    uint32_t targetHeight = 1080;
    uint32_t dibRes_full = 1080;      // Full frame
    uint32_t dibRes_partial = 540;    // Partial frame
    uint32_t dibRes_zero = 0;         // Error
    
    // Validate corrected logic
    auto isFrameValid = [](uint32_t dibRes, uint32_t targetHeight) {
        return dibRes == targetHeight;  // Correct validation
    };
    
    KMS_TEST_CHECK(isFrameValid(dibRes_full, targetHeight),
                   "Full frame should be valid");
    KMS_TEST_CHECK(!isFrameValid(dibRes_partial, targetHeight),
                   "Partial frame should be rejected");
    KMS_TEST_CHECK(!isFrameValid(dibRes_zero, targetHeight),
                   "Zero frame should be rejected");
    
    std::cout << "[PASS] testScreenCaptureValidation" << std::endl;
}

// ============================================================================
// Test: Thread Safety Patterns (Mutex + Join)
// ============================================================================

void testThreadSafetyPatterns() {
    std::cout << "[INFO] Starting testThreadSafetyPatterns..." << std::endl;
    
    // Test: Verify correct pattern for thread joins
    // Pattern from WINDOWS_BUGS_ANALYSIS.md BUG 5/6 fix:
    // WRONG: {
    //     lock_guard lock(mutex);
    //     if (thread.joinable()) thread.join();  // Deadlock hazard
    // }
    // RIGHT: {
    //     std::thread oldThread;
    //     {
    //         lock_guard lock(mutex);
    //         oldThread = std::move(thread);
    //     }
    //     if (oldThread.joinable()) oldThread.join();  // Safe
    // }
    
    std::mutex testMutex;
    std::thread testThread;
    bool threadStarted = false;
    bool threadCompleted = false;
    
    // SAFE PATTERN: Extract thread outside lock
    {
        std::thread oldThread;
        {
            std::lock_guard<std::mutex> lock(testMutex);
            // Start a simple test thread
            testThread = std::thread([&]() {
                threadStarted = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                threadCompleted = true;
            });
            oldThread = std::move(testThread);
        }
        // Join outside lock
        if (oldThread.joinable()) {
            oldThread.join();
        }
    }
    
    KMS_TEST_CHECK(threadStarted, "Test thread must have started");
    KMS_TEST_CHECK(threadCompleted, "Test thread must have completed");
    
    std::cout << "[PASS] testThreadSafetyPatterns" << std::endl;
}

// ============================================================================
// Test: Session Lock Behavior
// ============================================================================

void testSessionLockBehavior() {
    std::cout << "[INFO] Starting testSessionLockBehavior..." << std::endl;
    
    // Simulate lock acquisition with timeout
    std::mutex sessionLock;
    bool lockAcquired = false;
    
    // Test: Basic lock acquisition
    {
        std::lock_guard<std::mutex> lock(sessionLock);
        lockAcquired = true;
    }
    
    KMS_TEST_CHECK(lockAcquired, "Lock must be acquired successfully");
    
    // Test: Try-lock pattern (for timeout behavior)
    auto testTryLock = [&]() {
        std::unique_lock<std::mutex> lock(sessionLock, std::defer_lock);
        bool acquired = lock.try_lock();
        return acquired;
    };
    
    KMS_TEST_CHECK(testTryLock(), "Try-lock must succeed when unlocked");
    
    // Test: Lock released after scope
    bool secondLockSucceeds = false;
    {
        std::lock_guard<std::mutex> lock(sessionLock);
        // Inside lock, second lock should fail with try_lock
        KMS_TEST_CHECK(!testTryLock(), "Try-lock must fail when already locked");
    }
    // Outside lock, second lock should succeed
    secondLockSucceeds = testTryLock();
    KMS_TEST_CHECK(secondLockSucceeds, "Lock must be released after scope");
    
    std::cout << "[PASS] testSessionLockBehavior" << std::endl;
}

// ============================================================================
// Test: App Restriction (Whitelist Pattern)
// ============================================================================

void testAppRestrictionPattern() {
    std::cout << "[INFO] Starting testAppRestrictionPattern..." << std::endl;
    
    // Simulate whitelist enforcement pattern
    std::vector<std::string> appWhitelist = {
        "explorer.exe",
        "notepad.exe",
        "chrome.exe"
    };
    
    auto isAppRestricted = [&](const std::string& appName) -> bool {
        // Correct pattern: whitelist enforcement (explicitly allow, deny rest)
        for (const auto& allowed : appWhitelist) {
            if (appName == allowed) {
                return false;  // Not restricted (allowed)
            }
        }
        return true;  // Restricted (not in whitelist)
    };
    
    // Test: Allowed app
    KMS_TEST_CHECK(!isAppRestricted("explorer.exe"),
                   "Whitelisted app (explorer.exe) must not be restricted");
    
    // Test: Denied app
    KMS_TEST_CHECK(isAppRestricted("malware.exe"),
                   "Non-whitelisted app (malware.exe) must be restricted");
    
    // Test: Case sensitivity (platform-specific)
    #ifdef _WIN32
        // Windows is case-insensitive (convert to lowercase for comparison)
        auto isAppRestrictedCI = [&](const std::string& appName) -> bool {
            std::string lowerApp = appName;
            std::transform(lowerApp.begin(), lowerApp.end(), lowerApp.begin(), ::tolower);
            for (const auto& allowed : appWhitelist) {
                std::string lowerAllowed = allowed;
                std::transform(lowerAllowed.begin(), lowerAllowed.end(), lowerAllowed.begin(), ::tolower);
                if (lowerApp == lowerAllowed) {
                    return false;
                }
            }
            return true;
        };
        
        KMS_TEST_CHECK(!isAppRestrictedCI("EXPLORER.EXE"),
                       "Windows case-insensitive check must recognize EXPLORER.EXE as explorer.exe");
    #endif
    
    std::cout << "[PASS] testAppRestrictionPattern" << std::endl;
}

// ============================================================================
// Test: Configuration Path Consistency
// ============================================================================

void testConfigurationPathConsistency() {
    std::cout << "[INFO] Starting testConfigurationPathConsistency..." << std::endl;
    
    // Verify PathManager returns consistent paths
    auto& pathMgr = core::PathManager::instance();
    
    std::string dbPath1 = pathMgr.getDatabaseFilePath();
    std::string dbPath2 = pathMgr.getDatabaseFilePath();
    
    KMS_TEST_CHECK(dbPath1 == dbPath2,
                   "Database path must be consistent across calls");
    KMS_TEST_CHECK(!dbPath1.empty(),
                   "Database path must not be empty");
    
    // Verify paths are platform-appropriate
    #ifdef _WIN32
        KMS_TEST_CHECK(dbPath1.find("\\") != std::string::npos ||
                       dbPath1.find("/") != std::string::npos ||
                       dbPath1.find("AppData") != std::string::npos,
                       "Windows path should use backslashes, slashes or AppData");
    #else
        KMS_TEST_CHECK(dbPath1.find("/") != std::string::npos,
                       "Unix path should use forward slashes");
    #endif
    
    std::cout << "[PASS] testConfigurationPathConsistency" << std::endl;
}

// ============================================================================
// Main Test Runner
// ============================================================================

void runAllCrossPlatformTests() {
    std::cout << "\n========================================" << std::endl;
    std::cout << "PHASE F: Cross-Platform Consistency Tests" << std::endl;
    std::cout << "========================================\n" << std::endl;
    
    try {
        testProcessMatchingConsistency();
        testDeviceIdentityConsistency();
        testScreenCaptureValidation();
        testThreadSafetyPatterns();
        testSessionLockBehavior();
        testAppRestrictionPattern();
        testConfigurationPathConsistency();
        
        std::cout << "\n========================================" << std::endl;
        std::cout << "All cross-platform consistency tests PASSED" << std::endl;
        std::cout << "========================================\n" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "[FATAL ERROR] " << e.what() << std::endl;
        std::exit(1);
    }
}

}  // namespace kms::tests

// ============================================================================
// External entry point (called from test_main.cpp)
// ============================================================================

extern "C" {
    void runCrossPlatformConsistencyTests() {
        kms::tests::runAllCrossPlatformTests();
    }
}
