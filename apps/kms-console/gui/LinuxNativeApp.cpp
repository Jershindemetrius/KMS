// Linux Console GUI implementation stub
// X11-based GUI implementation

#include "LinuxNativeApp.hpp"
#include "core/logging/Logger.hpp"

namespace kms::gui {

int LinuxNativeApp::run(uint16_t serverPort) {
    KMS_LOG_INFO("Launching KMS Console GUI on Linux (server port: " + std::to_string(serverPort) + ")");
    
    // TODO: Implement Linux console GUI using X11
    // This is a stub for Phase B
    // The actual implementation will create an X11 window and connect via KmsApiClient
    
    KMS_LOG_INFO("Linux Console GUI stub - waiting for implementation");
    return 0;
}

}  // namespace kms::gui
