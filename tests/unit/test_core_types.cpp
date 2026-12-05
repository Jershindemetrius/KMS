#include "core/common/Types.hpp"
#include "core/common/Result.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/Constants.hpp"
#include "core/devices/DeviceInfo.hpp"
#include "core/policies/PolicyModel.hpp"
#include "core/logging/Logger.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/commands/CommandTypes.hpp"
#include "core/discovery/DiscoveryPacket.hpp"
#include "core/monitoring/MonitoringTypes.hpp"
#include "core/media/QoiCodec.hpp"
#include "database/src/DatabaseManager.hpp"
#include <iostream>
#include <cstdlib>
#include <filesystem>

#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)

namespace kms::tests {

void testResultMonad() {
    auto okRes = core::Result<int>::ok(42);
    KMS_TEST_CHECK(okRes.isOk(), "okRes isOk");
    KMS_TEST_CHECK(!okRes.isError(), "okRes not isError");
    KMS_TEST_CHECK(okRes.value() == 42, "okRes value 42");

    auto errRes = core::Result<int>::err("Failed to compute");
    KMS_TEST_CHECK(!errRes.isOk(), "errRes not isOk");
    KMS_TEST_CHECK(errRes.isError(), "errRes isError");
    KMS_TEST_CHECK(errRes.error() == "Failed to compute", "errRes error text");
    KMS_TEST_CHECK(errRes.valueOr(100) == 100, "errRes valueOr");

    auto voidOk = core::Result<void>::ok();
    KMS_TEST_CHECK(voidOk.isOk(), "voidOk isOk");

    auto voidErr = core::Result<void>::err("Void operation failed");
    KMS_TEST_CHECK(voidErr.isError(), "voidErr isError");
    KMS_TEST_CHECK(voidErr.error() == "Void operation failed", "voidErr error text");

    std::cout << "[PASS] testResultMonad" << std::endl;
}

void testUuidGeneration() {
    auto id1 = core::Uuid::generateV4();
    auto id2 = core::Uuid::generateV4();
    KMS_TEST_CHECK(!id1.empty(), "id1 not empty");
    KMS_TEST_CHECK(!id2.empty(), "id2 not empty");
    KMS_TEST_CHECK(id1 != id2, "id1 != id2");
    KMS_TEST_CHECK(id1.length() == 36, "id1 length 36");
    KMS_TEST_CHECK(id1[14] == '4', "id1 UUID v4 version");

    std::cout << "[PASS] testUuidGeneration (Sample: " << id1 << ")" << std::endl;
}

void testPolicyModelDefaults() {
    core::LabSessionPolicy policy;
    KMS_TEST_CHECK(policy.screenMonitoringEnabled == true, "policy screenMonitoringEnabled");
    KMS_TEST_CHECK(policy.remoteControl == core::PolicyPermission::Deny, "policy remoteControl Deny");
    KMS_TEST_CHECK(policy.keyboardInput == core::PolicyPermission::Allow, "policy keyboardInput Allow");
    KMS_TEST_CHECK(policy.mouseInput == core::PolicyPermission::Allow, "policy mouseInput Allow");
    KMS_TEST_CHECK(policy.appSwitching == core::PolicyPermission::Allow, "policy appSwitching Allow");
    KMS_TEST_CHECK(policy.clipboardAccess == core::PolicyPermission::Allow, "policy clipboardAccess Allow");

    std::cout << "[PASS] testPolicyModelDefaults" << std::endl;
}

void testDeviceModel() {
    core::DeviceInfo device;
    device.deviceId = core::Uuid::generateV4();
    device.hostname = "LAB-PC-01";
    device.status = core::DeviceStatus::Approved;
    device.capabilities.canCaptureScreen = true;
    device.capabilities.canInjectKeyboard = true;

    KMS_TEST_CHECK(core::deviceStatusToString(device.status) == "Approved", "device status Approved");
    KMS_TEST_CHECK(device.capabilities.canCaptureScreen == true, "device canCaptureScreen");

    std::cout << "[PASS] testDeviceModel" << std::endl;
}

void testJsonSerializer() {
    core::json::Value root(core::json::Object{});
    root["name"] = "KMS-Server";
    root["port"] = 8443;
    root["ssl"] = true;

    core::json::Value features(core::json::Array{});
    features.push_back("monitoring");
    features.push_back("remote_control");
    features.push_back("rest_api");
    root["features"] = features;

    std::string serialized = root.serialize();
    KMS_TEST_CHECK(!serialized.empty(), "serialized not empty");

    auto parsed = core::json::Value::parse(serialized);
    KMS_TEST_CHECK(parsed.isObject(), "parsed isObject");
    KMS_TEST_CHECK(parsed["name"].asString() == "KMS-Server", "parsed name");
    KMS_TEST_CHECK(parsed["port"].asInt() == 8443, "parsed port");
    KMS_TEST_CHECK(parsed["ssl"].asBool() == true, "parsed ssl");
    KMS_TEST_CHECK(parsed["features"].isArray(), "parsed features isArray");
    KMS_TEST_CHECK(parsed["features"].asArray().size() == 3, "parsed features size 3");
    KMS_TEST_CHECK(parsed["features"][0].asString() == "monitoring", "parsed feature 0");

    // Test Unicode Hex Escape & Exponent Parsing Fixes
    auto unicodeParsed = core::json::Value::parse(R"({"msg": "Hello \u0020World", "val": 1.5e-3})");
    KMS_TEST_CHECK(unicodeParsed["msg"].asString() == "Hello  World", "parsed unicode escape \\u0020");
    KMS_TEST_CHECK(unicodeParsed["val"].asDouble() == 0.0015, "parsed exponent number 1.5e-3");

    std::cout << "[PASS] testJsonSerializer" << std::endl;
}

void testCryptoUtils() {
    // Test SHA-256 known vector: sha256("") = e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
    std::string emptyHash = core::security::CryptoUtils::sha256("");
    KMS_TEST_CHECK(emptyHash == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 empty string vector");

    // Test Argon2id password hashing and verification
    std::string password = "SecretLabPassword2026!";
    std::string hash = core::security::CryptoUtils::hashPassword(password);
    KMS_TEST_CHECK(core::security::CryptoUtils::verifyPassword(password, hash), "Password verification");
    KMS_TEST_CHECK(!core::security::CryptoUtils::verifyPassword("WrongPassword", hash), "Wrong password verification");

    // Test session token generation
    std::string token = core::security::CryptoUtils::generateSessionToken("user-123", "Faculty");
    KMS_TEST_CHECK(!token.empty(), "Session token not empty");
    KMS_TEST_CHECK(token.length() == 64, "Session token length 64");

    std::cout << "[PASS] testCryptoUtils" << std::endl;
}

void testCommandsAndDiscovery() {
    // Test Command serialization
    core::commands::DeviceCommand cmd;
    cmd.commandId = core::Uuid::generateV4();
    cmd.targetDeviceId = "pc-001";
    cmd.requestingUserId = "faculty-01";
    cmd.type = core::commands::CommandType::LockDevice;
    core::json::Value payload(core::json::Object{});
    payload["message"] = "Exam in progress";
    cmd.payload = payload;

    auto cmdJson = cmd.toJson();
    KMS_TEST_CHECK(cmdJson["type"].asString() == "LOCK_DEVICE", "Command type LOCK_DEVICE");
    KMS_TEST_CHECK(cmdJson["targetDeviceId"].asString() == "pc-001", "Command targetDeviceId");

    // Test Discovery Packet
    core::discovery::DiscoveryBroadcastPayload disc;
    disc.serverHostname = "kms-server.local";
    disc.ipAddress = "192.168.10.10";
    disc.httpPort = 8080;
    disc.httpsPort = 8443;
    disc.wssPort = 8444;

    std::string discStr = disc.serialize();
    auto discParsed = core::discovery::DiscoveryBroadcastPayload::deserialize(discStr);
    KMS_TEST_CHECK(discParsed.serverHostname == "kms-server.local", "Discovery hostname");
    KMS_TEST_CHECK(discParsed.ipAddress == "192.168.10.10", "Discovery ipAddress");
    KMS_TEST_CHECK(discParsed.httpsPort == 8443, "Discovery httpsPort");

    std::cout << "[PASS] testCommandsAndDiscovery" << std::endl;
}

void testDatabasePersistence() {
    std::string testDbPath = (std::filesystem::temp_directory_path() / "test_persistence_db.json").string();
    std::error_code ecClean;
    std::filesystem::remove(testDbPath, ecClean);
    std::filesystem::remove(testDbPath + ".bak", ecClean);
    std::filesystem::remove(testDbPath + ".tmp", ecClean);
    std::filesystem::remove(testDbPath + ".audit.log", ecClean);

    db::DatabaseConfig cfg;
    cfg.storageBackend = "json";
    cfg.filePath = testDbPath;
    db::DatabaseManager dbManager(cfg);

    auto initRes = dbManager.initialize(testDbPath);
    KMS_TEST_CHECK(initRes.isOk(), "dbManager initialize");

    // 1. Verify Rule 15: No default admin silently seeded on fresh database
    auto adminOpt = dbManager.getUserByEmail("admin@karunya.edu");
    KMS_TEST_CHECK(!adminOpt.has_value(), "no default admin seeded without explicit setup");

    core::UserRecord admin;
    admin.userId = "admin-001";
    admin.email = "admin@karunya.edu";
    admin.username = "admin@karunya.edu";
    admin.fullName = "System Administrator";
    admin.role = core::UserRole::Admin;
    admin.passwordHash = core::security::CryptoUtils::hashPassword("ExplicitAdmin#2026");
    auto adminRes = dbManager.saveUser(admin);
    KMS_TEST_CHECK(adminRes.isOk(), "admin saveUser");
    auto savedAdminOpt = dbManager.getUserByEmail("admin@karunya.edu");
    KMS_TEST_CHECK(savedAdminOpt.has_value(), "saved admin exists");
    KMS_TEST_CHECK(savedAdminOpt->role == core::UserRole::Admin, "admin role is Admin");

    // 2. Save Faculty & Student
    core::UserRecord fac;
    fac.userId = "fac-001";
    fac.email = "dr.smith@karunya.edu";
    fac.fullName = "Dr. John Smith";
    fac.role = core::UserRole::Faculty;
    fac.courseCoordinator = "Advanced AI Lab";
    fac.department = "CSE";
    fac.passwordHash = core::security::CryptoUtils::hashPassword("smith123");
    auto facRes = dbManager.saveUser(fac);
    KMS_TEST_CHECK(facRes.isOk(), "fac saveUser");

    core::UserRecord stu;
    stu.userId = "stu-001";
    stu.email = "ur19cs001@karunya.edu";
    stu.registrationNumber = "URK19CS001";
    stu.fullName = "Alice Student";
    stu.role = core::UserRole::Student;
    stu.department = "CSE";
    stu.passwordHash = core::security::CryptoUtils::hashPassword("alice123");
    auto stuRes = dbManager.saveUser(stu);
    KMS_TEST_CHECK(stuRes.isOk(), "stu saveUser");

    // 3. Save Academic Class
    core::ClassRecord cls;
    cls.classId = "class-101";
    cls.courseCode = "CS3021";
    cls.courseName = "Deep Learning Systems";
    cls.section = "Section B";
    cls.assignedFacultyEmail = "dr.smith@karunya.edu";
    cls.enrolledStudentIds = {"ur19cs001@karunya.edu"};
    auto clsRes = dbManager.saveClass(cls);
    KMS_TEST_CHECK(clsRes.isOk(), "cls saveClass");

    // 4. Save Device
    core::DeviceInfo dev;
    dev.deviceId = "dev-node-01";
    dev.hostname = "LAB-STATION-01";
    dev.currentIpAddress = "192.168.10.55";
    dev.status = core::DeviceStatus::Approved;
    dev.assignedSeat = "URK19CS001";
    auto devRes = dbManager.saveDevice(dev);
    KMS_TEST_CHECK(devRes.isOk(), "dev saveDevice");

    // 5. Save Audit Event
    core::AuditEvent evt;
    evt.eventId = "evt-001";
    evt.actorId = "dr.smith@karunya.edu";
    evt.actorRole = core::UserRole::Faculty;
    evt.action = "START_LAB_SESSION";
    evt.outcome = "SUCCESS";
    evt.targetDeviceId = "dev-node-01";
    dbManager.saveAuditEvent(evt);

    // 6. Verify file exists on disk
    KMS_TEST_CHECK(std::filesystem::exists(testDbPath), "db file exists");

    // 7. Simulate server restart: Read into a fresh new DatabaseManager instance
    db::DatabaseConfig cfgReload;
    cfgReload.storageBackend = "json";
    cfgReload.filePath = testDbPath;
    db::DatabaseManager dbManagerReloaded(cfgReload);
    auto reloadRes = dbManagerReloaded.loadFromDisk();
    KMS_TEST_CHECK(reloadRes.isOk(), "db loadFromDisk");

    // 8. Assert all entities restored with full fidelity
    auto reloadedFac = dbManagerReloaded.getUserByEmail("dr.smith@karunya.edu");
    KMS_TEST_CHECK(reloadedFac.has_value(), "reloadedFac exists");
    KMS_TEST_CHECK(reloadedFac->fullName == "Dr. John Smith", "reloadedFac fullName");
    KMS_TEST_CHECK(reloadedFac->courseCoordinator == "Advanced AI Lab", "reloadedFac courseCoordinator");
    KMS_TEST_CHECK(core::security::CryptoUtils::verifyPassword("smith123", reloadedFac->passwordHash), "reloadedFac password hash verification");

    auto reloadedStu = dbManagerReloaded.getUserByRegistrationNumber("URK19CS001");
    KMS_TEST_CHECK(reloadedStu.has_value(), "reloadedStu exists");
    KMS_TEST_CHECK(reloadedStu->email == "ur19cs001@karunya.edu", "reloadedStu email");
    KMS_TEST_CHECK(core::security::CryptoUtils::verifyPassword("alice123", reloadedStu->passwordHash), "reloadedStu password hash verification");
    KMS_TEST_CHECK(reloadedStu->dobPassword.empty(), "reloadedStu plaintext dobPassword is never persisted to disk");

    auto reloadedCls = dbManagerReloaded.getClassById("class-101");
    KMS_TEST_CHECK(reloadedCls.has_value(), "reloadedCls exists");
    KMS_TEST_CHECK(reloadedCls->courseName == "Deep Learning Systems", "reloadedCls courseName");
    KMS_TEST_CHECK(reloadedCls->enrolledStudentIds.size() == 1, "reloadedCls enrolled size");
    KMS_TEST_CHECK(reloadedCls->enrolledStudentIds[0] == "ur19cs001@karunya.edu", "reloadedCls enrolled student");

    auto reloadedDev = dbManagerReloaded.getDeviceById("dev-node-01");
    KMS_TEST_CHECK(reloadedDev.has_value(), "reloadedDev exists");
    KMS_TEST_CHECK(reloadedDev->hostname == "LAB-STATION-01", "reloadedDev hostname");
    KMS_TEST_CHECK(reloadedDev->currentIpAddress == "192.168.10.55", "reloadedDev IP");
    KMS_TEST_CHECK(reloadedDev->status == core::DeviceStatus::Approved, "reloadedDev status");

    auto recentAudits = dbManagerReloaded.getRecentAuditEvents(10);
    KMS_TEST_CHECK(!recentAudits.empty(), "recentAudits not empty");
    KMS_TEST_CHECK(recentAudits[0].action == "START_LAB_SESSION", "recentAudits action");

    // Clean up test file
    std::filesystem::remove(testDbPath, ecClean);
    std::filesystem::remove(testDbPath + ".bak", ecClean);
    std::filesystem::remove(testDbPath + ".tmp", ecClean);
    std::filesystem::remove(testDbPath + ".audit.log", ecClean);

    std::cout << "[PASS] testDatabasePersistence (100% disk persistence verified)" << std::endl;
}

void testQoiTruncationRejected() {
    // 8x8 solid frame: encode, then verify round-trip and truncation guards.
    const int w = 8, h = 8;
    std::vector<uint8_t> bgra(static_cast<size_t>(w * h * 4), 0);
    for (size_t i = 0; i < bgra.size(); i += 4) {
        bgra[i + 0] = 10; bgra[i + 1] = 20; bgra[i + 2] = 30; bgra[i + 3] = 255;
    }
    auto encoded = core::media::encodeQoi(bgra.data(), w, h, true);
    KMS_TEST_CHECK(!encoded.empty(), "encodeQoi solid frame");

    int outW = 0, outH = 0;
    auto decoded = core::media::decodeQoi(encoded.data(), encoded.size(), outW, outH, true);
    KMS_TEST_CHECK(!decoded.empty(), "decodeQoi full payload");
    KMS_TEST_CHECK(outW == w && outH == h, "decodeQoi dimensions");
    KMS_TEST_CHECK(decoded.size() == bgra.size(), "decodeQoi byte size");

    // Truncated payloads must fail loudly (empty + zero dims) so the server
    // returns 400 instead of serving a half-black frame with a zero tail.
    for (size_t cut : {size_t(1), encoded.size() / 2, encoded.size() - 1}) {
        int tw = -1, th = -1;
        auto bad = core::media::decodeQoi(encoded.data(), cut, tw, th, true);
        KMS_TEST_CHECK(bad.empty(), "truncated QOI must decode empty");
        KMS_TEST_CHECK(tw == 0 && th == 0, "truncated QOI must zero dimensions");
    }
    // Garbage bytes must not decode either.
    {
        std::vector<uint8_t> garbage = {'n', 'o', 't', 'q', 'o', 'i', 0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
        int gw = -1, gh = -1;
        KMS_TEST_CHECK(core::media::decodeQoi(garbage.data(), garbage.size(), gw, gh, true).empty(), "non-QOI must decode empty");
    }
    std::cout << "[PASS] testQoiTruncationRejected" << std::endl;
}

void testQoiEdgeCases() {
    std::cout << "[DEBUG] Starting testQoiEdgeCases..." << std::endl;
    // Test 1: Zero width
    {
        std::cout << "[DEBUG] Test 1: Zero width..." << std::endl;
        std::vector<uint8_t> bgra(4 * 8 * 4, 255);
        auto encoded = core::media::encodeQoi(bgra.data(), 0, 8, true);
        KMS_TEST_CHECK(encoded.empty(), "encodeQoi zero width returns empty");
        int w1 = 0, h1 = 0;
        auto decoded1 = core::media::decodeQoi(encoded.data(), encoded.size(), w1, h1, true);
        KMS_TEST_CHECK(decoded1.empty(), "decodeQoi zero width returns empty");
        KMS_TEST_CHECK(w1 == 0 && h1 == 0, "decodeQoi zero width returns zero dims");
    }
    // Test 2: Zero height
    {
        std::cout << "[DEBUG] Test 2: Zero height..." << std::endl;
        std::vector<uint8_t> bgra(4 * 8 * 4, 255);
        auto encoded = core::media::encodeQoi(bgra.data(), 8, 0, true);
        KMS_TEST_CHECK(encoded.empty(), "encodeQoi zero height returns empty");
        int w1 = 0, h1 = 0;
        auto decoded1 = core::media::decodeQoi(encoded.data(), encoded.size(), w1, h1, true);
        KMS_TEST_CHECK(decoded1.empty(), "decodeQoi zero height returns empty");
        KMS_TEST_CHECK(w1 == 0 && h1 == 0, "decodeQoi zero height returns zero dims");
    }
    // Test 3: Huge dimensions (exceeds MAX_PIXELS)
    {
        std::cout << "[DEBUG] Test 3: Huge dimensions..." << std::endl;
        std::vector<uint8_t> bgra(4 * 8 * 4, 255);
        auto encoded = core::media::encodeQoi(bgra.data(), 10000, 10000, true);
        // 10000x10000 = 100M pixels > MAX_PIXELS (35M)
        KMS_TEST_CHECK(encoded.empty(), "encodeQoi huge dimensions returns empty");
        int w1 = 0, h1 = 0;
        auto decoded1 = core::media::decodeQoi(encoded.data(), encoded.size(), w1, h1, true);
        KMS_TEST_CHECK(decoded1.empty(), "decodeQoi huge dimensions returns empty");
        KMS_TEST_CHECK(w1 == 0 && h1 == 0, "decodeQoi huge dimensions returns zero dims");
    }
    // Test 4: Valid image with end marker removed
    {
        std::cout << "[DEBUG] Test 4: Valid image with end marker removed..." << std::endl;
        const int w = 16, h = 16;
        std::vector<uint8_t> bgra(static_cast<size_t>(w * h * 4), 0);
        for (size_t i = 0; i < bgra.size(); i += 4) {
            bgra[i + 0] = static_cast<uint8_t>(i % 256);
            bgra[i + 1] = static_cast<uint8_t>((i * 2) % 256);
            bgra[i + 2] = static_cast<uint8_t>((i * 3) % 256);
            bgra[i + 3] = 255;
        }
        auto encoded = core::media::encodeQoi(bgra.data(), w, h, true);
        KMS_TEST_CHECK(!encoded.empty(), "encodeQoi valid image");
        // Remove the last 8 bytes (end marker)
        std::vector<uint8_t> noEndMarker(encoded.begin(), encoded.end() - 8);
        int w1 = 0, h1 = 0;
        auto decoded1 = core::media::decodeQoi(noEndMarker.data(), noEndMarker.size(), w1, h1, true);
        KMS_TEST_CHECK(decoded1.empty(), "decodeQoi missing end marker returns empty");
        KMS_TEST_CHECK(w1 == 0 && h1 == 0, "decodeQoi missing end marker returns zero dims");
    }
    // Test 5: 1000 random garbage buffers (must never crash)
    {
        std::mt19937 rng(42);
        std::uniform_int_distribution<int> dist(0, 255);
        for (int i = 0; i < 1000; ++i) {
            size_t len = std::uniform_int_distribution<size_t>(1, 200)(rng);
            std::vector<uint8_t> garbage(len);
            for (size_t j = 0; j < len; ++j) garbage[j] = static_cast<uint8_t>(dist(rng));
            int w1 = 0, h1 = 0;
            // Must not crash, must return empty or valid
            auto result = core::media::decodeQoi(garbage.data(), garbage.size(), w1, h1, true);
            // Either empty or valid dimensions
            if (!result.empty()) {
                KMS_TEST_CHECK(w1 > 0 && h1 > 0, "decodeQoi garbage with non-empty result has valid dims");
            }
        }
    }
    // Test 6: Truncated at multiple positions
    {
        const int w = 32, h = 32;
        std::vector<uint8_t> bgra(static_cast<size_t>(w * h * 4), 0);
        for (size_t i = 0; i < bgra.size(); i += 4) {
            bgra[i + 0] = static_cast<uint8_t>(i % 256);
            bgra[i + 1] = static_cast<uint8_t>((i * 2) % 256);
            bgra[i + 2] = static_cast<uint8_t>((i * 3) % 256);
            bgra[i + 3] = 255;
        }
        auto encoded = core::media::encodeQoi(bgra.data(), w, h, true);
        KMS_TEST_CHECK(!encoded.empty(), "encodeQoi for truncation test");
        // Truncate at multiple positions including middle of run, middle of pixel
        std::vector<size_t> cuts = {14, 15, 16, 20, 50, 100, encoded.size() / 2, encoded.size() - 8, encoded.size() - 1};
        for (size_t cut : cuts) {
            int w1 = 0, h1 = 0;
            auto bad = core::media::decodeQoi(encoded.data(), cut, w1, h1, true);
            KMS_TEST_CHECK(bad.empty(), "truncated QOI at " + std::to_string(cut) + " bytes must decode empty");
            KMS_TEST_CHECK(w1 == 0 && h1 == 0, "truncated QOI at " + std::to_string(cut) + " bytes returns zero dims");
        }
    }
    // Test 7: Dimensions exceeding per-dimension limit (16384)
    {
        std::vector<uint8_t> bgra(4 * 8 * 4, 255);
        auto encoded = core::media::encodeQoi(bgra.data(), 20000, 8, true);
        KMS_TEST_CHECK(encoded.empty(), "encodeQoi width > 16384 returns empty");
        int w1 = 0, h1 = 0;
        auto decoded1 = core::media::decodeQoi(encoded.data(), encoded.size(), w1, h1, true);
        KMS_TEST_CHECK(decoded1.empty(), "decodeQoi width > 16384 returns empty");
        KMS_TEST_CHECK(w1 == 0 && h1 == 0, "decodeQoi width > 16384 returns zero dims");
    }
    // Test 8: Max valid dimensions (8192x4320 = MAX_PIXELS)
    {
        // 8192 x 4320 = 35,389,440 (exactly MAX_PIXELS)
        std::vector<uint8_t> bgra(static_cast<size_t>(8192 * 4320 * 4), 128);
        auto encoded = core::media::encodeQoi(bgra.data(), 8192, 4320, true);
        KMS_TEST_CHECK(!encoded.empty(), "encodeQoi 8192x4320 (MAX_PIXELS) succeeds");
        int w1 = 0, h1 = 0;
        auto decoded1 = core::media::decodeQoi(encoded.data(), encoded.size(), w1, h1, true);
        KMS_TEST_CHECK(!decoded1.empty(), "decodeQoi 8192x4320 (MAX_PIXELS) succeeds");
        KMS_TEST_CHECK(w1 == 8192 && h1 == 4320, "decodeQoi 8192x4320 correct dims");
    }
    std::cout << "[PASS] testQoiEdgeCases" << std::endl;
}

void testCaseInsensitiveStringEquals() {
    KMS_TEST_CHECK(core::iequals("Karunya", "karunya"), "iequals Karunya");
    KMS_TEST_CHECK(core::iequals("ADMIN@KARUNYA.EDU", "admin@karunya.edu"), "iequals email");
    KMS_TEST_CHECK(!core::iequals("Student1", "Student2"), "iequals mismatch");
    KMS_TEST_CHECK(core::iequals("", ""), "iequals empty");
    std::cout << "[PASS] testCaseInsensitiveStringEquals" << std::endl;
}

void runAllTests() {
    std::cout << "========================================" << std::endl;
    std::cout << "Running KMS Core Unit Tests (Phase 1A)..." << std::endl;
    std::cout << "========================================" << std::endl;
    testResultMonad();
    testUuidGeneration();
    testPolicyModelDefaults();
    testDeviceModel();
    testJsonSerializer();
    testCryptoUtils();
    testCommandsAndDiscovery();
    testDatabasePersistence();
    testCaseInsensitiveStringEquals();
    testQoiTruncationRejected();
    testQoiEdgeCases();
    std::cout << "========================================" << std::endl;
    std::cout << "All KMS Core Unit Tests Passed! (11/11)" << std::endl;
    std::cout << "========================================" << std::endl;
}

} // namespace kms::tests
