#pragma once

#include "core/common/Constants.hpp"
#include "core/common/Types.hpp"
#include <string>
#include <vector>
#include <chrono>

namespace kms::core {

enum class PolicyPermission {
    Allow,
    Deny
};

struct LabSessionPolicy {
    std::string policyId;
    std::string policyName;
    
    // Core Monitoring and Control Flags
    bool screenMonitoringEnabled{true};
    int screenMonitoringFps{10};
    int screenMonitoringWidth{1280};
    int screenMonitoringHeight{720};
    PolicyPermission remoteControl{PolicyPermission::Deny};
    PolicyPermission keyboardInput{PolicyPermission::Allow};
    PolicyPermission mouseInput{PolicyPermission::Allow};
    
    // Restrictions
    PolicyPermission appSwitching{PolicyPermission::Allow};
    PolicyPermission clipboardAccess{PolicyPermission::Allow};
    PolicyPermission screenLock{PolicyPermission::Deny};
    
    // Allowed / Blocked Applications
    std::vector<std::string> blockedProcessNames;
    std::vector<std::string> allowedProcessNames; // If non-empty, whitelist mode
    
    // Session Lifespan
    std::chrono::seconds sessionTimeout{7200}; // Default 2 hours

    // Focus mode (single-student live view via QOI)
    bool focusModeEnabled{false};
    int focusWidth{core::constants::FOCUS_WIDTH_DEFAULT};
    int focusHeight{core::constants::FOCUS_HEIGHT_DEFAULT};
    int focusFps{core::constants::FOCUS_FPS_DEFAULT};
};

enum class PolicyLifecycleState {
    NormalMode,
    SessionStarting,
    RestrictedModeActive,
    SessionEnding,
    RestoredNormalMode
};

} // namespace kms::core
