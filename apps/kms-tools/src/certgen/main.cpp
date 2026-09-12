#include "core/common/Constants.hpp"
#include "core/common/Uuid.hpp"
#include "core/logging/Logger.hpp"
#include <iostream>

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    KMS_LOG_INFO(std::string(kms::core::constants::APP_NAME) + " Certificate & Key Utility (Phase 0 Baseline)");
    KMS_LOG_INFO("Generated sample offline certificate UUID: " + kms::core::Uuid::generateV4());
    return 0;
}
