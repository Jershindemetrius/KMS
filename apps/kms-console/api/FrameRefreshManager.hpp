#pragma once

#include "KmsApiClient.hpp"
#include <string>
#include <vector>
#include <map>
#include <mutex>
#include <atomic>
#include <thread>
#include <optional>
#include <cstdint>
#include <chrono>

namespace kms::console::api {

enum class FrameState {
    Live,               // Frame < 3.0 seconds old
    Stale,              // Frame >= 3.0 seconds old
    Offline,            // Device offline / no heartbeat
    PermissionRequired, // Agent missing screen recording permission
    Error               // Capture/network error
};

struct CachedFrame {
    std::string deviceId;
    std::string macAddress;
    std::string hostname;
    std::string studentName;
    std::string seat;
    std::string os;
    int width{0};
    int height{0};
    int64_t timestampMs{0};
    int64_t lastFetchedMs{0};
    std::vector<uint8_t> data; // Image payload bytes (BMP / QOI / raw)
    FrameState state{FrameState::Offline};
    bool isOnline{false};
    bool isLocked{false};
    bool requestInFlight{false};
    std::string statusText;
    int64_t ageMs{0};
};

/**
 * FrameRefreshManager: Asynchronous, non-blocking frame refresh engine for KMS Console.
 * Owns bounded worker thread pool to fetch thumbnails (1-2 FPS) and focus frames (5-10 FPS).
 * GUI rendering threads read exclusively from local FrameCache (ZERO network I/O in render calls).
 */
class FrameRefreshManager {
public:
    static FrameRefreshManager& instance();

    FrameRefreshManager();
    ~FrameRefreshManager();

    void start();
    void stop();
    [[nodiscard]] bool isRunning() const noexcept;

    // Configure visible devices for grid monitoring (1-2 FPS)
    void setGridDevices(const std::vector<std::string>& deviceIdsOrMacs);

    // Set currently focused device for focus view monitoring (5-10 FPS)
    void setFocusedDevice(const std::string& deviceIdOrMac);
    void clearFocusedDevice();
    [[nodiscard]] std::string getFocusedDevice() const;

    // Non-blocking query of cached frame for GUI rendering
    [[nodiscard]] std::optional<CachedFrame> getCachedFrame(const std::string& deviceIdOrMac) const;
    [[nodiscard]] std::vector<CachedFrame> getAllCachedFrames() const;

    // Check if new frames arrived since last check
    [[nodiscard]] bool hasNewFrames() const;
    void resetNewFrameFlag();

    // Trigger immediate refresh pass
    void triggerRefresh();

private:
    void workerLoop();
    void refreshDeviceFrame(const std::string& key, bool isThumb);

    mutable std::mutex m_mutex;
    std::atomic<bool> m_running{false};
    std::unique_ptr<std::thread> m_workerThread;

    std::map<std::string, CachedFrame> m_cache;
    std::vector<std::string> m_gridDevices;
    std::string m_focusedDevice;

    mutable std::atomic<bool> m_hasNewFrames{false};
    int64_t m_lastGridRefreshMs{0};
    int64_t m_lastFocusRefreshMs{0};
    
    static constexpr int MAX_CONCURRENT_FETCHES = 6;
    std::atomic<int> m_activeFetchCount{0};
};

} // namespace kms::console::api
