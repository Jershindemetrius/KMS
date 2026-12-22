#include "FrameRefreshManager.hpp"
#include "core/common/Constants.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <algorithm>
#include <cstdio>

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
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_running) return;

    m_running = true;
    m_focusGeneration = 1;
    m_lastGridRefreshMs = 0;
    m_lastFocusRefreshMs = 0;

    // Launch scheduler thread
    m_schedulerThread = std::make_unique<std::thread>(&FrameRefreshManager::schedulerLoop, this);

    // Launch bounded worker thread pool (MAX 6 workers, zero detached threads)
    m_workers.clear();
    for (size_t i = 0; i < MAX_WORKERS; ++i) {
        m_workers.emplace_back(&FrameRefreshManager::workerLoop, this, i);
    }

    KMS_LOG_INFO("FrameRefreshManager started with " + std::to_string(MAX_WORKERS) + " bounded worker threads.");
}

void FrameRefreshManager::stop() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_running) return;
        m_running = false;
    }

    m_cvQueue.notify_all();

    // 1. Join scheduler thread
    if (m_schedulerThread && m_schedulerThread->joinable()) {
        m_schedulerThread->join();
    }
    m_schedulerThread.reset();

    // 2. Join ALL worker threads deterministically
    for (auto& worker : m_workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    m_workers.clear();

    std::vector<std::unique_ptr<core::networking::DirectScreenStreamClient>> toStop;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::queue<FrameRequest> emptyQueue;
        std::swap(m_requestQueue, emptyQueue);
        m_pendingKeys.clear();
        m_gridDevices.clear();
        m_focusedDevice.clear();
        for (auto& kv : m_directClients) {
            if (kv.second) toStop.push_back(std::move(kv.second));
        }
        m_directClients.clear();
        m_directEndpoints.clear();
        m_directLastSeq.clear();
    }
    for (auto& c : toStop) {
        if (c) c->stop();
    }

    KMS_LOG_INFO("FrameRefreshManager stopped safely; all worker threads joined.");
}

bool FrameRefreshManager::isRunning() const noexcept {
    return m_running;
}

void FrameRefreshManager::setGridDevices(const std::vector<std::string>& deviceIds) {
    std::unique_lock<std::mutex> lock(m_mutex);
    m_gridDevices = deviceIds;

    // Purge cache entries for devices no longer in grid (unless currently focused)
    std::set<std::string> validKeys(deviceIds.begin(), deviceIds.end());
    if (!m_focusedDevice.empty()) {
        validKeys.insert(m_focusedDevice);
    }

    // Clear evicted devices from cache
    for (auto it = m_cache.begin(); it != m_cache.end();) {
        if (validKeys.find(it->first) == validKeys.end()) {
            // Clear requestInFlight for evicted keys to prevent permanent fetch starvation
            m_pendingKeys.erase(it->first);
            auto cit = m_directClients.find(it->first);
            if (cit != m_directClients.end()) {
                if (cit->second) m_directEvictionQueue.push_back(std::move(cit->second));
                m_directClients.erase(cit);
            }
            m_directLastSeq.erase(it->first);
            it = m_cache.erase(it);
        } else {
            ++it;
        }
    }

    // Also clear pending requests from queue for evicted devices
    std::queue<FrameRequest> newQueue;
    while (!m_requestQueue.empty()) {
        const auto& req = m_requestQueue.front();
        if (validKeys.find(req.deviceId) != validKeys.end()) {
            newQueue.push(req);
        } else {
            m_pendingKeys.erase(req.deviceId);
        }
        m_requestQueue.pop();
    }
    m_requestQueue = newQueue;

    // Stop evicted clients outside the manager lock (join may block briefly).
    if (!m_directEvictionQueue.empty()) {
        std::vector<std::unique_ptr<core::networking::DirectScreenStreamClient>> toStop;
        toStop.swap(m_directEvictionQueue);
        lock.unlock();
        for (auto& c : toStop) {
            if (c) c->stop();
        }
    }
}

void FrameRefreshManager::setDirectEndpoint(const std::string& deviceId, const DirectEndpoint& ep) {
    if (deviceId.empty() || ep.host.empty()) return;
    std::unique_ptr<core::networking::DirectScreenStreamClient> oldClient;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto oldIt = m_directEndpoints.find(deviceId);
        bool changed = oldIt == m_directEndpoints.end() ||
                       oldIt->second.host != ep.host ||
                       oldIt->second.port != ep.port ||
                       oldIt->second.mac != ep.mac;
        m_directEndpoints[deviceId] = ep;
        if (changed) {
            auto cit = m_directClients.find(deviceId);
            if (cit != m_directClients.end()) {
                oldClient = std::move(cit->second);
                m_directClients.erase(cit);
            }
            m_directLastSeq.erase(deviceId);
        }
    }
    // Join the worker outside the manager lock: the client may be blocked
    // in connect() for up to ~2s and the scheduler must not stall on it.
    if (oldClient) oldClient->stop();
}

void FrameRefreshManager::clearDirectEndpoints() {
    std::vector<std::unique_ptr<core::networking::DirectScreenStreamClient>> toStop;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& kv : m_directClients) {
            if (kv.second) toStop.push_back(std::move(kv.second));
        }
        m_directClients.clear();
        m_directEndpoints.clear();
        m_directLastSeq.clear();
    }
    for (auto& c : toStop) {
        if (c) c->stop();
    }
}

void FrameRefreshManager::setFocusedDevice(const std::string& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_focusedDevice != deviceId) {
        m_focusedDevice = deviceId;
        m_focusGeneration++; // Increment focus generation ID to invalidate old responses
        m_lastFocusRefreshMs = 0; // Trigger immediate focus fetch
    }
}

void FrameRefreshManager::clearFocusedDevice() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_focusedDevice.clear();
    m_focusGeneration++;
}

void FrameRefreshManager::clearAllFrames() {
    std::vector<std::unique_ptr<core::networking::DirectScreenStreamClient>> toStop;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_cache.clear();
        m_pendingKeys.clear();
        m_gridDevices.clear();
        m_focusedDevice.clear();
        m_focusGeneration++;
        for (auto& kv : m_directClients) {
            if (kv.second) toStop.push_back(std::move(kv.second));
        }
        m_directClients.clear();
        m_directEndpoints.clear();
        m_directLastSeq.clear();
    }
    for (auto& c : toStop) {
        if (c) c->stop();
    }
}

std::string FrameRefreshManager::getFocusedDevice() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_focusedDevice;
}

std::optional<CachedFrame> FrameRefreshManager::getCachedFrame(const std::string& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_cache.find(deviceId);
    if (it != m_cache.end()) {
        CachedFrame frame = it->second;
        int64_t now = getCurrentTimeMs();
        int64_t refTime = (frame.timestampMs > 0) ? frame.timestampMs : frame.lastFetchedMs;
        frame.ageMs = (refTime > 0) ? std::max<int64_t>(0, now - refTime) : 999999;

        if (frame.state == FrameState::Error || frame.state == FrameState::PermissionRequired) {
            // Auth/permission failures are sticky until the next fetch
            // resolves them; freshness must not mask them as LIVE.
            return frame;
        }
        if (frame.data.empty()) {
            frame.state = FrameState::Offline;
            if (frame.statusText.empty() || frame.statusText == "LIVE") {
                frame.statusText = "NO FRAME YET";
            }
        } else if (frame.state == FrameState::Offline) {
            double ageSec = static_cast<double>(frame.ageMs) / 1000.0;
            char buf[64];
            snprintf(buf, sizeof(buf), "OFFLINE — last frame %.1fs ago", ageSec);
            frame.statusText = buf;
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
        int64_t refTime = (frame.timestampMs > 0) ? frame.timestampMs : frame.lastFetchedMs;
        frame.ageMs = (refTime > 0) ? std::max<int64_t>(0, now - refTime) : 999999;

        if (frame.state == FrameState::Error || frame.state == FrameState::PermissionRequired) {
            result.push_back(frame);
            continue;
        }
        if (frame.data.empty()) {
            frame.state = FrameState::Offline;
            if (frame.statusText.empty() || frame.statusText == "LIVE") {
                frame.statusText = "NO FRAME YET";
            }
        } else if (frame.state == FrameState::Offline) {
            double ageSec = static_cast<double>(frame.ageMs) / 1000.0;
            char buf[64];
            snprintf(buf, sizeof(buf), "OFFLINE — last frame %.1fs ago", ageSec);
            frame.statusText = buf;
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

FrameRefreshManager::FrameStatus FrameRefreshManager::frameStatus(const std::string& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    FrameStatus st;
    auto it = m_cache.find(deviceId);
    if (it == m_cache.end()) return st;
    st.known = true;
    st.hasData = !it->second.data.empty();
    st.inFlight = it->second.requestInFlight;
    st.statusText = it->second.statusText;
    int64_t now = getCurrentTimeMs();
    int64_t refTime = (it->second.timestampMs > 0) ? it->second.timestampMs : it->second.lastFetchedMs;
    st.ageMs = (refTime > 0) ? (now - refTime) : 999999;
    if (!st.hasData) {
        st.state = FrameState::Offline;
    } else if (st.ageMs > 3000) {
        st.state = FrameState::Stale;
    } else {
        st.state = it->second.state == FrameState::Error ? FrameState::Error : FrameState::Live;
    }
    if (it->second.state == FrameState::Error) st.state = FrameState::Error;
    return st;
}

void FrameRefreshManager::triggerRefresh() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastGridRefreshMs = 0;
    m_lastFocusRefreshMs = 0;
}

size_t FrameRefreshManager::queueDepth() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_requestQueue.size();
}

size_t FrameRefreshManager::inFlightCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t n = 0;
    for (const auto& kv : m_cache) {
        if (kv.second.requestInFlight) ++n;
    }
    return n;
}

size_t FrameRefreshManager::cachedCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_cache.size();
}

void FrameRefreshManager::schedulerLoop() {
    while (m_running) {
        if (!KmsApiClient::instance().isAuthenticated()) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                while (!m_requestQueue.empty()) m_requestQueue.pop();
                m_pendingKeys.clear();
                // Release stale in-flight flags so post-login scheduling
                // resumes immediately instead of starving on dead requests.
                for (auto& kv : m_cache) {
                    kv.second.requestInFlight = false;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            continue;
        }

        int64_t now = getCurrentTimeMs();
        std::vector<FrameRequest> newRequests;

        {
            std::lock_guard<std::mutex> lock(m_mutex);

            // 1. Schedule Focus Request (5-10 FPS / every 100ms)
            if (!m_focusedDevice.empty() && (now - m_lastFocusRefreshMs >= 100)) {
                m_lastFocusRefreshMs = now;
                std::string key = m_focusedDevice;
                if (m_pendingKeys.find(key) == m_pendingKeys.end()) {
                    auto it = m_cache.find(key);
                    int64_t lastTs = (it != m_cache.end()) ? it->second.timestampMs : 0;
                    if (it == m_cache.end() || !it->second.requestInFlight) {
                        FrameRequest req;
                        req.deviceId = key;
                        req.isThumb = false;
                        req.focusGeneration = m_focusGeneration;
                        req.lastTimestampMs = lastTs;
                        newRequests.push_back(req);
                        m_pendingKeys.insert(key);
                    }
                }
            }

            // 2. Schedule Grid Requests (1-2 FPS / every 600ms)
            if (now - m_lastGridRefreshMs >= 600) {
                m_lastGridRefreshMs = now;
                for (const auto& key : m_gridDevices) {
                    if (key.empty() || key == m_focusedDevice) continue;
                    if (m_pendingKeys.find(key) != m_pendingKeys.end()) continue; // Deduplicate

                    auto it = m_cache.find(key);
                    int64_t lastTs = (it != m_cache.end()) ? it->second.timestampMs : 0;
                    if (it == m_cache.end() || !it->second.requestInFlight) {
                        FrameRequest req;
                        req.deviceId = key;
                        req.isThumb = true;
                        req.focusGeneration = 0;
                        req.lastTimestampMs = lastTs;
                        newRequests.push_back(req);
                        m_pendingKeys.insert(key);
                    }
                }
            }

            for (auto& req : newRequests) {
                if (m_requestQueue.size() >= MAX_QUEUE_SIZE) {
                    if (!req.isThumb) {
                        if (!m_requestQueue.empty()) {
                            auto popped = m_requestQueue.front();
                            m_requestQueue.pop();
                            m_pendingKeys.erase(popped.deviceId);
                        }
                    } else {
                        m_pendingKeys.erase(req.deviceId);
                        continue;
                    }
                }
                m_requestQueue.push(req);
                m_cache[req.deviceId].deviceId = req.deviceId;
                m_cache[req.deviceId].requestInFlight = true;
            }
        }

        if (!newRequests.empty()) {
            m_cvQueue.notify_all();
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void FrameRefreshManager::workerLoop(size_t /*workerIndex*/) {
    while (m_running) {
        FrameRequest req;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cvQueue.wait(lock, [this]() {
                return !m_running || !m_requestQueue.empty();
            });

            if (!m_running) break;

            if (m_requestQueue.empty()) continue;

            req = m_requestQueue.front();
            m_requestQueue.pop();
        }

        processRequest(req);
    }
}

void FrameRefreshManager::processRequest(const FrameRequest& req) {
    const int64_t nowMs = getCurrentTimeMs();

    // 1. Preferred path: peer-to-peer direct LAN stream from the agent.
    //    Frames travel straight from the student workstation to this console
    //    (Veyon-style); the central server is not in the frame path.
    bool haveDirect = false;
    core::networking::DirectScreenFrame directFrame;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto epIt = m_directEndpoints.find(req.deviceId);
        if (epIt != m_directEndpoints.end() && !epIt->second.host.empty()) {
            auto& clientPtr = m_directClients[req.deviceId];
            if (!clientPtr) {
                clientPtr = std::make_unique<core::networking::DirectScreenStreamClient>();
                uint16_t port = epIt->second.port ? epIt->second.port
                                                  : core::constants::getDirectStreamPort();
                clientPtr->start(epIt->second.host, port, epIt->second.mac);
            }
            uint64_t seq = 0;
            if (clientPtr->getLatestFrame(directFrame, seq)) {
                int64_t ts = (directFrame.timestampMs > 0) ? static_cast<int64_t>(directFrame.timestampMs) : 0;
                if (ts > 0 && (nowMs - ts) <= 3000) {
                    haveDirect = true;
                }
            }
        }
    }

    if (haveDirect) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingKeys.erase(req.deviceId);
        auto it = m_cache.find(req.deviceId);
        if (it != m_cache.end()) {
            it->second.requestInFlight = false;
            if (req.focusGeneration != 0 && req.focusGeneration != m_focusGeneration) {
                return;
            }
            it->second.data = std::move(directFrame.payload);
            it->second.timestampMs = (directFrame.timestampMs > 0) ? static_cast<int64_t>(directFrame.timestampMs) : nowMs;
            it->second.width = directFrame.width;
            it->second.height = directFrame.height;
            it->second.lastFetchedMs = nowMs;
            it->second.state = FrameState::Live;
            it->second.statusText = "LIVE (DIRECT)";
            it->second.consecutiveNotFound = 0;
            it->second.consecutiveTransportError = 0;
            m_hasNewFrames = true;
        }
        return;
    }

    // 2. Fallback: server-hosted latest-frame cache (used while the direct
    //    peer connection is still being established, or if LAN-blocked).
    auto res = KmsApiClient::instance().fetchScreenFrame(req.deviceId, req.isThumb,
                                                          req.lastTimestampMs, req.isThumb);

    std::lock_guard<std::mutex> lock(m_mutex);
    m_pendingKeys.erase(req.deviceId);

    auto it = m_cache.find(req.deviceId);
    if (it != m_cache.end()) {
        it->second.requestInFlight = false;

        // Phase 6: the generation guard applies to focus requests only.
        // Grid thumbnails carry generation 0 and must never be discarded by
        // focus navigation (rapid focus changes used to starve the grid).
        if (req.focusGeneration != 0 && req.focusGeneration != m_focusGeneration) {
            return;
        }

        if (res.statusCode == 200 && !res.data.empty()) {
            it->second.data = std::move(res.data);
            it->second.timestampMs = (res.timestampMs > 0) ? res.timestampMs : getCurrentTimeMs();
            it->second.width = res.width;
            it->second.height = res.height;
            it->second.lastFetchedMs = getCurrentTimeMs();
            it->second.state = FrameState::Live;
            it->second.statusText = "LIVE";
            it->second.consecutiveNotFound = 0;
            it->second.consecutiveTransportError = 0;
            m_hasNewFrames = true;
        } else if (res.statusCode == 304) {
            it->second.lastFetchedMs = getCurrentTimeMs();
            if (res.timestampMs > 0) {
                it->second.timestampMs = res.timestampMs;
            }
            if (!it->second.data.empty()) {
                it->second.state = FrameState::Live;
                it->second.statusText = "LIVE";
            }
            it->second.consecutiveNotFound = 0;
            it->second.consecutiveTransportError = 0;
        } else if (res.statusCode == 401) {
            it->second.data.clear();
            it->second.state = FrameState::Error;
            it->second.statusText = "UNAUTHORIZED (401)";
            while (!m_requestQueue.empty()) m_requestQueue.pop();
            m_pendingKeys.clear();
            // Auth is dead: release every in-flight flag so a later re-login
            // can schedule fresh fetches instead of starving on stale flags.
            for (auto& kv : m_cache) {
                kv.second.requestInFlight = false;
            }
        } else if (res.statusCode == 403) {
            it->second.data.clear();
            it->second.state = FrameState::Error;
            it->second.statusText = "FORBIDDEN (403)";
        } else if (res.statusCode == 404) {
            it->second.consecutiveTransportError = 0;
            if (it->second.data.empty()) {
                it->second.state = FrameState::Offline;
                it->second.statusText = "NO FRAME YET";
            } else if (++it->second.consecutiveNotFound >= 5) {
                // Frame went away server-side (evicted/expired): after a
                // sustained run of 404s the device is effectively offline.
                it->second.state = FrameState::Offline;
                it->second.statusText = "OFFLINE";
            }
        } else if (res.statusCode == 0) {
            it->second.consecutiveNotFound = 0;
            // Debounce single transport blips: keep the last known state
            // until failures persist.
            if (++it->second.consecutiveTransportError >= 3 || it->second.data.empty()) {
                it->second.state = FrameState::Offline;
                it->second.statusText = "OFFLINE";
            }
        } else {
            it->second.state = FrameState::Error;
            it->second.statusText = "ERROR (" + std::to_string(res.statusCode) + ")";
        }
    }
}


} // namespace kms::console::api
