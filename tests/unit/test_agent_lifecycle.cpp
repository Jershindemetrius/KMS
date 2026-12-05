#include "apps/kms-agent/services/AgentDiscoveryService.hpp"
#include "apps/kms-agent/services/AgentRegistrationService.hpp"
#include "apps/kms-agent/services/AgentConnectionManager.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include <iostream>
#include <cstdlib>
#include <filesystem>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

namespace kms::tests {

void testAgentLifecycleAndServices() {
    using namespace agent::services;

    // 1. Test Agent Discovery
    AgentDiscoveryService discovery;
    discovery.setFallbackServer("kms-server.local", "192.168.10.10", 8443);
    discovery.startDiscovery();
    KMS_TEST_CHECK(discovery.isDiscovering(), "AgentDiscoveryService should be discovering");

    auto servers = discovery.getDiscoveredServers();
    KMS_TEST_CHECK(!servers.empty(), "Discovered servers list should not be empty");
    bool foundFallback = false;
    for (const auto& s : servers) {
        if (s.hostname == "kms-server.local" && s.ipAddress == "192.168.10.10" && s.port == 8443) {
            foundFallback = true;
            break;
        }
    }
    KMS_TEST_CHECK(foundFallback, "Configured fallback server must be present in discovered servers");
    discovery.stopDiscovery();
    KMS_TEST_CHECK(!discovery.isDiscovering(), "AgentDiscoveryService should not be discovering after stop");

    // 2. Test Agent Registration & Identity
    std::string testIdentityFile = (std::filesystem::temp_directory_path() / "test_device_identity.json").string();
    std::error_code ecId;
    std::filesystem::remove(testIdentityFile, ecId);

    AgentRegistrationService regService(testIdentityFile);
    auto id = regService.loadOrCreatePermanentDeviceId();
    KMS_TEST_CHECK(!id.empty(), "Permanent device ID should not be empty");
    KMS_TEST_CHECK(id.length() == 36, "Permanent device ID length should be 36");

    auto payload = regService.createRegistrationPayload();
    KMS_TEST_CHECK(payload.isObject(), "Registration payload should be a JSON object");
    KMS_TEST_CHECK(payload["deviceId"].asString() == id, "Payload deviceId should match generated id");
    auto sysInfo = kms::platform::PlatformFactory::createSystemInfo();
    bool expectedCanCapture = sysInfo ? sysInfo->getCapabilities().canCaptureScreen : false;
    KMS_TEST_CHECK(payload["capabilities"]["canCaptureScreen"].asBool() == expectedCanCapture, "Capability canCaptureScreen mismatch");
    (void)expectedCanCapture;

    // Clean up identity file after test
    std::filesystem::remove(testIdentityFile, ecId);

    // 3. Test Agent Connection State Machine
    AgentConnectionManager connMgr;
    KMS_TEST_CHECK(connMgr.getState() == AgentConnectionState::Disconnected, "Initial connection state should be Disconnected");
    connMgr.setServerEndpoint("127.0.0.1", 8080);
    connMgr.start();

    // Deterministic state transition polling without arbitrary flaky sleep
    bool transitioned = false;
    for (int i = 0; i < 100; ++i) {
        if (connMgr.getState() != AgentConnectionState::Disconnected) {
            transitioned = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    KMS_TEST_CHECK(transitioned, "Connection state should transition from Disconnected");

    connMgr.triggerReconnect();
    KMS_TEST_CHECK(connMgr.getState() == AgentConnectionState::Reconnecting, "Connection state should be Reconnecting");
    connMgr.stop();
    KMS_TEST_CHECK(connMgr.getState() == AgentConnectionState::Disconnected, "Connection state should be Disconnected after stop");

    std::cout << "[PASS] testAgentLifecycleAndServices" << std::endl;
}

} // namespace kms::tests
