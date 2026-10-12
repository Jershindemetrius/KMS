#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <windows.h>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

#include "WindowsSessionManager.hpp"
#include "core/logging/Logger.hpp"
#include <thread>
#include <chrono>

namespace kms::platform::windows {

static const wchar_t* const CURTAIN_CLASS_NAME = L"KMS_LockCurtain_Class";

// Dynamic link to MessageBoxTimeoutW if available in user32.dll
typedef int (WINAPI *MessageBoxTimeoutWFn)(HWND, LPCWSTR, LPCWSTR, UINT, WORD, DWORD);

LRESULT CALLBACK WindowsSessionManager::CurtainWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);

            // Dark navy background (#0f172a)
            HBRUSH bgBrush = CreateSolidBrush(RGB(15, 23, 42));
            FillRect(hdc, &rc, bgBrush);
            DeleteObject(bgBrush);

            SetBkMode(hdc, TRANSPARENT);

            // Title Font
            HFONT hFontTitle = CreateFontW(36, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            HFONT hOldFont = (HFONT)SelectObject(hdc, hFontTitle);
            SetTextColor(hdc, RGB(248, 250, 252)); // Slate 50

            RECT titleRc = rc;
            titleRc.top = (rc.bottom / 2) - 140;
            titleRc.bottom = titleRc.top + 60;
            DrawTextW(hdc, L"KARUNYA MONITORING SYSTEM", -1, &titleRc, DT_CENTER | DT_SINGLELINE);

            // Subtitle Font
            HFONT hFontSub = CreateFontW(22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            SelectObject(hdc, hFontSub);
            SetTextColor(hdc, RGB(239, 68, 68)); // Red 500

            RECT subRc = rc;
            subRc.top = titleRc.bottom + 10;
            subRc.bottom = subRc.top + 40;
            DrawTextW(hdc, L"[ WORKSTATION LOCKED BY INSTRUCTOR ]", -1, &subRc, DT_CENTER | DT_SINGLELINE);

            // Message Font
            HFONT hFontMsg = CreateFontW(20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            SelectObject(hdc, hFontMsg);
            SetTextColor(hdc, RGB(203, 213, 225)); // Slate 300

            auto* mgr = reinterpret_cast<WindowsSessionManager*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
            std::wstring wMsg = L"Session in progress. Please await instructor instructions.";
            if (mgr) {
                std::lock_guard<std::mutex> lock(mgr->m_mutex);
                if (!mgr->m_lockMessage.empty()) {
                    int len = MultiByteToWideChar(CP_UTF8, 0, mgr->m_lockMessage.data(),
                                                  static_cast<int>(mgr->m_lockMessage.size()), nullptr, 0);
                    if (len > 0) {
                        wMsg.resize(len);
                        MultiByteToWideChar(CP_UTF8, 0, mgr->m_lockMessage.data(),
                                            static_cast<int>(mgr->m_lockMessage.size()), wMsg.data(), len);
                    }
                }
            }

            RECT msgRc = rc;
            msgRc.left = rc.left + 80;
            msgRc.right = rc.right - 80;
            msgRc.top = subRc.bottom + 20;
            msgRc.bottom = msgRc.top + 100;
            DrawTextW(hdc, wMsg.c_str(), -1, &msgRc, DT_CENTER | DT_WORDBREAK);

            // Cleanup Fonts
            SelectObject(hdc, hOldFont);
            DeleteObject(hFontTitle);
            DeleteObject(hFontSub);
            DeleteObject(hFontMsg);

            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_USER + 101: {
            // Signal to close curtain window cleanly on unlock
            DestroyWindow(hWnd);
            PostQuitMessage(0);
            return 0;
        }

        case WM_CLOSE: {
            // Block user attempts to close the lock window
            auto* mgr = reinterpret_cast<WindowsSessionManager*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
            if (mgr && mgr->isScreenLocked()) {
                return 0; // Ignore close while locked
            }
            DestroyWindow(hWnd);
            PostQuitMessage(0);
            return 0;
        }

        case WM_SETFOCUS: {
            // Maintain topmost focus
            SetWindowPos(hWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            return 0;
        }

        case WM_SYSCOMMAND: {
            if ((wParam & 0xFFF0) == SC_CLOSE || (wParam & 0xFFF0) == SC_MINIMIZE) {
                return 0; // Prevent minimizing or closing via system menu
            }
            break;
        }

        default:
            break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

static std::once_flag s_curtainClassOnce;
static void registerCurtainClass() {
    HINSTANCE hInstance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WindowsSessionManager::CurtainWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = CURTAIN_CLASS_NAME;
    if (!RegisterClassExW(&wc)) {
        DWORD err = GetLastError();
        if (err != ERROR_CLASS_ALREADY_EXISTS) {
            core::Logger::instance().warn("WindowsSessionManager: RegisterClassExW failed (Error " + std::to_string(err) + ")");
        }
    }
}

WindowsSessionManager::WindowsSessionManager() {
    std::call_once(s_curtainClassOnce, registerCurtainClass);
}

WindowsSessionManager::~WindowsSessionManager() {
    (void)unlockScreen();

    // Deterministically close and join all in-flight dialog tasks without holding lock
    std::vector<std::thread> threadsToJoin;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& task : m_dialogTasks) {
            if (task.hwnd && IsWindow(task.hwnd)) {
                PostMessageW(task.hwnd, WM_CLOSE, 0, 0);
            }
            if (task.thread.joinable()) {
                threadsToJoin.push_back(std::move(task.thread));
            }
        }
        m_dialogTasks.clear();
    }
    for (auto& t : threadsToJoin) {
        if (t.joinable()) {
            t.join();
        }
    }

    HINSTANCE hInstance = GetModuleHandleW(nullptr);
    if (!UnregisterClassW(CURTAIN_CLASS_NAME, hInstance)) {
        DWORD err = GetLastError();
        if (err != ERROR_CLASS_DOES_NOT_EXIST) {
            core::Logger::instance().debug("WindowsSessionManager: UnregisterClassW returned error " + std::to_string(err));
        }
    }
}

void WindowsSessionManager::curtainWindowThread(std::string message) {
    (void)message;
    HINSTANCE hInstance = GetModuleHandleW(nullptr);
    std::call_once(s_curtainClassOnce, registerCurtainClass);

    int vLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vWidth = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    if (vWidth <= 0 || vHeight <= 0) {
        vLeft = 0;
        vTop = 0;
        vWidth = GetSystemMetrics(SM_CXSCREEN);
        vHeight = GetSystemMetrics(SM_CYSCREEN);
    }

    HWND hWnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        CURTAIN_CLASS_NAME,
        L"KMS Workstation Lock Screen",
        WS_POPUP | WS_VISIBLE,
        vLeft, vTop, vWidth, vHeight,
        nullptr, nullptr, hInstance, nullptr
    );

    if (!hWnd) {
        std::lock_guard<std::mutex> lock(m_curtainMutex);
        m_curtainReady = true;
        m_curtainCv.notify_all();
        return;
    }

    SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    SetWindowPos(hWnd, HWND_TOPMOST, vLeft, vTop, vWidth, vHeight, SWP_SHOWWINDOW);
    UpdateWindow(hWnd);

    {
        std::lock_guard<std::mutex> lock(m_curtainMutex);
        m_curtainHwnd = hWnd;
        m_curtainReady = true;
        m_curtainCv.notify_all();
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

core::Result<void> WindowsSessionManager::lockScreen(std::string_view lockMessage) {
    std::string sMsg = lockMessage.empty() ? "Station locked by instructor" : std::string(lockMessage);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_lockMessage = sMsg;
    }

    if (m_isLocked.load()) {
        std::lock_guard<std::mutex> lock(m_curtainMutex);
        if (m_curtainHwnd && IsWindow(m_curtainHwnd)) {
            InvalidateRect(m_curtainHwnd, nullptr, TRUE);
        }
        return core::Result<void>::ok();
    }

    // Launch fullscreen topmost Lock Curtain window
    // NOTE: this curtain is an app-level topmost overlay, NOT an OS-level
    // secure lock. Power users can bypass it via Task Manager / Alt+F4 /
    // Win+L races, so it is a deterrent curtain only. When curtain creation
    // fails we fall back to LockWorkStation(), which IS secure but requires
    // an interactive credential unlock (cannot be undone programmatically).
    // NOTE: Join outside lock to avoid deadlock
    {
        std::thread old_curtain_thread;
        {
            std::unique_lock<std::mutex> lock(m_curtainMutex);
            m_curtainReady = false;
            m_curtainHwnd = nullptr;
            if (m_curtainThread.joinable()) {
                old_curtain_thread = std::move(m_curtainThread);
            }
        }
        // Join outside lock
        if (old_curtain_thread.joinable()) {
            old_curtain_thread.join();
        }
        
        // Now launch new thread
        {
            std::unique_lock<std::mutex> lock(m_curtainMutex);
            m_curtainThread = std::thread(&WindowsSessionManager::curtainWindowThread, this, sMsg);
            m_curtainCv.wait(lock, [this] { return m_curtainReady; });
        }

        if (!m_curtainHwnd) {
            core::Logger::instance().warn("WindowsSessionManager: Failed to initialize curtain window, falling back to LockWorkStation.");
            if (::LockWorkStation()) {
                m_osLockEngaged = true;
                m_isLocked = true;
                return core::Result<void>::ok();
            }
            DWORD err = GetLastError();
            return core::Result<void>::err("Failed to lock Windows workstation (Error " + std::to_string(err) + ")");
        }
    }

    m_isLocked = true;
    core::Logger::instance().info("WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: " + sMsg);
    return core::Result<void>::ok();
}

core::Result<void> WindowsSessionManager::unlockScreen() {
    if (!m_isLocked.load()) {
        return core::Result<void>::ok();
    }

    if (m_osLockEngaged.load()) {
        // OS-level LockWorkStation() cannot be undone programmatically: the
        // workstation stays locked until the local user re-authenticates.
        // Keep m_isLocked=true so status queries stay truthful; report the
        // limitation instead of silently clearing the locked flag.
        core::Logger::instance().warn("WindowsSessionManager: Station was locked via LockWorkStation(); OS credential unlock required by local user.");
        return core::Result<void>::err("Workstation was locked at OS level via LockWorkStation(); user credential unlock required at Windows logon screen");
    }

    m_isLocked = false;

    std::thread threadToJoin;
    {
        std::lock_guard<std::mutex> lock(m_curtainMutex);
        if (m_curtainHwnd && IsWindow(m_curtainHwnd)) {
            PostMessageW(m_curtainHwnd, WM_USER + 101, 0, 0);
        }
        if (m_curtainThread.joinable()) {
            threadToJoin = std::move(m_curtainThread);
        }
        m_curtainHwnd = nullptr;
    }

    if (threadToJoin.joinable()) {
        threadToJoin.join();
    }

    core::Logger::instance().info("WindowsSessionManager: Lab screen unlocked and curtain window dismissed.");
    return core::Result<void>::ok();
}

bool WindowsSessionManager::isScreenLocked() const noexcept {
    return m_isLocked.load();
}

core::Result<void> WindowsSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    std::string sTitle = std::string(title);
    std::string sBody = std::string(body);

    // Clean up finished dialog tasks OUTSIDE the lock
    std::vector<std::thread> threads_to_join;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto it = m_dialogTasks.begin(); it != m_dialogTasks.end(); ) {
            if (*(it->done) && it->thread.joinable()) {
                threads_to_join.push_back(std::move(it->thread));
                it = m_dialogTasks.erase(it);
            } else {
                ++it;
            }
        }
    }
    // Join outside lock
    for (auto& t : threads_to_join) {
        if (t.joinable()) t.join();
    }

    // Limit maximum concurrent dialogs (max 5) to prevent spam DoS
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_dialogTasks.size() >= 5) {
            KMS_LOG_WARN("Broadcast queue overflow: dropping message \"" + sTitle + "\" (" + std::to_string(m_dialogTasks.size()) + " dialogs already active)");
            return core::Result<void>::err("Too many active alert dialogs displayed");
        }

        auto doneFlag = std::make_shared<std::atomic<bool>>(false);
        DialogTask task;
        task.done = doneFlag;

        task.thread = std::thread([sTitle, sBody, doneFlag]() {
            std::wstring wTitle;
            std::wstring wBody;
            if (!sTitle.empty()) {
                int wideTitleLen = MultiByteToWideChar(CP_UTF8, 0, sTitle.data(), static_cast<int>(sTitle.size()), nullptr, 0);
                if (wideTitleLen > 0) {
                    wTitle.resize(wideTitleLen);
                    MultiByteToWideChar(CP_UTF8, 0, sTitle.data(), static_cast<int>(sTitle.size()), wTitle.data(), wideTitleLen);
                }
            }
            if (!sBody.empty()) {
                int wideBodyLen = MultiByteToWideChar(CP_UTF8, 0, sBody.data(), static_cast<int>(sBody.size()), nullptr, 0);
                if (wideBodyLen > 0) {
                    wBody.resize(wideBodyLen);
                    MultiByteToWideChar(CP_UTF8, 0, sBody.data(), static_cast<int>(sBody.size()), wBody.data(), wideBodyLen);
                }
            }

            // Attempt MessageBoxTimeoutW (auto-dismiss after 45 seconds to prevent hung threads)
            HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
            MessageBoxTimeoutWFn pfnMsgBoxTimeout = nullptr;
            if (hUser32) {
                pfnMsgBoxTimeout = reinterpret_cast<MessageBoxTimeoutWFn>(GetProcAddress(hUser32, "MessageBoxTimeoutW"));
            }

            if (pfnMsgBoxTimeout) {
                pfnMsgBoxTimeout(nullptr, wBody.c_str(), wTitle.c_str(),
                                 MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND, 0, 45000);
            } else {
                MessageBoxW(nullptr, wBody.c_str(), wTitle.c_str(),
                            MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
        }

        *doneFlag = true;
    });

        m_dialogTasks.push_back(std::move(task));
    }
    return core::Result<void>::ok();
}

} // namespace kms::platform::windows
#endif
