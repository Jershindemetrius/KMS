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
                std::string norm = core::normalizeMac(ss.str());
                if (!norm.empty() && norm != "00:00:00:00:00:00" && norm != "ff:ff:ff:ff:ff:ff" && std::find(macs.begin(), macs.end(), norm) == macs.end()) {
                    macs.push_back(norm);
                }
            }
        }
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

    return ips;
}

core::OperatingSystemType WindowsSystemInfo::getOsType() {
    return core::OperatingSystemType::Windows;
}

std::string WindowsSystemInfo::getOsVersion() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t prodName[256] = {0};
        DWORD prodSize = sizeof(prodName);
        wchar_t dispVer[64] = {0};
        DWORD dispSize = sizeof(dispVer);
        wchar_t buildNum[64] = {0};
        DWORD buildSize = sizeof(buildNum);

        RegQueryValueExW(hKey, L"ProductName", nullptr, nullptr, reinterpret_cast<LPBYTE>(prodName), &prodSize);
        RegQueryValueExW(hKey, L"DisplayVersion", nullptr, nullptr, reinterpret_cast<LPBYTE>(dispVer), &dispSize);
        RegQueryValueExW(hKey, L"CurrentBuildNumber", nullptr, nullptr, reinterpret_cast<LPBYTE>(buildNum), &buildSize);
        RegCloseKey(hKey);

        char pBuf[256] = {0};
        WideCharToMultiByte(CP_UTF8, 0, prodName, -1, pBuf, sizeof(pBuf), nullptr, nullptr);
        std::string res = pBuf;
        if (dispVer[0] != 0) {
            char dBuf[64] = {0};
            WideCharToMultiByte(CP_UTF8, 0, dispVer, -1, dBuf, sizeof(dBuf), nullptr, nullptr);
            res += " " + std::string(dBuf);
        }
        if (buildNum[0] != 0) {
            char bBuf[64] = {0};
            WideCharToMultiByte(CP_UTF8, 0, buildNum, -1, bBuf, sizeof(bBuf), nullptr, nullptr);
            res += " (Build " + std::string(bBuf) + ")";
        }
        if (!res.empty()) return res;
    }
    return "Microsoft Windows";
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

    BOOL isAdmin = FALSE;
    PSID adminGroup = nullptr;
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &adminGroup)) {
        CheckTokenMembership(nullptr, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }
    caps.hasAdminPrivileges = (isAdmin != FALSE);

    // Verify active desktop accessibility dynamically
    HDESK hDesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (hDesk) {
        CloseDesktop(hDesk);
        caps.canCaptureScreen = true;
        caps.canInjectKeyboard = true;
        caps.canInjectMouse = true;
    } else {
        HWND hDesktop = GetDesktopWindow();
        HDC hdc = GetDC(hDesktop);
        if (hdc) {
            caps.canCaptureScreen = (GetDeviceCaps(hdc, BITSPIXEL) > 0);
            ReleaseDC(hDesktop, hdc);
        } else {
            caps.canCaptureScreen = false;
        }
        caps.canInjectKeyboard = false;
        caps.canInjectMouse = false;
    }

    caps.canRestrictAppSwitching = true;
    caps.canBlockClipboard = true;
    caps.canLockScreen = true;
    caps.canEnumerateProcesses = true;
    caps.canTerminateProcess = caps.hasAdminPrivileges;

    return caps;
}

} // namespace kms::platform::windows
#endif
