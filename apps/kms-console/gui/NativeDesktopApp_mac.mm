// macOS Console GUI implementation stub
// Objective-C++ implementation for macOS
// References shared MacKmsApiClient for API communication

#include "NativeDesktopApp.hpp"
#include "core/logging/Logger.hpp"

namespace kms::gui {

int NativeDesktopApp::run(uint16_t serverPort) {
    KMS_LOG_INFO("Launching KMS Console GUI on macOS (server port: " + std::to_string(serverPort) + ")");
    
    // TODO: Implement macOS console GUI using AppKit
    // This is a stub for Phase B
    // The actual implementation will use NSWindow and connect via MacKmsApiClient
    
    KMS_LOG_INFO("macOS Console GUI stub - waiting for implementation");
    return 0;
}

}  // namespace kms::gui
