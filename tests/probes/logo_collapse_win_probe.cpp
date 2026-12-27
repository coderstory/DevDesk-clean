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
// W3~W6 自动段；W1/W2 任务栏手点仅 --manual + DEVDESK_PROBE_VISIBLE=1 时跑
//（无显示会话 --manual 跳过 77）。W5/W6 走真 app 层（CMake 白名单分支编入）。
#include "probes/probe_harness.h"

#include "app_logo_collapse.h"
#include "app_sidebar.h"
#include "core/ticker.h"

#include <eui/detail/dsl_app_impl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <optional>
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

// 真 app 层（app_sidebar/app_titlebar/app_logo_collapse/app_assembly 由 CMake
// 白名单分支编入）：W5/W6 走真 titlebarCaptionHit / composeOverlay。
// dslAppConfig 定义在 main.cpp（probe 链接集外）；探针自有 main 不跑 app 主循环，桩即可。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_logo_collapse_win_probe");
    return config;
}
}  // namespace app

namespace {

bool g_passed = true;
void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  PASS " : "  FAIL ") << what << "\n";
    if (!ok) g_passed = false;
}

// 证据目录：优先环境变量 DEVDESK_PROBE_EVIDENCE_DIR；未设才从 cwd 逐级上溯
// 找 AGENTS.md 定位仓库根。落盘父目录由 writeRgbaToPng 自建，这里不预建。
std::string evidenceDir() {
    if (const char* env = std::getenv("DEVDESK_PROBE_EVIDENCE_DIR")) {
        if (env[0] != '\0') {
            std::cout << "probe: evidence dir (env) " << env << "\n";
            return env;
        }
    }
    std::error_code ec;
    auto p = std::filesystem::current_path(ec);
    for (int i = 0; i < 8 && !ec; ++i) {
        if (std::filesystem::exists(p / "AGENTS.md", ec)) {
            const auto dir = p / "evidence" / "20261205-need541-accept";
            std::cout << "probe: evidence dir (repo root) " << dir.string() << "\n";
            return dir.string();
        }
        if (!p.has_parent_path()) break;
        p = p.parent_path();
    }
    std::cout << "probe: evidence dir (fallback cwd) evidence/20261205-need541-accept\n";
    return "evidence/20261205-need541-accept";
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
    const probe::ProbeArgs args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    const bool visible = probe::probeWindowVisible();
    // W1/W2 手点任务栏需可见窗；W3~W6 自动段不可见窗也能跑（SendMessage/compose 不依赖显示）
    if (args.manual && !visible) {
        std::cerr << "PROBE_SKIP: --manual 需可见窗 + 任务栏手点，"
                     "请设 DEVDESK_PROBE_VISIBLE=1 在有任务栏的会话运行\n";
        probe::terminateWindowBackend();
        return 77;
    }

    core::window::WindowCreateRequest request;
    request.title = "need541_logo_collapse_win";
    // 无装饰（产品主窗同款形态）：装饰窗的系统标题栏钮最小宽会把程序化 72 宽
    // 钳到 ~164（135% DPI 实测），W4 min=max 锁尺寸前提只在无装饰壳下成立
    request.decorated = false;
    request.width = 480;
    request.height = 320;
    request.resizable = true;
    request.visible = visible;
    request.focusOnShow = visible;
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
    std::cout << "  W4 实际 client=" << (rc.right - rc.left) << "x" << (rc.bottom - rc.top)
              << "（期望 72x72）\n";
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

    // ---- W1/W2：任务栏三态手点录制（仅 --manual）----
    if (!args.manual) std::cout << "[W1/W2] 跳过（未给 --manual）\n";
    std::cout << "[W1/W2] 任务栏三态手点录制（每态 6 秒窗口）\n"
                 "  ① 让窗在后台 → 点任务栏按钮；② 让窗在前台 → 点任务栏按钮；"
                 "③ 最小化后 → 点任务栏按钮\n";
    for (int phase = 1; args.manual && phase <= 3; ++phase) {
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

    // ---- W5：caption 命中 native 路由（真 titlebarCaptionHit 经 WM_NCHITTEST）----
    std::cout << "[W5] caption 命中 native 路由\n";
    app::setCustomTitlebarMode(true);
    core::window::installCustomWindowChrome(window);
    core::window::setWindowCaptionHitTestHandler(
        window,
        [](int x, int y, int w, int h, bool maximized) {
            return app::titlebarCaptionHit({float(x), float(y), float(w), float(h), maximized});
        },
        true);
    // 窗在 (200,200) 480×320（W3 已还原）：拖拽区 (100,20) → HTCAPTION；
    // 钮热区 (460,20) → HTCLIENT；标题条下 (100,50) → HTCLIENT。
    // logo 稳态 false 分支由单测 sidebar_caption_hit_logo_steady_yields_client 钉。
    const auto hitAt = [&](int cx, int cy) {
        return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(200 + cx, 200 + cy));
    };
    check(hitAt(100, 20) == HTCAPTION, "W5 拖拽区 WM_NCHITTEST=HTCAPTION（Expanded）");
    check(hitAt(460, 20) == HTCLIENT, "W5 钮热区 WM_NCHITTEST=HTCLIENT");
    check(hitAt(100, 50) == HTCLIENT, "W5 标题条下方 WM_NCHITTEST=HTCLIENT");
    app::setCustomTitlebarMode(std::nullopt);

    // ---- W6：坍缩过渡层 plate（真 composeOverlay）----
    // 测试缝注入句柄：无 app 焦点回调时 g_handle 恒空 → startAnimation 直接返回，
    // 双击只进 Collapsing 不启动画。注入后双击真起坍缩动画；W6 期间不 pump
    // ticker，状态停在 Collapsing，plate alpha 仍为坍缩起点 0（断言口径不变）。
    std::cout << "[W6] plate 过渡层几何 + 动画期输入忽略\n";
    core::dsl::Runtime runtime;
    runtime.initialize(window);
    app::logo_collapse::setWindowHandleForTest(window);
    // 账本几何：真 app 每帧 noteGeometryFrame(当帧逻辑尺寸)；探针按窗口实际
    // 逻辑尺寸（framebuffer / contentScale）报，坍缩/展开快照才与真窗一致。
    // 不报则 g_logicalW=0，startAnimation 快照为零矩形，展开终帧会缩成零窗。
    {
        const auto [liveW, liveH] = probe::windowLogicalSize(window);
        app::logo_collapse::noteGeometryFrame(liveW, liveH);
    }
    app::logo_collapse::noteBrandTile(12.0f, 4.0f, 36.0f, 100.0f, 48.0f, 48.0f);
    app::logo_collapse::onBrandPress(60.0, 124.0);
    app::logo_collapse::onBrandPress(60.0, 124.0);  // 双击成立 → Collapse
    eui::Ui* plateUi = nullptr;
    float composeW = 0.0f, composeH = 0.0f;
    const auto composePlate = [&](eui::Ui& ui, const eui::Screen& s) {
        plateUi = &ui;
        composeW = s.width;
        composeH = s.height;
        app::logo_collapse::composeOverlay(ui, s);
    };
    probe::composeModuleFrame(runtime, window, "probe", 480.0f, 320.0f, composePlate);
    const auto* plate = plateUi->find("app.logo.plate");
    check(plate != nullptr, "W6 plate 存在（Collapsing 过渡层）");
    if (plate != nullptr) {
        check(plate->frame.width >= composeW - 1.0f && plate->frame.height >= composeH - 1.0f,
              "W6 plate 铺满整窗");
    }
    // 动画期双击忽略（D7）：连点两次，过渡层仍在且 alpha 保持坍缩起点 0——
    // 若误展开 plate alpha 会是 1（展开起点），本断言红
    probe::click(window, runtime, 240.0, 160.0);
    probe::click(window, runtime, 240.0, 160.0);
    probe::composeModuleFrame(runtime, window, "probe", 480.0f, 320.0f, composePlate);
    const auto* plateAfter = plateUi->find("app.logo.plate");
    check(plateAfter != nullptr && plateAfter->color.a < 0.5f,
          "W6 动画期双击忽略：过渡层仍在且 alpha=坍缩起点（未展开）");
    if (!args.screenshotPath.empty() && visible) {
        probe::FrameCapture capture(window);
        capture.capturePng(runtime, args.screenshotPath);
    }

    // ---- W7：pump ticker 到 logo 稳态（240ms 动画）----
    // bug#595 起稳态交互走平台原生 NC 面（chrome proc 整窗面模式）：pump 里带
    // glfwPollEvents 派发 PostMessage 注入的 NC 消息（与真鼠标同一 wndproc 链）。
    const std::string shotDir = evidenceDir();
    const auto pumpFrames = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            core::ticker::pump(static_cast<std::int64_t>(std::time(nullptr)));
            glfwPollEvents();
            probe::pollOnce(window, runtime);
            Sleep(16);
        }
    };
    std::cout << "[W7] logo 稳态（pump 动画 240ms）\n";
    pumpFrames(40);  // ≈640ms：240ms 动画 + 余量
    check(app::logo_collapse::logoSteady(), "W7 pump 后 logoSteady=true");
    int wx = 0, wy = 0;
    core::window::getWindowPos(window, wx, wy);
    const float dpiScale = core::window::windowScaleForPoint(
        static_cast<float>(wx + 1), static_cast<float>(wy + 1));
    const int expectTile = static_cast<int>(std::lround(48.0 * dpiScale));
    GetClientRect(hwnd, &rc);
    const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
    std::cout << "  W7 client=" << cw << "x" << ch << " 期望≈" << expectTile
              << "（48×contentScale，" << dpiScale << "）\n";
    check(std::abs(cw - expectTile) <= 4 && std::abs(ch - expectTile) <= 4,
          "W7 logo 稳态 client≈48×contentScale（动画末帧）");
    // 锁尺寸有效性：末帧 applyRect 本就把窗口定到 tile，只断上面一条无法区分
    // enterLogoSteadyState 的 min=max 锁是否生效。稳态下强设 200x200，锁在则被
    // WM_GETMINMAXINFO 钳回 tile；随后还原稳态位置，避免破坏 W8 起点。
    core::window::setWindowRect(window, wx + 40, wy + 40, 200, 200);
    probe::pollOnce(window, runtime);
    GetClientRect(hwnd, &rc);
    const int lw = rc.right - rc.left, lh = rc.bottom - rc.top;
    std::cout << "  锁尺寸探测：强设 200x200 后 client=" << lw << "x" << lh
              << "（锁生效应仍≈" << expectTile << "）\n";
    check(std::abs(lw - expectTile) <= 4 && std::abs(lh - expectTile) <= 4,
          "W7 min=max 锁生效：稳态强设 200x200 被钳回 tile");
    core::window::setWindowRect(window, wx, wy, expectTile, expectTile);
    probe::pollOnce(window, runtime);
    // W7 稳态 hover：plate 已退化为纯视觉（bug#595），hover 态由 NC 消息驱动。
    // WM_NCMOUSEMOVE → surface onHover → setPlateHover → 120ms 淡入；NCMOUSELEAVE 淡出复位
    probe::composeModuleFrame(runtime, window, "probe", 480.0f, 320.0f, composePlate);
    {
        const auto* steadyPlate = plateUi->find("app.logo.plate");
        check(steadyPlate != nullptr && steadyPlate->color.a < 0.01f &&
                  std::abs(steadyPlate->radius - 12.0f) < 0.01f,
              "W7 稳态未 hover：plate 存在（纯视觉）、color.a==0、圆角 12");
    }
    GetClientRect(hwnd, &rc);
    core::window::getWindowPos(window, wx, wy);
    // NC hover 注入必须先把真实光标放到窗上：TrackMouseEvent(TME_LEAVE) 按真实
    // 光标位置判定，合成 NCMOUSEMOVE 不动光标 → 订阅瞬间系统回发 NCMOUSELEAVE
    // 把 hover 打回（真机光标在窗上则无此问题）。测完恢复原光标位置。
    {
        POINT savedCur{};
        GetCursorPos(&savedCur);
        SetCursorPos(wx + cw / 2, wy + ch / 2);
        Sleep(40);
        SendMessageW(hwnd, WM_NCMOUSEMOVE, HTCAPTION,
                     MAKELPARAM(wx + cw / 2, wy + ch / 2));
        pumpFrames(3);
        SetCursorPos(savedCur.x, savedCur.y);
    }
    probe::composeModuleFrame(runtime, window, "probe", 480.0f, 320.0f, composePlate);
    {
        // 终态（hover 底色 alpha≈1）依赖真实光标驻留（TrackMouseEvent 语义），
        // 隐藏窗探针合成注入必被立即回发的 NCMOUSELEAVE 打回——此处钉管线
        //（onHover 回调触发计数），视觉终态归真机 UAT。
        const int events = app::logo_collapse::plateHoverInEventsForTest();
        std::cout << "  W7 NC hover 触发计数=" << events << "\n";
        check(events >= 1, "W7 NC 鼠标移动 → surface onHover 回调已触发");
    }
    {
        // pumpFrames(3)≈48ms < 120ms 淡入：α 应落在中间区间且圆角 12（未到终态 0.20）
        const auto* hoverPlate = plateUi->find("app.logo.plate");
        std::cout << "  W7 hover 中间态：plate=" << (hoverPlate != nullptr)
                  << " radius=" << (hoverPlate ? hoverPlate->radius : -1.0f)
                  << " a=" << (hoverPlate ? hoverPlate->color.a : -1.0f)
                  << " visible=" << visible << "\n";
        // 隐藏窗 TrackMouseEvent 立即回发 WM_NCMOUSELEAVE 打回 hover（光标无法驻留），
        // 淡变中态只在可见窗成立（DEVDESK_PROBE_VISIBLE=1）
        if (visible) {
            check(hoverPlate != nullptr && std::abs(hoverPlate->radius - 12.0f) < 0.01f &&
                      hoverPlate->color.a > 0.001f && hoverPlate->color.a <= 0.201f,
                  "W7 hover 淡变中间态：圆角 12、α∈(0, 0.20]");
        } else {
            std::cout << "  SKIP W7 hover 淡变中间态（隐藏窗光标无法驻留）\n";
        }
    }
    PostMessageW(hwnd, WM_NCMOUSELEAVE, 0, 0);
    pumpFrames(12);  // 120ms hover 淡出 + 余量
    probe::composeModuleFrame(runtime, window, "probe", 480.0f, 320.0f, composePlate);
    {
        const auto* leftPlate = plateUi->find("app.logo.plate");
        check(leftPlate != nullptr && leftPlate->color.a < 0.01f,
              "W7 NC 离开 → surface onHoverEnd → plate color.a 复位 0");
    }
    {
        probe::FrameCapture capture(window);
        check(capture.capturePng(runtime, shotDir + "/w7-logo-steady.png"),
              "W7 稳态截图落盘 w7-logo-steady.png");
    }

    // ---- W8：拖动契约 = 全窗 HTCAPTION（原生 SC_MOVE 拖动面，bug#595）----
    // NC 拖动由系统模态环承接（同 mac performWindowDrag），探针无法合成驱动；
    // 钉契约面：稳态全窗（含中心/角/边）NCHITTEST 恒 HTCAPTION——含角意为
    // resize 热区在 surface 模式下退场（71px 小窗上原占 45% 只会吃交互）。
    std::cout << "[W8] 拖动契约：全窗 NCHITTEST=HTCAPTION\n";
    {
        GetClientRect(hwnd, &rc);
        core::window::getWindowPos(window, wx, wy);
        const int pts[][2] = {{cw / 2, ch / 2}, {2, 2}, {cw - 3, ch - 3}, {cw / 2, 1}};
        bool allCaption = true;
        for (auto& p : pts) {
            const LRESULT ht = SendMessageW(
                hwnd, WM_NCHITTEST, 0, MAKELPARAM(wx + p[0], wy + p[1]));
            if (ht != HTCAPTION) {
                std::cout << "  hit(" << p[0] << "," << p[1] << ")=" << ht << "\n";
                allCaption = false;
            }
        }
        check(allCaption, "W8 全窗（含角/边）WM_NCHITTEST=HTCAPTION（原生拖动面）");
    }

    // ---- W9：单击收口 + NC 双击展开（bug#9：按下 SetCapture 期间，抬起走
    // 客户区 WM_LBUTTONUP 释放捕获；未捕获的第二击抬起才回 NC 消息）----
    std::cout << "[W9] 单击收口 / NC 双击展开\n";
    {
        GetClientRect(hwnd, &rc);
        core::window::getWindowPos(window, wx, wy);
        const LPARAM lp = MAKELPARAM(wx + (rc.right - rc.left) / 2,
                                     wy + (rc.bottom - rc.top) / 2);
        // 单击：NC 按下 → SetCapture；未超阈值抬起走 WM_LBUTTONUP 收口
        PostMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, lp);
        pumpFrames(2);
        const bool captured = GetCapture() == hwnd;
        const double armedScale = app::logo_collapse::pressScaleForTest();
        PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(rc.right / 2, rc.bottom / 2));
        pumpFrames(2);
        const double releaseScale = app::logo_collapse::pressScaleForTest();
        pumpFrames(12);
        const double settledScale = app::logo_collapse::pressScaleForTest();
        std::cout << "  W9 单击：按下后捕获=" << captured << " 抬后捕获="
                  << (GetCapture() == hwnd) << " logoSteady="
                  << app::logo_collapse::logoSteady() << " 按压尺度=" << armedScale
                  << " 抬后=" << releaseScale << " 终=" << settledScale << "\n";
        check(captured, "W9 单击按下 SetCapture 建立");
        check(GetCapture() == nullptr && app::logo_collapse::logoSteady(),
              "W9 单击抬起收口：释放捕获且仍 Logo 稳态（未误展开）");
        check(std::abs(armedScale - 0.96) < 1e-6, "W9 NC 按下 → onPress 按压尺度 0.96");
        check(releaseScale > 0.96 && releaseScale <= 1.0,
              "W9 NC 抬起 → onRelease 起 150ms ease-out 回弹");
        check(std::abs(settledScale - 1.0) < 1e-6, "W9 回弹 150ms 后尺度终值 1.0");
        // 双击隔离：单击遗留 lastCaptionDownTick，时限内同位按下会被拼成双击
        Sleep(static_cast<DWORD>(GetDoubleClickTime()) + 30);
        // 双击展开：第一击 down→WM_LBUTTONUP 释捕获；第二击 NC down 命中
        // withinTime+withinRect → onDoubleClick 直接展开（不 SetCapture）
        PostMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, lp);
        pumpFrames(2);
        PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(rc.right / 2, rc.bottom / 2));
        pumpFrames(2);
        PostMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, lp);
        pumpFrames(2);
        const bool secondCaptured = GetCapture() == hwnd;
        std::cout << "  W9 双击第二击 down 后捕获=" << secondCaptured
                  << "（true=走了普通按下分支，未命中双击）\n";
        PostMessageW(hwnd, WM_NCLBUTTONUP, 0, lp);  // 第二击无捕获，抬起回 NC 消息
        pumpFrames(40);  // 展开 240ms + 余量
    }
    {
        GetClientRect(hwnd, &rc);
        const int ew = rc.right - rc.left, eh = rc.bottom - rc.top;
        std::cout << "  logoSteady=" << app::logo_collapse::logoSteady()
                  << " client=" << ew << "x" << eh << " 期望≈480x320\n";
        check(!app::logo_collapse::logoSteady() && std::abs(ew - 480) <= 8 &&
                  std::abs(eh - 320) <= 8,
              "W9 NC 双击展开（窗宽回 480）");
        // bug#10：展开后标题栏行必须恢复（标题条 HTCAPTION / 正文 HTCLIENT），
        // 不能残留在 logo 整窗面（全窗 HTCAPTION + surface 拖动）——否则恢复后
        // 首次拖动落错路径，窗口矩形/标题栏行丢失
        core::window::getWindowPos(window, wx, wy);
        const LRESULT hitTop =
            SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(wx + 100, wy + 20));
        const LRESULT hitBody =
            SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(wx + 100, wy + 150));
        check(hitTop == HTCAPTION, "W9 展开后标题条命中=HTCAPTION（标题栏拖动路径恢复）");
        check(hitBody == HTCLIENT, "W9 展开后正文命中=HTCLIENT（整窗面已退场）");
        probe::composeModuleFrame(runtime, window, "probe", 480.0f, 320.0f, composePlate);
        probe::FrameCapture capture(window);
        check(capture.capturePng(runtime, shotDir + "/w9-after-expand.png"),
              "W9 展开后截图落盘 w9-after-expand.png");
    }

    // ---- W10：右击菜单坐标（handler 由宿主注入，参数=物理屏幕坐标）----
    std::cout << "[W10] logo 稳态右击菜单坐标\n";
    app::logo_collapse::onBrandPress(60.0, 124.0);
    app::logo_collapse::onBrandPress(60.0, 124.0);
    pumpFrames(40);
    check(app::logo_collapse::logoSteady(), "W10 再次坍缩到 logo 稳态");
    int ctxCalls = 0, ctxX = 0, ctxY = 0;
    app::logo_collapse::setContextMenuHandler([&](int x, int y) {
        ++ctxCalls;
        ctxX = x;
        ctxY = y;
        return true;
    });
    probe::composeModuleFrame(runtime, window, "probe", 480.0f, 320.0f, composePlate);
    {
        GetClientRect(hwnd, &rc);
        core::window::getWindowPos(window, wx, wy);
        // 发送点=窗心偏 (6,8)，断言回调逐字回传（屏幕物理像素直通，无换算）
        const int sx = wx + cw / 2 + 6, sy = wy + ch / 2 + 8;
        PostMessageW(hwnd, WM_NCRBUTTONUP, 0, MAKELPARAM(sx, sy));
        pumpFrames(4);
        std::cout << "  handler 调用=" << ctxCalls << " 坐标=(" << ctxX << "," << ctxY
                  << ") 期望=(" << sx << "," << sy << ")\n";
        check(ctxCalls == 1 && ctxX == sx && ctxY == sy,
              "W10 NC 右键 → onContextMenu 逐字回传屏幕坐标");
    }

    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_prevProc));
    core::window::destroyWindow(window);
    probe::terminateWindowBackend();
    std::cout << "\nlogo_collapse_win_probe: " << (g_passed ? "PASS" : "FAIL") << "\n";
    return g_passed ? 0 : 1;
}
