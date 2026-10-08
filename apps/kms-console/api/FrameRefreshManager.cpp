#include "FrameRefreshManager.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <algorithm>

namespace kms::console::api {

static int64_t getCurrentTimeMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

FrameRefreshManager& FrameRefreshManager::instance() {
    static FrameRefreshManager s_instance;
    return s_instance;
}

FrameRefreshManager::FrameRefreshManager() = default;

FrameRefreshManager::~FrameRefreshManager() {
    stop();
}

void FrameRefreshManager::start() {
    if (m_running) return;
    m_running = true;
    m_workerThread = std::make_unique<std::thread>(&FrameRefreshManager::workerLoop, this);
    KMS_LOG_INFO("FrameRefreshManager background refresh engine started.");
}

void FrameRefreshManager::stop() {
    if (!m_running) return;
    m_running = false;
    if (m_workerThread && m_workerThread->joinable()) {
        m_workerThread->join();
    }
    m_workerThread.reset();
    KMS_LOG_INFO("FrameRefreshManager background refresh engine stopped.");
}

bool FrameRefreshManager::isRunning() const noexcept {
    return m_running;
}

void FrameRefreshManager::setGridDevices(const std::vector<std::string>& deviceIdsOrMacs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_gridDevices = deviceIdsOrMacs;
}

void FrameRefreshManager::setFocusedDevice(const std::string& deviceIdOrMac) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_focusedDevice != deviceIdOrMac) {
        m_focusedDevice = deviceIdOrMac;
        m_lastFocusRefreshMs = 0; // Trigger immediate focus fetch
    }
}

void FrameRefreshManager::clearFocusedDevice() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_focusedDevice.clear();
}

std::string FrameRefreshManager::getFocusedDevice() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_focusedDevice;
}

std::optional<CachedFrame> FrameRefreshManager::getCachedFrame(const std::string& deviceIdOrMac) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_cache.find(deviceIdOrMac);
    if (it != m_cache.end()) {
        CachedFrame frame = it->second;
        int64_t now = getCurrentTimeMs();
        frame.ageMs = (frame.timestampMs > 0) ? (now - frame.timestampMs) : 999999;
        
        // Update frame state based on age
        if (frame.timestampMs == 0 || frame.data.empty()) {
            frame.state = FrameState::Offline;
            frame.statusText = "OFFLINE";
        } else if (frame.ageMs > 3000) {
            frame.state = FrameState::Stale;
            double ageSec = static_cast<double>(frame.ageMs) / 1000.0;
            char buf[64];
            snprintf(buf, sizeof(buf), "STALE — last frame %.1fs ago", ageSec);
            frame.statusText = buf;
        } else {
            frame.state = FrameState::Live;
            frame.statusText = "LIVE";
        }
        return frame;
    }
    return std::nullopt;
}

std::vector<CachedFrame> FrameRefreshManager::getAllCachedFrames() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<CachedFrame> result;
    int64_t now = getCurrentTimeMs();
    for (const auto& kv : m_cache) {
        CachedFrame frame = kv.second;
        frame.ageMs = (frame.timestampMs > 0) ? (now - frame.timestampMs) : 999999;
        if (frame.timestampMs == 0 || frame.data.empty()) {
            frame.state = FrameState::Offline;
            frame.statusText = "OFFLINE";
        } else if (frame.ageMs > 3000) {
            frame.state = FrameState::Stale;
            double ageSec = static_cast<double>(frame.ageMs) / 1000.0;
            char buf[64];
            snprintf(buf, sizeof(buf), "STALE — last frame %.1fs ago", ageSec);
            frame.statusText = buf;
        } else {
            frame.state = FrameState::Live;
            frame.statusText = "LIVE";
        }
        result.push_back(frame);
    }
    return result;
}

bool FrameRefreshManager::hasNewFrames() const {
    return m_hasNewFrames;
}

void FrameRefreshManager::resetNewFrameFlag() {
    m_hasNewFrames = false;
}

void FrameRefreshManager::triggerRefresh() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastGridRefreshMs = 0;
    m_lastFocusRefreshMs = 0;
}

void FrameRefreshManager::refreshDeviceFrame(const std::string& key, bool isThumb) {
    if (key.empty()) return;
    
    int64_t lastTs = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_cache.find(key);
        if (it != m_cache.end()) {
            if (it->second.requestInFlight) return; // Request already in flight
            it->second.requestInFlight = true;
            lastTs = it->second.timestampMs;
        } else {
            m_cache[key].deviceId = key;
            m_cache[key].requestInFlight = true;
        }
    }

    m_activeFetchCount++;
    
    // Asynchronously call KmsApiClient on worker thread
    auto res = KmsApiClient::instance().fetchScreenFrame(key, isThumb, lastTs);
    
    m_activeFetchCount--;

    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_cache.find(key);
    if (it != m_cache.end()) {
        it->second.requestInFlight = false;
        if (res.statusCode == 200 && !res.data.empty()) {
            it->second.data = std::move(res.data);
            it->second.timestampMs = res.timestampMs;
            it->second.width = res.width;
            it->second.height = res.height;
            it->second.lastFetchedMs = getCurrentTimeMs();
            it->second.state = FrameState::Live;
            it->second.statusText = "LIVE";
            m_hasNewFrames = true;
        } else if (res.statusCode == 304) {
            // Not modified - frame is still current!
            it->second.lastFetchedMs = getCurrentTimeMs();
        } else if (res.statusCode == 404) {
            it->second.state = FrameState::Offline;
            it->second.statusText = "OFFLINE";
        }
    }
}

void FrameRefreshManager::workerLoop() {
    while (m_running) {
        int64_t now = getCurrentTimeMs();

        std::string focusKey;
        std::vector<std::string> gridKeys;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            focusKey = m_focusedDevice;
            gridKeys = m_gridDevices;
        }

        // 1. Focus Refresh: Target 5-10 FPS (every 100ms)
        if (!focusKey.empty() && (now - m_lastFocusRefreshMs >= 100)) {
            m_lastFocusRefreshMs = now;
            if (m_activeFetchCount < MAX_CONCURRENT_FETCHES) {
                std::thread([this, focusKey]() {
                    refreshDeviceFrame(focusKey, false);
                }).detach();
            }
        }

        // 2. Grid Refresh: Target 1-2 FPS (every 500ms - 1000ms)
        if (now - m_lastGridRefreshMs >= 600) {
            m_lastGridRefreshMs = now;
            for (const auto& key : gridKeys) {
                if (!m_running) break;
                if (key == focusKey) continue; // Focus handled separately

                // Bounded concurrency check
                while (m_activeFetchCount >= MAX_CONCURRENT_FETCHES && m_running) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }

                if (!m_running) break;

                std::thread([this, key]() {
                    refreshDeviceFrame(key, true);
                }).detach();
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

} // namespace kms::console::api
