// Console GUI implementation stub
// This file references the shared GUI implementation from kms-server
// For now, we reuse the existing NativeDesktopApp from server
// In future phases, this can be separated into platform-specific implementations

#include "NativeDesktopApp.hpp"
#include "core/logging/Logger.hpp"

namespace kms::gui {

int NativeDesktopApp::run(uint16_t serverPort) {
    KMS_LOG_INFO("Launching KMS Console GUI (server port: " + std::to_string(serverPort) + ")");
    
    // TODO: Implement platform-specific console GUI
    // This is a stub for Phase B
    // The actual implementation will launch the native window and connect via KmsApiClient
    
    KMS_LOG_INFO("Console GUI stub - waiting for implementation");
    return 0;
}

}  // namespace kms::gui
