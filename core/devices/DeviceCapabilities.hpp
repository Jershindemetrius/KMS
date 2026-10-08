#pragma once

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

namespace kms::core {

struct DeviceCapabilities {
    bool canCaptureScreen{false};
    bool canInjectKeyboard{false};
    bool canInjectMouse{false};
    bool canRestrictAppSwitching{false};
    bool canBlockClipboard{false};
    bool canLockScreen{false};
    bool canEnumerateProcesses{false};
    bool canTerminateProcess{false};
    bool hasAdminPrivileges{false};
};

} // namespace kms::core
