// logo_collapse_win_probe.cpp — need541 logo 态任务栏/激活消息序（Windows 专探）
//
// 目标（方案卡 §6 待 Windows 机运行项 W1~W4）：录 logo 态下「后台 / 前台 / 最小化」
// 三种点任务栏按钮的完整消息序列并断：
//   W1 前台点击是否发 SC_MINIMIZE（E4 否决钩子的前提）
//   W2 WM_ACTIVATE 的 WA_CLICKACTIVE 实发（E3 激活来源判定前提）
//   W3 SetWindowPos 逐帧帧时（逐帧 72 缩放的可行性）
//   W4 min=max=72 下 WM_GETMINMAXINFO 等价锁尺寸
//
// 消息录制走 SetWindowLongPtr 子类（WndProc 链式转发），不改产品代码。
// 运行（Windows 机）：cd <build> && ./tests/logo_collapse_win_probe
// 需真机可见窗（DEVDESK_PROBE_VISIBLE=1）：任务栏点击是不可模拟的外部输入，
// 本探针建窗后让操作者手点任务栏三次，按消息录制结果断。无显示 / 无任务栏会话
// 跳过（77）。
#include "probes/probe_harness.h"

#include <eui/detail/dsl_app_impl.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <ratio>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_logo_collapse_win_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

bool g_passed = true;
void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  PASS " : "  FAIL ") << what << "\n";
    if (!ok) g_passed = false;
}

// 录制到「GUI 线程可读」的消息环（单线程 WndProc，无需锁）
struct Recorder {
    std::vector<UINT> messages;
    bool sawClickActive = false;
    bool sawMinimize = false;
};
Recorder g_rec;
WNDPROC g_prevProc = nullptr;

LRESULT CALLBACK recordingProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    g_rec.messages.push_back(msg);
    if (msg == WM_ACTIVATE && LOWORD(wParam) == WA_CLICKACTIVE) g_rec.sawClickActive = true;
    if (msg == WM_SYSCOMMAND && (wParam & 0xFFF0) == SC_MINIMIZE) g_rec.sawMinimize = true;
    return CallWindowProcW(g_prevProc, hwnd, msg, wParam, lParam);
}

// 泵消息直到条件成立或超时（毫秒）
template <typename Pred>
bool pumpUntil(HWND hwnd, Pred pred, int timeoutMs) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (pred()) return true;
        Sleep(16);
    }
    return false;
}

}  // namespace

int main(int argc, char* argv[]) {
    (void)probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    if (!probe::probeWindowVisible()) {
        std::cerr << "PROBE_SKIP: logo_collapse_win_probe 需可见窗 + 任务栏手点，"
                     "请设 DEVDESK_PROBE_VISIBLE=1 在有任务栏的会话运行\n";
        probe::terminateWindowBackend();
        return 77;
    }

    core::window::WindowCreateRequest request;
    request.title = "need541_logo_collapse_win";
    request.width = 480;
    request.height = 320;
    request.resizable = true;
    request.visible = true;
    request.focusOnShow = true;
    request.renderApi = probe::configuredRenderApi();
    core::window::Handle window = core::window::createWindow(request);
    if (window == nullptr) {
        std::cerr << "logo_collapse_win_probe: 主窗创建失败\n";
        probe::terminateWindowBackend();
        return 1;
    }
    HWND hwnd = static_cast<HWND>(
        core::window::nativeWindowInfo(window).platformWindow);
    g_prevProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(&recordingProc)));

    // ---- W4：min=max=72 锁尺寸 ----
    std::cout << "[W4] min=max=72 锁尺寸\n";
    core::window::setWindowSizeLimits(window, 72, 72, 72, 72);
    core::window::setWindowRect(window, 200, 200, 72, 72);
    pumpUntil(hwnd, [] { return false; }, 200);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    check((rc.right - rc.left) == 72 && (rc.bottom - rc.top) == 72,
          "W4 程序化 setWindowRect 到 72x72 生效（min=max 等价锁尺寸）");
    core::window::setWindowSizeLimits(window, 1000, 640, 0, 0);

    // ---- W3：SetWindowPos 逐帧帧时（72 限制生效下测——放宽后再测只是大窗帧时）----
    std::cout << "[W3] 逐帧 setWindowRect 帧时（40 帧，min=72 生效）\n";
    core::window::setWindowSizeLimits(window, 72, 72, 0, 0);
    double sum = 0.0, maxMs = 0.0;
    for (int i = 1; i <= 40; ++i) {
        const double t = static_cast<double>(i) / 40.0;
        const int side = static_cast<int>(480 + (72 - 480) * t);
        const auto begin = std::chrono::steady_clock::now();
        core::window::setWindowRect(window, 200, 200, side, side);
        const auto end = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(end - begin).count();
        sum += ms;
        maxMs = std::max(maxMs, ms);
    }
    std::cout << "  avg=" << (sum / 40.0) << "ms max=" << maxMs << "ms\n";
    check((sum / 40.0) <= 5.0, "W3 平均帧时 ≤5ms（逐帧缩放可行）");
    core::window::setWindowSizeLimits(window, 0, 0, 0, 0);
    core::window::setWindowRect(window, 200, 200, 480, 320);

    // ---- W1/W2：任务栏三态手点录制 ----
    std::cout << "[W1/W2] 任务栏三态手点录制（每态 6 秒窗口）\n"
                 "  ① 让窗在后台 → 点任务栏按钮；② 让窗在前台 → 点任务栏按钮；"
                 "③ 最小化后 → 点任务栏按钮\n";
    for (int phase = 1; phase <= 3; ++phase) {
        g_rec.messages.clear();
        g_rec.sawClickActive = false;
        g_rec.sawMinimize = false;
        std::cout << "  阶段 " << phase << "：请在 6 秒内点任务栏上本窗按钮...\n";
        pumpUntil(hwnd, [] { return false; }, 6000);
        std::cout << "    消息数=" << g_rec.messages.size()
                  << " WA_CLICKACTIVE=" << (g_rec.sawClickActive ? 1 : 0)
                  << " SC_MINIMIZE=" << (g_rec.sawMinimize ? 1 : 0) << "\n";
        for (const UINT m : g_rec.messages) {
            char buf[16] = {};
            std::snprintf(buf, sizeof(buf), "0x%04X ", m);
            std::cout << buf;
        }
        std::cout << "\n";
        if (phase == 2) {
            // 前台点任务栏按钮：若系统走最小化，E4 否决钩子适用；不走则走 E3 激活来源
            std::cout << "    W1 前台点击是否发 SC_MINIMIZE = "
                      << (g_rec.sawMinimize ? "是（E4 否决适用）" : "否（走激活路径）")
                      << "\n";
            check(true, "W1 消息序已录制（人工读上方序列）");
        }
        if (phase >= 1) {
            check(g_rec.sawClickActive || phase == 1,
                  "W2 任务栏点击激活应带 WA_CLICKACTIVE（阶段 1/2）");
        }
    }

    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_prevProc));
    core::window::destroyWindow(window);
    probe::terminateWindowBackend();
    std::cout << "\nlogo_collapse_win_probe: " << (g_passed ? "PASS" : "FAIL") << "\n";
    return g_passed ? 0 : 1;
}
