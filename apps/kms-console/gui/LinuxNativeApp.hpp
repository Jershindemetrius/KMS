#pragma once

#include <cstdint>

namespace kms::console::gui {

class LinuxNativeApp {
public:
    static int run(uint16_t httpPort);
    static void stop();
};

} // namespace kms::console::gui
