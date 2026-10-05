// macOS-specific KMS API client implementation stub
// Uses NSURLSession for native HTTP/HTTPS communication

#include "MacKmsApiClient.hpp"
#include "core/logging/Logger.hpp"

namespace kms::gui {

MacKmsApiClient& MacKmsApiClient::instance() {
    static MacKmsApiClient singleton;
    return singleton;
}

void MacKmsApiClient::setServerEndpoint(const std::string& host, uint16_t port) {
    m_serverHost = host;
    m_serverPort = port;
    KMS_LOG_INFO("macOS API client configured for: " + host + ":" + std::to_string(port));
}

}  // namespace kms::gui
