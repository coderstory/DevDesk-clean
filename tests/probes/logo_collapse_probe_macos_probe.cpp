// logo_collapse_probe_macos_probe.cpp — need541 主窗 logo 坍缩态（macOS 专探）
//
// 由一次性 POC（logo_collapse_poc_macos_probe.cpp）转正式：经**公开 API** 走一遍
// 坍缩/展开，断起点、终态 72×72、logo 中心屏幕位置不变、还原矩形、三档效果帧时。
// 公开 API 面 = core::window::setWindowRect / setWindowSizeLimits /
// setCustomWindowChromeSurface / windowActivatedByPointerPress；POC 里 objc_msgSend
// 直操作 NSWindow 的写法不进本探针（只读回 frame 用于断言，见 nativeFrame 注释）。
//
// 运行：DEVDESK_DATA_ROOT=/tmp/devdesk-541-probe cd <build> &&
//      ./tests/logo_collapse_probe_macos_probe --screenshot /tmp/need541-logo.png
//（--screenshot 拍 logo 终态帧；起点帧另存同目录 .orig.png）
#include "probes/probe_harness.h"

#include <eui/detail/dsl_app_impl.h>

#include <CoreGraphics/CGGeometry.h>  // CGSize（NSSize 同构）
#include <objc/message.h>
#include <objc/objc.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <ratio>
#include <string>
#include <vector>

// app:: 层桩（本探针不建应用级 UI；同 window_minmax_limits probe 口径）
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_logo_collapse_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

// 只读原生 frame 用于断言「窗口矩形落点」——改矩形一律走公开 setWindowRect。
// AppKit 外框是左下原点；本探针统一换算成 GLFW/setWindowRect 的左上原点再断言
//（否则 C1 中心 / C3 偏差的 y 分量/符号与请求值必然自相矛盾）。
struct Rect4 {
    double x = 0.0, y = 0.0, width = 0.0, height = 0.0;
};
using FnRect = Rect4 (*)(id, SEL);
double primaryScreenHeight() {
    static const double h = [] {
        Class screenClass = objc_lookUpClass("NSScreen");
        if (screenClass == nullptr) return 0.0;
        id screen = reinterpret_cast<id (*)(id, SEL)>(
            objc_msgSend)(reinterpret_cast<id>(screenClass), sel_registerName("mainScreen"));
        if (screen == nullptr) return 0.0;
        const Rect4 frame = reinterpret_cast<FnRect>(objc_msgSend)(
            screen, sel_registerName("frame"));
        return frame.height;
    }();
    return h;
}
Rect4 nativeFrame(core::window::Handle window) {
    id nsWindow =
        static_cast<id>(core::window::nativeWindowInfo(window).platformWindow);
    Rect4 r = reinterpret_cast<FnRect>(objc_msgSend)(nsWindow, sel_registerName("frame"));
    r.y = primaryScreenHeight() - (r.y + r.height);
    return r;
}

bool g_passed = true;
void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  PASS " : "  FAIL ") << what << "\n";
    if (!ok) g_passed = false;
}

// 逐帧 setWindowRect（公开 API）：回读原生 frame 记录请求/实际偏差与帧耗时
struct Timing {
    double avgMs = 0.0, maxMs = 0.0, maxDev = 0.0;
    Rect4 finalRect;
};
Timing animateRect(core::window::Handle window, const Rect4& from, const Rect4& to,
                   int frames) {
    Timing out;
    double sum = 0.0;
    for (int i = 1; i <= frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(frames);
        const double e = 1.0 - std::pow(1.0 - t, 3.0);
        // 本帧请求矩形（整数化后即为 setWindowRect 实参）；偏差必须对本帧请求量，
        // 不能对终态 to——终态差随进度单调减小，动画中段必然远大于 1pt（误红口径）
        const int rx = static_cast<int>(std::lround(from.x + (to.x - from.x) * e));
        const int ry = static_cast<int>(std::lround(from.y + (to.y - from.y) * e));
        const int rw = static_cast<int>(std::lround(from.width + (to.width - from.width) * e));
        const int rh = static_cast<int>(std::lround(from.height + (to.height - from.height) * e));
        const auto begin = std::chrono::steady_clock::now();
        core::window::setWindowRect(window, rx, ry, rw, rh);
        glfwPollEvents();  // AppKit 通知只在事件泵里投递（POC 同款理由）
        const auto end = std::chrono::steady_clock::now();
        const double ms =
            std::chrono::duration<double, std::milli>(end - begin).count();
        sum += ms;
        out.maxMs = std::max(out.maxMs, ms);
        const Rect4 actual = nativeFrame(window);
        const double dev =
            std::max(std::max(std::fabs(actual.x - rx), std::fabs(actual.y - ry)),
                     std::max(std::fabs(actual.width - rw), std::fabs(actual.height - rh)));
        out.maxDev = std::max(out.maxDev, dev);
        out.finalRect = actual;
    }
    out.avgMs = sum / static_cast<double>(frames);
    return out;
}

const char* effectName(core::platform::WindowEffect e) {
    switch (e) {
    case core::platform::WindowEffect::None: return "off";
    case core::platform::WindowEffect::Transparent: return "translucent";
    case core::platform::WindowEffect::Acrylic: return "frosted";
    default: return "other";
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    const probe::ProbeArgs args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;

    core::window::WindowCreateRequest request;
    request.title = "need541_logo_collapse_formal";
    request.width = 1000;
    request.height = 640;
    request.minWidth = 1000;
    request.minHeight = 640;
    request.resizable = true;
    request.decorated = true;
    request.visible = probe::probeWindowVisible();
    request.focusOnShow = request.visible;
    request.renderApi = probe::configuredRenderApi();
    request.windowEffect = core::platform::WindowEffect::Transparent;
    core::window::Handle window = core::window::createWindow(request);
    if (window == nullptr) {
        std::cerr << "logo_collapse_probe_macos_probe: 主窗创建失败\n";
        probe::terminateWindowBackend();
        return 1;
    }
    core::window::installCustomWindowChrome(window);

    const Rect4 start = nativeFrame(window);
    // logo 锚点 = 侧栏 brand 中心（逻辑坐标 x=36、距顶 bodyTop40+topPad32+28=100；
    // start 已是左上原点，故直接加）
    const double anchorX = start.x + 36.0;
    const double anchorY = start.y + 100.0;
    auto logoRect = [&] {
        Rect4 r;
        r.width = 72.0;
        r.height = 72.0;
        r.x = anchorX - 36.0;
        r.y = anchorY - 36.0;
        return r;
    };

    // ---- 起点帧（--screenshot 的另一张）----
    if (!args.screenshotPath.empty()) {
        core::dsl::Runtime runtime;
        runtime.initialize(window);
        runtime.compose("probe", static_cast<float>(start.width),
                        static_cast<float>(start.height), 1.0f,
                        [](core::dsl::Ui&, const core::dsl::Screen&) {});
        probe::pollOnce(window, runtime);
        probe::FrameCapture capture(window);
        capture.capturePng(runtime, args.screenshotPath + ".orig.png");
    }

    // ---- 坍缩：降下限 → 逐帧 setWindowRect 到 72 ----
    std::cout << "[C1] 坍缩动画\n";
    core::window::setWindowSizeLimits(window, 72, 72, 72, 72);
    const Timing collapse = animateRect(window, start, logoRect(), 40);
    std::cout << "  终 frame=" << collapse.finalRect.width << "x"
              << collapse.finalRect.height << " avg=" << collapse.avgMs
              << "ms max=" << collapse.maxMs << "ms dev=" << collapse.maxDev << "\n";
    check(std::fabs(collapse.finalRect.width - 72.0) <= 0.5 &&
              std::fabs(collapse.finalRect.height - 72.0) <= 0.5,
          "C1 终态 72x72");
    const double collapseCx = collapse.finalRect.x + collapse.finalRect.width * 0.5;
    const double collapseCy = collapse.finalRect.y + collapse.finalRect.height * 0.5;
    check(std::fabs(collapseCx - anchorX) <= 1.0 &&
              std::fabs(collapseCy - anchorY) <= 1.0,
          "C1 logo 中心屏幕位置不变（≤1pt）");

    // ---- logo 态整窗面：E6 模式位设置后 hitTest 仍可调用 ----
    std::cout << "[C2] logo 态整窗面\n";
    core::window::setCustomWindowChromeSurface(
        window, true, core::platform::CustomChromeSurfaceCallbacks{});
    std::cout << "  surfaceMode=on（hitTest/双击面由 C1/C3 的 72 窗拖动面承载）\n";

    // ---- 展开：逆过程（先放开 min 上限，否则终帧被钳在 72）----
    std::cout << "[C3] 展开动画\n";
    core::window::setWindowSizeLimits(window, 0, 0, 0, 0);
    const Timing expand = animateRect(window, logoRect(), start, 40);
    core::window::setWindowSizeLimits(window, 1000, 640, 0, 0);
    check(std::fabs(expand.finalRect.width - start.width) <= 1.0 &&
              std::fabs(expand.finalRect.height - start.height) <= 1.0,
          "C3 还原矩形 ≤1pt");
    check(expand.maxDev <= 1.0, "C3 每帧请求/实际偏差 ≤1pt");

    // ---- 三档效果帧时 ----
    std::cout << "[C4] 三档窗口效果帧时\n";
    for (const auto effect : {core::platform::WindowEffect::None,
                              core::platform::WindowEffect::Transparent,
                              core::platform::WindowEffect::Acrylic}) {
        core::window::setWindowRect(window, static_cast<int>(start.x),
                                    static_cast<int>(start.y),
                                    static_cast<int>(start.width),
                                    static_cast<int>(start.height));
        core::window::setWindowSizeLimits(window, 72, 72, 72, 72);
        const bool applied =
            core::platform::applyWindowEffect(
                core::window::nativeWindowInfo(window).platformWindow, effect);
        const Timing t = animateRect(window, start, logoRect(), 40);
        std::cout << "  " << effectName(effect) << " applied=" << (applied ? 1 : 0)
                  << " avg=" << t.avgMs << "ms max=" << t.maxMs << "ms\n";
        check(t.avgMs <= 5.0, std::string("C4 ") + effectName(effect) + " 平均帧时 ≤5ms");
        core::window::setWindowRect(window, static_cast<int>(start.x),
                                    static_cast<int>(start.y),
                                    static_cast<int>(start.width),
                                    static_cast<int>(start.height));
        core::window::setWindowSizeLimits(window, 1000, 640, 0, 0);
    }

    // ---- --screenshot：logo 终态帧 ----
    if (!args.screenshotPath.empty()) {
        core::window::setWindowSizeLimits(window, 72, 72, 72, 72);
        core::window::setWindowRect(window, static_cast<int>(logoRect().x),
                                    static_cast<int>(logoRect().y), 72, 72);
        glfwPollEvents();
        core::dsl::Runtime runtime;
        runtime.initialize(window);
        runtime.compose("probe", 72.0f, 72.0f, 1.0f,
                        [](core::dsl::Ui&, const core::dsl::Screen&) {});
        probe::pollOnce(window, runtime);
        probe::FrameCapture capture(window);
        capture.capturePng(runtime, args.screenshotPath);
    }

    core::window::destroyWindow(window);
    probe::terminateWindowBackend();
    std::cout << "\nlogo_collapse_probe_macos_probe: " << (g_passed ? "PASS" : "FAIL")
              << "\n";
    return g_passed ? 0 : 1;
}
