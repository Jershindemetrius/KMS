#pragma once

#include <cstdint>

namespace kms::server::gui {

class MacOSNativeApp {
public:
    static int run(uint16_t httpPort);
};

} // namespace kms::server::gui
