#include "apps/kms-server/services/BulkImportService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-agent/services/AgentPolicyWatchdog.hpp"
#include "core/common/Uuid.hpp"
#include "core/logging/Logger.hpp"
#include <iostream>
#include <cstdlib>
#include <vector>
#include <thread>
#include <future>
#include <chrono>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

using namespace kms;
using namespace kms::server::services;
using namespace kms::agent::services;

void testBulkCsvImport() {
    std::cout << "Testing Bulk CSV Student/Faculty Importer...\n";

    for (const char* uname : {"csv_student1", "csv_student2", "csv_student3", "csv_faculty1"}) {
        auto uOpt = AuthService::instance().getUserByUsername(uname);
        if (uOpt) {
            (void)AuthService::instance().deleteUser(uOpt->userId);
        }
    }

    std::string sampleCsv =
        "username,password,fullName,email,role,regOrEmpId,department\n"
        "csv_student1,pass123,Alice Smith,alice@karunya.edu,Student,URK21CS101,CSE\n"
        "csv_student2,pass123,Bob Jones,bob@karunya.edu,Student,URK21CS102,CSE\n"
        "csv_student3,pass123,Charlie Brown,charlie@karunya.edu,Student,URK21CS103,CSE\n"
        "csv_faculty1,facpass123,Dr. Alice Faculty,afac@karunya.edu,Faculty,EMP901,CSE\n";

    auto res = BulkImportService::instance().importUsersFromCsv(sampleCsv);
    KMS_TEST_CHECK(res.isOk(), "Bulk CSV import must succeed");
    auto summary = res.value();
    KMS_TEST_CHECK(summary.totalRows == 4, "Total rows imported mismatch");
    KMS_TEST_CHECK(summary.importedCount == 4, "Imported count mismatch");
    KMS_TEST_CHECK(summary.failedCount == 0, "Failed count should be zero");

    // Verify imported student can authenticate
    auto authRes = AuthService::instance().login("csv_student1", "pass123");
    KMS_TEST_CHECK(authRes.isOk(), "Imported student login must succeed");
    KMS_TEST_CHECK(authRes.value().fullName == "Alice Smith", "Imported student fullName mismatch");

    std::cout << "[PASS] testBulkCsvImport\n";
}

void testPolicyWatchdogFailSafe() {
    std::cout << "Testing Fail-Safe Policy Watchdog & Zero Residual State...\n";

    auto& watchdog = AgentPolicyWatchdog::instance();
    watchdog.start();

    core::LabSessionPolicy policy;
    policy.screenMonitoringEnabled = true;
    policy.clipboardAccess = core::PolicyPermission::Deny;
    policy.appSwitching = core::PolicyPermission::Deny;
    policy.blockedProcessNames = {"notepad.exe", "calc.exe"};

    watchdog.applyPolicy(policy);
    KMS_TEST_CHECK(watchdog.isPolicyActive(), "Policy watchdog should be active");

    // Reset to default
    watchdog.resetToDefaultState();
    KMS_TEST_CHECK(!watchdog.isPolicyActive(), "Policy watchdog should be inactive after reset");

    watchdog.stop();
    std::cout << "[PASS] testPolicyWatchdogFailSafe\n";
}

void test60DeviceScaleConcurrency() {
    std::cout << "Testing 60-PC Scale High-Concurrency Simulation...\n";

    const int NUM_DEVICES = 60;
    std::vector<std::future<bool>> futures;

    auto startTime = std::chrono::high_resolution_clock::now();

    for (int i = 1; i <= NUM_DEVICES; ++i) {
        futures.push_back(std::async(std::launch::async, [i]() {
            core::DeviceInfo dev;
            dev.deviceId = "dev-scale-" + std::to_string(i);
            dev.hostname = "KMS-LAB3-PC" + std::to_string(i);
            dev.currentIpAddress = "192.168.1." + std::to_string(100 + i);
            dev.osType = core::OperatingSystemType::Windows;
            dev.osVersion = "10.0.22631";
            dev.cpuArchitecture = "x86_64";
            dev.agentVersion = "1.0.0";
            dev.status = core::DeviceStatus::Online;
            dev.capabilities.canCaptureScreen = true;
            dev.capabilities.canInjectKeyboard = true;
            dev.capabilities.canInjectMouse = true;
            dev.capabilities.canLockScreen = true;

            // Register
            auto regRes = DeviceRegistryService::instance().registerOrUpdateDevice(dev);
            if (!regRes.isOk()) return false;

            // Approve
            auto appRes = DeviceRegistryService::instance().approveDevice(dev.deviceId);
            if (!appRes.isOk()) return false;

            // Heartbeat updates
            for (int h = 0; h < 5; ++h) {
                auto hbRes = DeviceRegistryService::instance().updateHeartbeat(dev.deviceId, dev.currentIpAddress);
                if (!hbRes.isOk()) return false;
            }

            return true;
        }));
    }

    for (auto& f : futures) {
        bool res = f.get();
        KMS_TEST_CHECK(res == true, "Device thread simulation failed");
    }

    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::high_resolution_clock::now() - startTime
    ).count();

    size_t onlineCount = DeviceRegistryService::instance().getOnlineDeviceCount();
    KMS_TEST_CHECK(onlineCount >= NUM_DEVICES, "Online devices count must be at least 60");

    std::cout << "Successfully processed 60 concurrent lab workstations with heartbeats in "
              << elapsed << " ms!\n";
    std::cout << "[PASS] test60DeviceScaleConcurrency\n";
}
