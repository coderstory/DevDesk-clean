// Windows 多显示器「显示桌面」（need:31）：WH_KEYBOARD_LL 专用线程接管 Win+D。
//
// 线程模型：钩子线程只泵 GetMessageW 消息循环，低级键盘回调命中 Win+D 时只把
// 计数入队（atomic）并吞掉按键；主线程每帧经 takePendingTrigger() 取走事件后
// 执行窗口枚举/最小化/还原（与热键全局钩子同款入队-主线程消费，钩子回调禁碰 UI）。
//
// 吞键细节：吞掉 D 的按下/抬起；不吞 Win 抬起（吞 Win 抬起会让系统 Win 键异步
// 状态卡在按下，之后所有按键都被拼成 Win 快捷键），改为在 D 按下被吞后注入一个
// 无害虚拟键（VK_NONAME），打破系统「Win 单独按下又松开」弹开始菜单的判定。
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
std::atomic<bool> g_hookThreadAlive{false};
std::atomic<int> g_pendingPress{0};
std::atomic<bool> g_hookStop{false};  // 卸载信号：不依赖线程 ID 已就绪

// 只在钩子线程读写（回调单线程串行执行）
bool g_dHeld = false;

// 注入无害键（VK_NONAME = 0xFC，无系统功能）：让系统认为本次 Win 组合里还有
// 别的按键，之后 Win 抬起就不会弹开始菜单。
void injectDummyKey() {
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_NONAME;
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    const UINT sent = SendInput(2, inputs, sizeof(INPUT));
    if (sent != 2) {
        LOG_WARN("show_desktop: injectDummyKey SendInput 仅注入 " +
                 std::to_string(static_cast<unsigned long>(sent)) + "/2（GetLastError=" +
                 std::to_string(static_cast<long>(GetLastError())) + "）");
    }
}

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
            if (vk == 'D') {
                // D-up 丢失退路：物理态复核未按则复位残留 g_dHeld，不吞下次按下
                if (down && g_dHeld && (GetAsyncKeyState('D') & 0x8000) == 0) {
                    g_dHeld = false;
                }
                if (down && (winDown || g_dHeld)) {
                    if (!g_dHeld) {
                        g_dHeld = true;
                        // 忽略注入事件（重复计数/脚本合成），避免一次组合多次切换
                        if ((kbd->flags & LLKHF_INJECTED) == 0) {
                            g_pendingPress.fetch_add(1);
                            injectDummyKey();
                        }
                    }
                    return 1;  // 吞掉 D 按下/抬起：系统原生 Win+D 不触发
                }
                if (up && g_dHeld) {
                    g_dHeld = false;
                    return 1;  // 仅吞掉与已扣 D 配对的抬起，避免先按 D 后按 Win 时目标程序认为 D 仍按住
                }
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

void hookThreadMain() {
    // 先建立线程消息队列，PostThreadMessage(WM_QUIT) 才能送达并退出循环
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    const DWORD tid = GetCurrentThreadId();
    g_hookThreadId.store(tid);
    HHOOK hook = nullptr;
    if (!g_hookStop.load()) {
        hook = SetWindowsHookExW(WH_KEYBOARD_LL, lowLevelKeyboardProc,
                                 GetModuleHandleW(nullptr), 0);
        if (hook == nullptr) {
            LOG_ERROR("show_desktop: WH_KEYBOARD_LL 安装失败（GetLastError=" +
                      std::to_string(static_cast<long>(GetLastError())) + "）");
        }
    }
    g_hook.store(hook);
    g_hookThreadAlive.store(hook != nullptr);
    if (const HANDLE ready = g_readyEvent.load(); ready != nullptr) {
        SetEvent(ready);
    }
    if (hook == nullptr) {
        // 安装失败自退：不泵消息循环，由下次 setHook(true) 回收线程后重试
        g_hookThreadAlive.store(false);
        g_hookThreadId.store(0);
        return;
    }
    while (!g_hookStop.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    UnhookWindowsHookEx(hook);
    g_hookThreadAlive.store(false);
    g_hook.store(nullptr);
    g_hookThreadId.store(0);
}

// 信号并回收钩子线程：先置停止标志（线程尚未记下 tid 也能自退），再补一条
// WM_QUIT 唤醒已阻塞在 GetMessageW 的线程；join 不会因 tid=0 永久阻塞。
void stopHookThread() {
    g_hookStop.store(true);
    if (g_hookThread.joinable()) {
        const DWORD tid = g_hookThreadId.exchange(0);
        if (tid != 0) PostThreadMessageW(tid, WM_QUIT, 0, 0);
        g_hookThread.join();
    }
    g_hookThreadAlive.store(false);
    g_hookThreadId.store(0);
    g_hook.store(nullptr);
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
    std::vector<RecordedWindow> minimized;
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
    // 提权窗口（UIPI）ShowWindow 静默失败：复核窗口仍在、仍可见且已进 iconic 态才入账
    ShowWindow(hwnd, SW_MINIMIZE);
    if (IsWindow(hwnd) != FALSE && IsWindowVisible(hwnd) != FALSE &&
        IsIconic(hwnd) != FALSE) {
        ctx->minimized.push_back(RecordedWindow{
            reinterpret_cast<std::uintptr_t>(hwnd),
            static_cast<std::uint32_t>(pid)});
    }
    return TRUE;
}

struct WinShowDesktopOps final : public ShowDesktopOps {
    ~WinShowDesktopOps() override { setHook(false); }

    bool setHook(bool on) override {
        std::lock_guard<std::mutex> lock(g_hookMutex);
        if (on) {
            if (g_hookThread.joinable()) {
                if (hookActive()) return true;  // 已装：幂等
                // 上次安装失败或线程已退：回收后再重试安装（不留 joinable 死线程）
                stopHookThread();
            }
            g_pendingPress.store(0);
            g_dHeld = false;
            g_hookStop.store(false);
            const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            g_readyEvent.store(ready);
            g_hookThread = std::thread(hookThreadMain);
            bool ok = false;
            if (ready != nullptr) {
                const DWORD waited = WaitForSingleObject(ready, 2000);
                g_readyEvent.store(nullptr);
                ok = waited == WAIT_OBJECT_0 && g_hook.load() != nullptr;
            }
            if (!ok) {
                // 超时/安装失败按失败处理：回收线程，下次可重试
                stopHookThread();
                if (ready != nullptr) CloseHandle(ready);
                return false;
            }
            CloseHandle(ready);
            return true;
        }
        stopHookThread();
        g_pendingPress.store(0);
        return false;
    }

    bool hookActive() const override {
        const HHOOK hook = g_hook.load();
        if (hook == nullptr) return false;
        // 校验探针：钩子线程已退出（系统撤钩/异常）→ 清掉假真值，下次 setTakeover 重装
        if (!g_hookThreadAlive.load() || !g_hookThread.joinable()) {
            g_hook.store(nullptr);
            return false;
        }
        return true;
    }

    int takePendingTrigger() override { return g_pendingPress.exchange(0); }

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

    std::vector<RecordedWindow> minimizeMonitorWindows(
        std::uintptr_t monitor) override {
        MinimizeEnumCtx ctx;
        ctx.target = reinterpret_cast<HMONITOR>(monitor);
        if (ctx.target == nullptr) return {};
        EnumWindows(enumMinimizeProc, reinterpret_cast<LPARAM>(&ctx));
        return ctx.minimized;
    }

    void restoreWindows(const std::vector<RecordedWindow>& windows) override {
        for (const RecordedWindow& w : windows) {
            const HWND hwnd = reinterpret_cast<HWND>(w.handle);
            const bool alive = hwnd != nullptr && IsWindow(hwnd) != FALSE;
            DWORD currentPid = 0;
            if (alive) GetWindowThreadProcessId(hwnd, &currentPid);
            if (!shouldRestoreRecorded(
                    w, alive, alive && IsIconic(hwnd) != FALSE,
                    static_cast<std::uint32_t>(currentPid))) {
                continue;
            }
            // 提权窗口还原同样受 UIPI 限制，失败忽略
            ShowWindow(hwnd, SW_RESTORE);
        }
    }
};

} // namespace

bool supported() { return true; }

std::unique_ptr<ShowDesktopOps> systemOps() {
    return std::make_unique<WinShowDesktopOps>();
}

} // namespace platform::show_desktop
