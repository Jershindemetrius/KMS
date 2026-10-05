#pragma once

#include "apps/kms-console/config/ConsoleConfig.hpp"
#include <memory>
#include <atomic>

namespace kms::console {

class ConsoleApplication {
public:
    ConsoleApplication();
    ~ConsoleApplication();

    // Main entry point
    int run(int argc, char* argv[]);

private:
    config::ConsoleConfig m_config;
    std::atomic<bool> m_running{false};

    // Parse command-line arguments
    void parseArguments(int argc, char* argv[]);

    // Initialize console subsystems
    bool initialize();

    // Shutdown console subsystems
    void shutdown();

    // Launch native GUI (does NOT start a server)
    bool launchGui();
};

}  // namespace kms::console
