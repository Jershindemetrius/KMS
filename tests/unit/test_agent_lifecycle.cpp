#include "apps/kms-agent/services/AgentDiscoveryService.hpp"
#include "apps/kms-agent/services/AgentRegistrationService.hpp"
#include "apps/kms-agent/services/AgentConnectionManager.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include <iostream>
#include <cassert>

namespace kms::tests {

void testAgentLifecycleAndServices() {
    using namespace agent::services;

    // 1. Test Agent Discovery
    AgentDiscoveryService discovery;
    discovery.setFallbackServer("kms-server.local", "192.168.10.10", 8443);
    discovery.startDiscovery();
    assert(discovery.isDiscovering());

    auto servers = discovery.getDiscoveredServers();
    assert(!servers.empty());
    assert(servers.front().hostname == "kms-server.local");
    assert(servers.front().ipAddress == "192.168.10.10");
    assert(servers.front().port == 8443);
    discovery.stopDiscovery();
    assert(!discovery.isDiscovering());

    // 2. Test Agent Registration & Identity
    AgentRegistrationService regService("test_device_identity.json");
    auto id = regService.loadOrCreatePermanentDeviceId();
    assert(!id.empty());
    assert(id.length() == 36);

    auto payload = regService.createRegistrationPayload();
    assert(payload.isObject());
    assert(payload["deviceId"].asString() == id);
    auto sysInfo = kms::platform::PlatformFactory::createSystemInfo();
    bool expectedCanCapture = sysInfo ? sysInfo->getCapabilities().canCaptureScreen : false;
    assert(payload["capabilities"]["canCaptureScreen"].asBool() == expectedCanCapture);
    (void)expectedCanCapture;

    // 3. Test Agent Connection State Machine
    AgentConnectionManager connMgr;
    assert(connMgr.getState() == AgentConnectionState::Disconnected);
    connMgr.start();
    // Allow brief time for transition from discovering -> connecting -> online
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    assert(connMgr.getState() != AgentConnectionState::Disconnected);
    connMgr.triggerReconnect();
    assert(connMgr.getState() == AgentConnectionState::Reconnecting);
    connMgr.stop();
    assert(connMgr.getState() == AgentConnectionState::Disconnected);

    std::cout << "[PASS] testAgentLifecycleAndServices" << std::endl;
}

} // namespace kms::tests
