#include "ServerApplication.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/PathManager.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

int WINAPI WinMain(HINSTANCE /*hInstance*/, HINSTANCE /*hPrevInstance*/, LPSTR /*lpCmdLine*/, int /*nCmdShow*/) {
    // Init logger/log file BEFORE detaching console so early errors are captured.
    kms::core::Logger::instance().setLogFile(kms::core::PathManager::instance().getServerLogFilePath());
    KMS_LOG_INFO("KMS Server process starting (WinMain).");
    // Forcefully detach and suppress any console window
    FreeConsole();
    HWND consoleHwnd = GetConsoleWindow();
    if (consoleHwnd != nullptr) {
        ShowWindow(consoleHwnd, SW_HIDE);
    }

    kms::server::ServerApplication app;
    return app.run(__argc, __argv);
}
#else
int main(int argc, char* argv[]) {
    kms::server::ServerApplication app;
    return app.run(argc, argv);
}
#endif
