#pragma once

#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include "HttpRouter.hpp"
#include "core/common/Result.hpp"
#include <string>
#include <string_view>
#include <cstdint>
#include <memory>
#include <thread>
#include <atomic>
#include <vector>
#include <mutex>

namespace kms::server::http {

class HttpServer {
public:
    HttpServer(std::string bindAddress, uint16_t port, bool enableTls = false, std::string certPath = "", std::string keyPath = "", std::string caPath = "");
    ~HttpServer();

    [[nodiscard]] core::Result<void> start();
    void stop();
    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] bool isTlsEnabled() const noexcept { return m_enableTls; }

    [[nodiscard]] HttpRouter& router() noexcept { return m_router; }
    [[nodiscard]] const HttpRouter& router() const noexcept { return m_router; }
    [[nodiscard]] uint16_t port() const noexcept { return m_port; }

private:
    struct ClientWorker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    void serverLoop();
    void handleClient(uintptr_t clientSocket, std::string clientIp);
    static HttpRequest parseRawRequest(std::string_view rawHttp, std::string clientIp);

    std::string m_bindAddress;
    uint16_t m_port;
    bool m_enableTls{false};
    std::string m_tlsCertPath;
    std::string m_tlsKeyPath;
    std::string m_tlsCaPath;
    HttpRouter m_router;
    std::atomic<bool> m_running{false};
    std::atomic<size_t> m_activeClients{0};
    std::unique_ptr<std::thread> m_serverThread;
    uintptr_t m_listenSocket{0};

    mutable std::mutex m_clientMutex;
    std::vector<uintptr_t> m_activeSockets;
    std::vector<ClientWorker> m_clientWorkers;
    void* m_sslCtx{nullptr};
};


} // namespace kms::server::http
