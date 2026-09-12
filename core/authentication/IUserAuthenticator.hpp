#pragma once

#include "core/common/Result.hpp"
#include "core/common/Types.hpp"
#include <string>

namespace kms::core {

class IUserAuthenticator {
public:
    virtual ~IUserAuthenticator() = default;

    [[nodiscard]] virtual Result<std::string> authenticateUser(
        const std::string& username,
        const std::string& passwordPlaintext
    ) = 0;

    [[nodiscard]] virtual Result<UserRole> validateUserSession(const std::string& sessionToken) = 0;
};

} // namespace kms::core
