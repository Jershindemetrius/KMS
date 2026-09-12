#pragma once

#include <string>
#include <random>
#include <sstream>
#include <iomanip>

namespace kms::core {

class Uuid {
public:
    [[nodiscard]] static std::string generateV4() {
        std::random_device rd;
        std::mt19937_64 gen(rd());
        std::uniform_int_distribution<uint64_t> dis;

        uint64_t part1 = dis(gen);
        uint64_t part2 = dis(gen);

        // Set UUID v4 variant & version bits
        part1 = (part1 & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL; // version 4
        part2 = (part2 & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL; // variant 1

        std::stringstream ss;
        ss << std::hex << std::setfill('0')
           << std::setw(8) << ((part1 >> 32) & 0xFFFFFFFF) << "-"
           << std::setw(4) << ((part1 >> 16) & 0xFFFF) << "-"
           << std::setw(4) << (part1 & 0xFFFF) << "-"
           << std::setw(4) << ((part2 >> 48) & 0xFFFF) << "-"
           << std::setw(12) << (part2 & 0xFFFFFFFFFFFFULL);

        return ss.str();
    }
};

} // namespace kms::core
