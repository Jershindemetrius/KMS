#pragma once

#include "core/common/Result.hpp"
#include <string>

namespace kms::platform {

class ICredentialStore {
public:
    virtual ~ICredentialStore() = default;

    [[nodiscard]] virtual core::Result<void> storeSecret(const std::string& key, const std::string& secret) = 0;
    [[nodiscard]] virtual core::Result<std::string> retrieveSecret(const std::string& key) = 0;
    [[nodiscard]] virtual core::Result<void> deleteSecret(const std::string& key) = 0;
    [[nodiscard]] virtual bool hasSecret(const std::string& key) = 0;
};

} // namespace kms::platform
