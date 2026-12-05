#pragma once

#include <string>

namespace kms::core {

class PathManager {
public:
    static PathManager& instance();

    // 1. Application Binaries
    [[nodiscard]] std::string getBinDirectory() const;
    [[nodiscard]] std::string getServerExecutablePath() const;
    [[nodiscard]] std::string getConsoleExecutablePath() const;
    [[nodiscard]] std::string getAgentExecutablePath() const;
    [[nodiscard]] std::string getCertGenExecutablePath() const;

    // 2. Data & Persistent Database (Local AppData / Non-Roaming)
    [[nodiscard]] std::string getDataDirectory() const;
    [[nodiscard]] std::string getDatabaseFilePath() const;

    // 3. User Configurations & Profiles (Roaming AppData / ~/.config)
    [[nodiscard]] std::string getConfigDirectory() const;
    [[nodiscard]] std::string getServerConfigFilePath() const;
    [[nodiscard]] std::string getConsoleConfigFilePath() const;
    [[nodiscard]] std::string getUserPreferencesFilePath() const;

    // 4. Diagnostics & Crash Logs
    [[nodiscard]] std::string getLogsDirectory() const;
    [[nodiscard]] std::string getServerLogFilePath() const;
    [[nodiscard]] std::string getAgentLogFilePath() const;

    // 5. Security Certificates & Key Stores
    [[nodiscard]] std::string getCertsDirectory() const;

    // 6. User Workspace & Academic Documents (~/Documents/KMS)
    [[nodiscard]] std::string getUserDocumentsDirectory() const;
    [[nodiscard]] std::string getExportsDirectory() const;
    [[nodiscard]] std::string getImportsDirectory() const;
    [[nodiscard]] std::string getBackupsDirectory() const;

    // Provisions all multi-location directories and default templates
    void initializeEnvironment();

    // Role Mode (Primary vs Viewer)
    void setRole(const std::string& role, const std::string& primaryUrl = "");
    [[nodiscard]] std::string getRole() const;
    [[nodiscard]] bool isPrimaryRole() const noexcept;

    // Viewer Mode (Rule: Viewers have no local DB, queries redirect to Primary IP)
    void setViewerMode(bool isViewer, const std::string& primaryUrl = "");
    [[nodiscard]] bool isViewerMode() const noexcept;
    [[nodiscard]] std::string getPrimaryServerUrl() const;

private:
    PathManager();
    ~PathManager() = default;

    std::string m_binDir;
    std::string m_dataDir;
    std::string m_configDir;
    std::string m_logsDir;
    std::string m_certsDir;
    std::string m_userDocsDir;
    bool m_isViewerMode{false};
    std::string m_primaryServerUrl{"http://127.0.0.1:8080"};

    void discoverPlatformPaths();
    void seedSampleImportTemplates();
    void seedDefaultConfigIfMissing();
};

} // namespace kms::core
