// Windows 多显示器「显示桌面」（need:31）：WH_KEYBOARD_LL 专用线程接管 Win+D。
//
// 线程模型：钩子线程只泵 GetMessageW 消息循环，低级键盘回调命中 Win+D 时只把
// 计数入队（atomic）并吞掉按键；主线程每帧经 takePendingTrigger() 取走事件后
// 执行窗口枚举/最小化/还原（与热键全局钩子同款入队-主线程消费，钩子回调禁碰 UI）。
//
// 吞键细节：吞掉 D 的按下/抬起，并吞掉此次组合后的下一次 Win 抬起（防松 Win 键
// 弹开始菜单，参照 ShowDesktopOneMonitor 的做法）。
//
// 窗口过滤：EnumWindows 可见 + 非本进程 + 任务栏按钮语义（无 owner 或
// WS_EX_APPWINDOW、非 WS_EX_TOOLWINDOW）+ 非 DWM cloak + 属于目标显示器；
// ShowWindow 对提权窗口失败（UIPI：非提权进程最小化不了高完整性窗口），忽略
// 失败不入账，还原时同样忽略。
//
// 目标屏：前台窗口所在屏（MonitorFromWindow(GetForegroundWindow())），前台为
// 桌面（Progman/WorkerW）或无前台退鼠标所在屏；可切「始终鼠标屏」模式。
#include "show_desktop.h"

#include "core/logging.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>  // DwmGetWindowAttribute / DWMWA_CLOAKED

#include <atomic>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>

// MinGW-w64 旧 SDK 的 dwmapi.h 可能缺该枚举：自 Vista 起恒为 14（同 window_visibility_win.cpp）
#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

namespace platform::show_desktop {

namespace {

// 钩子线程共享状态（回调在钩子线程跑，主线程只经 atomic 读队列/真值）
std::mutex g_hookMutex;
std::thread g_hookThread;
std::atomic<HHOOK> g_hook{nullptr};
std::atomic<HANDLE> g_readyEvent{nullptr};
std::atomic<DWORD> g_hookThreadId{0};
std::atomic<int> g_pendingPress{0};

// 以下两个只在钩子线程读写（回调单线程串行执行）
bool g_dHeld = false;
bool g_swallowWinUp = false;

LRESULT CALLBACK lowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        const bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        const bool up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
        if (down || up) {
            const auto* kbd = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
            const DWORD vk = kbd->vkCode;
            const bool winDown =
                (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 ||
                (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0;
            if (vk == 'D' && (winDown || g_swallowWinUp)) {
                if (down) {
                    if (!g_dHeld) {
                        g_dHeld = true;
                        // 忽略注入事件（重复计数/脚本合成），避免一次组合多次切换
                        if ((kbd->flags & LLKHF_INJECTED) == 0) {
                            g_pendingPress.fetch_add(1);
                        }
                        g_swallowWinUp = true;
                    }
                } else {
                    g_dHeld = false;
                }
                return 1;  // 吞掉 D 按下/抬起：系统原生 Win+D 不触发
            }
            if (up && g_swallowWinUp && (vk == VK_LWIN || vk == VK_RWIN)) {
                g_swallowWinUp = false;
                return 1;  // 吞掉 Win 抬起：防松 Win 键弹开始菜单
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

void hookThreadMain() {
    // 先建立线程消息队列，PostThreadMessage(WM_QUIT) 才能送达并退出循环
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    g_hookThreadId.store(GetCurrentThreadId());
    HHOOK hook =
        SetWindowsHookExW(WH_KEYBOARD_LL, lowLevelKeyboardProc,
                          GetModuleHandleW(nullptr), 0);
    if (hook == nullptr) {
        LOG_ERROR("show_desktop: WH_KEYBOARD_LL 安装失败（GetLastError=" +
                  std::to_string(static_cast<long>(GetLastError())) + "）");
    }
    g_hook.store(hook);
    if (const HANDLE ready = g_readyEvent.load(); ready != nullptr) {
        SetEvent(ready);
    }
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (hook != nullptr) {
        UnhookWindowsHookEx(hook);
        g_hook.store(nullptr);
    }
}

bool windowCloaked(HWND hwnd) {
    DWORD cloaked = 0;
    if (FAILED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked,
                                       sizeof(cloaked)))) {
        return false;
    }
    return cloaked != 0;
}

bool isDesktopWindow(HWND hwnd) {
    wchar_t cls[32] = {};
    const int len = GetClassNameW(hwnd, cls, 32);
    if (len <= 0) return false;
    return wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0;
}

std::uintptr_t cursorMonitor() {
    POINT pt{};
    if (!GetCursorPos(&pt)) return 0;
    const HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    return reinterpret_cast<std::uintptr_t>(mon);
}

struct MinimizeEnumCtx {
    HMONITOR target = nullptr;
    std::vector<std::uintptr_t> minimized;
};

BOOL CALLBACK enumMinimizeProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<MinimizeEnumCtx*>(lp);
    WindowMeta meta;
    meta.visible = IsWindowVisible(hwnd) != FALSE;
    meta.minimized = IsIconic(hwnd) != FALSE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    meta.ownProcess = pid == GetCurrentProcessId();
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    meta.toolWindow = (ex & WS_EX_TOOLWINDOW) != 0;
    meta.appWindow = (ex & WS_EX_APPWINDOW) != 0;
    meta.owned = GetWindow(hwnd, GW_OWNER) != nullptr;
    meta.cloaked = windowCloaked(hwnd);
    meta.onTargetMonitor =
        MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) == ctx->target;
    if (!isMinimizableTargetWindow(meta)) return TRUE;
    // 提权窗口（UIPI）ShowWindow 静默失败：以最小化后是否真进 iconic 态判定，失败不入账
    ShowWindow(hwnd, SW_MINIMIZE);
    if (IsIconic(hwnd) != FALSE) {
        ctx->minimized.push_back(reinterpret_cast<std::uintptr_t>(hwnd));
    }
    return TRUE;
}

struct WinShowDesktopOps final : public ShowDesktopOps {
    ~WinShowDesktopOps() override { setHook(false); }

    bool setHook(bool on) override {
        std::lock_guard<std::mutex> lock(g_hookMutex);
        if (on) {
            if (g_hookThread.joinable()) {
                return g_hook.load() != nullptr;  // 已装：幂等
            }
            g_pendingPress.store(0);
            g_dHeld = false;
            g_swallowWinUp = false;
            const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            g_readyEvent.store(ready);
            g_hookThread = std::thread(hookThreadMain);
            if (ready != nullptr) {
                WaitForSingleObject(ready, 2000);
                g_readyEvent.store(nullptr);
                CloseHandle(ready);
            }
            return g_hook.load() != nullptr;
        }
        if (g_hookThread.joinable()) {
            const DWORD tid = g_hookThreadId.exchange(0);
            if (tid != 0) PostThreadMessageW(tid, WM_QUIT, 0, 0);
            g_hookThread.join();
        }
        g_hook.store(nullptr);
        g_pendingPress.store(0);
        return false;
    }

    bool hookActive() const override { return g_hook.load() != nullptr; }

    bool takePendingTrigger() override {
        return g_pendingPress.exchange(0) > 0;
    }

    std::uintptr_t targetMonitor(TargetMode mode) override {
        if (mode == TargetMode::MousePosition) return cursorMonitor();
        const HWND foreground = GetForegroundWindow();
        // 前台为桌面（Progman/WorkerW）或无前台 → 退鼠标所在屏
        if (foreground == nullptr || isDesktopWindow(foreground)) {
            return cursorMonitor();
        }
        const HMONITOR mon =
            MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
        return mon != nullptr ? reinterpret_cast<std::uintptr_t>(mon)
                              : cursorMonitor();
    }

    std::vector<std::uintptr_t> minimizeMonitorWindows(
        std::uintptr_t monitor) override {
        MinimizeEnumCtx ctx;
        ctx.target = reinterpret_cast<HMONITOR>(monitor);
        if (ctx.target == nullptr) return {};
        EnumWindows(enumMinimizeProc, reinterpret_cast<LPARAM>(&ctx));
        return ctx.minimized;
    }

    void restoreWindows(const std::vector<std::uintptr_t>& windows) override {
        for (const std::uintptr_t raw : windows) {
            const HWND hwnd = reinterpret_cast<HWND>(raw);
            if (hwnd == nullptr || IsWindow(hwnd) == FALSE) continue;
            if (IsIconic(hwnd) != FALSE) {
                // 提权窗口还原同样受 UIPI 限制，失败忽略
                ShowWindow(hwnd, SW_RESTORE);
            }
        }
    }
};

} // namespace

bool supported() { return true; }

std::unique_ptr<ShowDesktopOps> systemOps() {
    return std::make_unique<WinShowDesktopOps>();
}

} // namespace platform::show_desktop