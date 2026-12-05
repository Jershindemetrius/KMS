#pragma once

#include <string>
#include <sstream>
#include <iomanip>
#include <vector>
#include <fstream>
#include <random>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif
#elif defined(__APPLE__)
#include <stdlib.h>
#elif defined(__linux__)
#include <sys/random.h>
#include <unistd.h>
#else
#include <unistd.h>
#endif

namespace kms::core {

class Uuid {
public:
    [[nodiscard]] static std::string generateV4() {
        uint8_t bytes[16] = {0};
        bool filled = false;

#ifdef _WIN32
        NTSTATUS status = BCryptGenRandom(nullptr, bytes, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        if (BCRYPT_SUCCESS(status)) filled = true;
#elif defined(__APPLE__)
        arc4random_buf(bytes, 16);
        filled = true;
#elif defined(__linux__)
        ssize_t ret = getrandom(bytes, 16, 0);
        if (ret == 16) filled = true;
#endif

        if (!filled) {
#if !defined(_WIN32)
            std::ifstream urandom("/dev/urandom", std::ios::in | std::ios::binary);
            if (urandom.is_open()) {
                urandom.read(reinterpret_cast<char*>(bytes), 16);
                if (urandom.gcount() == 16) filled = true;
            }
#endif
        }

        if (!filled) {
            // Last-resort fallback: random_device (never emit deterministic zero UUID)
            std::random_device rd;
            for (int i = 0; i < 16; ++i) {
                bytes[i] = static_cast<uint8_t>(rd() & 0xFF);
            }
            filled = true;
        }

        // Set UUID v4 variant & version bits per RFC 4122
        bytes[6] = (bytes[6] & 0x0F) | 0x40; // Version 4
        bytes[8] = (bytes[8] & 0x3F) | 0x80; // Variant 1

        std::stringstream ss;
        ss << std::hex << std::setfill('0');
        for (int i = 0; i < 16; ++i) {
            if (i == 4 || i == 6 || i == 8 || i == 10) {
                ss << "-";
            }
            ss << std::setw(2) << static_cast<int>(bytes[i]);
        }
        return ss.str();
    }
};

} // namespace kms::core
