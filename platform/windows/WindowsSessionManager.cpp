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
#include <iostream>

namespace kms::platform::windows {

static const wchar_t* const CURTAIN_CLASS_NAME = L"KMS_LockCurtain_Class";

// Dynamic link to MessageBoxTimeoutW if available in user32.dll
typedef int (WINAPI *MessageBoxTimeoutWFn)(HWND, LPCWSTR, LPCWSTR, UINT, WORD, DWORD);

static thread_local std::shared_ptr<std::atomic<HWND>> s_tlDialogHwnd;
static thread_local HHOOK s_tlDialogHook = nullptr;

static LRESULT CALLBACK DialogCbtProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HCBT_CREATEWND) {
        HWND hWnd = reinterpret_cast<HWND>(wParam);
        wchar_t cls[64]{};
        if (GetClassNameW(hWnd, cls, 64) > 0) {
            if (wcscmp(cls, L"#32770") == 0 && s_tlDialogHwnd) {
                s_tlDialogHwnd->store(hWnd);
            }
        }
    } else if (nCode == HCBT_DESTROYWND) {
        HWND hWnd = reinterpret_cast<HWND>(wParam);
        if (s_tlDialogHwnd && s_tlDialogHwnd->load() == hWnd) {
            s_tlDialogHwnd->store(nullptr);
        }
    }
    return CallNextHookEx(s_tlDialogHook, nCode, wParam, lParam);
}

static const SessionManagerTestHooks* s_sessionHooks = nullptr;
static std::atomic<int> s_curtainClassRefCount{0};
static std::mutex s_classRegMutex;

void WindowsSessionManager::setTestHooks(const SessionManagerTestHooks* hooks) {
    s_sessionHooks = hooks;
}

bool WindowsSessionManager::isCurtainClassRegistered() {
    HINSTANCE hInstance = GetModuleHandleW(nullptr);
    WNDCLASSEXW existingClass{};
    return GetClassInfoExW(hInstance, CURTAIN_CLASS_NAME, &existingClass) != 0;
}

SessionLockState WindowsSessionManager::getSessionState() const noexcept {
    std::lock_guard<std::mutex> lock(m_lifecycleMutex);
    return m_sessionState;
}

HWND WindowsSessionManager::getCurtainHwnd() const noexcept {
    std::lock_guard<std::mutex> lock(m_curtainMutex);
    return m_curtainHwnd;
}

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
                std::lock_guard<std::mutex> lock(mgr->m_messageMutex);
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

        case WM_KEYDOWN: {
            // Emergency administrator unlock: Ctrl+Shift+F12
            if (wParam == VK_F12) {
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (ctrl && shift) {
                    auto* mgr = reinterpret_cast<WindowsSessionManager*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
                    if (mgr) {
                        core::Logger::instance().warn("WindowsSessionManager: Emergency administrator unlock hotkey (Ctrl+Shift+F12) triggered.");
                        (void)mgr->unlockScreen();
                    }
                    return 0;
                }
            }
            break;
        }

        case WM_USER + 101: {
            // Signal to close curtain window cleanly on unlock (executed on GUI thread)
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
            DestroyWindow(hWnd);
            PostQuitMessage(0);
            return 0;
        }

        case WM_CLOSE: {
            // Block user attempts to close the lock window while locked
            auto* mgr = reinterpret_cast<WindowsSessionManager*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
            if (mgr && mgr->isScreenLocked()) {
                return 0; // Ignore close while locked
            }
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
            DestroyWindow(hWnd);
            PostQuitMessage(0);
            return 0;
        }

        case WM_NCDESTROY: {
            // Clear tracked handle immediately when window is destroyed (even externally)
            auto* mgr = reinterpret_cast<WindowsSessionManager*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
            if (mgr) {
                std::lock_guard<std::mutex> lock(mgr->m_curtainMutex);
                if (mgr->m_curtainHwnd == hWnd) {
                    mgr->m_curtainHwnd = nullptr;
                }
            }
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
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

static bool registerCurtainClass() {
    std::lock_guard<std::mutex> lock(s_classRegMutex);
    HINSTANCE hInstance = GetModuleHandleW(nullptr);
    WNDCLASSEXW existingClass{};
    if (GetClassInfoExW(hInstance, CURTAIN_CLASS_NAME, &existingClass)) {
        s_curtainClassRefCount.fetch_add(1, std::memory_order_relaxed);
        return true; // Already registered
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WindowsSessionManager::CurtainWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = CURTAIN_CLASS_NAME;

    ATOM atom = 0;
    if (s_sessionHooks && s_sessionHooks->registerClassExW) {
        atom = s_sessionHooks->registerClassExW(&wc);
    } else {
        atom = RegisterClassExW(&wc);
    }

    if (!atom) {
        DWORD err = GetLastError();
        if (err != ERROR_CLASS_ALREADY_EXISTS) {
            core::Logger::instance().warn("WindowsSessionManager: RegisterClassExW failed (Error " + std::to_string(err) + ")");
            return false;
        }
    }
    s_curtainClassRefCount.fetch_add(1, std::memory_order_relaxed);
    return true;
}

static void unregisterCurtainClass() {
    std::lock_guard<std::mutex> lock(s_classRegMutex);
    int prev = s_curtainClassRefCount.fetch_sub(1, std::memory_order_relaxed);
    if (prev <= 1) {
        s_curtainClassRefCount.store(0, std::memory_order_relaxed);
        HINSTANCE hInstance = GetModuleHandleW(nullptr);
        UnregisterClassW(CURTAIN_CLASS_NAME, hInstance);
    }
}

WindowsSessionManager::WindowsSessionManager() {
    registerCurtainClass();
}

WindowsSessionManager::~WindowsSessionManager() {
    (void)unlockScreen();
    stopCurtainInternal();

    // Deterministically close and join all in-flight dialog tasks without holding lock
    for (int retry = 0; retry < 15; ++retry) {
        bool allDone = true;
        {
            std::lock_guard<std::mutex> lock(m_dialogMutex);
            for (auto& task : m_dialogTasks) {
                if (*(task.done)) continue;
                allDone = false;
                if (task.hwnd) {
                    HWND h = task.hwnd->load();
                    if (h && IsWindow(h)) {
                        PostMessageW(h, WM_COMMAND, MAKEWPARAM(IDOK, 0), 0);
                        PostMessageW(h, WM_CLOSE, 0, 0);
                    }
                }
            }
        }
        if (allDone) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    std::vector<std::thread> threadsToJoin;
    {
        std::lock_guard<std::mutex> lock(m_dialogMutex);
        for (auto& task : m_dialogTasks) {
            if (task.hwnd) {
                HWND h = task.hwnd->load();
                if (h && IsWindow(h)) {
                    PostMessageW(h, WM_COMMAND, MAKEWPARAM(IDOK, 0), 0);
                    PostMessageW(h, WM_CLOSE, 0, 0);
                }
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

    unregisterCurtainClass();
}

void WindowsSessionManager::curtainWindowThread(std::string message) {
    (void)message;
    HINSTANCE hInstance = GetModuleHandleW(nullptr);
    registerCurtainClass();

    if (m_curtainStopRequested.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lock(m_curtainMutex);
        m_curtainReady = true;
        m_curtainCv.notify_all();
        return;
    }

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

    HWND hWnd = nullptr;
    if (s_sessionHooks && s_sessionHooks->createWindowExW) {
        hWnd = s_sessionHooks->createWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            CURTAIN_CLASS_NAME,
            L"KMS Workstation Lock Screen",
            WS_POPUP,
            vLeft, vTop, vWidth, vHeight,
            nullptr, nullptr, hInstance, nullptr
        );
    } else {
        hWnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            CURTAIN_CLASS_NAME,
            L"KMS Workstation Lock Screen",
            WS_POPUP,
            vLeft, vTop, vWidth, vHeight,
            nullptr, nullptr, hInstance, nullptr
        );
    }

    if (!hWnd) {
        std::lock_guard<std::mutex> lock(m_curtainMutex);
        m_curtainHwnd = nullptr;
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

    // Teardown state on GUI thread
    SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
    {
        std::lock_guard<std::mutex> lock(m_curtainMutex);
        m_curtainHwnd = nullptr;
    }
}

void WindowsSessionManager::stopCurtainInternal() {
    std::thread threadToJoin;
    {
        std::lock_guard<std::mutex> lock(m_curtainMutex);
        m_curtainStopRequested = true;
        if (m_curtainHwnd && IsWindow(m_curtainHwnd)) {
            PostMessageW(m_curtainHwnd, WM_USER + 101, 0, 0);
        }
        if (m_curtainThread.joinable()) {
            DWORD tid = GetThreadId(m_curtainThread.native_handle());
            if (tid != 0) {
                PostThreadMessageW(tid, WM_QUIT, 0, 0);
            }
            threadToJoin = std::move(m_curtainThread);
        }
        m_curtainHwnd = nullptr;
        m_curtainReady = false;
        m_curtainCv.notify_all();
    }

    if (threadToJoin.joinable()) {
        if (std::this_thread::get_id() != threadToJoin.get_id()) {
            threadToJoin.join();
        } else {
            threadToJoin.detach();
        }
    }
}

core::Result<void> WindowsSessionManager::lockScreen(std::string_view lockMessage) {
    std::string sMsg = lockMessage.empty() ? "Station locked by instructor" : std::string(lockMessage);

    std::unique_lock<std::mutex> lifeLock(m_lifecycleMutex);

    {
        std::lock_guard<std::mutex> lock(m_messageMutex);
        m_lockMessage = sMsg;
    }

    if (m_sessionState == SessionLockState::LockedCurtain) {
        std::lock_guard<std::mutex> cLock(m_curtainMutex);
        if (m_curtainHwnd && IsWindow(m_curtainHwnd)) {
            InvalidateRect(m_curtainHwnd, nullptr, TRUE);
        }
        return core::Result<void>::ok();
    }

    if (m_sessionState == SessionLockState::LockedOs) {
        return core::Result<void>::ok();
    }

    m_sessionState = SessionLockState::Locking;

    // Clean up any stale curtain thread first
    stopCurtainInternal();

    // Launch fullscreen topmost Lock Curtain window
    {
        std::unique_lock<std::mutex> cLock(m_curtainMutex);
        m_curtainStopRequested = false;
        m_curtainReady = false;
        m_curtainHwnd = nullptr;

        try {
            m_curtainThread = std::thread(&WindowsSessionManager::curtainWindowThread, this, sMsg);
            bool ready = m_curtainCv.wait_for(cLock, std::chrono::seconds(5), [this] {
                return m_curtainReady;
            });
            if (!ready) {
                core::Logger::instance().warn("WindowsSessionManager: Curtain window initialization timed out after 5s");
            }
        } catch (const std::exception& e) {
            core::Logger::instance().warn("WindowsSessionManager: Failed to spawn curtain thread: " + std::string(e.what()));
        }

        if (!m_curtainHwnd) {
            cLock.unlock();
            stopCurtainInternal();

            m_sessionState = SessionLockState::Unlocked;
            m_isLocked = false;
            m_osLockEngaged = false;
            DWORD err = GetLastError();
            core::Logger::instance().warn("WindowsSessionManager: Failed to initialize curtain window (Error " + std::to_string(err) + ")");
            return core::Result<void>::err("Failed to initialize session lockdown UI window (Win32 Error " + std::to_string(err) + ")");
        }
    }

    m_sessionState = SessionLockState::LockedCurtain;
    m_isLocked = true;
    m_osLockEngaged = false;
    core::Logger::instance().info("WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: " + sMsg);
    return core::Result<void>::ok();
}

core::Result<void> WindowsSessionManager::unlockScreen() {
    std::unique_lock<std::mutex> lifeLock(m_lifecycleMutex);

    if (m_sessionState == SessionLockState::Unlocked && !m_isLocked.load()) {
        stopCurtainInternal();
        return core::Result<void>::ok();
    }

    if (m_sessionState == SessionLockState::LockedOs || m_osLockEngaged.load()) {
        core::Logger::instance().warn("WindowsSessionManager: Station was locked via LockWorkStation(); OS credential unlock required by local user.");
        return core::Result<void>::err("Workstation was locked at OS level via LockWorkStation(); user credential unlock required at Windows logon screen");
    }

    m_sessionState = SessionLockState::Unlocking;
    m_isLocked = false;

    stopCurtainInternal();

    m_sessionState = SessionLockState::Unlocked;
    core::Logger::instance().info("WindowsSessionManager: Lab screen unlocked and curtain window dismissed.");
    return core::Result<void>::ok();
}

bool WindowsSessionManager::isScreenLocked() const noexcept {
    return m_isLocked.load(std::memory_order_relaxed);
}

core::Result<void> WindowsSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    std::string sTitle = std::string(title);
    std::string sBody = std::string(body);

    // Clean up finished dialog tasks OUTSIDE the dialog lock
    std::vector<std::thread> threads_to_join;
    {
        std::lock_guard<std::mutex> lock(m_dialogMutex);
        for (auto it = m_dialogTasks.begin(); it != m_dialogTasks.end(); ) {
            if (*(it->done) && it->thread.joinable()) {
                threads_to_join.push_back(std::move(it->thread));
                it = m_dialogTasks.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& t : threads_to_join) {
        if (t.joinable()) t.join();
    }

    // Limit maximum concurrent dialogs (max 5) to prevent spam DoS
    {
        std::lock_guard<std::mutex> lock(m_dialogMutex);
        if (m_dialogTasks.size() >= 5) {
            KMS_LOG_WARN("Broadcast queue overflow: dropping message \"" + sTitle + "\" (" + std::to_string(m_dialogTasks.size()) + " dialogs already active)");
            return core::Result<void>::err("Too many active alert dialogs displayed");
        }

        auto doneFlag = std::make_shared<std::atomic<bool>>(false);
        auto hwndFlag = std::make_shared<std::atomic<HWND>>(nullptr);
        DialogTask task;
        task.done = doneFlag;
        task.hwnd = hwndFlag;

        task.thread = std::thread([sTitle, sBody, doneFlag, hwndFlag]() {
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

            // Install CBT hook to capture dialog HWND for responsive shutdown
            s_tlDialogHwnd = hwndFlag;
            s_tlDialogHook = SetWindowsHookExW(WH_CBT, DialogCbtProc, nullptr, GetCurrentThreadId());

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

            if (s_tlDialogHook) {
                UnhookWindowsHookEx(s_tlDialogHook);
                s_tlDialogHook = nullptr;
            }
            s_tlDialogHwnd.reset();
            *doneFlag = true;
        });

        m_dialogTasks.push_back(std::move(task));
    }
    return core::Result<void>::ok();
}

} // namespace kms::platform::windows
#endif
