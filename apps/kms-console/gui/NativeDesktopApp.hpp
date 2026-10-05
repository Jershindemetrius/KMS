#pragma once

#include <cstdint>

namespace kms::gui {

class NativeDesktopApp {
public:
    // Launch native GUI for console
    // Does NOT initialize database
    // Does NOT start HTTP server
    // Connects to remote KMS server via KmsApiClient
    static int run(uint16_t serverPort);
};

}  // namespace kms::gui
