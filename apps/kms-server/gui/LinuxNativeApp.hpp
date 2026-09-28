#pragma once

#include <cstdint>

namespace kms::server::gui {

class LinuxNativeApp {
public:
    static int run(uint16_t httpPort);
    static void stop();
};

} // namespace kms::server::gui
