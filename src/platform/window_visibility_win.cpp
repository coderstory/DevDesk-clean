// src/platform/window_visibility_win.cpp
// Windows 实现：原 app_sidebar.cpp 内的 Win32 可见态查询原样迁入，判定逻辑、
// 阈值与降级语义逐行不变（行为等价）。
//
// 主窗 HWND 一次性捕获（首次门控查询时执行一次，static 缓存终身复用）：
// EnumWindows 扫本进程顶层窗口，取「可见 + 非 WS_EX_TOOLWINDOW」命中——
// styledMenu 弹层窗带 TOOLWINDOW、single_instance 辅助窗隐藏，首帧时主窗是
// 唯一命中；标题精确等于 "DevDesk" 者优先（将来有第二个可见顶窗也保命）。
// 捕获不到（无头单测/窗口未就绪）返回空 → 门控按可见降级（fail-open），
// 零成本兜底仍由 EUI 主循环的 hidden/iconified 跳帧保证。
//
// bug#228（平台不对称）：macOS 侧用 NSWindow.occlusionState 把「被完全遮挡/
// 锁屏/Space 未显示」判为不可见，Windows 侧此前只有 IsIconic/IsWindowVisible，
// 于是在「窗口未最小化、IsWindowVisible 仍为真、肉眼却看不见」的几种系统态下
// 仍 20fps 出帧烧 CPU。本文件补第二层 DWMWA_CLOAKED 检测。
//
// **能力边界（不假装与 macOS 等价）**：DWMWA_CLOAKED 只反映 DWM 的 cloak
// 标记——UWP 挂起、虚拟桌面切换离开当前桌面、被系统整体隐藏（含部分锁屏/会话
// 切换场景）时置位；它**判不出**「被另一个普通 Win32 窗口完全遮挡」（那需要
// 桌面合成层的遮挡几何，Win32 无对等 API）。故本文件对「完全遮挡」保持不可判
// → 按可见处理（与 macOS 的差异如实留在这里，不靠推测抹平）。
#include "window_visibility.h"

#include "core/logging.h"

// 宏守卫与 EUI-NEO detail 头同款（LEAN_AND_MEAN + NOMINMAX），本 TU 不引
// EUI 头，仍统一防止 min/max 宏污染。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>  // DwmGetWindowAttribute / DWMWA_CLOAKED（链接 dwmapi）

#include <cwchar>

// MinGW-w64 / 旧 Win SDK 的 dwmapi.h 可能缺该枚举（与 EUI window_backend.cpp
// 同一保底写法）：DWMWA_CLOAKED 自 Vista 起恒为 14。
#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

namespace platform::window_visibility {

namespace {

struct MainHwndSearch {
    HWND fallback = nullptr;
    HWND titled = nullptr;
};

BOOL CALLBACK enumMainWindowsProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<MainHwndSearch*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    if ((GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (ctx->fallback == nullptr) ctx->fallback = hwnd;
    WCHAR title[64] = {};
    if (GetWindowTextW(hwnd, title, 64) > 0 &&
        wcscmp(title, L"DevDesk") == 0 && ctx->titled == nullptr) {
        ctx->titled = hwnd;
    }
    return TRUE;
}

HWND mainWindowHwnd() {
    static const HWND cached = [] {
        MainHwndSearch search;
        EnumWindows(enumMainWindowsProc, reinterpret_cast<LPARAM>(&search));
        const HWND picked =
            search.titled != nullptr ? search.titled : search.fallback;
        if (picked == nullptr) {
            LOG_WARN("动态背景：主窗 HWND 一次性捕获未命中（无头环境或窗口未就绪），"
                     "可见态门控本轮按可见降级（EUI 主循环跳帧兜底不变）");
        }
        return picked;
    }();
    return cached;
}

// DWM cloak 标记：非 0 = 被 DWM 隐藏（UWP 挂起/虚拟桌面别的桌面/系统整体隐藏）。
// 查询失败（旧系统无该属性等）→ 返回 false（不冒充「不可见」，fail-open）。
bool windowCloaked(HWND hwnd) {
    DWORD cloaked = 0;
    const HRESULT hr =
        ::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (FAILED(hr)) return false;
    return cloaked != 0;
}

} // namespace

bool mainWindowVisible() {
    const HWND hwnd = mainWindowHwnd();
    if (hwnd == nullptr) return true;  // 捕获失败按可见降级
    // 裁定走平台无关纯函数（visibleFromNativeFlags，见头文件；三条件合取）：
    // 最小化 || 已隐藏 || 被系统 cloak → 不可见。
    return visibleFromNativeFlags(/*iconified=*/::IsIconic(hwnd) != FALSE,
                                  /*windowShown=*/::IsWindowVisible(hwnd) != FALSE,
                                  /*systemHidden=*/windowCloaked(hwnd));
}

bool canQueryOffMainThread() {
    // 只读 HWND 缓存与系统状态，无 GL 上下文依赖 → 任意线程可查。
    return true;
}

} // namespace platform::window_visibility
