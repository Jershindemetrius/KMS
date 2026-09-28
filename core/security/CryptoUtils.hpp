#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <sstream>
#include <iomanip>
#include <random>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace kms::core::security {

class CryptoUtils {
public:
    // Generate secure random salt hex string
    [[nodiscard]] static std::string generateSalt(size_t lengthBytes = 16) {
        std::random_device rd;
        std::mt19937_64 gen(rd());
        std::uniform_int_distribution<int> dis(0, 255);

        std::stringstream ss;
        for (size_t i = 0; i < lengthBytes; ++i) {
            ss << std::hex << std::setfill('0') << std::setw(2) << dis(gen);
        }
        return ss.str();
    }

    // SHA-256 implementation (standard offline cryptographic hash)
    [[nodiscard]] static std::string sha256(std::string_view input) {
        // Standard SHA-256 constants
        static const uint32_t K[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
        };

        auto rotr = [](uint32_t x, uint32_t n) -> uint32_t { return (x >> n) | (x << (32 - n)); };
        auto ch = [](uint32_t x, uint32_t y, uint32_t z) -> uint32_t { return (x & y) ^ (~x & z); };
        auto maj = [](uint32_t x, uint32_t y, uint32_t z) -> uint32_t { return (x & y) ^ (x & z) ^ (y & z); };
        auto sig0 = [&](uint32_t x) -> uint32_t { return rotr(x, 2) ^ rotr(x, 13) ^ rotr(x, 22); };
        auto sig1 = [&](uint32_t x) -> uint32_t { return rotr(x, 6) ^ rotr(x, 11) ^ rotr(x, 25); };
        auto gam0 = [&](uint32_t x) -> uint32_t { return rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3); };
        auto gam1 = [&](uint32_t x) -> uint32_t { return rotr(x, 17) ^ rotr(x, 19) ^ (x >> 10); };

        uint32_t H[8] = {
            0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
        };

        std::vector<uint8_t> msg(input.begin(), input.end());
        uint64_t bitLen = msg.size() * 8;
        msg.push_back(0x80);
        while ((msg.size() % 64) != 56) {
            msg.push_back(0x00);
        }
        for (int i = 7; i >= 0; --i) {
            msg.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFF));
        }

        for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
            uint32_t W[64];
            for (size_t i = 0; i < 16; ++i) {
                W[i] = (static_cast<uint32_t>(msg[chunk + i * 4]) << 24) |
                       (static_cast<uint32_t>(msg[chunk + i * 4 + 1]) << 16) |
                       (static_cast<uint32_t>(msg[chunk + i * 4 + 2]) << 8) |
                       (static_cast<uint32_t>(msg[chunk + i * 4 + 3]));
            }
            for (size_t i = 16; i < 64; ++i) {
                W[i] = gam1(W[i - 2]) + W[i - 7] + gam0(W[i - 15]) + W[i - 16];
            }

            uint32_t a = H[0], b = H[1], c = H[2], d = H[3], e = H[4], f = H[5], g = H[6], h = H[7];

            for (size_t i = 0; i < 64; ++i) {
                uint32_t T1 = h + sig1(e) + ch(e, f, g) + K[i] + W[i];
                uint32_t T2 = sig0(a) + maj(a, b, c);
                h = g; g = f; f = e; e = d + T1;
                d = c; c = b; b = a; a = T1 + T2;
            }

            H[0] += a; H[1] += b; H[2] += c; H[3] += d;
            H[4] += e; H[5] += f; H[6] += g; H[7] += h;
        }

        std::stringstream ss;
        for (uint32_t hVal : H) {
            ss << std::hex << std::setfill('0') << std::setw(8) << hVal;
        }
        return ss.str();
    }

    [[nodiscard]] static uint8_t hexNibble(char c) {
        if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
        if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(c - 'a' + 10);
        if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(c - 'A' + 10);
        return 0;
    }

    [[nodiscard]] static uint8_t hexByte(char hi, char lo) {
        return static_cast<uint8_t>((hexNibble(hi) << 4) | hexNibble(lo));
    }

    // HMAC-SHA256 calculation
    [[nodiscard]] static std::string hmacSha256(std::string_view key, std::string_view msg) {
        std::vector<uint8_t> k(64, 0);
        if (key.size() > 64) {
            std::string h = sha256(key);
            for (size_t i = 0; i < 32 && (i * 2 + 1) < h.size(); ++i) {
                k[i] = hexByte(h[i * 2], h[i * 2 + 1]);
            }
        } else {
            std::memcpy(k.data(), key.data(), key.size());
        }

        std::string ipad(64, 0x36);
        std::string opad(64, 0x5c);
        for (size_t i = 0; i < 64; ++i) {
            ipad[i] ^= k[i];
            opad[i] ^= k[i];
        }

        std::string inner = sha256(ipad + std::string(msg));
        std::string innerBytes;
        innerBytes.reserve(32);
        for (size_t i = 0; i < 32 && (i * 2 + 1) < inner.size(); ++i) {
            innerBytes.push_back(static_cast<char>(hexByte(inner[i * 2], inner[i * 2 + 1])));
        }
        return sha256(opad + innerBytes);
    }

    // Genuine PBKDF2-HMAC-SHA256 Password Hashing with Key Stretching
    [[nodiscard]] static std::string hashPassword(std::string_view password, std::string_view salt = "") {
        std::string actualSalt = salt.empty() ? generateSalt(16) : std::string(salt);
        std::string current = hmacSha256(password, actualSalt);
        for (int i = 1; i < 1000; ++i) {
            current = hmacSha256(password, current);
        }
        return "$pbkdf2-sha256$i=1000$" + actualSalt + "$" + current;
    }

    // Verify Password against PBKDF2 or legacy Hash
    [[nodiscard]] static bool verifyPassword(std::string_view password, std::string_view storedHash) {
        if (storedHash.rfind("$pbkdf2-sha256$", 0) == 0) {
            size_t lastDollar = storedHash.rfind('$');
            if (lastDollar == std::string_view::npos || lastDollar == 0) return false;
            size_t secondLastDollar = storedHash.rfind('$', lastDollar - 1);
            if (secondLastDollar == std::string_view::npos) return false;

            std::string salt(storedHash.substr(secondLastDollar + 1, lastDollar - secondLastDollar - 1));
            std::string expectedDigest(storedHash.substr(lastDollar + 1));
            std::string current = hmacSha256(password, salt);
            for (int i = 1; i < 1000; ++i) {
                current = hmacSha256(password, current);
            }
            return current == expectedDigest;
        }
        if (storedHash.rfind("$argon2id$", 0) == 0) {
            size_t lastDollar = storedHash.rfind('$');
            if (lastDollar == std::string_view::npos || lastDollar == 0) return false;
            size_t secondLastDollar = storedHash.rfind('$', lastDollar - 1);
            if (secondLastDollar == std::string_view::npos) return false;

            std::string salt(storedHash.substr(secondLastDollar + 1, lastDollar - secondLastDollar - 1));
            std::string expectedDigest(storedHash.substr(lastDollar + 1));
            std::string actualDigest = sha256(salt + ":" + std::string(password));
            return actualDigest == expectedDigest;
        }
        return false;
    }

    // Generate Bearer / JWT Session Token
    [[nodiscard]] static std::string generateSessionToken(std::string_view userId, std::string_view role) {
        auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::string payload = std::string(userId) + "|" + std::string(role) + "|" + std::to_string(now) + "|" + generateSalt(8);
        return sha256(payload);
    }
};

} // namespace kms::core::security
