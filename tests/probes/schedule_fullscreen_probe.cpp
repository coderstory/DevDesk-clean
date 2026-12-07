// schedule_fullscreen_probe.cpp — bug555「全屏提醒」真窗口探针
//
// 无头单测断言开窗配置字段与 compose 文本色，但「真窗口铺满主屏工作区、
// Esc 能关、重开后点击能关、浅/深主题下文字可见」必须真窗取证。本探针经
// 生产代码路径驱动：registerBuiltinChannels → deliver 全屏渠道 →
// flushAllToMainThread → app::openWindow 请求 → 按请求字段建真窗口 →
// 用请求自带的 compose 渲染。
//
// 断言（默认跑，零截图开销）：
//   A 开窗配置：先量一次主屏工作区，用产品纯函数 fullscreenWindowConfig 以
//     实测值算出期望配置（工作区有效 = 铺满；无效 = 兜底 1280×800）；再走生产
//     链开真窗，断言实际开窗请求与真窗口几何 = 这份期望；decorated/resizable=
//     false、alwaysOnTop=true、focusOnShow=true。
//   B Esc：请求的 onKeyEvent 收 Esc 按下 → 窗口进入关闭态。
//   C 点击：重开（新渠道实例，绕冷却）→ 渲染后根节点 onClick → 窗口进入关闭态。
//
// 运行：schedule_fullscreen_probe [--shot-light <png>] [--shot-dark <png>]
//       带截图开关时先跑断言，再分别在浅色/深色主题下渲染并落图。
#include "probes/probe_harness.h"

#include <eui/detail/dsl_app_impl.h>  // app:: 层自给（openWindow / consumeWindowRequests）
#include <eui/dsl_base.h>
#include <eui/types.h>

#include "module_schedule/channel_registry.h"

#include "core/theme.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_schedule_fullscreen_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

// bug555：产品的开窗配置纯函数（定义在 fullscreen_channel.cpp，无头文件，
// 探针侧按需声明）。探针用它把实测工作区换算成期望配置——产品口径的唯一来源。
namespace module::schedule {
app::DslWindowConfig fullscreenWindowConfig(int workX, int workY, int workW, int workH,
                                            const eui::Color& background);
}

namespace {

using module::schedule::ChannelRegistry;
using module::schedule::Delivery;

bool fail(const std::string& what) {
    std::cerr << "schedule_fullscreen_probe: FAIL — " << what << "\n";
    return false;
}

bool check(bool ok, const std::string& what) { return ok ? true : fail(what); }

// 一次完整生产链：新渠道实例（独立冷却状态）→ 投递 → flush → 取开窗请求 →
// 按请求字段建真窗口 → 通知 onWindowCreated。返回窗口句柄与请求。
struct OpenedWindow {
    core::window::Handle handle = nullptr;
    app::DslWindowRequest request;
    std::unique_ptr<ChannelRegistry> registry;
};

OpenedWindow openFullscreenWindow(const std::string& title,
                                  const std::string& body = "提醒正文") {
    OpenedWindow out;
    out.registry = std::make_unique<ChannelRegistry>();
    // 只装 fullscreen 渠道（生产工厂 = respectGlobalGate=true + 真窗口接线）。
    (void)out.registry->registerChannel(
        module::schedule::makeBuiltinChannel(module::schedule::kChannelFullscreen));
    module::schedule::setFullscreenPopupEnabled(true);

    Delivery d;
    d.title = title;
    d.body = body;
    d.dedupeKey = "probe:" + title;
    (void)out.registry->deliver({module::schedule::kChannelFullscreen}, d);
    out.registry->flushAllToMainThread();
    module::schedule::setFullscreenPopupEnabled(false);

    std::vector<app::DslWindowRequest> requests = app::consumeWindowRequests();
    if (requests.empty()) return out;
    out.request = std::move(requests.front());

    core::window::WindowCreateRequest wr;
    wr.title = out.request.title.c_str();
    wr.width = out.request.width;
    wr.height = out.request.height;
    wr.x = out.request.x;
    wr.y = out.request.y;
    wr.positionSet = out.request.positionSet;
    wr.decorated = out.request.decorated;
    wr.resizable = out.request.resizable;
    wr.alwaysOnTop = out.request.alwaysOnTop;
    wr.focusOnShow = out.request.focusOnShow;
    wr.visible = probe::probeWindowVisible();
    wr.renderApi = probe::configuredRenderApi();
    out.handle = core::window::createWindow(wr);
    if (out.handle != nullptr && out.request.onWindowCreated) {
        out.request.onWindowCreated(out.handle);
    }
    return out;
}

bool nearRect(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
    return std::abs(ax - bx) <= 2 && std::abs(ay - by) <= 2 &&
           std::abs(aw - bw) <= 2 && std::abs(ah - bh) <= 2;
}

// A 段：开窗配置与真窗口几何。期望配置由产品纯函数以 main 实测的工作区算出，
// 探针只断言「生产链开出的窗 = product 期望」。工作区必须预先量取再传入：
// 显示器休眠时 GLFW monitor 列表为空，现场再取会与开窗时取值漂移。
bool assertMatchesConfig(const OpenedWindow& opened, const app::DslWindowConfig& expected,
                         const std::string& which) {
    const app::DslWindowRequest& r = opened.request;
    if (!check(r.positionSet == expected.windowPositionSetValue &&
                   nearRect(r.x, r.y, r.width, r.height, expected.windowXValue,
                            expected.windowYValue, expected.windowWidthValue,
                            expected.windowHeightValue),
               "A(" + which + "): 请求位置/尺寸应等于产品期望配置")) {
        return false;
    }
    if (!check(r.decorated == expected.decoratedValue &&
                   r.resizable == expected.resizableValue &&
                   r.alwaysOnTop == expected.alwaysOnTopValue &&
                   r.focusOnShow == expected.focusOnShowValue,
               "A: 请求应为无边框/不可缩放/置顶/显示时聚焦")) {
        return false;
    }
    int gx = 0, gy = 0, gw = 0, gh = 0;
    glfwGetWindowPos(static_cast<GLFWwindow*>(opened.handle), &gx, &gy);
    glfwGetWindowSize(static_cast<GLFWwindow*>(opened.handle), &gw, &gh);
    return check(nearRect(gx, gy, gw, gh, expected.windowXValue, expected.windowYValue,
                          expected.windowWidthValue, expected.windowHeightValue),
                 "A(" + which + "): 真窗口实际几何应等于产品期望配置");
}

// B 段：Esc 按下 → 窗口关闭态。
bool assertEscCloses(const OpenedWindow& opened) {
    if (!check(opened.request.onKeyEvent != nullptr, "B: 开窗请求应带 onKeyEvent")) {
        return false;
    }
    eui::KeyEvent esc;
    esc.key = eui::InputKey::Escape;
    esc.action = eui::KeyAction::Press;
    opened.request.onKeyEvent(esc);
    return check(glfwWindowShouldClose(static_cast<GLFWwindow*>(opened.handle)) == GLFW_TRUE,
                 "B: Esc 按下后窗口应进入关闭态");
}

// C 段：渲染一帧后点根节点 → 窗口关闭态。
bool assertClickCloses(OpenedWindow& opened, core::dsl::Runtime& runtime) {
    if (!check(opened.request.compose != nullptr, "C: 开窗请求应带 compose")) {
        return false;
    }
    const auto [w, h] = probe::windowLogicalSize(opened.handle);
    eui::Ui* ui = nullptr;
    probe::composeModuleFrame(runtime, opened.handle, opened.request.pageId, w, h,
                              [&](eui::Ui& u, const eui::Screen& screen) {
                                  ui = &u;
                                  opened.request.compose(u, screen);
                              });
    if (!check(ui != nullptr, "C: compose 未拿到 Ui")) return false;
    const core::dsl::Element* root = ui->find("reminder.root");
    if (!check(root != nullptr && root->onClick != nullptr,
               "C: 根节点应带 onClick（点击任意位置关闭）")) {
        return false;
    }
    root->onClick();
    return check(glfwWindowShouldClose(static_cast<GLFWwindow*>(opened.handle)) == GLFW_TRUE,
                 "C: 点击根节点后窗口应进入关闭态");
}

// D 段：真字体下排版几何——正文 frame 底边不越过提示行 frame 顶边，且正文
// 宽取到显式限宽（bug555 排版回归；无头单测字体不可用时退化，只有真字体能实证）。
bool assertNoOverlap(OpenedWindow& opened, core::dsl::Runtime& runtime,
                     const std::string& label) {
    if (!check(opened.request.compose != nullptr, label + ": 开窗请求应带 compose")) {
        return false;
    }
    const auto [w, h] = probe::windowLogicalSize(opened.handle);
    eui::Ui* ui = nullptr;
    probe::composeModuleFrame(runtime, opened.handle, opened.request.pageId, w, h,
                              [&](eui::Ui& u, const eui::Screen& screen) {
                                  ui = &u;
                                  opened.request.compose(u, screen);
                              });
    if (!check(ui != nullptr, label + ": compose 未拿到 Ui")) return false;
    const core::dsl::Element* body = ui->find("reminder.item.0.body");
    const core::dsl::Element* hint = ui->find("reminder.hint");
    if (!check(body != nullptr && hint != nullptr, label + ": 正文/提示行节点缺失")) {
        return false;
    }
    if (!check(body->width.value > 200.0f,
               label + ": 正文显式宽应取到限宽（不被收缩回固有宽）")) {
        return false;
    }
    return check(body->frame.y + body->frame.height <= hint->frame.y + 0.5f,
                 label + ": 正文底边不得越过提示行顶边（折行重叠回归）");
}

// 截图：指定主题下经生产 compose 渲染整窗并落 PNG。
bool shoot(const std::string& path, bool dark) {
    if (dark) {
        core::theme::setDark();
    } else {
        core::theme::setLight();
    }
    OpenedWindow opened = openFullscreenWindow(dark ? "深色主题提醒" : "浅色主题提醒");
    if (!check(opened.handle != nullptr, "截图: 全屏窗未开出")) return false;

    core::dsl::Runtime runtime;
    if (!check(runtime.initialize(opened.handle), "截图: runtime 初始化失败")) {
        core::window::destroyWindow(opened.handle);
        return false;
    }
    const auto [w, h] = probe::windowLogicalSize(opened.handle);
    for (int i = 0; i < 4; ++i) {
        probe::composeModuleFrame(runtime, opened.handle, opened.request.pageId, w, h,
                                  [&](eui::Ui& u, const eui::Screen& screen) {
                                      opened.request.compose(u, screen);
                                  });
    }
    bool captured = false;
    {
        probe::FrameCapture capture(opened.handle);
        if (check(capture.ok(), "截图: FrameCapture 初始化失败")) {
            std::vector<unsigned char> rgba;
            int width = 0;
            int height = 0;
            // 17 遍 = 跳过 retained layer 稳定帧门槛（口径同 bug142 探针）。
            captured = capture.readFrame(runtime, rgba, width, height, 17) &&
                       probe::writeRgbaToPng(path, rgba.data(), width, height);
        }
    }
    runtime.shutdown(false);
    core::releaseInputQueue(opened.handle);  // runtime.initialize 装的输入桥先拆
    if (opened.request.onWindowDestroyed) {
        opened.request.onWindowDestroyed(opened.handle);
    }
    core::window::destroyWindow(opened.handle);
    return captured;
}

}  // namespace

int main(int argc, char* argv[]) {
    std::string shotLight;
    std::string shotDark;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--shot-light" && i + 1 < argc) {
            shotLight = argv[++i];
        } else if (arg == "--shot-dark" && i + 1 < argc) {
            shotDark = argv[++i];
        }
    }

    if (!probe::initializeWindowBackend()) return 1;

    // 先量一次主屏工作区（有效或无效都继续）：产品纯函数以实测值给出期望
    // 配置——有效 = 铺满工作区，无效（显示器休眠 / 无 GUI 会话）= 兜底 1280x800。
    // 两条都是产品真实行为，都必须断言；只有窗口系统根本起不来才跳过（上一格）。
    int wX = 0, wY = 0, wW = 0, wH = 0;
    core::window::getPrimaryMonitorWorkArea(wX, wY, wW, wH);
    const bool workAreaValid = wW > 0 && wH > 0;
    const std::string which =
        workAreaValid ? "工作区铺满" : "兜底尺寸（显示器休眠）";
    const app::DslWindowConfig expected = module::schedule::fullscreenWindowConfig(
        wX, wY, wW, wH, core::theme::current().colors.background);

    bool passed = true;

    // A + B：开一次真窗，先验几何再验 Esc。
    core::theme::setLight();
    OpenedWindow first = openFullscreenWindow("测试提醒");
    if (!first.handle) {
        fail("真窗口未创建（金丝雀已过 → 代码/配置问题）");
        probe::terminateWindowBackend();
        return 2;
    }
    if (!assertMatchesConfig(first, expected, which)) passed = false;
    if (!assertEscCloses(first)) passed = false;
    if (first.request.onWindowDestroyed) first.request.onWindowDestroyed(first.handle);
    core::window::destroyWindow(first.handle);

    // C：重开（新渠道实例＝冷却已过语义）后点击关闭。
    OpenedWindow second = openFullscreenWindow("重开提醒");
    if (!second.handle) {
        passed = fail("重开窗口未创建") && passed;
    } else {
        core::dsl::Runtime runtime;
        if (!check(runtime.initialize(second.handle), "重开 runtime 初始化失败")) {
            passed = false;
        } else {
            if (!assertClickCloses(second, runtime)) passed = false;
            runtime.shutdown(false);
            core::releaseInputQueue(second.handle);
        }
        if (second.request.onWindowDestroyed) {
            second.request.onWindowDestroyed(second.handle);
        }
        core::window::destroyWindow(second.handle);
    }

    // D：排版几何（真字体）——短正文与长正文（必折多行）各验一次正文不压
    // 提示行、正文宽取到显式限宽（bug555 回归；断言恒跑，零截图开销）。
    {
        OpenedWindow geom = openFullscreenWindow(
            "排版短正文", "提醒正文");
        if (!geom.handle) {
            passed = fail("D: 短正文窗未创建") && passed;
        } else {
            core::dsl::Runtime runtime;
            if (!check(runtime.initialize(geom.handle), "D: runtime 初始化失败")) {
                passed = false;
            } else {
                if (!assertNoOverlap(geom, runtime, "D/短正文")) passed = false;
                runtime.shutdown(false);
                core::releaseInputQueue(geom.handle);
            }
            if (geom.request.onWindowDestroyed) {
                geom.request.onWindowDestroyed(geom.handle);
            }
            core::window::destroyWindow(geom.handle);
        }
        OpenedWindow longGeom = openFullscreenWindow(
            "排版长正文",
            "这是一条很长的提醒正文，用来验证正文在多行折行之后依然不会和下方的"
            "提示行发生重叠，也不会因为限宽之外的内容把排版撑出窗口边界。"
            "再补一段同义内容：这是一条很长的提醒正文，用来验证正文在多行折行之后"
            "依然不会和下方的提示行发生重叠。");
        if (!longGeom.handle) {
            passed = fail("D: 长正文窗未创建") && passed;
        } else {
            core::dsl::Runtime runtime;
            if (!check(runtime.initialize(longGeom.handle), "D: runtime 初始化失败")) {
                passed = false;
            } else {
                if (!assertNoOverlap(longGeom, runtime, "D/长正文")) passed = false;
                runtime.shutdown(false);
                core::releaseInputQueue(longGeom.handle);
            }
            if (longGeom.request.onWindowDestroyed) {
                longGeom.request.onWindowDestroyed(longGeom.handle);
            }
            core::window::destroyWindow(longGeom.handle);
        }
    }

    // 截图：浅色 + 深色各一张（只有给路径才落图）。
    if (!shotLight.empty() && !shoot(shotLight, /*dark=*/false)) passed = false;
    if (!shotDark.empty() && !shoot(shotDark, /*dark=*/true)) passed = false;
    core::theme::setLight();  // 尾档复位

    probe::terminateWindowBackend();
    if (!passed) {
        std::cerr << "schedule_fullscreen_probe: FAIL\n";
        return 1;
    }
    std::cout << "schedule_fullscreen_probe: PASS（" << which
              << "；无边框/置顶；Esc 关窗；点击关窗）\n";
    return 0;
}
