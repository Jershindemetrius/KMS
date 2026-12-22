#pragma once

#include "KmsApiClient.hpp"
#include "core/networking/DirectScreenStream.hpp"
#include <string>
#include <vector>
#include <map>
#include <set>
#include <queue>
#include <mutex>
#include <atomic>
#include <thread>
#include <condition_variable>
#include <optional>
#include <memory>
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
    // Consecutive-failure counters for debounced offline transitions.
    // 404 with cached data and transport errors (statusCode 0) must not
    // flap Live->Offline on a single blip; Offline is declared only after
    // a sustained run of failures. Reset on any successful (200/304) fetch.
    int consecutiveNotFound{0};
    int consecutiveTransportError{0};
    std::string statusText;
    int64_t ageMs{0};
};

struct FrameRequest {
    std::string deviceId;
    bool isThumb{true};
    uint64_t focusGeneration{0};
    int64_t lastTimestampMs{0};
};

/**
 * FrameRefreshManager: Asynchronous, non-blocking frame refresh engine for KMS Console.
 * Uses a fixed bounded worker pool (MAX 6 threads) with task queue and deduplication.
 * ZERO detached threads. Safe start/stop lifecycle with deterministic thread joining.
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
    void setGridDevices(const std::vector<std::string>& deviceIds);

    // Peer-to-peer direct LAN stream endpoint info (from the server's device
    // listing). When present the console streams frames straight from the
    // agent, bypassing the server entirely (Veyon-style).
    struct DirectEndpoint {
        std::string host;
        uint16_t port{0};
        std::string mac;
    };
    void setDirectEndpoint(const std::string& deviceId, const DirectEndpoint& ep);
    void clearDirectEndpoints();

    // Set currently focused device for focus view monitoring (5-10 FPS)
    void setFocusedDevice(const std::string& deviceId);
    void clearFocusedDevice();
    // Phase 4: drop every cached frame (all devices), the grid device list,
    // and the focus selection. Called on logout so no other user's screen
    // data remains in memory after the session ends.
    void clearAllFrames();
    [[nodiscard]] std::string getFocusedDevice() const;

    // Non-blocking query of cached frame for GUI rendering
    [[nodiscard]] std::optional<CachedFrame> getCachedFrame(const std::string& deviceId) const;
    [[nodiscard]] std::vector<CachedFrame> getAllCachedFrames() const;

    // Phase 6: lightweight status probe (no pixel copy) for state pills and
    // attention filters. Same freshness rule as the getters above.
    struct FrameStatus {
        bool known{false};
        bool hasData{false};
        FrameState state{FrameState::Offline};
        int64_t ageMs{999999};
        bool inFlight{false};
        std::string statusText;
    };
    [[nodiscard]] FrameStatus frameStatus(const std::string& deviceId) const;
    // Check if new frames arrived since last check
    [[nodiscard]] bool hasNewFrames() const;
    void resetNewFrameFlag();

    // Trigger immediate refresh pass
    void triggerRefresh();

    // Phase 6: observability for tests and status UI (all lock-guarded,
    // non-blocking). queueDepth bounds the parallelism claim.
    [[nodiscard]] size_t queueDepth() const;
    [[nodiscard]] size_t inFlightCount() const;
    [[nodiscard]] size_t cachedCount() const;

private:
    void schedulerLoop();
    void workerLoop(size_t workerIndex);
    void processRequest(const FrameRequest& req);

    mutable std::mutex m_mutex;
    std::condition_variable m_cvQueue;
    std::atomic<bool> m_running{false};

    std::unique_ptr<std::thread> m_schedulerThread;
    std::vector<std::thread> m_workers;

    static constexpr size_t MAX_WORKERS = 6;
    static constexpr size_t MAX_QUEUE_SIZE = 120;

    std::queue<FrameRequest> m_requestQueue;
    std::set<std::string> m_pendingKeys; // Deduplication set for queued keys

    std::map<std::string, CachedFrame> m_cache;
    std::vector<std::string> m_gridDevices;
    std::string m_focusedDevice;
    uint64_t m_focusGeneration{1};

    // Direct LAN stream clients keyed by deviceId. These connect straight to
    // the student agent's TCP stream server.
    std::map<std::string, DirectEndpoint> m_directEndpoints;
    std::map<std::string, std::unique_ptr<core::networking::DirectScreenStreamClient>> m_directClients;
    std::map<std::string, uint64_t> m_directLastSeq;
    // Clients moved aside under the lock, stopped/joined after release.
    std::vector<std::unique_ptr<core::networking::DirectScreenStreamClient>> m_directEvictionQueue;

    mutable std::atomic<bool> m_hasNewFrames{false};
    int64_t m_lastGridRefreshMs{0};
    int64_t m_lastFocusRefreshMs{0};
};

} // namespace kms::console::api
