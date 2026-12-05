#pragma once

#include "apps/kms-agent/services/AgentConnectionManager.hpp"
#include <memory>
#include <atomic>

namespace kms::agent {

class AgentApplication {
public:
    AgentApplication();
    ~AgentApplication();

    int run(int argc, char* argv[]);
    void shutdown();

    bool acquireInstanceLock();
    void releaseInstanceLock();

private:
    std::atomic<bool> m_running{false};
    std::unique_ptr<services::AgentConnectionManager> m_connManager;
    std::string m_instanceLockPath;
    bool m_instanceLockHeld{false};
};

} // namespace kms::agent
