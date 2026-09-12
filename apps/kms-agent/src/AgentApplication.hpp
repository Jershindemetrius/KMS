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

private:
    std::atomic<bool> m_running{false};
    std::unique_ptr<services::AgentConnectionManager> m_connManager;
};

} // namespace kms::agent
