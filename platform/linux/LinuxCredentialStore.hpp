#pragma once

#include "platform/interface/ICredentialStore.hpp"
#include <string>
#include <mutex>
#include <filesystem>

namespace kms::platform::linux_pal {

class LinuxCredentialStore : public ICredentialStore {
public:
    explicit LinuxCredentialStore(std::string vaultDirectory = "");
    ~LinuxCredentialStore() override = default;

    [[nodiscard]] core::Result<void> storeSecret(const std::string& key, const std::string& secret) override;
    [[nodiscard]] core::Result<std::string> retrieveSecret(const std::string& key) override;
    [[nodiscard]] core::Result<void> deleteSecret(const std::string& key) override;
    [[nodiscard]] bool hasSecret(const std::string& key) override;

    void setVaultDirectory(const std::string& dir);

private:
    [[nodiscard]] std::filesystem::path getSecretPath(const std::string& key) const;
    [[nodiscard]] core::Result<void> validateFilePermissions(const std::filesystem::path& file) const;
    [[nodiscard]] core::Result<void> ensureVaultDirectory() const;

    std::string m_vaultDir;
    mutable std::mutex m_mutex;
};

} // namespace kms::platform::linux_pal