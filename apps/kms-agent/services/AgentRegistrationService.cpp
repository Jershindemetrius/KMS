#include "AgentRegistrationService.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/Constants.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/PathManager.hpp"
#include <fstream>
#include <sstream>
#include <cstdio>
#include <cstring>
#include <filesystem>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace kms::agent::services {

AgentRegistrationService::AgentRegistrationService(std::string identityFilePath)
    : m_identityFilePath(std::move(identityFilePath)) {
    if (m_identityFilePath == "configs/device_identity.json" || m_identityFilePath.empty()) {
        const char* envPath = std::getenv("KMS_DEVICE_IDENTITY_PATH");
        if (envPath && std::strlen(envPath) > 0) {
            m_identityFilePath = envPath;
        } else {
            namespace fs = std::filesystem;
            if (!fs::exists("configs") && !fs::exists(m_identityFilePath)) {
                m_identityFilePath = (fs::path(core::PathManager::instance().getConfigDirectory()) / "device_identity.json").string();
            }
        }
    }
    m_deviceInfo.deviceId = loadOrCreatePermanentDeviceId();
    m_deviceInfo = collectDeviceInfo();
}

core::DeviceId AgentRegistrationService::loadOrCreatePermanentDeviceId() {
    auto credStore = platform::PlatformFactory::createCredentialStore();

    auto tryLoadFromFile = [](const std::string& path) -> std::string {
        if (path.empty()) return "";
        std::ifstream inFile(path);
        if (inFile.is_open()) {
            std::stringstream buffer;
            buffer << inFile.rdbuf();
            auto val = core::json::Value::parse(buffer.str());
            if (val.isObject() && val.hasKey("deviceId")) {
                std::string savedId = val["deviceId"].asString();
                if (!savedId.empty()) {
                    return savedId;
                }
            }
        }
        return "";
    };

    // 1. Try reading from the primary identity file path
    std::string existingId = tryLoadFromFile(m_identityFilePath);
    if (!existingId.empty()) {
        KMS_LOG_INFO("Loaded permanent KMS Device ID from vault: " + existingId);
        if (credStore) {
            (void)credStore->storeSecret("agent_permanent_device_id", existingId);
        }
        return existingId;
    }

    std::string fallbackPath = (std::filesystem::path(core::PathManager::instance().getConfigDirectory()) / "device_identity.json").string();

    // 2. Try credential store (secure storage), and sync to identity file if found
    if (credStore) {
        auto secRes = credStore->retrieveSecret("agent_permanent_device_id");
        if (secRes.isOk() && !secRes.value().empty()) {
            KMS_LOG_INFO("Loaded permanent KMS Device ID from secure credential store: " + secRes.value());
            bool saved = persistDeviceId(m_identityFilePath, secRes.value());
            if (!saved && m_identityFilePath != fallbackPath) {
                if (persistDeviceId(fallbackPath, secRes.value())) {
                    m_identityFilePath = fallbackPath;
                }
            }
            return secRes.value();
        }
    }

    // 3. If primary path doesn't exist, check fallback path ONLY IF primary path is inaccessible/unwriteable
    if (m_identityFilePath != fallbackPath) {
        bool primaryWritable = false;
        try {
            auto parent = std::filesystem::path(m_identityFilePath).parent_path();
            if (parent.empty() || std::filesystem::exists(parent)) {
                std::ofstream testOut(m_identityFilePath, std::ios::app);
                if (testOut.is_open()) {
                    primaryWritable = true;
                }
            }
        } catch (...) {}

        if (!primaryWritable) {
            existingId = tryLoadFromFile(fallbackPath);
            if (!existingId.empty()) {
                KMS_LOG_INFO("Loaded permanent KMS Device ID from fallback vault: " + existingId);
                m_identityFilePath = fallbackPath;
                if (credStore) {
                    (void)credStore->storeSecret("agent_permanent_device_id", existingId);
                }
                return existingId;
            }
        }
    }

    // 4. Generate new permanent cryptographic UUIDv4
    std::string newId = core::Uuid::generateV4();
    if (credStore) {
        (void)credStore->storeSecret("agent_permanent_device_id", newId);
    }
    bool saved = persistDeviceId(m_identityFilePath, newId);
    if (!saved && m_identityFilePath != fallbackPath) {
        KMS_LOG_WARN("Primary identity vault inaccessible; falling back to user configuration directory: " + fallbackPath);
        if (persistDeviceId(fallbackPath, newId)) {
            m_identityFilePath = fallbackPath;
        }
    }

    KMS_LOG_INFO("Generated and securely persisted permanent KMS Device ID: " + newId);
    return newId;
}

bool AgentRegistrationService::persistDeviceId(const std::string& identityFilePath, const std::string& deviceId) {
    if (identityFilePath.empty() || deviceId.empty()) {
        return false;
    }
    auto credStore = platform::PlatformFactory::createCredentialStore();
    if (credStore) {
        (void)credStore->storeSecret("agent_permanent_device_id", deviceId);
    }
    core::json::Value val(core::json::Object{});
    val["deviceId"] = deviceId;
    val["created"] = true;


    try {
        if (auto p = std::filesystem::path(identityFilePath).parent_path(); !p.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(p, ec);
        }
        std::string tmpPath = identityFilePath + ".tmp." + core::Uuid::generateV4();
        {
            std::ofstream outFile(tmpPath, std::ios::binary | std::ios::trunc);
            if (!outFile.is_open()) {
                return false;
            }
            std::string s = val.serialize();
            outFile.write(s.data(), s.size());
            outFile.flush();
            if (!outFile.good()) {
                return false;
            }
        }
#ifndef _WIN32
        ::chmod(tmpPath.c_str(), 0600);
#endif
#ifdef _WIN32
        std::wstring wTmp = std::filesystem::path(tmpPath).wstring();
        std::wstring wDest = std::filesystem::path(identityFilePath).wstring();
        if (!MoveFileExW(wTmp.c_str(), wDest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::rename(tmpPath, identityFilePath);
        }
#else
        std::filesystem::rename(tmpPath, identityFilePath);
#endif
        return true;
    } catch (const std::exception& e) {
        KMS_LOG_WARN("Could not atomically write identity vault: " + std::string(e.what()));
        return false;
    }
}

void AgentRegistrationService::updateDeviceId(const core::DeviceId& deviceId) {
    if (deviceId.empty() || deviceId == m_deviceInfo.deviceId) {
        return;
    }
    m_deviceInfo.deviceId = deviceId;
    if (!persistDeviceId(m_identityFilePath, deviceId)) {
        std::string fallbackPath = (std::filesystem::path(core::PathManager::instance().getConfigDirectory()) / "device_identity.json").string();
        if (m_identityFilePath != fallbackPath) {
            if (persistDeviceId(fallbackPath, deviceId)) {
                m_identityFilePath = fallbackPath;
            }
        }
    }
    KMS_LOG_INFO("Adopted canonical KMS Device ID from server: " + deviceId);
}

core::DeviceInfo AgentRegistrationService::collectDeviceInfo() {
    auto sysInfo = platform::PlatformFactory::createSystemInfo();
    if (!sysInfo) {
        KMS_LOG_ERROR("Registration identity incomplete: PlatformFactory::createSystemInfo() returned null - refusing to proceed with empty identity");
        return m_deviceInfo;
    }
    {
        if (!m_customHostname.empty()) {
            m_deviceInfo.hostname = m_customHostname;
        } else {
            m_deviceInfo.hostname = sysInfo->getHostname();
        }
        std::string cleanHost;
        for (char ch : m_deviceInfo.hostname) {
            if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' || ch == '_' || ch == '.') {
                cleanHost += ch;
            } else if (ch == ' ' || ch == '\t') {
                cleanHost += '-';
            }
        }
        m_deviceInfo.hostname = cleanHost.empty() ? "Workstation" : cleanHost;

        m_deviceInfo.macAddresses.clear();
        for (const auto& rawMac : sysInfo->getMacAddresses()) {
            std::string norm = core::normalizeMac(rawMac);
            if (!norm.empty()) {
                m_deviceInfo.macAddresses.push_back(norm);
            }
        }
        auto ips = sysInfo->getIpAddresses();
        m_deviceInfo.currentIpAddress = ips.empty() ? "" : ips.front();
        m_deviceInfo.osType = sysInfo->getOsType();
        m_deviceInfo.osVersion = sysInfo->getOsVersion();
        m_deviceInfo.cpuArchitecture = sysInfo->getCpuArchitecture();
        m_deviceInfo.agentVersion = core::constants::APP_VERSION;
        m_deviceInfo.capabilities = sysInfo->getCapabilities();
    }
    return m_deviceInfo;
}

core::json::Value AgentRegistrationService::createRegistrationPayload() {
    (void)collectDeviceInfo();
    core::json::Value obj(core::json::Object{});
    obj["deviceId"] = m_deviceInfo.deviceId;
    obj["hostname"] = m_deviceInfo.hostname.empty() ? "KMS-Agent" : m_deviceInfo.hostname;
    std::string ip = m_deviceInfo.currentIpAddress;
    if (ip.empty() || ip == "0.0.0.0") {
        ip = "127.0.0.1";
    }
    obj["currentIp"] = ip;
    obj["os"] = std::string(core::osTypeToString(m_deviceInfo.osType));
    obj["osVersion"] = m_deviceInfo.osVersion;
    obj["cpuArch"] = m_deviceInfo.cpuArchitecture;
    obj["agentVersion"] = m_deviceInfo.agentVersion;

    core::json::Value macs(core::json::Array{});
    for (const auto& mac : m_deviceInfo.macAddresses) {
        std::string norm = core::normalizeMac(mac);
        if (!norm.empty() && norm != "00:00:00:00:00:00" && norm != "ff:ff:ff:ff:ff:ff") {
            macs.push_back(norm);
        }
    }
    if (macs.asArray().empty()) {
        // Never register a hardcoded placeholder MAC (it collides across all
        // NIC-less hosts and breaks server-side MAC matching). Derive a
        // locally-administered temporary identifier from a fresh UUID so the
        // record stays unique until a real NIC appears.
        std::string uuid = core::Uuid::generateV4();
        unsigned h[6] = {0};
        for (size_t i = 0; i < 6 && i < uuid.size(); ++i) {
            h[i] = static_cast<unsigned>(uuid[i * 2] % 256);
        }
        char tmp[32];
        std::snprintf(tmp, sizeof(tmp), "02:%02x:%02x:%02x:%02x:%02x",
                      h[1] & 0xff, h[2] & 0xff, h[3] & 0xff, h[4] & 0xff, h[5] & 0xff);
        std::string fallbackMac = core::normalizeMac(tmp);
        KMS_LOG_WARN("No physical MAC found - using temporary UUID-derived identifier " + fallbackMac + " for this registration only");
        macs.push_back(fallbackMac);
        obj["macAddress"] = fallbackMac;
    } else {
        obj["macAddress"] = macs.asArray().front().asString();
    }
    obj["macAddresses"] = macs;

    core::json::Value caps(core::json::Object{});
    caps["canCaptureScreen"] = m_deviceInfo.capabilities.canCaptureScreen;
    caps["canInjectKeyboard"] = m_deviceInfo.capabilities.canInjectKeyboard;
    caps["canInjectMouse"] = m_deviceInfo.capabilities.canInjectMouse;
    caps["canLockScreen"] = m_deviceInfo.capabilities.canLockScreen;
    caps["canRestrictAppSwitching"] = m_deviceInfo.capabilities.canRestrictAppSwitching;
    caps["canBlockClipboard"] = m_deviceInfo.capabilities.canBlockClipboard;
    obj["capabilities"] = caps;

    return obj;
}

} // namespace kms::agent::services
