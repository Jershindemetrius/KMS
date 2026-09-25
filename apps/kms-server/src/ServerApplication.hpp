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

    int run(int argc, char* argv[]);
    void shutdown();

private:
    bool acquireAuthorityLock();
    void releaseAuthorityLock();

    std::atomic<bool> m_running{false};
    bool m_authorityLockHeld{false};
    std::string m_authorityLockPath;
    config::ServerConfig m_config;
    std::unique_ptr<http::HttpServer> m_httpServer;
};

} // namespace kms::server
