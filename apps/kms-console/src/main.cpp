#include "ConsoleApplication.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

int WINAPI WinMain(HINSTANCE /*hInstance*/, HINSTANCE /*hPrevInstance*/, LPSTR /*lpCmdLine*/, int /*nCmdShow*/) {
    kms::console::ConsoleApplication app;
    return app.run(__argc, __argv);
}
#else
int main(int argc, char* argv[]) {
    kms::console::ConsoleApplication app;
    return app.run(argc, argv);
}
#endif
