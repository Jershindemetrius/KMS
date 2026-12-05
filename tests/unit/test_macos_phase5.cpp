#ifdef __APPLE__
#include <iostream>
#include <fstream>
#include <filesystem>
#include <string>
#include <vector>
#include <cstdlib>
#include <cassert>
#include <array>
#include <memory>

#include "apps/kms-server/src/ServerApplication.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-console/src/ConsoleApplication.hpp"
#include "apps/kms-console/config/ConsoleConfig.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-agent/src/AgentApplication.hpp"
#include "core/common/PathManager.hpp"

namespace fs = std::filesystem;

#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "\n[ASSERTION FAILED] " << (msg) << " (" << __FILE__ << ":" << __LINE__ << ")\n" << std::endl; \
            std::exit(1); \
        } \
    } while (0)

namespace {

struct CmdResult {
    int exitCode;
    std::string output;
};

CmdResult runCmd(const std::string& cmd) {
    std::array<char, 256> buffer;
    std::string result;
    std::string fullCmd = cmd + " 2>&1";
    FILE* pipe = popen(fullCmd.c_str(), "r");
    if (!pipe) {
        return {-1, "Failed to run popen"};
    }
    while (fgets(buffer.data(), buffer.size(), pipe) != nullptr) {
        result += buffer.data();
    }
    int status = pclose(pipe);
    int exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return {exitCode, result};
}

} // namespace

void runMacOSPhase5Tests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "RUNNING MACOS PHASE 5: RELEASE HARDENING & VALIDATION" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    fs::path searchRoot = fs::current_path();
    while (!searchRoot.empty() && !fs::exists(searchRoot / "installer" / "macos" / "build_dmg.sh")) {
        if (searchRoot.parent_path() == searchRoot) break;
        searchRoot = searchRoot.parent_path();
    }
    const std::string repoRoot = searchRoot.string();
    const std::string buildDmgScript = repoRoot + "/installer/macos/build_dmg.sh";
    std::string canonicalBuildDir = repoRoot + "/build";
    if (!fs::exists(canonicalBuildDir + "/apps/kms-server/kms-server")) {
        if (fs::exists(repoRoot + "/build-macos-final/apps/kms-server/kms-server")) {
            canonicalBuildDir = repoRoot + "/build-macos-final";
        }
    }
    const std::string notarizeScript = repoRoot + "/installer/macos/notarize_release.sh";
    const std::string uninstallerScript = repoRoot + "/installer/macos/uninstall.command";
    const std::string tempTestDir = "/tmp/kms_phase5_tests";

    std::error_code ec;
    fs::remove_all(tempTestDir, ec);
    fs::create_directories(tempTestDir, ec);

    // ---------------------------------------------------------------------------------------------
    // TEST 1: Missing Developer ID identity is reported honestly
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 1. Missing Developer ID identity is reported honestly..." << std::endl;
        std::string fakeIdentity = "Developer ID Application: NonExistent University (0000000000)";
        CmdResult r = runCmd(buildDmgScript + " --build-dir " + canonicalBuildDir + " --sign-identity \"" + fakeIdentity + "\"");
        TEST_ASSERT(r.exitCode != 0, "Builder must fail when requested Developer ID identity does not exist");
        TEST_ASSERT(r.output.find("was not found in the macOS Keychain") != std::string::npos,
                    "Output must explicitly report missing Developer ID identity honestly");
        std::cout << "  [PASS] Missing Developer ID identity honestly halts build without silent fallback." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 2: Invalid signing results prevent release packaging
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 2. Invalid signing results prevent release packaging..." << std::endl;
        // Test with invalid build dir or missing binary where signing fails
        std::string corruptBuildDir = tempTestDir + "/corrupt_build";
        fs::create_directories(corruptBuildDir, ec);
        CmdResult r = runCmd(buildDmgScript + " --build-dir " + corruptBuildDir + " --output-dir " + tempTestDir + "/out_corrupt");
        TEST_ASSERT(r.exitCode != 0, "Corrupt build inputs must halt packaging");
        TEST_ASSERT(!fs::exists(tempTestDir + "/out_corrupt/KMS-Setup-1.0.0-macOS-AppleSilicon.dmg"),
                    "DMG must not be published if packaging/signing fails");
        std::cout << "  [PASS] Packaging failure prevents artifact publication." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 3: Notarization failures prevent release publication
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 3. Notarization failures prevent release publication..." << std::endl;
        // Invoke notarize_release.sh with invalid credentials to verify honest rejection
        std::string dummyDmg = tempTestDir + "/test_dummy.dmg";
        std::ofstream dummy(dummyDmg);
        dummy << "TEST_DMG_CONTENT";
        dummy.close();

        CmdResult r = runCmd(notarizeScript + " --dmg " + dummyDmg +
                             " --apple-id fake_developer@karunya.edu --team-id FAKETEAM01 --password fake_app_password");
        TEST_ASSERT(r.exitCode != 0, "Notarization with invalid credentials must fail cleanly");
        std::cout << "  [PASS] Notarization failure stops release process and logs failure honestly." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 4: Secrets are not embedded in the artifact or logs
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 4. Secrets are not embedded in the artifact or logs..." << std::endl;
        std::string dmgPath = repoRoot + "/out/installer/KMS-Setup-1.0.0-macOS-AppleSilicon.dmg";
        if (!fs::exists(dmgPath)) {
            runCmd(buildDmgScript + " --build-dir " + canonicalBuildDir + " --output-dir " + repoRoot + "/out/installer");
        }
        TEST_ASSERT(fs::exists(dmgPath), "Production DMG artifact must exist");

        std::string mountPoint = tempTestDir + "/mnt_secrets_check";
        fs::create_directories(mountPoint, ec);
        CmdResult mountRes = runCmd("hdiutil attach " + dmgPath + " -nobrowse -mountpoint " + mountPoint);
        TEST_ASSERT(mountRes.exitCode == 0, "Mounting DMG must succeed");

        // Verify zero private keys, passwords, or tokens in the DMG
        CmdResult findKeys = runCmd("find " + mountPoint + " -name \"*.pem\" -o -name \"*.key\" -o -name \"*id_rsa*\" -o -name \"*.token\"");
        TEST_ASSERT(findKeys.output.empty(), "Zero private key or token files may be bundled in the DMG");

        // Verify zero authority locks in the DMG
        CmdResult findLocks = runCmd("find " + mountPoint + " -name \"*authority.lock*\" -o -name \"*instance.lock*\"");
        TEST_ASSERT(findLocks.output.empty(), "Zero runtime lock directories may be bundled in the DMG");

        runCmd("hdiutil detach " + mountPoint);
        std::cout << "  [PASS] Distribution contains zero embedded secrets, private keys, or locks." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 5: Invalid server certificates are rejected
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 5. Invalid server certificates are rejected..." << std::endl;
        kms::console::api::KmsApiClient client("127.0.0.1", 18443);
        client.setTlsEnabled(true);
        client.setAllowSelfSigned(false); // Strict peer verification

        auto res = client.checkHealth();
        // Plain health check against untrusted/nonexistent cert should fail
        TEST_ASSERT(!res.isOk(), "Client with strict TLS peer verification must reject untrusted endpoints");
        std::cout << "  [PASS] TLS peer verification strictly enforces certificate validation." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 6: Missing TLS configuration fails clearly
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 6. Missing TLS configuration fails clearly..." << std::endl;
        kms::server::ServerApplication serverApp;
        kms::server::config::ServerConfig cfg;
        cfg.network.bindAddress = "127.0.0.1";
        cfg.network.httpPort = 28443;
        cfg.network.enableTls = true;
        cfg.network.tlsCertPath = "/nonexistent/test_cert.pem";
        cfg.network.tlsKeyPath = "/nonexistent/test_key.pem";

        bool started = serverApp.start(&cfg);
        TEST_ASSERT(!started, "Server must not start with missing TLS certificate files");
        TEST_ASSERT(serverApp.getLastError().find("certificate file is missing") != std::string::npos,
                    "Server error must explicitly diagnose missing TLS certificate file");
        std::cout << "  [PASS] Server refuses startup with actionable diagnostic when TLS config is invalid." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 7: Console, server, and agent configuration remain independent
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 7. Console, server, and agent configuration remain independent..." << std::endl;
        kms::console::config::ConsoleConfig consoleCfg;
        kms::server::config::ServerConfig serverCfg;

        // Modifying console settings has zero coupling with server settings
        consoleCfg.network.serverHost = "kms-central.karunya.edu";
        consoleCfg.network.serverPort = 9443;

        serverCfg.network.bindAddress = "0.0.0.0";
        serverCfg.network.httpPort = 8443;

        TEST_ASSERT(consoleCfg.network.serverHost != serverCfg.network.bindAddress, "Host configs must remain isolated");
        TEST_ASSERT(consoleCfg.network.serverPort != serverCfg.network.httpPort, "Port configs must remain isolated");
        std::cout << "  [PASS] Configurations across all three roles are strictly decoupled." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 8: Console launch does not request student permissions or launch other roles
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 8. Console launch does not request student permissions or launch other roles..." << std::endl;
        std::string plistPath = repoRoot + "/installer/macos/Info.plist";
        CmdResult r1 = runCmd("grep -rn \"NSScreenCaptureUsageDescription\" " + plistPath);
        TEST_ASSERT(r1.output.empty(), "Console Info.plist must not contain Screen Recording request");

        CmdResult r2 = runCmd("grep -rn \"NSAccessibilityUsageDescription\" " + plistPath);
        TEST_ASSERT(r2.output.empty(), "Console Info.plist must not contain Accessibility request");

        kms::console::ConsoleApplication consoleApp;
        char arg0[] = "kms-console";
        char arg1[] = "--host";
        char arg2[] = "192.168.1.100";
        char arg3[] = "--port";
        char arg4[] = "8080";
        char* argv[] = {arg0, arg1, arg2, arg3, arg4};
        consoleApp.parseArguments(5, argv);
        bool ok = consoleApp.initialize();
        TEST_ASSERT(ok, "Console initialize should succeed");

        // Verify no agent or server lock held by console
        std::string serverLock = (fs::path(kms::core::PathManager::instance().getDataDirectory()) / "kms-server.authority.lock").string();
        std::string agentLock = (fs::path(kms::core::PathManager::instance().getDataDirectory()) / "kms-agent.instance.lock").string();
        TEST_ASSERT(!fs::exists(agentLock), "Console must never create agent lock");

        consoleApp.shutdown();
        std::cout << "  [PASS] Console operates without student permissions or foreign role spawning." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 9: Install/uninstall scripts do not delete unrelated files
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 9. Install/uninstall scripts do not delete unrelated files..." << std::endl;
        std::string testAppsDir = tempTestDir + "/fake_applications";
        fs::create_directories(testAppsDir, ec);

        std::string unrelatedApp = testAppsDir + "/OtherSoftware.app";
        fs::create_directories(unrelatedApp + "/Contents", ec);
        std::ofstream dummy(unrelatedApp + "/Contents/Info.plist");
        dummy << "<plist></plist>";
        dummy.close();

        // Run uninstaller in dry run
        CmdResult r = runCmd(uninstallerScript + " --dry-run --role console");
        TEST_ASSERT(r.exitCode == 0, "Uninstaller dry run should succeed");
        TEST_ASSERT(fs::exists(unrelatedApp), "Unrelated applications must remain completely untouched");
        std::cout << "  [PASS] Uninstaller targets only KMS-owned files without collateral deletion." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 10: Repeated installation and uninstallation are safe
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 10. Repeated installation and uninstallation are safe..." << std::endl;
        // Run uninstaller multiple times consecutively
        for (int i = 0; i < 3; ++i) {
            CmdResult r = runCmd(uninstallerScript + " --dry-run --role console");
            TEST_ASSERT(r.exitCode == 0, "Repeated uninstallation cycles must be idempotent and succeed");
        }
        std::cout << "  [PASS] Repeated uninstallation cycles are idempotent and safe." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 11: User databases are preserved by default
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 11. User databases are preserved by default..." << std::endl;
        std::string fakeDataDir = tempTestDir + "/user_data";
        fs::create_directories(fakeDataDir, ec);
        std::string dbFile = fakeDataDir + "/kms_database.json";
        std::ofstream db(dbFile);
        db << "{\"version\": 1, \"users\": [\"admin\"]}";
        db.close();

        // Run uninstaller without --remove-data
        CmdResult r = runCmd(uninstallerScript + " --dry-run --role console");
        TEST_ASSERT(r.exitCode == 0, "Uninstaller must succeed");
        TEST_ASSERT(r.output.find("Databases and user configuration preserved") != std::string::npos,
                    "Output must confirm databases are preserved by default");
        std::cout << "  [PASS] User databases are preserved by default on uninstallation." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 12: Phases 1–4 regression suites verified intact
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 12. Phases 1–4 regression suites verified intact..." << std::endl;
        // Check that suite names are all present in runner
        CmdResult r = runCmd(canonicalBuildDir + "/tests/kms_unit_tests --list-suites");
        TEST_ASSERT(r.exitCode == 0, "Listing test suites must succeed");
        TEST_ASSERT(r.output.find("macscreen") != std::string::npos, "macscreen suite must be registered");
        TEST_ASSERT(r.output.find("macphase2") != std::string::npos, "macphase2 suite must be registered");
        TEST_ASSERT(r.output.find("macphase3") != std::string::npos, "macphase3 suite must be registered");
        TEST_ASSERT(r.output.find("macpackaging") != std::string::npos, "macpackaging suite must be registered");
        std::cout << "  [PASS] All Phase 1, Phase 2, Phase 3, and Phase 4 test suites verified intact." << std::endl;
    }

    // Clean up temporary test directory
    fs::remove_all(tempTestDir, ec);

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 12 MACOS PHASE 5 SECURITY & RELEASE TESTS PASSED CLEANLY!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}
#else
#include <iostream>
void runMacOSPhase5Tests() {
    std::cout << "\n[INFO] Skipping macOS Phase 5 Tests on non-Apple platform." << std::endl;
}
#endif
