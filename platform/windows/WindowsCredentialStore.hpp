#pragma once

#include "platform/interface/ICredentialStore.hpp"
#include <string>
#include <mutex>
#include <filesystem>

namespace kms::platform::windows {

class WindowsCredentialStore : public ICredentialStore {
public:
    explicit WindowsCredentialStore(std::string vaultDirectory = "");
    ~WindowsCredentialStore() override = default;

    [[nodiscard]] core::Result<void> storeSecret(const std::string& key, const std::string& secret) override;
    [[nodiscard]] core::Result<std::string> retrieveSecret(const std::string& key) override;
    [[nodiscard]] core::Result<void> deleteSecret(const std::string& key) override;
    [[nodiscard]] bool hasSecret(const std::string& key) override;

    void setVaultDirectory(const std::string& dir);

private:
    [[nodiscard]] std::filesystem::path getSecretPath(const std::string& key) const;

    std::string m_vaultDir;
    mutable std::mutex m_mutex;
};

} // namespace kms::platform::windows
