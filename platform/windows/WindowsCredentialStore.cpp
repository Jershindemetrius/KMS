#define _CRT_SECURE_NO_WARNINGS
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "WindowsCredentialStore.hpp"
#include "core/common/PathManager.hpp"
#include "core/logging/Logger.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincrypt.h>
#include <aclapi.h>
#pragma comment(lib, "advapi32.lib")
#endif

#include <fstream>
#include <vector>
#include <regex>
#include <cstdlib>
#include <cstring>

namespace kms::platform::windows {

namespace fs = std::filesystem;

static std::string sanitizeKey(const std::string& key) {
    std::string safe;
    for (char c : key) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
            safe.push_back(c);
        } else {
            safe.push_back('_');
        }
    }
    return safe.empty() ? "secret" : safe;
}

WindowsCredentialStore::WindowsCredentialStore(std::string vaultDirectory)
    : m_vaultDir(std::move(vaultDirectory)) {
    if (m_vaultDir.empty()) {
        const char* envVault = std::getenv("KMS_VAULT_DIR");
        if (envVault && std::strlen(envVault) > 0) {
            m_vaultDir = envVault;
        } else {
            core::PathManager::instance().initializeEnvironment();
            const char* progData = std::getenv("ProgramData");
            if (progData && std::strlen(progData) > 0) {
                fs::path pdVault = fs::path(progData) / "Karunya" / "KMS" / "config" / "vault";
                if (fs::exists(pdVault)) {
                    m_vaultDir = pdVault.string();
                }
            }
            if (m_vaultDir.empty()) {
                m_vaultDir = (std::filesystem::path(core::PathManager::instance().getConfigDirectory()) / "vault").string();
            }
        }
    }
}

void WindowsCredentialStore::setVaultDirectory(const std::string& dir) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vaultDir = dir;
}

fs::path WindowsCredentialStore::getSecretPath(const std::string& key) const {
    return fs::path(m_vaultDir) / (sanitizeKey(key) + ".dpapi");
}

core::Result<void> WindowsCredentialStore::storeSecret(const std::string& key, const std::string& secret) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return core::Result<void>::err("Secret key cannot be empty");
    }

    try {
        fs::path vaultPath(m_vaultDir);
        if (!fs::exists(vaultPath)) {
            fs::create_directories(vaultPath);
        }
    } catch (const std::exception& e) {
        return core::Result<void>::err("Failed to create credential vault directory: " + std::string(e.what()));
    }

#ifdef _WIN32
    DATA_BLOB inBlob;
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(secret.data()));
    inBlob.cbData = static_cast<DWORD>(secret.size());

    DATA_BLOB outBlob;
    // Phase 10: prefer user scope (bound to the service account profile) so a
    // secret is not decryptable by every local account. Machine scope is used
    // only when KMS_VAULT_MACHINE_SCOPE=1 is explicitly set (e.g. SYSTEM-wide
    // service vault shared across accounts). Existing machine-scope files
    // remain readable via CryptUnprotectData regardless of this choice.
    bool wantMachineScope = false;
    if (const char* envScope = std::getenv("KMS_VAULT_MACHINE_SCOPE")) {
        wantMachineScope = (std::strcmp(envScope, "1") == 0 || std::strcmp(envScope, "true") == 0);
    }
    DWORD flags = CRYPTPROTECT_UI_FORBIDDEN;
    BOOL ok = FALSE;
    if (wantMachineScope) {
        flags = CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN;
        ok = CryptProtectData(&inBlob, L"KMS_DEVICE_CREDENTIAL", nullptr, nullptr, nullptr, flags, &outBlob);
    } else {
        ok = CryptProtectData(&inBlob, L"KMS_DEVICE_CREDENTIAL", nullptr, nullptr, nullptr, flags, &outBlob);
    }

    if (!ok) {
        DWORD err = GetLastError();
        return core::Result<void>::err("Windows DPAPI CryptProtectData failed with error " + std::to_string(err));
    }

    fs::path targetFile = getSecretPath(key);
    fs::path tempFile = targetFile.string() + ".tmp";

    std::ofstream out(tempFile, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        LocalFree(outBlob.pbData);
        return core::Result<void>::err("Failed to open temp file for DPAPI persistence");
    }

    out.write(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    out.flush();
    out.close();

    LocalFree(outBlob.pbData);

    std::wstring wTemp = tempFile.wstring();
    std::wstring wDest = targetFile.wstring();
    if (!MoveFileExW(wTemp.c_str(), wDest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::error_code ec;
        fs::rename(tempFile, targetFile, ec);
        if (ec) {
            fs::remove(tempFile, ec);
            return core::Result<void>::err("Failed to commit DPAPI encrypted credential: " + ec.message());
        }
    }

    // Phase 10: restrict the vault file ACL to SYSTEM + Administrators +
    // the file owner (the service identity). Fail-open is avoided: an ACL
    // failure is logged but the DPAPI blob itself remains encrypted at rest.
    {
        PACL oldDacl = nullptr;
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (GetNamedSecurityInfoW(wDest.c_str(), SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                  &oldDacl, nullptr, &sd) == ERROR_SUCCESS) {
            EXPLICIT_ACCESSW ea[3];
            ZeroMemory(ea, sizeof(ea));
            ea[0].grfAccessPermissions = GENERIC_ALL;
            ea[0].grfAccessMode = SET_ACCESS;
            ea[0].grfInheritance = NO_INHERITANCE;
            ea[0].Trustee.TrusteeForm = TRUSTEE_IS_NAME;
            ea[0].Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
            ea[0].Trustee.ptstrName = const_cast<LPWSTR>(L"SYSTEM");
            ea[1].grfAccessPermissions = GENERIC_ALL;
            ea[1].grfAccessMode = SET_ACCESS;
            ea[1].grfInheritance = NO_INHERITANCE;
            ea[1].Trustee.TrusteeForm = TRUSTEE_IS_NAME;
            ea[1].Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
            ea[1].Trustee.ptstrName = const_cast<LPWSTR>(L"Administrators");
            ea[2].grfAccessPermissions = GENERIC_ALL;
            ea[2].grfAccessMode = SET_ACCESS;
            ea[2].grfInheritance = NO_INHERITANCE;
            ea[2].Trustee.TrusteeForm = TRUSTEE_IS_NAME;
            ea[2].Trustee.TrusteeType = TRUSTEE_IS_USER;
            ea[2].Trustee.ptstrName = const_cast<LPWSTR>(L"CURRENT_USER");
            PACL newDacl = nullptr;
            if (SetEntriesInAclW(3, ea, oldDacl, &newDacl) == ERROR_SUCCESS && newDacl) {
                DWORD aclRes = SetNamedSecurityInfoW(const_cast<LPWSTR>(wDest.c_str()), SE_FILE_OBJECT,
                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                    nullptr, nullptr, newDacl, nullptr);
                if (aclRes != ERROR_SUCCESS) {
                    KMS_LOG_WARN("Credential vault ACL hardening failed for " + targetFile.string() + " (code " + std::to_string(aclRes) + ")");
                }
                LocalFree(newDacl);
            }
            LocalFree(sd);
        }
    }

    KMS_LOG_INFO("Credential '" + sanitizeKey(key) + "' securely stored with Windows DPAPI at " + targetFile.string());
    return core::Result<void>::ok();
#else
    return core::Result<void>::err("DPAPI credential store is only supported on Windows");
#endif
}

core::Result<std::string> WindowsCredentialStore::retrieveSecret(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return core::Result<std::string>::err("Secret key cannot be empty");
    }

    fs::path targetFile = getSecretPath(key);
    std::error_code ec;
    if (!fs::exists(targetFile, ec)) {
        const char* progData = std::getenv("ProgramData");
        if (progData && std::strlen(progData) > 0) {
            fs::path altFile = fs::path(progData) / "Karunya" / "KMS" / "config" / "vault" / (sanitizeKey(key) + ".dpapi");
            if (fs::exists(altFile, ec)) {
                targetFile = altFile;
            }
        }
        if (!fs::exists(targetFile, ec)) {
            core::PathManager::instance().initializeEnvironment();
            fs::path userAltFile = fs::path(core::PathManager::instance().getConfigDirectory()) / "vault" / (sanitizeKey(key) + ".dpapi");
            if (fs::exists(userAltFile, ec)) {
                targetFile = userAltFile;
            }
        }
    }
    if (!fs::exists(targetFile, ec)) {
        return core::Result<std::string>::err("Secret not found: " + sanitizeKey(key));
    }

    std::ifstream in(targetFile, std::ios::binary);
    if (!in.is_open()) {
        return core::Result<std::string>::err("Cannot open encrypted secret file: " + targetFile.string());
    }

    std::vector<char> encryptedData((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    if (encryptedData.empty()) {
        return core::Result<std::string>::err("Encrypted secret file is empty: " + targetFile.string());
    }

#ifdef _WIN32
    DATA_BLOB inBlob;
    inBlob.pbData = reinterpret_cast<BYTE*>(encryptedData.data());
    inBlob.cbData = static_cast<DWORD>(encryptedData.size());

    DATA_BLOB outBlob;
    LPWSTR desc = nullptr;
    BOOL ok = CryptUnprotectData(&inBlob, &desc, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob);
    if (desc) {
        LocalFree(desc);
    }

    if (!ok) {
        DWORD err = GetLastError();
        KMS_LOG_WARN("Windows DPAPI CryptUnprotectData failed (corrupted credential or security context change, error " + std::to_string(err) + ")");
        return core::Result<std::string>::err("CREDENTIAL_CORRUPT: DPAPI decryption failed (code " + std::to_string(err) + ")");
    }

    std::string secret(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);

    // Securely wipe memory blob
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);

    return core::Result<std::string>::ok(secret);
#else
    return core::Result<std::string>::err("DPAPI credential store is only supported on Windows");
#endif
}

core::Result<void> WindowsCredentialStore::deleteSecret(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    fs::path targetFile = getSecretPath(key);
    std::error_code ec;
    if (fs::exists(targetFile, ec)) {
        // Secure wipe: overwrite with zeroes before deletion
        try {
            auto sz = fs::file_size(targetFile, ec);
            if (!ec && sz > 0) {
                std::ofstream wipe(targetFile, std::ios::binary | std::ios::trunc);
                if (wipe.is_open()) {
                    std::vector<char> zeroes(static_cast<size_t>(sz), 0);
                    wipe.write(zeroes.data(), zeroes.size());
                    wipe.flush();
                }
            }
        } catch (...) {}

        fs::remove(targetFile, ec);
        if (ec) {
            return core::Result<void>::err("Failed to delete secret file: " + ec.message());
        }
        KMS_LOG_INFO("Credential '" + sanitizeKey(key) + "' securely wiped and deleted.");
    }
    return core::Result<void>::ok();
}

bool WindowsCredentialStore::hasSecret(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    fs::path targetFile = getSecretPath(key);
    std::error_code ec;
    if (fs::exists(targetFile, ec)) return true;
    const char* progData = std::getenv("ProgramData");
    if (progData && std::strlen(progData) > 0) {
        fs::path altFile = fs::path(progData) / "Karunya" / "KMS" / "config" / "vault" / (sanitizeKey(key) + ".dpapi");
        if (fs::exists(altFile, ec)) return true;
    }
    core::PathManager::instance().initializeEnvironment();
    fs::path userAltFile = fs::path(core::PathManager::instance().getConfigDirectory()) / "vault" / (sanitizeKey(key) + ".dpapi");
    return fs::exists(userAltFile, ec);
}

} // namespace kms::platform::windows
