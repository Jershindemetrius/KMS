#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/HttpRequest.hpp"
#include "apps/kms-server/http/HttpResponse.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/BulkImportService.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-console/api/FrameRefreshManager.hpp"
#include "database/src/DatabaseManager.hpp"
#include "database/src/PostgresClient.hpp"
#include "core/common/Uuid.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/security/CryptoUtils.hpp"
#include <iostream>
#include <stdexcept>
#include <cassert>
#include <vector>
#include <future>
#include <chrono>
#include <fstream>
#include <sstream>
#include <thread>
#include <atomic>
#include <memory>
#include <algorithm>

#ifndef _WIN32
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <fcntl.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#else
#include <windows.h>
#endif

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

namespace kms::tests {

using namespace kms::server::http;
using namespace kms::server::api;
using namespace kms::server::services;
using namespace kms::console::api;

static std::string s_testExecutablePath;

void setTestExecutablePath(const std::string& path) {
    s_testExecutablePath = path;
}

static std::string getCurrentExecutablePath() {
    if (!s_testExecutablePath.empty()) {
        return s_testExecutablePath;
    }
#if defined(__APPLE__)
    char path[1024];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) == 0) {
        return std::string(path);
    }
#elif defined(_WIN32)
    char path[MAX_PATH];
    if (GetModuleFileNameA(NULL, path, MAX_PATH) > 0) {
        return std::string(path);
    }
#else
    char path[1024];
    ssize_t len = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (len != -1) {
        path[len] = '\0';
        return std::string(path);
    }
#endif
    return "./build/tests/kms_unit_tests";
}

struct SubprocessResult {
    bool completed = false;      // true if subprocess completed within timeout
    bool timedOut = false;       // true if subprocess timed out and was killed
    int exitCode = -1;           // exit code (0 = success)
    std::string diagnostic;      // diagnostic message or captured output
};

// Priority 2 & Priority 3: Dedicated child-process worker scenario execution.
// Executed when kms_unit_tests is invoked with --child-worker=<scenario>.
// Executing a dedicated subprocess entrypoint via execv / CreateProcess guarantees
// that no parent worker threads or held mutexes exist in the child address space.
int runChildWorkerScenario(const std::string& scenario, int argc, char* argv[]) {
    if (scenario == "deliberate-stall") {
        std::this_thread::sleep_for(std::chrono::seconds(10));
        std::cout << "STALL_COMPLETED" << std::endl;
        return 0;
    }

    if (scenario == "exit-code-test") {
        int code = 0;
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i] ? argv[i] : "";
            if (arg.rfind("--code=", 0) == 0) {
                try {
                    code = std::stoi(arg.substr(7));
                } catch (...) {}
            }
        }
        std::cout << "EXITING_WITH_" << code << std::endl;
        return code;
    }

    if (scenario == "large-output-test") {
        // Generates 80 KB of output (larger than typical 64 KB pipe buffer)
        // to prove that the parent drains concurrently without deadlock
        std::string chunk(1024, 'K');
        for (int i = 0; i < 80; ++i) {
            std::cout << chunk;
        }
        std::cout << std::endl;
        return 0;
    }

    if (scenario == "http-401-deadlock") {
        uint16_t port = 0;
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i] ? argv[i] : "";
            if (arg.rfind("--port=", 0) == 0) {
                try {
                    port = static_cast<uint16_t>(std::stoi(arg.substr(7)));
                } catch (...) {}
            }
        }
        if (port == 0) {
            std::cerr << "FAIL: Missing or invalid --port argument" << std::endl;
            return 2;
        }

        auto& client = KmsApiClient::instance();
        client.setServerEndpoint("127.0.0.1", port);
        client.setTlsEnabled(false);
        client.setAuthToken("expired_jwt_token_for_deadlock_test");

        std::atomic<bool> expiryCallbackRan{false};
        std::atomic<bool> nestedConsumeSuccess{false};

        client.setSessionExpiredCallback([&]() {
            expiryCallbackRan.store(true);
            // Critical regression test: consumeSessionExpired() acquires m_mutex.
            // In the bug, request() held m_mutex when invoking this callback, causing a deadlock!
            bool consumed = client.consumeSessionExpired();
            if (consumed) {
                nestedConsumeSuccess.store(true);
            }
        });

        auto wireResp = client.request("GET", "/api/v1/classes");

        if (wireResp.statusCode != 401) {
            std::cerr << "FAIL: Expected status 401, got " << wireResp.statusCode << std::endl;
            return 3;
        }
        if (!expiryCallbackRan.load()) {
            std::cerr << "FAIL: Session expiry callback did not run" << std::endl;
            return 4;
        }
        if (!nestedConsumeSuccess.load()) {
            std::cerr << "FAIL: Nested consumeSessionExpired failed" << std::endl;
            return 5;
        }

        std::cout << "SUCCESS" << std::endl;
        return 0;
    }

    std::cerr << "FAIL: Unknown child worker scenario: " << scenario << std::endl;
    return 1;
}

// Priority 1, 2 & 3: Safe Subprocess Runner.
// On POSIX:
// 1. Prebuilds child arguments, pointer array, and captures raw C pointers in the parent BEFORE calling fork().
// 2. Child performs strictly async-signal-safe system calls (close, dup2, execv with raw pointers, _exit).
//    Zero dynamic memory allocations (malloc/new), zero std:: calls, zero mutexes, zero member functions.
// 3. Parent enforces hard timeout, SIGKILL, and waitpid() reap (no zombie processes, no descriptor leaks).
// 4. Concurrently drains the diagnostic pipe non-blockingly so child cannot block on pipe buffer capacity.
// On Windows:
// Uses CreateProcessA + WaitForSingleObject + TerminateProcess + PeekNamedPipe concurrent drain (zero thread detachment).
SubprocessResult runWorkerSubprocess(const std::string& scenario,
                                    const std::vector<std::string>& extraArgs,
                                    std::chrono::milliseconds timeout,
                                    const std::string& overrideExecPath = "") {
    SubprocessResult result;
    std::string execPath = overrideExecPath.empty() ? getCurrentExecutablePath() : overrideExecPath;

#ifndef _WIN32
    // 1. Construct all child argument strings and pointer array in the PARENT
    // before calling fork(). This guarantees that in the child between fork() and execv(),
    // NO heap allocations, NO C++ standard-library calls, and NO mutex locks are executed.
    std::string workerArg = "--child-worker=" + scenario;
    std::vector<std::string> argStorage;
    argStorage.reserve(2 + extraArgs.size());
    argStorage.push_back(execPath);
    argStorage.push_back(workerArg);
    for (const auto& a : extraArgs) {
        argStorage.push_back(a);
    }

    std::vector<char*> rawArgs;
    rawArgs.reserve(argStorage.size() + 1);
    for (auto& s : argStorage) {
        rawArgs.push_back(s.data());
    }
    rawArgs.push_back(nullptr);

    // Precompute raw C pointers in parent before fork() to ensure zero member calls in child
    const char* childExecPath = execPath.c_str();
    char* const* childArgs = rawArgs.data();

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        result.completed = false;
        result.timedOut = false;
        result.exitCode = -1;
        result.diagnostic = "Failed to create pipe for worker subprocess: " + std::string(strerror(errno));
        return result;
    }

    std::cout.flush();
    std::cerr.flush();

    pid_t pid = fork();
    if (pid < 0) {
        int forkErr = errno;
        close(pipefd[0]);
        close(pipefd[1]);
        result.completed = false;
        result.timedOut = false;
        result.exitCode = -1;
        result.diagnostic = "Failed to fork worker subprocess: " + std::string(strerror(forkErr));
        return result;
    }

    if (pid == 0) {
        // --- CHILD PROCESS ---
        // STRICT ASYNC-SIGNAL-SAFE OPERATIONS ONLY:
        // No heap allocations, no mutexes, no C++ standard library calls, no member functions!
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        if (pipefd[1] > STDERR_FILENO) {
            close(pipefd[1]);
        }

        // execv completely replaces process image using precomputed C pointers.
        execv(childExecPath, childArgs);

        // If execv returns, it failed. Must use _exit (async-signal-safe).
        _exit(127);
    }

    // --- PARENT PROCESS ---
    close(pipefd[1]); // Close unused write end in parent

    // Set read end non-blocking so parent can drain concurrently while waiting
    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) {
        fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);
    }

    auto start = std::chrono::steady_clock::now();
    bool childFinished = false;
    std::string output;
    output.reserve(4096);
    constexpr size_t kMaxOutputCapture = 128 * 1024; // 128 KB bounded limit to prevent memory exhaustion
    char readBuf[1024];

    while (std::chrono::steady_clock::now() - start < timeout) {
        // Concurrently drain any output produced by child so pipe buffer never fills up and blocks child
        ssize_t n = 0;
        while ((n = read(pipefd[0], readBuf, sizeof(readBuf))) > 0) {
            if (output.size() < kMaxOutputCapture) {
                size_t toAppend = std::min(static_cast<size_t>(n), kMaxOutputCapture - output.size());
                output.append(readBuf, toAppend);
            }
        }

        int status = 0;
        pid_t res = waitpid(pid, &status, WNOHANG);
        if (res == pid) {
            childFinished = true;
            result.completed = true;
            result.timedOut = false;
            if (WIFEXITED(status)) {
                result.exitCode = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                result.exitCode = 128 + WTERMSIG(status);
            }
            break;
        } else if (res < 0) {
            if (errno == ECHILD) {
                childFinished = true;
                result.completed = true;
                result.timedOut = false;
                result.exitCode = -1;
            }
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    if (!childFinished) {
        // Hard-terminate stalled or deadlocked child process with SIGKILL
        kill(pid, SIGKILL);
        int status = 0;
        waitpid(pid, &status, 0); // Reap child process to prevent zombies
        result.completed = false;
        result.timedOut = true;
        result.exitCode = -1;
        result.diagnostic = "Child worker process timed out and was killed with SIGKILL";
        close(pipefd[0]);
        return result;
    }

    // Child finished within timeout: drain any remaining bytes in the pipe
    ssize_t n = 0;
    while ((n = read(pipefd[0], readBuf, sizeof(readBuf))) > 0) {
        if (output.size() < kMaxOutputCapture) {
            size_t toAppend = std::min(static_cast<size_t>(n), kMaxOutputCapture - output.size());
            output.append(readBuf, toAppend);
        }
    }
    close(pipefd[0]);

    while (!output.empty() && (output.back() == '\n' || output.back() == '\r' || output.back() == ' ')) {
        output.pop_back();
    }
    result.diagnostic = output;
    return result;

#else
    // --- WINDOWS SAFE PROCESS ISOLATION ---
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;

    HANDLE hRead = NULL;
    HANDLE hWrite = NULL;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
        result.completed = false;
        result.timedOut = false;
        result.exitCode = -1;
        result.diagnostic = "Failed to create pipe for Windows worker subprocess";
        return result;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.dwFlags |= STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    std::string cmdLine = "\"" + execPath + "\" --child-worker=" + scenario;
    for (const auto& a : extraArgs) {
        cmdLine += " " + a;
    }

    BOOL created = CreateProcessA(
        NULL,
        cmdLine.data(),
        NULL,
        NULL,
        TRUE,
        0,
        NULL,
        NULL,
        &si,
        &pi
    );

    CloseHandle(hWrite);

    if (!created) {
        CloseHandle(hRead);
        result.completed = false;
        result.timedOut = false;
        result.exitCode = -1;
        result.diagnostic = "Failed to launch child worker process on Windows";
        return result;
    }

    DWORD waitStart = GetTickCount();
    DWORD timeoutMs = static_cast<DWORD>(timeout.count());
    char buffer[1024];
    std::string output;
    output.reserve(4096);
    constexpr size_t kMaxOutputCapture = 128 * 1024;
    bool childFinished = false;

    while (GetTickCount() - waitStart < timeoutMs) {
        // Concurrently drain any output produced by child using PeekNamedPipe
        DWORD bytesAvail = 0;
        if (PeekNamedPipe(hRead, NULL, 0, NULL, &bytesAvail, NULL) && bytesAvail > 0) {
            DWORD bytesRead = 0;
            DWORD toRead = (std::min)(bytesAvail, static_cast<DWORD>(sizeof(buffer) - 1));
            if (ReadFile(hRead, buffer, toRead, &bytesRead, NULL) && bytesRead > 0) {
                if (output.size() < kMaxOutputCapture) {
                    size_t toAppend = std::min(static_cast<size_t>(bytesRead), kMaxOutputCapture - output.size());
                    output.append(buffer, toAppend);
                }
            }
        }

        DWORD waitRes = WaitForSingleObject(pi.hProcess, 10);
        if (waitRes == WAIT_OBJECT_0) {
            DWORD exitCode = 0;
            GetExitCodeProcess(pi.hProcess, &exitCode);
            result.completed = true;
            result.timedOut = false;
            result.exitCode = static_cast<int>(exitCode);
            childFinished = true;
            break;
        }
    }

    if (!childFinished) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 1000);
        result.completed = false;
        result.timedOut = true;
        result.exitCode = -1;
        result.diagnostic = "Child worker process timed out and was terminated via TerminateProcess";
    } else {
        // Final drain
        DWORD bytesAvail = 0;
        while (PeekNamedPipe(hRead, NULL, 0, NULL, &bytesAvail, NULL) && bytesAvail > 0) {
            DWORD bytesRead = 0;
            DWORD toRead = (std::min)(bytesAvail, static_cast<DWORD>(sizeof(buffer) - 1));
            if (ReadFile(hRead, buffer, toRead, &bytesRead, NULL) && bytesRead > 0) {
                if (output.size() < kMaxOutputCapture) {
                    size_t toAppend = std::min(static_cast<size_t>(bytesRead), kMaxOutputCapture - output.size());
                    output.append(buffer, toAppend);
                }
            } else {
                break;
            }
        }
        while (!output.empty() && (output.back() == '\n' || output.back() == '\r' || output.back() == ' ')) {
            output.pop_back();
        }
        result.diagnostic = output;
    }

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hRead);
    return result;
#endif
}

void testPhase1Stability() {
    std::cout << "[INFO] Starting testPhase1Stability..." << std::endl;

    HttpRouter router;
    ApiController controller;
    controller.registerRoutes(router);

    // =========================================================================
    // WORKSTREAM A: HttpRouter Duplicate Parameterized Route Registration Guard
    // =========================================================================
    {
        std::cout << "  -> Testing Workstream A: Duplicate parameterized route detection..." << std::endl;
        bool caughtDuplicate = false;
        try {
            // Register an identical route that should conflict with existing route
            router.addRoute(HttpMethod::Post, "/api/v1/classes/:id/roster/import",
                [](const HttpRequest&) {
                    return HttpResponse::ok("duplicate");
                });
        } catch (const std::runtime_error& ex) {
            caughtDuplicate = true;
        }
        KMS_TEST_CHECK(caughtDuplicate, "HttpRouter must reject duplicate parameterized route registration");
    }

    // Set up Admin account for testing
    std::string adminEmail = "admin_phase1_" + core::Uuid::generateV4().substr(0, 6) + "@karunya.edu";
    std::string adminPassword = "AdminSecret#2026!";
    {
        HttpRequest setupReq;
        setupReq.method = HttpMethod::Post;
        setupReq.path = "/api/v1/auth/setup-admin";
        core::json::Value body(core::json::Object{});
        body["email"] = adminEmail;
        body["password"] = adminPassword;
        body["fullName"] = "Phase1 Admin";
        setupReq.body = body.serialize();
        auto resp = router.route(setupReq);
        KMS_TEST_CHECK(resp.statusCode == 200 || resp.statusCode == 201 || resp.statusCode == 400, "Setup admin");
    }

    // Login as Admin
    std::string adminToken;
    {
        HttpRequest loginReq;
        loginReq.method = HttpMethod::Post;
        loginReq.path = "/api/v1/auth/login";
        core::json::Value body(core::json::Object{});
        body["email"] = adminEmail;
        body["password"] = adminPassword;
        loginReq.body = body.serialize();
        auto resp = router.route(loginReq);
        KMS_TEST_CHECK(resp.statusCode == 200, "Admin login status 200");
        adminToken = core::json::Value::parse(resp.body)["token"].asString();
        KMS_TEST_CHECK(!adminToken.empty(), "Admin token must not be empty");
    }

    // Create Faculty A and Faculty B
    std::string facAEmail = "facA_" + core::Uuid::generateV4().substr(0, 6) + "@karunya.edu";
    std::string facBEmail = "facB_" + core::Uuid::generateV4().substr(0, 6) + "@karunya.edu";
    std::string facPassword = "FacultySecret#2026!";
    std::string facAToken, facBToken;

    for (int i = 0; i < 2; ++i) {
        std::string email = (i == 0) ? facAEmail : facBEmail;
        HttpRequest createReq;
        createReq.method = HttpMethod::Post;
        createReq.path = "/api/v1/users";
        createReq.headers["Authorization"] = "Bearer " + adminToken;
        core::json::Value body(core::json::Object{});
        body["email"] = email;
        body["password"] = facPassword;
        body["fullName"] = (i == 0) ? "Faculty A" : "Faculty B";
        body["role"] = "Faculty";
        body["mustChangePassword"] = false;
        createReq.body = body.serialize();
        auto resp = router.route(createReq);
        KMS_TEST_CHECK(resp.statusCode == 200 || resp.statusCode == 201, "Create faculty");

        HttpRequest loginReq;
        loginReq.method = HttpMethod::Post;
        loginReq.path = "/api/v1/auth/login";
        core::json::Value lbody(core::json::Object{});
        lbody["email"] = email;
        lbody["password"] = facPassword;
        loginReq.body = lbody.serialize();
        auto lresp = router.route(loginReq);
        KMS_TEST_CHECK(lresp.statusCode == 200, "Faculty login");
        if (i == 0) facAToken = core::json::Value::parse(lresp.body)["token"].asString();
        else facBToken = core::json::Value::parse(lresp.body)["token"].asString();
    }

    // Faculty A creates Class A
    std::string classAId;
    {
        HttpRequest createClassReq;
        createClassReq.method = HttpMethod::Post;
        createClassReq.path = "/api/v1/classes";
        createClassReq.headers["Authorization"] = "Bearer " + facAToken;
        core::json::Value body(core::json::Object{});
        body["courseName"] = "Stability Lab";
        body["courseCode"] = "CS101";
        body["department"] = "CSE";
        createClassReq.body = body.serialize();
        auto resp = router.route(createClassReq);
        KMS_TEST_CHECK(resp.statusCode == 200 || resp.statusCode == 201, "Faculty A create class");
        classAId = core::json::Value::parse(resp.body)["classId"].asString();
        KMS_TEST_CHECK(!classAId.empty(), "Class ID created");
    }

    // =========================================================================
    // WORKSTREAM A: CSV Roster Import Verification
    // =========================================================================
    {
        std::cout << "  -> Testing Workstream A: CSV Roster import permissions and parsing..." << std::endl;

        // 1. Non-existent class returns 404
        HttpRequest badClassReq;
        badClassReq.method = HttpMethod::Post;
        badClassReq.path = "/api/v1/classes/nonexistent-class-id-999/roster/import";
        badClassReq.headers["Authorization"] = "Bearer " + facAToken;
        core::json::Value body(core::json::Object{});
        body["csvData"] = "Register No,Name,Email\nURK26CS001,Student One,s1@karunya.edu\n";
        badClassReq.headers["content-type"] = "application/json";
        badClassReq.body = body.serialize();
        auto resp404 = router.route(badClassReq);
        KMS_TEST_CHECK(resp404.statusCode == 404, "Import to nonexistent class must return 404");

        // 2. Foreign Faculty B attempting import to Faculty A's class returns 403 Forbidden
        HttpRequest forbiddenReq;
        forbiddenReq.method = HttpMethod::Post;
        forbiddenReq.path = "/api/v1/classes/" + classAId + "/roster/import";
        forbiddenReq.headers["Authorization"] = "Bearer " + facBToken;
        forbiddenReq.headers["content-type"] = "application/json";
        forbiddenReq.body = body.serialize();
        auto resp403 = router.route(forbiddenReq);
        KMS_TEST_CHECK(resp403.statusCode == 403, "Import to foreign faculty class must return 403");

        // 3. Empty CSV returns 400 Bad Request
        HttpRequest emptyCsvReq;
        emptyCsvReq.method = HttpMethod::Post;
        emptyCsvReq.path = "/api/v1/classes/" + classAId + "/roster/import";
        emptyCsvReq.headers["Authorization"] = "Bearer " + facAToken;
        emptyCsvReq.headers["content-type"] = "application/json";
        core::json::Value emptyBody(core::json::Object{});
        emptyBody["csvData"] = "   \n\n  ";
        emptyCsvReq.body = emptyBody.serialize();
        auto respEmpty = router.route(emptyCsvReq);
        KMS_TEST_CHECK(respEmpty.statusCode == 400, "Empty CSV import must return 400");

        // 4. Valid Roster Import with standard headers
        std::string studentReg = "URK26CS" + core::Uuid::generateV4().substr(0, 4);
        std::string studentEmail = "stu_" + studentReg + "@karunya.edu";
        // Pre-create student so they exist in user directory
        {
            HttpRequest createStu;
            createStu.method = HttpMethod::Post;
            createStu.path = "/api/v1/users";
            createStu.headers["Authorization"] = "Bearer " + adminToken;
            createStu.headers["content-type"] = "application/json";
            core::json::Value sbody(core::json::Object{});
            sbody["email"] = studentEmail;
            sbody["fullName"] = "Valid Roster Student";
            sbody["registrationNumber"] = studentReg;
            sbody["role"] = "Student";
            sbody["password"] = "StudentSecret#2026!";
            createStu.body = sbody.serialize();
            auto stuResp = router.route(createStu);
            if (stuResp.statusCode != 200 && stuResp.statusCode != 201) {
                std::cerr << "Pre-create student failed with status " << stuResp.statusCode << " body: " << stuResp.body << std::endl;
            }
            KMS_TEST_CHECK(stuResp.statusCode == 200 || stuResp.statusCode == 201, "Pre-create student");
        }

        HttpRequest validImportReq;
        validImportReq.method = HttpMethod::Post;
        validImportReq.path = "/api/v1/classes/" + classAId + "/roster/import";
        validImportReq.headers["Authorization"] = "Bearer " + facAToken;
        validImportReq.headers["content-type"] = "application/json";
        core::json::Value validBody(core::json::Object{});
        validBody["csvData"] = "Register No,Name,Email\n" + studentReg + ",Valid Roster Student," + studentEmail + "\n";
        validImportReq.body = validBody.serialize();
        auto validResp = router.route(validImportReq);
        KMS_TEST_CHECK(validResp.statusCode == 200, "Valid roster import must return 200");
        auto vJson = core::json::Value::parse(validResp.body);
        KMS_TEST_CHECK(vJson["assignedCount"].asInt(0) >= 1 || vJson["success"].asBool(false), "Student assigned to class");

        // 5. Test CSV Parsing with quoted fields, commas inside quotes, duplicate records, and malformed rows
        std::string stuQuotedReg = "URK26CS" + core::Uuid::generateV4().substr(0, 4);
        std::string stuQuotedEmail = "quoted_" + stuQuotedReg + "@karunya.edu";
        {
            HttpRequest createStuQuoted;
            createStuQuoted.method = HttpMethod::Post;
            createStuQuoted.path = "/api/v1/users";
            createStuQuoted.headers["Authorization"] = "Bearer " + adminToken;
            createStuQuoted.headers["content-type"] = "application/json";
            core::json::Value qbody(core::json::Object{});
            qbody["email"] = stuQuotedEmail;
            qbody["fullName"] = "Special, Student Comma";
            qbody["registrationNumber"] = stuQuotedReg;
            qbody["role"] = "Student";
            qbody["password"] = "StudentSecret#2026!";
            createStuQuoted.body = qbody.serialize();
            auto qresp = router.route(createStuQuoted);
            KMS_TEST_CHECK(qresp.statusCode == 200 || qresp.statusCode == 201, "Create student with comma name");
        }

        // 6. Verify preview does NOT modify database
        // Query class before preview
        auto clsBefore = SessionCoordinatorService::instance().getClassById(classAId);
        KMS_TEST_CHECK(clsBefore.has_value(), "Class A exists before preview");
        size_t countBefore = clsBefore->enrolledStudentIds.size();

        // CSV containing:
        // - Row 1: Quoted field with comma inside ("Special, Student Comma")
        // - Row 2: Duplicate of Row 1
        // - Row 3: Malformed row (missing email / columns)
        std::string complexCsv =
            "Register No,Name,Email\n"
            + std::string("\"") + stuQuotedReg + "\",\"Special, Student Comma\",\"" + stuQuotedEmail + "\"\n"
            + std::string("\"") + stuQuotedReg + "\",\"Special, Student Comma\",\"" + stuQuotedEmail + "\"\n"
            + "MALFORMED_ROW_NO_COLUMNS\n";

        HttpRequest previewReq;
        previewReq.method = HttpMethod::Post;
        previewReq.path = "/api/v1/classes/" + classAId + "/roster/preview";
        previewReq.headers["Authorization"] = "Bearer " + facAToken;
        previewReq.headers["content-type"] = "application/json";
        core::json::Value prevBody(core::json::Object{});
        prevBody["csv"] = complexCsv;
        previewReq.body = prevBody.serialize();
        auto prevResp = router.route(previewReq);
        KMS_TEST_CHECK(prevResp.statusCode == 200, "Preview returns 200");
        auto prevJson = core::json::Value::parse(prevResp.body);

        KMS_TEST_CHECK(prevJson["valid"].asInt(0) >= 1, "Quoted row with internal comma is parsed as valid");
        KMS_TEST_CHECK(prevJson["duplicate"].asInt(0) >= 1, "Duplicate record in CSV detected and reported");
        KMS_TEST_CHECK(prevJson["notFound"].asInt(0) >= 1 || prevJson["total"].asInt(0) >= 3, "Malformed/unknown row handled");

        // Verify database was NOT modified by preview
        auto clsAfter = SessionCoordinatorService::instance().getClassById(classAId);
        KMS_TEST_CHECK(clsAfter.has_value(), "Class A exists after preview");
        size_t countAfter = clsAfter->enrolledStudentIds.size();
        KMS_TEST_CHECK(countBefore == countAfter, "Roster preview must NOT modify the database");

        // 7. Verify failed imports do NOT leave partial changes when atomicity is required
        std::string atomicFacultyEmail = "atomic_fac_" + core::Uuid::generateV4().substr(0, 6) + "@karunya.edu";
        std::string atomicCsv =
            "Karunya Mail,Password(DOB),Course Coordinator\n"
            + atomicFacultyEmail + ",FacultyPass#2026,Valid Coordinator\n"
            "duplicate_fail@karunya.edu\n"; // Missing password column -> validation failure

        auto atomicRes = BulkImportService::instance().importFacultyCsv(atomicCsv);
        KMS_TEST_CHECK(atomicRes.isOk(), "importFacultyCsv completes with summary");
        KMS_TEST_CHECK(atomicRes.value().failedCount > 0, "Validation failure detected");
        KMS_TEST_CHECK(atomicRes.value().importedCount == 0, "No records imported when transaction aborts");

        // Ensure row 1 was rolled back / never committed to database
        auto checkUser = kms::db::DatabaseManager::instance().getUserByEmail(atomicFacultyEmail);
        KMS_TEST_CHECK(!checkUser.has_value(), "Failed import must NOT leave partial database changes (atomicity preserved)");
    }

    // =========================================================================
    // WORKSTREAM B: Password Initialization & Forced Password Change Workflow
    // =========================================================================
    {
        std::cout << "  -> Testing Workstream B: mustChangePassword enforcement..." << std::endl;

        // 1. Create student without password -> auto-generates temp password and forces mustChangePassword = true
        std::string forcedStudentEmail = "forced_stu_" + core::Uuid::generateV4().substr(0, 6) + "@karunya.edu";
        std::string tempPassword;
        {
            HttpRequest createReq;
            createReq.method = HttpMethod::Post;
            createReq.path = "/api/v1/users";
            createReq.headers["Authorization"] = "Bearer " + adminToken;
            core::json::Value body(core::json::Object{});
            body["email"] = forcedStudentEmail;
            body["fullName"] = "Forced Change Student";
            body["role"] = "Student";
            createReq.body = body.serialize();
            auto resp = router.route(createReq);
            KMS_TEST_CHECK(resp.statusCode == 200 || resp.statusCode == 201, "Create student with auto temp password");
            auto rJson = core::json::Value::parse(resp.body);
            tempPassword = rJson["temporaryPassword"].asString();
            KMS_TEST_CHECK(!tempPassword.empty(), "Temporary password was generated");
            KMS_TEST_CHECK(rJson["mustChangePassword"].asBool(false) == true, "User marked with mustChangePassword = true");
        }

        // 2. Login with temp password
        std::string studentToken;
        {
            HttpRequest loginReq;
            loginReq.method = HttpMethod::Post;
            loginReq.path = "/api/v1/auth/login";
            core::json::Value body(core::json::Object{});
            body["email"] = forcedStudentEmail;
            body["password"] = tempPassword;
            loginReq.body = body.serialize();
            auto resp = router.route(loginReq);
            KMS_TEST_CHECK(resp.statusCode == 200, "Login with temp password succeeds");
            auto lJson = core::json::Value::parse(resp.body);
            KMS_TEST_CHECK(lJson["mustChangePassword"].asBool(false) == true, "Session reports mustChangePassword == true");
            studentToken = lJson["token"].asString();
            KMS_TEST_CHECK(!studentToken.empty(), "Token issued");
        }

        // 3. User with mustChangePassword == true is blocked from protected API endpoints (403 Forbidden)
        {
            HttpRequest protectedReq;
            protectedReq.method = HttpMethod::Get;
            protectedReq.path = "/api/v1/classes";
            protectedReq.headers["Authorization"] = "Bearer " + studentToken;
            auto resp = router.route(protectedReq);
            KMS_TEST_CHECK(resp.statusCode == 403, "Protected endpoint must be blocked with 403 for mustChangePassword accounts");
            auto errJson = core::json::Value::parse(resp.body);
            KMS_TEST_CHECK(errJson["mustChangePassword"].asBool(false) == true, "Error payload includes mustChangePassword indicator");
        }

        // 4. User CAN access /api/v1/auth/me to check identity
        {
            HttpRequest meReq;
            meReq.method = HttpMethod::Get;
            meReq.path = "/api/v1/auth/me";
            meReq.headers["Authorization"] = "Bearer " + studentToken;
            auto resp = router.route(meReq);
            KMS_TEST_CHECK(resp.statusCode == 200, "User with mustChangePassword can still call /api/v1/auth/me");
            auto meJson = core::json::Value::parse(resp.body);
            KMS_TEST_CHECK(meJson["mustChangePassword"].asBool(false) == true, "Me payload confirms mustChangePassword");
        }

        // 5. Failed password change (e.g. invalid current password) preserves mustChangePassword
        {
            HttpRequest badChangeReq;
            badChangeReq.method = HttpMethod::Post;
            badChangeReq.path = "/api/v1/auth/change-password";
            badChangeReq.headers["Authorization"] = "Bearer " + studentToken;
            core::json::Value body(core::json::Object{});
            body["currentPassword"] = "WrongPassword#123!";
            body["newPassword"] = "ValidNewSecret#2026!";
            badChangeReq.body = body.serialize();
            auto resp = router.route(badChangeReq);
            KMS_TEST_CHECK(resp.statusCode == 400 || resp.statusCode == 401, "Failed password change rejects wrong current password");

            // Verify protected endpoint is STILL blocked
            HttpRequest checkReq;
            checkReq.method = HttpMethod::Get;
            checkReq.path = "/api/v1/classes";
            checkReq.headers["Authorization"] = "Bearer " + studentToken;
            auto checkResp = router.route(checkReq);
            KMS_TEST_CHECK(checkResp.statusCode == 403, "Failed change preserves 403 block on protected endpoints");
        }

        // 6. Successful password change clears mustChangePassword and unblocks access
        std::string permanentPassword = "PermPassword#2026!";
        {
            HttpRequest goodChangeReq;
            goodChangeReq.method = HttpMethod::Post;
            goodChangeReq.path = "/api/v1/auth/change-password";
            goodChangeReq.headers["Authorization"] = "Bearer " + studentToken;
            core::json::Value body(core::json::Object{});
            body["currentPassword"] = tempPassword;
            body["newPassword"] = permanentPassword;
            goodChangeReq.body = body.serialize();
            auto resp = router.route(goodChangeReq);
            KMS_TEST_CHECK(resp.statusCode == 200, "Password change succeeds with valid credentials");

            // Old token is securely invalidated on password rotation
            HttpRequest oldTokenReq;
            oldTokenReq.method = HttpMethod::Get;
            oldTokenReq.path = "/api/v1/classes";
            oldTokenReq.headers["Authorization"] = "Bearer " + studentToken;
            auto oldTokenResp = router.route(oldTokenReq);
            KMS_TEST_CHECK(oldTokenResp.statusCode == 401, "Old token must be invalidated after password change");

            // Re-login with new permanent password
            HttpRequest newLoginReq;
            newLoginReq.method = HttpMethod::Post;
            newLoginReq.path = "/api/v1/auth/login";
            core::json::Value nlBody(core::json::Object{});
            nlBody["email"] = forcedStudentEmail;
            nlBody["password"] = permanentPassword;
            newLoginReq.body = nlBody.serialize();
            auto nlResp = router.route(newLoginReq);
            KMS_TEST_CHECK(nlResp.statusCode == 200, "Re-login with permanent password succeeds");
            auto nlJson = core::json::Value::parse(nlResp.body);
            KMS_TEST_CHECK(nlJson["mustChangePassword"].asBool(true) == false, "mustChangePassword is cleared after change");
            std::string newStudentToken = nlJson["token"].asString();
            KMS_TEST_CHECK(!newStudentToken.empty(), "New token issued");

            // Now protected endpoints succeed with the new token
            HttpRequest checkReq;
            checkReq.method = HttpMethod::Get;
            checkReq.path = "/api/v1/classes";
            checkReq.headers["Authorization"] = "Bearer " + newStudentToken;
            auto checkResp = router.route(checkReq);
            KMS_TEST_CHECK(checkResp.statusCode == 200, "Protected endpoint unblocked after successful password change and re-login");
        }
    }

    // =========================================================================
    // WORKSTREAM C: Session Expiry & Re-Login Handling
    // =========================================================================
    {
        std::cout << "  -> Testing Workstream C: Session expiry callback & FrameRefreshManager guard..." << std::endl;

        // 1. Expired/invalid session token returns 401 via Router
        HttpRequest invalidTokenReq;
        invalidTokenReq.method = HttpMethod::Get;
        invalidTokenReq.path = "/api/v1/classes";
        invalidTokenReq.headers["Authorization"] = "Bearer expired-or-invalid-token-xyz";
        auto resp401 = router.route(invalidTokenReq);
        KMS_TEST_CHECK(resp401.statusCode == 401, "Invalid token must return 401 Unauthorized");

        // 2. Start loopback HTTP server on an ephemeral port (port 0) for real wire verification
        HttpServer loopbackServer("127.0.0.1", 0, false);
        controller.registerRoutes(loopbackServer.router());
        auto startRes = loopbackServer.start();
        KMS_TEST_CHECK(startRes.isOk(), "Loopback HTTP server started on ephemeral port");
        uint16_t loopbackPort = loopbackServer.port();
        KMS_TEST_CHECK(loopbackPort > 0, "Ephemeral port bound");

        auto& client = KmsApiClient::instance();
        client.setServerEndpoint("127.0.0.1", loopbackPort);
        client.setTlsEnabled(false);

        // 3. Login failures without an existing bearer token do NOT trigger session-expiry
        client.clearAuth();
        std::atomic<bool> loginExpiryTriggered{false};
        client.setSessionExpiredCallback([&]() {
            loginExpiryTriggered.store(true);
        });

        auto failedLogin = client.login("nonexistent_user_phase1@karunya.edu", "WrongPassword#123!");
        KMS_TEST_CHECK(!failedLogin.isOk(), "Login with bad credentials must fail");
        KMS_TEST_CHECK(!loginExpiryTriggered.load(), "Login 401 without bearer token must NEVER trigger session-expiry callback");
        KMS_TEST_CHECK(!client.consumeSessionExpired(), "consumeSessionExpired must be false after failed login");

        // 4. Real HTTP 401 response triggers session-expiry callback without deadlocking on m_mutex
        // Set an expired token on the client so request() attaches Authorization: Bearer <token>
        client.setAuthToken("expired_jwt_token_for_deadlock_test");

        // Priority 1, 2 & 3: Safe Subprocess Isolation Tests.
        // First, verify that our safe worker subprocess isolates stalled/deadlocked operations
        // and hard-terminates them (SIGKILL on POSIX / TerminateProcess on Windows) without thread detachment.
        std::cout << "  -> Testing Workstream C: Subprocess isolation on deliberate stall..." << std::endl;
        SubprocessResult stalledResult = runWorkerSubprocess("deliberate-stall", {}, std::chrono::milliseconds(200));
        KMS_TEST_CHECK(stalledResult.timedOut, "Worker subprocess must be terminated on timeout without hanging test suite");
        KMS_TEST_CHECK(!stalledResult.completed, "Stalled subprocess must not report completed");

        // Regression test: verify successful child execution and exit code 0 reporting
        std::cout << "  -> Testing Workstream C: Subprocess execution with exit code 0..." << std::endl;
        SubprocessResult zeroResult = runWorkerSubprocess("exit-code-test", {"--code=0"}, std::chrono::seconds(2));
        KMS_TEST_CHECK(zeroResult.completed, "Subprocess with exit code 0 completed successfully");
        KMS_TEST_CHECK(!zeroResult.timedOut, "Subprocess with exit code 0 did not time out");
        KMS_TEST_CHECK(zeroResult.exitCode == 0, "Subprocess reported exit code 0");
        KMS_TEST_CHECK(zeroResult.diagnostic.find("EXITING_WITH_0") != std::string::npos, "Subprocess output captured 'EXITING_WITH_0'");

        // Regression test: verify non-zero exit code reporting and diagnostic capture
        std::cout << "  -> Testing Workstream C: Subprocess execution with custom exit code 42..." << std::endl;
        SubprocessResult customResult = runWorkerSubprocess("exit-code-test", {"--code=42"}, std::chrono::seconds(2));
        KMS_TEST_CHECK(customResult.completed, "Subprocess with custom exit code completed");
        KMS_TEST_CHECK(!customResult.timedOut, "Subprocess with custom exit code did not time out");
        KMS_TEST_CHECK(customResult.exitCode == 42, "Subprocess reported exact exit code 42");
        KMS_TEST_CHECK(customResult.diagnostic.find("EXITING_WITH_42") != std::string::npos, "Subprocess output captured 'EXITING_WITH_42'");

        // Regression test: verify failed execution (invalid executable path) handling, child reaping, and non-blocking exit
        std::cout << "  -> Testing Workstream C: Subprocess execution with invalid binary path..." << std::endl;
        SubprocessResult failedExecResult = runWorkerSubprocess("deliberate-stall", {}, std::chrono::seconds(2), "/bin/nonexistent_kms_test_binary_path");
#ifndef _WIN32
        KMS_TEST_CHECK(failedExecResult.completed, "Failed execv child reaped successfully by parent");
        KMS_TEST_CHECK(failedExecResult.exitCode == 127, "Child exited with code 127 after execv failure");
#else
        KMS_TEST_CHECK(!failedExecResult.completed, "CreateProcess failed cleanly for nonexistent binary");
        KMS_TEST_CHECK(failedExecResult.exitCode == -1, "Reported exit code -1 for failed process creation");
#endif

        // Regression test: verify concurrent pipe draining with large output (>64 KB OS pipe buffer) to prevent deadlock
        std::cout << "  -> Testing Workstream C: Concurrent pipe drain with 80KB child output..." << std::endl;
        SubprocessResult largeOutResult = runWorkerSubprocess("large-output-test", {}, std::chrono::seconds(5));
        KMS_TEST_CHECK(largeOutResult.completed, "Large output child completed without pipe buffer deadlock");
        KMS_TEST_CHECK(!largeOutResult.timedOut, "Large output child did not time out");
        KMS_TEST_CHECK(largeOutResult.exitCode == 0, "Large output child exited with code 0");
        KMS_TEST_CHECK(largeOutResult.diagnostic.size() >= 80 * 1024, "Concurrent pipe drain captured at least 80KB of child output");

        // Now run the real wire HTTP 401 request inside a dedicated child worker process with hard bounded timeout.
        // The child process re-launches the test executable with --child-worker=http-401-deadlock --port=<port>.
        // This guarantees complete memory isolation, zero inherited mutex deadlocks, and safe termination if deadlocked.
        std::cout << "  -> Testing Workstream C: Real HTTP 401 & session-expiry callback in isolated child worker..." << std::endl;
        SubprocessResult reqResult = runWorkerSubprocess(
            "http-401-deadlock",
            {"--port=" + std::to_string(loopbackPort)},
            std::chrono::seconds(5)
        );

        KMS_TEST_CHECK(reqResult.completed, "Real 401 child worker completed within 5s without deadlocking on m_mutex");
        KMS_TEST_CHECK(!reqResult.timedOut, "Real 401 child worker did not time out");
        KMS_TEST_CHECK(reqResult.exitCode == 0, "Real 401 child worker exited with code 0: " + reqResult.diagnostic);
        KMS_TEST_CHECK(reqResult.diagnostic == "SUCCESS", "Child worker reported SUCCESS diagnostic: " + reqResult.diagnostic);

        // Also verify in parent client to verify parent client state transition without any deadlock
        std::atomic<bool> expiryCallbackRan{false};
        std::atomic<bool> nestedConsumeSuccess{false};
        client.setSessionExpiredCallback([&]() {
            expiryCallbackRan.store(true);
            bool consumed = client.consumeSessionExpired();
            if (consumed) {
                nestedConsumeSuccess.store(true);
            }
        });
        auto wireResp = client.request("GET", "/api/v1/classes");
        KMS_TEST_CHECK(wireResp.statusCode == 401, "Server wire response must be HTTP 401 Unauthorized in parent");
        KMS_TEST_CHECK(expiryCallbackRan.load(), "Session-expiry callback was invoked on HTTP 401 in parent");
        KMS_TEST_CHECK(nestedConsumeSuccess.load(), "Nested consumeSessionExpired() succeeded inside callback in parent without deadlock");

        // 5. Test the real FrameRefreshManager 401 path (Priority 3)
        // Set up testable FrameRefreshManager worker and request path
        std::cout << "  -> Testing Workstream C (Priority 3): Real FrameRefreshManager HTTP 401 queue drain & error state..." << std::endl;
        auto& frm = FrameRefreshManager::instance();
        frm.clearAllFrames();

        // Ensure client still has an invalid/expired token
        client.setAuthToken("expired_jwt_frame_token_xyz");

        std::atomic<bool> frame401SessionExpired{false};
        client.setSessionExpiredCallback([&]() {
            frame401SessionExpired.store(true);
            client.clearAuth();
        });
        // Register devices in DeviceRegistryService so /api/v1/devices/:id/screen resolves the device
        // and returns HTTP 401 Unauthorized when evaluated against an invalid/expired user bearer token
        for (int d = 1; d <= 3; ++d) {
            core::DeviceInfo dev;
            dev.deviceId = "dev-real-401-" + std::to_string(d);
            dev.hostname = "PC-REAL-401-" + std::to_string(d);
            dev.status = core::DeviceStatus::Online;
            dev.authToken = "device_internal_token_" + std::to_string(d);
            (void)kms::server::services::DeviceRegistryService::instance().registerOrUpdateDevice(dev);
        }

        // Queue multiple pending screen-frame requests
        frm.setGridDevices({"dev-real-401-1", "dev-real-401-2", "dev-real-401-3"});

        // Start worker pool and scheduler
        frm.start();
        KMS_TEST_CHECK(frm.isRunning(), "FrameRefreshManager worker pool started");

        // Wait for worker to receive actual HTTP 401 from loopback server and report Error state
        bool frameErrorDetected = false;
        auto frmWaitStart = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - frmWaitStart < std::chrono::seconds(5)) {
            auto st1 = frm.frameStatus("dev-real-401-1");
            if (st1.state == FrameState::Error && st1.statusText == "UNAUTHORIZED (401)") {
                frameErrorDetected = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        KMS_TEST_CHECK(frameErrorDetected, "FrameRefreshManager worker received wire 401 and reported Error state");
        auto stFinal = frm.frameStatus("dev-real-401-1");
        KMS_TEST_CHECK(stFinal.state == FrameState::Error, "Reported state is FrameState::Error");
        KMS_TEST_CHECK(stFinal.statusText == "UNAUTHORIZED (401)", "Reported statusText is UNAUTHORIZED (401)");

        // Verifies that pending work is drained and pending keys are removed
        KMS_TEST_CHECK(frm.queueDepth() == 0, "Queue depth is 0: pending work was drained on HTTP 401");

        // Verifies that repeated unauthorized requests are not generated indefinitely
        // Wait longer than the 600ms grid refresh interval
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        KMS_TEST_CHECK(frm.queueDepth() == 0, "No new unauthorized frame requests generated after session expiry");
        KMS_TEST_CHECK(frm.inFlightCount() == 0, "No in-flight frame requests remaining");

        // Clean up all worker threads and test resources reliably
        frm.stop();
        frm.clearAllFrames();
        frm.setGridDevices({});
        KMS_TEST_CHECK(!frm.isRunning(), "FrameRefreshManager safely stopped and all worker threads joined");

        loopbackServer.stop();
    }

    // =========================================================================
    // WORKSTREAM D: Database Safety Guards & Safe Migrations Validation
    // =========================================================================
    {
        // Priority 1 & 2: Automated tests proving test harness refuses destructive cleanup on regular and misleading application databases
        std::cout << "  -> Testing Workstream D (Priority 1 & 2): Database safety guards against destructive cleanup on regular and misleading databases..." << std::endl;
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("kms_db"), "Regular application database 'kms_db' must NEVER be identified as a test database");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("postgres"), "System database 'postgres' must NEVER be identified as a test database");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("kms_dev"), "Development database 'kms_dev' must NEVER be identified as a test database");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("kms_prod"), "Production database 'kms_prod' must NEVER be identified as a test database");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase(""), "Empty database name must NEVER be identified as a test database");

        // Misleading and ordinary database names:
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("finance_test"), "Ordinary database 'finance_test' must be refused unless explicitly allowlisted");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("production_test_archive"), "Misleading database 'production_test_archive' must be refused");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("contest_analytics"), "Misleading database 'contest_analytics' must be refused");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("customer_data"), "Regular database 'customer_data' must be refused");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("contest"), "Non-test database 'contest' must be refused");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("protest_db"), "Non-test database 'protest_db' must be refused");

        // Allowlist verification: finance_test is rejected by default, but accepted when explicitly allowlisted
#if defined(_WIN32)
        _putenv_s("KMS_TEST_DB_ALLOWLIST", "finance_test, other_custom_test");
#else
        setenv("KMS_TEST_DB_ALLOWLIST", "finance_test, other_custom_test", 1);
#endif
        KMS_TEST_CHECK(kms::db::TestDatabaseSafety::isDesignatedTestDatabase("finance_test"), "Explicitly allowlisted database 'finance_test' is permitted");
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("production_test_archive"), "Prohibited substrings (production) still rejected even if allowlisted");

        // Clear allowlist again
#if defined(_WIN32)
        _putenv_s("KMS_TEST_DB_ALLOWLIST", "");
#else
        unsetenv("KMS_TEST_DB_ALLOWLIST");
#endif
        KMS_TEST_CHECK(!kms::db::TestDatabaseSafety::isDesignatedTestDatabase("finance_test"), "After clearing allowlist, 'finance_test' is refused again");

        // Approved designated names under strict naming policy (exact kms_test or prefix kms_test_)
        KMS_TEST_CHECK(kms::db::TestDatabaseSafety::isDesignatedTestDatabase("kms_test"), "Exact 'kms_test' is positively identified as a test database");
        KMS_TEST_CHECK(kms::db::TestDatabaseSafety::isDesignatedTestDatabase("kms_test_db"), "Database 'kms_test_db' is positively identified as a test database");
        KMS_TEST_CHECK(kms::db::TestDatabaseSafety::isDesignatedTestDatabase("kms_test_ci"), "Prefix 'kms_test_ci' is positively identified as a test database");
        KMS_TEST_CHECK(kms::db::TestDatabaseSafety::isDesignatedTestDatabase("kms_test_integration"), "Prefix 'kms_test_integration' is positively identified as a test database");

        // Verify validateOrRefuseDestructiveCleanup refuses regular, ordinary, and misleading databases
        std::vector<std::string> refusedDbs = {"kms_db", "finance_test", "production_test_archive", "contest_analytics", "customer_data"};
        bool allowed = false;
        std::string refuseReason;
        for (const auto& refusedDb : refusedDbs) {
            kms::db::PostgresConfig badConfig;
            badConfig.dbName = refusedDb;
            allowed = kms::db::TestDatabaseSafety::validateOrRefuseDestructiveCleanup(badConfig, refuseReason);
            KMS_TEST_CHECK(!allowed, "validateOrRefuseDestructiveCleanup MUST refuse database '" + refusedDb + "'");
            KMS_TEST_CHECK(!refuseReason.empty(), "Refusal reason must be provided when refusing destructive cleanup for '" + refusedDb + "'");
        }

        // Verify refusal when KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1 is missing
        kms::db::PostgresConfig testConfig;
        testConfig.dbName = "kms_test_db";
#if defined(_WIN32)
        _putenv_s("KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP", "0");
#else
        setenv("KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP", "0", 1);
#endif
        allowed = kms::db::TestDatabaseSafety::validateOrRefuseDestructiveCleanup(testConfig, refuseReason);
        KMS_TEST_CHECK(!allowed, "validateOrRefuseDestructiveCleanup MUST refuse when KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP is not 1");

#if defined(_WIN32)
        _putenv_s("KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP", "1");
#else
        setenv("KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP", "1", 1);
#endif
        allowed = kms::db::TestDatabaseSafety::validateOrRefuseDestructiveCleanup(testConfig, refuseReason);
        KMS_TEST_CHECK(allowed, "validateOrRefuseDestructiveCleanup allows cleanup only when database is test db AND KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1");

        // Priority 4: Safe isolated database migration and seed validation
        std::cout << "  -> Testing Workstream D (Priority 4): PostgreSQL safe isolated migrations & seed..." << std::endl;
        const char* testDbEnv = std::getenv("KMS_TEST_DB_NAME");
        std::string targetDbName = testDbEnv ? testDbEnv : "";

        if (targetDbName.empty() || !kms::db::TestDatabaseSafety::isDesignatedTestDatabase(targetDbName)) {
            std::cout << "    [SKIP] No isolated test database configured (KMS_TEST_DB_NAME). "
                      << "Regular application database 'kms_db' is strictly protected from test execution. "
                      << "To run isolated PostgreSQL validation, execute: "
                      << "createdb -U postgres -h 127.0.0.1 kms_test_db && "
                      << "export KMS_TEST_DB_NAME=kms_test_db KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1."
                      << std::endl;
        } else {
            kms::db::PostgresConfig pgConf;
            pgConf.dbName = targetDbName;
            if (const char* h = std::getenv("KMS_DB_HOST")) pgConf.host = h;
            if (const char* p = std::getenv("KMS_DB_PORT")) {
                try { pgConf.port = static_cast<uint16_t>(std::stoi(p)); } catch (...) {}
            }
            if (const char* u = std::getenv("KMS_DB_USER")) pgConf.user = u;
            if (const char* pw = std::getenv("KMS_DB_PASSWORD")) pgConf.password = pw;
            kms::db::PostgresClient pg(pgConf);
            auto connRes = pg.connect();
            if (!connRes.isOk() || !pg.isConnected()) {
                std::cout << "    [SKIP] PostgreSQL is unavailable at " << pgConf.host << ":" << pgConf.port
                          << " (cannot connect). To run: brew services start postgresql@14 (or pg_ctl start)." << std::endl;
            } else {
            // 1. Create unique disposable test schema
            std::string rawUuid = core::Uuid::generateV4();
            std::string schemaSuffix;
            for (char c : rawUuid) {
                if (c == '-') schemaSuffix.push_back('_');
                else schemaSuffix.push_back(c);
            }
            std::string schemaName = "kms_iso_test_" + schemaSuffix;

            // Ensure clean start: create isolated disposable schema and set search_path
            auto createSchemaRes = pg.executeParams("CREATE SCHEMA " + schemaName + ";");
            KMS_TEST_CHECK(createSchemaRes.isOk(), "Created isolated disposable test schema");

            auto setSearchPathRes = pg.executeParams("SET search_path TO " + schemaName + ", public;");
            KMS_TEST_CHECK(setSearchPathRes.isOk(), "Set search_path to isolated test schema");

            // Verify clean state: zero tables exist in this schema
            auto cleanCheck = pg.queryParams(
                "SELECT COUNT(*) as count FROM information_schema.tables WHERE table_schema = '" + schemaName + "';"
            );
            KMS_TEST_CHECK(cleanCheck.ok && !cleanCheck.rows.empty(), "Clean schema table query");
            KMS_TEST_CHECK(cleanCheck.rows[0].get("count") == "0", "Isolated schema must start completely empty (0 tables)");

            // 2. Read and apply each required migration in sequence: 001, 002, 003
            std::vector<std::string> migrationFiles = {
                "database/migrations/001_initial_schema.sql",
                "database/migrations/002_soft_delete_unique_partial_indexes.sql",
                "database/migrations/003_repair_missing_schema_objects.sql"
            };

            for (const auto& mFile : migrationFiles) {
                std::ifstream f(mFile);
                KMS_TEST_CHECK(f.is_open(), ("Migration file must exist: " + mFile).c_str());
                std::stringstream buf;
                buf << f.rdbuf();
                std::string sql = buf.str();
                auto execRes = pg.executeScript(sql);
                if (!execRes.isOk()) {
                    std::cerr << "[ERROR] Migration " << mFile << " failed: " << execRes.error() << std::endl;
                }
                KMS_TEST_CHECK(execRes.isOk(), ("Migration " + mFile + " executed successfully").c_str());
            }

            // Verify schema_migrations table exists and records versions 1, 2, 3
            auto migVersions = pg.queryParams("SELECT version FROM schema_migrations ORDER BY version ASC;");
            KMS_TEST_CHECK(migVersions.ok, "schema_migrations queried");
            KMS_TEST_CHECK(migVersions.rows.size() >= 3, "All 3 migrations recorded in schema_migrations");

            // 3. Verify expected tables, columns, indexes, and constraints
            std::vector<std::string> expectedTables = {
                "schema_migrations", "roles", "users", "classes", "devices",
                "device_assignments", "monitoring_sessions", "audit_logs", "kms_metadata"
            };
            for (const auto& tbl : expectedTables) {
                auto tblRes = pg.queryParams(
                    "SELECT table_name FROM information_schema.tables WHERE table_schema = '" + schemaName + "' AND table_name = '" + tbl + "';"
                );
                KMS_TEST_CHECK(tblRes.ok && !tblRes.rows.empty(), ("Expected table " + tbl + " exists in schema").c_str());
            }

            // Verify specific columns (users.must_change_password, users.deleted, users.revision)
            auto colCheck = pg.queryParams(
                "SELECT column_name FROM information_schema.columns WHERE table_schema = '" + schemaName + "' AND table_name = 'users' AND column_name IN ('must_change_password', 'deleted', 'revision');"
            );
            KMS_TEST_CHECK(colCheck.ok && colCheck.rows.size() == 3, "users table contains must_change_password, deleted, revision");

            // Verify device_assignments columns
            auto daColCheck = pg.queryParams(
                "SELECT column_name FROM information_schema.columns WHERE table_schema = '" + schemaName + "' AND table_name = 'device_assignments' AND column_name IN ('assignment_id', 'device_id', 'user_id', 'is_active');"
            );
            KMS_TEST_CHECK(daColCheck.ok && daColCheck.rows.size() == 4, "device_assignments table contains required columns");

            // Verify indexes exist
            auto idxCheck = pg.queryParams(
                "SELECT indexname FROM pg_indexes WHERE schemaname = '" + schemaName + "' AND indexname IN ('idx_users_username_active', 'idx_users_email_active', 'idx_device_assignments_user', 'idx_device_assignments_device');"
            );
            KMS_TEST_CHECK(idxCheck.ok && idxCheck.rows.size() == 4, "Expected partial and foreign key lookup indexes exist");

            // Verify foreign key constraints on device_assignments
            auto fkCheck = pg.queryParams(
                "SELECT constraint_name FROM information_schema.table_constraints WHERE table_schema = '" + schemaName + "' AND table_name = 'device_assignments' AND constraint_type = 'FOREIGN KEY';"
            );
            KMS_TEST_CHECK(fkCheck.ok && fkCheck.rows.size() >= 2, "device_assignments has foreign key constraints");

            // 4. Read and execute seed records
            std::string seedSql;
            {
                std::ifstream sf("database/seeds/001_seed_initial_data.sql");
                KMS_TEST_CHECK(sf.is_open(), "Seed file database/seeds/001_seed_initial_data.sql must exist");
                std::stringstream sbuf;
                sbuf << sf.rdbuf();
                seedSql = sbuf.str();
            }
            auto seedRes = pg.executeScript(seedSql);
            KMS_TEST_CHECK(seedRes.isOk(), "Seed data script executed successfully on isolated clean schema");

            // Verify seed roles
            auto roleCheck = pg.queryParams("SELECT role_name FROM roles WHERE role_name IN ('Admin', 'Faculty', 'Student');");
            KMS_TEST_CHECK(roleCheck.ok && roleCheck.rows.size() == 3, "Seed roles Admin, Faculty, Student exist");

            // Verify seed classes
            auto classCheck = pg.queryParams("SELECT course_code, course_name FROM classes WHERE course_code IN ('CS3012', 'CS3014');");
            KMS_TEST_CHECK(classCheck.ok && classCheck.rows.size() == 2, "Seed classes CS3012 and CS3014 exist");

            // 5. Repeated migration and seed execution (100% idempotent)
            for (const auto& mFile : migrationFiles) {
                std::ifstream f(mFile);
                std::stringstream buf;
                buf << f.rdbuf();
                auto repeatRes = pg.executeScript(buf.str());
                KMS_TEST_CHECK(repeatRes.isOk(), ("Repeated migration " + mFile + " must be 100% idempotent").c_str());
            }
            auto repeatSeedRes = pg.executeScript(seedSql);
            KMS_TEST_CHECK(repeatSeedRes.isOk(), "Repeated seed data execution must be 100% idempotent");

            // 6. Failure handling and transaction rollback behavior
            auto txRes = pg.beginTransaction();
            KMS_TEST_CHECK(txRes.isOk(), "Begin transaction for rollback test");
            std::string rollbackUserId = "rb_user_" + rawUuid.substr(0, 8);
            auto insRes = pg.executeParams(
                "INSERT INTO users (user_id, username, password_hash, full_name, email, role) VALUES ('"
                + rollbackUserId + "', 'rbuser', 'hash', 'Rollback User', 'rb@karunya.edu', 'Student');"
            );
            KMS_TEST_CHECK(insRes.isOk(), "Insert user inside transaction succeeded");
            auto rbRes = pg.rollbackTransaction();
            KMS_TEST_CHECK(rbRes.isOk(), "Rollback transaction succeeded");

            auto verifyRb = pg.queryParams("SELECT user_id FROM users WHERE user_id = '" + rollbackUserId + "';");
            KMS_TEST_CHECK(verifyRb.ok && verifyRb.rows.empty(), "Rolled back record must not exist in table");

            // Test statement error causing rollback
            auto txErrRes = pg.beginTransaction();
            KMS_TEST_CHECK(txErrRes.isOk(), "Begin transaction for error rollback test");
            auto badStmtRes = pg.executeParams("INSERT INTO non_existent_table_xyz VALUES (123);");
            KMS_TEST_CHECK(!badStmtRes.isOk(), "Invalid statement correctly failed inside transaction");
            (void)pg.rollbackTransaction();

            // 7. Clean up: reset search path and drop disposable isolated schema
            (void)pg.executeParams("SET search_path TO public;");
            auto dropRes = pg.executeParams("DROP SCHEMA IF EXISTS " + schemaName + " CASCADE;");
            KMS_TEST_CHECK(dropRes.isOk(), "Isolated test schema dropped cleanly without affecting production");
            std::cout << "    [PASS] Isolated PostgreSQL test schema created, migrated, validated, and dropped." << std::endl;
        }
    }
}

    std::cout << "[PASS] testPhase1Stability — All Phase 1 Workstream regression checks passed cleanly!" << std::endl;
}

} // namespace kms::tests
