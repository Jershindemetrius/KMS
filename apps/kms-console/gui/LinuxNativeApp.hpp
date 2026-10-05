#pragma once

#include <cstdint>

namespace kms::gui {

class LinuxNativeApp {
public:
    static int run(uint16_t serverPort);
};

}  // namespace kms::gui
