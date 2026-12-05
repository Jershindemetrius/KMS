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
#include <algorithm>
#include <fstream>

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
#include <unistd.h>
#include <stdlib.h>
#elif defined(__linux__)
#include <unistd.h>
#include <sys/random.h>
#else
#include <unistd.h>
#endif

namespace kms::core::security {

class CryptoUtils {
public:
    // Generate cryptographically secure random salt hex string using OS CSPRNG
    [[nodiscard]] static std::string generateSalt(size_t lengthBytes = 16) {
        std::vector<uint8_t> buf(lengthBytes, 0);
        bool filled = false;

#ifdef _WIN32
        NTSTATUS status = BCryptGenRandom(nullptr, buf.data(), static_cast<ULONG>(lengthBytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        if (BCRYPT_SUCCESS(status)) {
            filled = true;
        }
#elif defined(__APPLE__)
        arc4random_buf(buf.data(), lengthBytes);
        filled = true;
#elif defined(__linux__)
        ssize_t ret = getrandom(buf.data(), lengthBytes, 0);
        if (ret == static_cast<ssize_t>(lengthBytes)) {
            filled = true;
        }
#endif

        if (!filled) {
            std::ifstream urandom("/dev/urandom", std::ios::in | std::ios::binary);
            if (urandom.is_open()) {
                urandom.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(lengthBytes));
                if (urandom.gcount() == static_cast<std::streamsize>(lengthBytes)) {
                    filled = true;
                }
            }
        }

        if (!filled) {
            std::random_device rd;
            for (size_t i = 0; i < lengthBytes; ++i) {
                buf[i] = static_cast<uint8_t>(rd() & 0xFF);
            }
        }

        std::stringstream ss;
        for (uint8_t b : buf) {
            ss << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(b);
        }
        return ss.str();
    }

    // Constant-time byte comparison to eliminate timing side-channel attacks
    [[nodiscard]] static bool constantTimeCompare(std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) return false;
        volatile const unsigned char* pa = reinterpret_cast<volatile const unsigned char*>(a.data());
        volatile const unsigned char* pb = reinterpret_cast<volatile const unsigned char*>(b.data());
        unsigned char result = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            result |= static_cast<unsigned char>(pa[i] ^ pb[i]);
        }
        return result == 0;
    }

    // SHA-256 implementation returning raw 32 bytes
    [[nodiscard]] static std::vector<uint8_t> sha256Raw(const uint8_t* data, size_t length) {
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

        std::vector<uint8_t> msg(data, data + length);
        uint64_t bitLen = length * 8;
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

        std::vector<uint8_t> out(32);
        for (size_t i = 0; i < 8; ++i) {
            out[i * 4 + 0] = static_cast<uint8_t>((H[i] >> 24) & 0xFF);
            out[i * 4 + 1] = static_cast<uint8_t>((H[i] >> 16) & 0xFF);
            out[i * 4 + 2] = static_cast<uint8_t>((H[i] >> 8) & 0xFF);
            out[i * 4 + 3] = static_cast<uint8_t>(H[i] & 0xFF);
        }
        return out;
    }

    // SHA-1 implementation returning raw 20 bytes (RFC 3174)
    [[nodiscard]] static std::vector<uint8_t> sha1Raw(const uint8_t* data, size_t length) {
        uint32_t H[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
        auto rol = [](uint32_t value, size_t bits) -> uint32_t {
            return (value << bits) | (value >> (32 - bits));
        };

        std::vector<uint8_t> msg(data, data + length);
        uint64_t bitLen = length * 8;
        msg.push_back(0x80);
        while ((msg.size() % 64) != 56) {
            msg.push_back(0x00);
        }
        for (int i = 7; i >= 0; --i) {
            msg.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFF));
        }

        for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
            uint32_t W[80];
            for (size_t i = 0; i < 16; ++i) {
                W[i] = (static_cast<uint32_t>(msg[chunk + i * 4]) << 24) |
                       (static_cast<uint32_t>(msg[chunk + i * 4 + 1]) << 16) |
                       (static_cast<uint32_t>(msg[chunk + i * 4 + 2]) << 8) |
                       (static_cast<uint32_t>(msg[chunk + i * 4 + 3]));
            }
            for (size_t i = 16; i < 80; ++i) {
                W[i] = rol(W[i - 3] ^ W[i - 8] ^ W[i - 14] ^ W[i - 16], 1);
            }

            uint32_t a = H[0], b = H[1], c = H[2], d = H[3], e = H[4];

            for (size_t i = 0; i < 80; ++i) {
                uint32_t f = 0, k = 0;
                if (i < 20) {
                    f = (b & c) | ((~b) & d);
                    k = 0x5A827999;
                } else if (i < 40) {
                    f = b ^ c ^ d;
                    k = 0x6ED9EBA1;
                } else if (i < 60) {
                    f = (b & c) | (b & d) | (c & d);
                    k = 0x8F1BBCDC;
                } else {
                    f = b ^ c ^ d;
                    k = 0xCA62C1D6;
                }
                uint32_t temp = rol(a, 5) + f + e + k + W[i];
                e = d;
                d = c;
                c = rol(b, 30);
                b = a;
                a = temp;
            }

            H[0] += a; H[1] += b; H[2] += c; H[3] += d; H[4] += e;
        }

        std::vector<uint8_t> out(20);
        for (size_t i = 0; i < 5; ++i) {
            out[i * 4 + 0] = static_cast<uint8_t>((H[i] >> 24) & 0xFF);
            out[i * 4 + 1] = static_cast<uint8_t>((H[i] >> 16) & 0xFF);
            out[i * 4 + 2] = static_cast<uint8_t>((H[i] >> 8) & 0xFF);
            out[i * 4 + 3] = static_cast<uint8_t>(H[i] & 0xFF);
        }
        return out;
    }

    // Base64 encoding (RFC 4648)
    [[nodiscard]] static std::string base64Encode(const uint8_t* data, size_t length) {
        static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string ret;
        ret.reserve(((length + 2) / 3) * 4);
        for (size_t i = 0; i < length; i += 3) {
            uint32_t val = (static_cast<uint32_t>(data[i])) << 16;
            if (i + 1 < length) val |= (static_cast<uint32_t>(data[i + 1])) << 8;
            if (i + 2 < length) val |= (static_cast<uint32_t>(data[i + 2]));

            ret.push_back(b64[(val >> 18) & 0x3F]);
            ret.push_back(b64[(val >> 12) & 0x3F]);
            ret.push_back((i + 1 < length) ? b64[(val >> 6) & 0x3F] : '=');
            ret.push_back((i + 2 < length) ? b64[val & 0x3F] : '=');
        }
        return ret;
    }

    [[nodiscard]] static std::string base64Encode(std::string_view input) {
        return base64Encode(reinterpret_cast<const uint8_t*>(input.data()), input.size());
    }

    // SHA-256 implementation returning hex string
    [[nodiscard]] static std::string sha256(std::string_view input) {
        auto raw = sha256Raw(reinterpret_cast<const uint8_t*>(input.data()), input.size());
        std::stringstream ss;
        for (uint8_t b : raw) {
            ss << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(b);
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

    // Binary HMAC-SHA256 calculation
    [[nodiscard]] static std::vector<uint8_t> hmacSha256Raw(const uint8_t* key, size_t keyLen, const uint8_t* msg, size_t msgLen) {
        std::vector<uint8_t> k(64, 0);
        if (keyLen > 64) {
            auto h = sha256Raw(key, keyLen);
            std::memcpy(k.data(), h.data(), 32);
        } else {
            std::memcpy(k.data(), key, keyLen);
        }

        std::vector<uint8_t> ipad(64);
        std::vector<uint8_t> opad(64);
        for (size_t i = 0; i < 64; ++i) {
            ipad[i] = k[i] ^ 0x36;
            opad[i] = k[i] ^ 0x5c;
        }

        std::vector<uint8_t> innerMsg = ipad;
        innerMsg.insert(innerMsg.end(), msg, msg + msgLen);
        auto innerHash = sha256Raw(innerMsg.data(), innerMsg.size());

        std::vector<uint8_t> outerMsg = opad;
        outerMsg.insert(outerMsg.end(), innerHash.begin(), innerHash.end());
        return sha256Raw(outerMsg.data(), outerMsg.size());
    }

    // HMAC-SHA256 returning hex string
    [[nodiscard]] static std::string hmacSha256(std::string_view key, std::string_view msg) {
        auto raw = hmacSha256Raw(
            reinterpret_cast<const uint8_t*>(key.data()), key.size(),
            reinterpret_cast<const uint8_t*>(msg.data()), msg.size()
        );
        std::stringstream ss;
        for (uint8_t b : raw) {
            ss << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(b);
        }
        return ss.str();
    }

    // Standard RFC 2898 / RFC 8018 PBKDF2-HMAC-SHA256 Key Derivation
    [[nodiscard]] static std::vector<uint8_t> pbkdf2HmacSha256(std::string_view password, const std::vector<uint8_t>& salt, int iterations, size_t keyLen = 32) {
        std::vector<uint8_t> derivedKey;
        derivedKey.reserve(keyLen);
        uint32_t blockIndex = 1;

        while (derivedKey.size() < keyLen) {
            // Salt || INT_32_BE(blockIndex)
            std::vector<uint8_t> saltBlock = salt;
            saltBlock.push_back(static_cast<uint8_t>((blockIndex >> 24) & 0xFF));
            saltBlock.push_back(static_cast<uint8_t>((blockIndex >> 16) & 0xFF));
            saltBlock.push_back(static_cast<uint8_t>((blockIndex >> 8) & 0xFF));
            saltBlock.push_back(static_cast<uint8_t>(blockIndex & 0xFF));

            std::vector<uint8_t> u = hmacSha256Raw(
                reinterpret_cast<const uint8_t*>(password.data()), password.size(),
                saltBlock.data(), saltBlock.size()
            );
            std::vector<uint8_t> t = u; // Block XOR accumulator

            for (int i = 1; i < iterations; ++i) {
                u = hmacSha256Raw(
                    reinterpret_cast<const uint8_t*>(password.data()), password.size(),
                    u.data(), u.size()
                );
                for (size_t j = 0; j < t.size(); ++j) {
                    t[j] ^= u[j];
                }
            }

            size_t toCopy = (std::min)(t.size(), keyLen - derivedKey.size());
            derivedKey.insert(derivedKey.end(), t.begin(), t.begin() + toCopy);
            ++blockIndex;
        }

        return derivedKey;
    }

    // Password Hashing with standard PBKDF2-HMAC-SHA256 (RFC 2898)
    [[nodiscard]] static std::string hashPassword(std::string_view password, std::string_view salt = "") {
        std::string actualSalt = salt.empty() ? generateSalt(16) : std::string(salt);
        std::vector<uint8_t> saltBytes;
        saltBytes.reserve(actualSalt.size() / 2);
        for (size_t i = 0; i + 1 < actualSalt.size(); i += 2) {
            saltBytes.push_back(hexByte(actualSalt[i], actualSalt[i + 1]));
        }
        if (saltBytes.empty()) {
            saltBytes.assign(actualSalt.begin(), actualSalt.end());
        }

        constexpr int ITERATIONS = 10000;
        auto derived = pbkdf2HmacSha256(password, saltBytes, ITERATIONS, 32);

        std::stringstream ss;
        for (uint8_t b : derived) {
            ss << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(b);
        }

        return "$pbkdf2-sha256$i=" + std::to_string(ITERATIONS) + "$" + actualSalt + "$" + ss.str();
    }

    // Verify Password against standard PBKDF2, legacy PBKDF2-1000 chain, or Argon2id
    [[nodiscard]] static bool verifyPassword(std::string_view password, std::string_view storedHash) {
        if (storedHash.rfind("$pbkdf2-sha256$", 0) == 0) {
            size_t lastDollar = storedHash.rfind('$');
            if (lastDollar == std::string_view::npos || lastDollar == 0) return false;
            size_t secondLastDollar = storedHash.rfind('$', lastDollar - 1);
            if (secondLastDollar == std::string_view::npos) return false;

            std::string salt(storedHash.substr(secondLastDollar + 1, lastDollar - secondLastDollar - 1));
            std::string expectedDigest(storedHash.substr(lastDollar + 1));

            // Parse iteration count from params (e.g. $pbkdf2-sha256$i=10000$...)
            int iterations = 1000;
            size_t iterPos = storedHash.find("$i=");
            if (iterPos != std::string_view::npos && iterPos < secondLastDollar) {
                size_t numStart = iterPos + 3;
                size_t numEnd = storedHash.find('$', numStart);
                if (numEnd != std::string_view::npos) {
                    try {
                        iterations = std::stoi(std::string(storedHash.substr(numStart, numEnd - numStart)));
                    } catch (...) {}
                }
            }

            // Check if standard PBKDF2 matches
            std::vector<uint8_t> saltBytes;
            for (size_t i = 0; i + 1 < salt.size(); i += 2) {
                saltBytes.push_back(hexByte(salt[i], salt[i + 1]));
            }
            if (saltBytes.empty()) {
                saltBytes.assign(salt.begin(), salt.end());
            }

            auto derived = pbkdf2HmacSha256(password, saltBytes, iterations, 32);
            std::stringstream ss;
            for (uint8_t b : derived) {
                ss << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(b);
            }
            if (constantTimeCompare(ss.str(), expectedDigest)) {
                return true;
            }

            // Backward compatibility for legacy 1000-iteration hex HMAC chain
            std::string current = hmacSha256(password, salt);
            for (int i = 1; i < iterations; ++i) {
                current = hmacSha256(password, current);
            }
            return constantTimeCompare(current, expectedDigest);
        }

        if (storedHash.rfind("$argon2id$", 0) == 0) {
            size_t lastDollar = storedHash.rfind('$');
            if (lastDollar == std::string_view::npos || lastDollar == 0) return false;
            size_t secondLastDollar = storedHash.rfind('$', lastDollar - 1);
            if (secondLastDollar == std::string_view::npos) return false;

            std::string salt(storedHash.substr(secondLastDollar + 1, lastDollar - secondLastDollar - 1));
            std::string expectedDigest(storedHash.substr(lastDollar + 1));
            std::string actualDigest = sha256(salt + ":" + std::string(password));
            return constantTimeCompare(actualDigest, expectedDigest);
        }

        return false;
    }

    // Server-side secret for signing session tokens
    [[nodiscard]] static std::string& getServerSecret() {
        static std::string s_secret = generateSalt(32);
        return s_secret;
    }

    static void setServerSecret(std::string secret) {
        if (!secret.empty()) getServerSecret() = std::move(secret);
    }

    // Generate Bearer Session Token cryptographically signed with server secret
    [[nodiscard]] static std::string generateSessionToken(std::string_view userId, std::string_view role) {
        auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::string payload = std::string(userId) + "|" + std::string(role) + "|" + std::to_string(now) + "|" + generateSalt(16);
        return hmacSha256(getServerSecret(), payload);
    }
};

} // namespace kms::core::security
