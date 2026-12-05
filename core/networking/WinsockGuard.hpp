#pragma once

#include "core/networking/SocketCompat.hpp"
#include <cstdlib>

namespace kms::core::networking {

class WinsockGuard {
public:
    static WinsockGuard& instance() {
        static WinsockGuard s_instance;
        return s_instance;
    }

    [[nodiscard]] bool isInitialized() const noexcept {
        return m_initialized;
    }

    static void ensureInitialized() {
        (void)instance();
    }

private:
    WinsockGuard() {
#ifdef _WIN32
        WSADATA wsaData;
        int res = WSAStartup(MAKEWORD(2, 2), &wsaData);
        m_initialized = (res == 0);
        if (m_initialized) {
            std::atexit([]() {
                WSACleanup();
            });
        }
#else
        m_initialized = true;
#endif
    }

    ~WinsockGuard() {
#ifdef _WIN32
        if (m_initialized) {
            WSACleanup();
        }
#endif
    }

    bool m_initialized{false};
};

} // namespace kms::core::networking
