#include "LinuxCredentialStore.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/PathManager.hpp"
#include <fstream>
#include <filesystem>
#include <cstdlib>
#include <unistd.h>
#include <sys/stat.h>
#include <pwd.h>

namespace kms::platform::linux_pal {

namespace fs = std::filesystem;

namespace {
constexpr mode_t kVaultDirMode = 0700;
constexpr mode_t kSecretFileMode = 0600;

std::string sanitizeKey(const std::string& key) {
    std::string safe;
    for (char c : key) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
            safe.push_back(c);
        } else {
            safe.push_back('_');
        }
    }
    return safe.empty() ? "secret" : safe;
}

std::string getDefaultVaultDir() {
    // Prefer /var/lib/kms for system-wide (root) agent
    const char* envVault = std::getenv("KMS_VAULT_DIR");
    if (envVault && std::strlen(envVault) > 0) {
        return envVault;
    }

    // Check if running as root (system service)
    if (geteuid() == 0) {
        return "/var/lib/kms/vault";
    }

    // Fallback to user config directory
    core::PathManager::instance().initializeEnvironment();
    return (fs::path(core::PathManager::instance().getConfigDirectory()) / "vault").string();
}

bool isRoot() {
    return geteuid() == 0;
}

void ensureDirectoryPermissions(const fs::path& dir) {
    struct stat st;
    if (stat(dir.c_str(), &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) return;
    if ((st.st_mode & 0777) != kVaultDirMode) {
        chmod(dir.c_str(), kVaultDirMode);
    }
    if (st.st_uid != 0) {
        chown(dir.c_str(), 0, st.st_gid);
    }
}
} // anonymous namespace

LinuxCredentialStore::LinuxCredentialStore(std::string vaultDirectory)
    : m_vaultDir(std::move(vaultDirectory)) {
    if (m_vaultDir.empty()) {
        m_vaultDir = getDefaultVaultDir();
    }
}

void LinuxCredentialStore::setVaultDirectory(const std::string& dir) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vaultDir = dir;
}

fs::path LinuxCredentialStore::getSecretPath(const std::string& key) const {
    return fs::path(m_vaultDir) / (sanitizeKey(key) + ".cred");
}

core::Result<void> LinuxCredentialStore::ensureVaultDirectory() const {
    try {
        fs::path vaultPath(m_vaultDir);
        if (!fs::exists(vaultPath)) {
            fs::create_directories(vaultPath);
            // Set strict permissions on newly created directory
            chmod(vaultPath.c_str(), kVaultDirMode);
            if (isRoot()) {
                chown(vaultPath.c_str(), 0, 0);
            }
        } else {
            // Verify and fix permissions on existing directory
            ensureDirectoryPermissions(vaultPath);
        }
        return core::Result<void>::ok();
    } catch (const std::exception& e) {
        return core::Result<void>::err("Failed to create credential vault directory: " + std::string(e.what()));
    }
}

core::Result<void> LinuxCredentialStore::validateFilePermissions(const fs::path& file) const {
    struct stat st;
    if (stat(file.c_str(), &st) != 0) {
        return core::Result<void>::err("Cannot stat file: " + std::string(strerror(errno)));
    }

    // Must be a regular file
    if (!S_ISREG(st.st_mode)) {
        return core::Result<void>::err("Not a regular file: " + file.string());
    }

    // Check file permissions (0600)
    mode_t perms = st.st_mode & 0777;
    if (perms != kSecretFileMode) {
        KMS_LOG_WARN("Credential file " + file.string() + " has insecure permissions (0" + std::to_string(perms) + "), expected 0600. Refusing to read.");
        return core::Result<void>::err("Credential file has insecure permissions (expected 0600, got 0" + std::to_string(perms) + ")");
    }

    // If running as root, file must be owned by root
    if (isRoot() && st.st_uid != 0) {
        KMS_LOG_WARN("Credential file " + file.string() + " is not owned by root (uid=" + std::to_string(st.st_uid) + "). Refusing to read.");
        return core::Result<void>::err("Credential file not owned by root");
    }

    // If running as non-root, file must be owned by current user
    if (!isRoot() && st.st_uid != geteuid()) {
        KMS_LOG_WARN("Credential file " + file.string() + " is owned by different user (uid=" + std::to_string(st.st_uid) + "). Refusing to read.");
        return core::Result<void>::err("Credential file owned by different user");
    }

    return core::Result<void>::ok();
}

core::Result<void> LinuxCredentialStore::storeSecret(const std::string& key, const std::string& secret) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return core::Result<void>::err("Secret key cannot be empty");
    }

    auto dirRes = ensureVaultDirectory();
    if (!dirRes.isOk()) {
        return dirRes;
    }

    fs::path targetFile = getSecretPath(key);
    fs::path tempFile = targetFile;
    tempFile += ".tmp." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

    // Write to temp file
    {
        std::ofstream out(tempFile, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            return core::Result<void>::err("Failed to open temp file for credential persistence: " + tempFile.string());
        }

        // Obfuscation: XOR with a fixed pattern (NOT encryption, just obfuscation)
        // This is NOT strong protection - it only prevents casual reading.
        std::string obfuscated = secret;
        const char* key_bytes = "KMS_LINUX_OBFUSCATION_KEY_2024";
        size_t key_len = std::strlen(key_bytes);
        for (size_t i = 0; i < obfuscated.size(); ++i) {
            obfuscated[i] ^= key_bytes[i % key_len];
        }

        out.write(obfuscated.data(), obfuscated.size());
        out.flush();
        out.close();
    }

    // Set strict permissions on temp file
    if (chmod(tempFile.c_str(), kSecretFileMode) != 0) {
        fs::remove(tempFile);
        return core::Result<void>::err("Failed to set permissions on temp credential file: " + std::string(strerror(errno)));
    }
    if (isRoot()) {
        chown(tempFile.c_str(), 0, 0);
    }

    // Atomic rename
    std::error_code ec;
    fs::rename(tempFile, targetFile, ec);
    if (ec) {
        fs::remove(tempFile, ec);
        return core::Result<void>::err("Failed to commit credential file: " + ec.message());
    }

    KMS_LOG_INFO("Credential '" + sanitizeKey(key) + "' stored in Linux vault at " + targetFile.string() + " (obfuscated, NOT encrypted)");
    return core::Result<void>::ok();
}

core::Result<std::string> LinuxCredentialStore::retrieveSecret(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return core::Result<std::string>::err("Secret key cannot be empty");
    }

    fs::path targetFile = getSecretPath(key);
    std::error_code ec;

    if (!fs::exists(targetFile, ec)) {
        return core::Result<std::string>::err("Secret not found: " + sanitizeKey(key));
    }

    // Validate file permissions before reading
    auto permRes = validateFilePermissions(targetFile);
    if (!permRes.isOk()) {
        return core::Result<std::string>::err(permRes.error());
    }

    std::ifstream in(targetFile, std::ios::binary);
    if (!in.is_open()) {
        return core::Result<std::string>::err("Cannot open credential file: " + targetFile.string());
    }

    std::string obfuscated((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    if (obfuscated.empty()) {
        return core::Result<std::string>::err("Credential file is empty: " + targetFile.string());
    }

    // De-obfuscate (same XOR operation)
    std::string secret = obfuscated;
    const char* key_bytes = "KMS_LINUX_OBFUSCATION_KEY_2024";
    size_t key_len = std::strlen(key_bytes);
    for (size_t i = 0; i < secret.size(); ++i) {
        secret[i] ^= key_bytes[i % key_len];
    }

    return core::Result<std::string>::ok(secret);
}

core::Result<void> LinuxCredentialStore::deleteSecret(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return core::Result<void>::err("Secret key cannot be empty");
    }

    fs::path targetFile = getSecretPath(key);
    std::error_code ec;

    if (fs::exists(targetFile, ec)) {
        // Secure wipe: overwrite with zeroes before deletion
        try {
            auto sz = fs::file_size(targetFile, ec);
            if (!ec && sz > 0) {
                std::ofstream wipe(targetFile, std::ios::binary | std::ios::trunc);
                if (wipe.is_open()) {
                    std::vector<char> zeroes(static_cast<size_t>(sz), 0);
                    wipe.write(zeroes.data(), zeroes.size());
                    wipe.flush();
                }
            }
        } catch (...) {}

        fs::remove(targetFile, ec);
        if (ec) {
            return core::Result<void>::err("Failed to delete secret file: " + ec.message());
        }
        KMS_LOG_INFO("Credential '" + sanitizeKey(key) + "' securely wiped and deleted from Linux vault");
    }
    return core::Result<void>::ok();
}

bool LinuxCredentialStore::hasSecret(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return false;
    }

    fs::path targetFile = getSecretPath(key);
    std::error_code ec;
    if (!fs::exists(targetFile, ec)) return false;

    // Quick permission check
    return validateFilePermissions(targetFile).isOk();
}

} // namespace kms::platform::linux_pal