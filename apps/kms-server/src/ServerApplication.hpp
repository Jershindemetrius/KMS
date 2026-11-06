#pragma once

#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include <memory>
#include <atomic>

namespace kms::server {

class ServerApplication {
public:
    ServerApplication();
    ~ServerApplication();

    bool start(const config::ServerConfig* customConfig = nullptr);
    int run(int argc, char* argv[]);
    void shutdown();
    bool isRunning() const noexcept { return m_running; }
    const config::ServerConfig& getConfig() const noexcept { return m_config; }
    const std::string& lastError() const noexcept { return m_lastError; }
    const std::string& getLastError() const noexcept { return m_lastError; }

private:
    bool acquireAuthorityLock();
    void releaseAuthorityLock();
    void startBeacon();
    void stopBeacon();
    void startFocusReaper();
    void stopFocusReaper();
    void focusReaperLoop();

    std::atomic<bool> m_running{false};
    bool m_authorityLockHeld{false};
    std::string m_authorityLockPath;
    std::string m_lastError;
    config::ServerConfig m_config;
    std::unique_ptr<http::HttpServer> m_httpServer;
    std::unique_ptr<std::thread> m_beaconThread;
    std::atomic<bool> m_beaconRunning{false};
    std::unique_ptr<std::thread> m_focusReaperThread;
    std::atomic<bool> m_focusReaperRunning{false};
};

} // namespace kms::server
