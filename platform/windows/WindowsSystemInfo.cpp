#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

#include "WindowsSystemInfo.hpp"
#include <iomanip>
#include <sstream>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace kms::platform::windows {

std::string WindowsSystemInfo::getHostname() {
    char buffer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = sizeof(buffer);
    if (GetComputerNameA(buffer, &size)) {
        return std::string(buffer);
    }
    return "Unknown-Windows-Host";
}

std::vector<std::string> WindowsSystemInfo::getMacAddresses() {
    std::vector<std::string> macs;
    ULONG outBufLen = 15000;
    std::vector<BYTE> buffer(outBufLen);
    PIP_ADAPTER_ADDRESSES pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());

    DWORD ret = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, nullptr, pAddresses, &outBufLen);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(outBufLen);
        pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        ret = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, nullptr, pAddresses, &outBufLen);
    }

    if (ret == NO_ERROR) {
        for (PIP_ADAPTER_ADDRESSES curr = pAddresses; curr != nullptr; curr = curr->Next) {
            if (curr->PhysicalAddressLength == 6 && curr->IfType != IF_TYPE_SOFTWARE_LOOPBACK) {
                std::stringstream ss;
                for (ULONG i = 0; i < curr->PhysicalAddressLength; ++i) {
                    if (i > 0) ss << ":";
                    ss << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(curr->PhysicalAddress[i]);
                }
                macs.push_back(ss.str());
            }
        }
    }

    if (macs.empty()) {
        macs.push_back("00:00:00:00:00:00");
    }
    return macs;
}

std::vector<std::string> WindowsSystemInfo::getIpAddresses() {
    std::vector<std::string> ips;
    ULONG outBufLen = 15000;
    std::vector<BYTE> buffer(outBufLen);
    PIP_ADAPTER_ADDRESSES pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());

    // First query IPv4 addresses
    DWORD ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, pAddresses, &outBufLen);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(outBufLen);
        pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, pAddresses, &outBufLen);
    }

    if (ret == NO_ERROR) {
        for (PIP_ADAPTER_ADDRESSES curr = pAddresses; curr != nullptr; curr = curr->Next) {
            if (curr->OperStatus == IfOperStatusUp && curr->IfType != IF_TYPE_SOFTWARE_LOOPBACK) {
                for (PIP_ADAPTER_UNICAST_ADDRESS unicast = curr->FirstUnicastAddress; unicast != nullptr; unicast = unicast->Next) {
                    if (unicast->Address.lpSockaddr && unicast->Address.lpSockaddr->sa_family == AF_INET) {
                        sockaddr_in* sa_in = reinterpret_cast<sockaddr_in*>(unicast->Address.lpSockaddr);
                        char ipStr[INET_ADDRSTRLEN] = {0};
                        inet_ntop(AF_INET, &(sa_in->sin_addr), ipStr, sizeof(ipStr));
                        std::string sIp(ipStr);
                        if (!sIp.empty() && sIp.rfind("127.", 0) != 0 && sIp.rfind("169.254.", 0) != 0) {
                            ips.push_back(sIp);
                        }
                    }
                }
            }
        }
    }

    // Fallback query AF_UNSPEC if no IPv4 addresses found
    if (ips.empty()) {
        buffer.resize(15000);
        outBufLen = static_cast<ULONG>(buffer.size());
        pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        if (GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, nullptr, pAddresses, &outBufLen) == NO_ERROR) {
            for (PIP_ADAPTER_ADDRESSES curr = pAddresses; curr != nullptr; curr = curr->Next) {
                if (curr->OperStatus == IfOperStatusUp && curr->IfType != IF_TYPE_SOFTWARE_LOOPBACK) {
                    for (PIP_ADAPTER_UNICAST_ADDRESS unicast = curr->FirstUnicastAddress; unicast != nullptr; unicast = unicast->Next) {
                        if (!unicast->Address.lpSockaddr) continue;
                        char ipStr[INET6_ADDRSTRLEN] = {0};
                        if (unicast->Address.lpSockaddr->sa_family == AF_INET) {
                            sockaddr_in* sa_in = reinterpret_cast<sockaddr_in*>(unicast->Address.lpSockaddr);
                            inet_ntop(AF_INET, &(sa_in->sin_addr), ipStr, sizeof(ipStr));
                            ips.push_back(ipStr);
                        } else if (unicast->Address.lpSockaddr->sa_family == AF_INET6) {
                            sockaddr_in6* sa_in6 = reinterpret_cast<sockaddr_in6*>(unicast->Address.lpSockaddr);
                            inet_ntop(AF_INET6, &(sa_in6->sin6_addr), ipStr, sizeof(ipStr));
                            std::string sIp(ipStr);
                            size_t pctPos = sIp.find('%');
                            if (pctPos != std::string::npos) sIp = sIp.substr(0, pctPos);
                            if (!sIp.empty()) ips.push_back(sIp);
                        }
                    }
                }
            }
        }
    }

    if (ips.empty()) {
        ips.push_back("127.0.0.1");
    }
    return ips;
}

core::OperatingSystemType WindowsSystemInfo::getOsType() {
    return core::OperatingSystemType::Windows;
}

std::string WindowsSystemInfo::getOsVersion() {
    return "Microsoft Windows 10/11 x64";
}

std::string WindowsSystemInfo::getCpuArchitecture() {
    SYSTEM_INFO sysInfo;
    GetNativeSystemInfo(&sysInfo);
    switch (sysInfo.wProcessorArchitecture) {
        case PROCESSOR_ARCHITECTURE_AMD64: return "x86_64";
        case PROCESSOR_ARCHITECTURE_ARM64: return "ARM64";
        case PROCESSOR_ARCHITECTURE_INTEL: return "x86";
        default: return "Unknown";
    }
}

core::DeviceCapabilities WindowsSystemInfo::getCapabilities() {
    core::DeviceCapabilities caps;
    caps.canCaptureScreen = true;
    caps.canInjectKeyboard = true;
    caps.canInjectMouse = true;
    caps.canRestrictAppSwitching = true;
    caps.canBlockClipboard = true;
    caps.canLockScreen = true;
    caps.canEnumerateProcesses = true;
    caps.canTerminateProcess = true;
    caps.hasAdminPrivileges = true;
    return caps;
}

} // namespace kms::platform::windows
#endif
