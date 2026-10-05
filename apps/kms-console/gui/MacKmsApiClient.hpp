#pragma once

#include <string>
#include <cstdint>

namespace kms::gui {

class MacKmsApiClient {
public:
    static MacKmsApiClient& instance();
    
    // Configure server endpoint
    void setServerEndpoint(const std::string& host, uint16_t port);
    
    // TODO: Add macOS-specific API client methods
    
private:
    MacKmsApiClient() = default;
    std::string m_serverHost = "127.0.0.1";
    uint16_t m_serverPort = 8080;
};

}  // namespace kms::gui
