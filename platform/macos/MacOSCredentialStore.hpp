#pragma once

#include "platform/interface/ICredentialStore.hpp"
#include <string>
#include <mutex>

namespace kms::platform::macos {

class MacOSCredentialStore : public ICredentialStore {
public:
    MacOSCredentialStore() = default;
    ~MacOSCredentialStore() override = default;

    [[nodiscard]] core::Result<void> storeSecret(const std::string& key, const std::string& secret) override;
    [[nodiscard]] core::Result<std::string> retrieveSecret(const std::string& key) override;
    [[nodiscard]] core::Result<void> deleteSecret(const std::string& key) override;
    [[nodiscard]] bool hasSecret(const std::string& key) override;

private:
    static std::string makeServiceKey(const std::string& key);
    mutable std::mutex m_mutex;
};

} // namespace kms::platform::macos