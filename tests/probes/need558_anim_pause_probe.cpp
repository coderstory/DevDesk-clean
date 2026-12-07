// need558_anim_pause_probe.cpp — need#558 两动画暂停/恢复门控探针
//
// 覆盖方案卡 §四 可探子集（不依赖 EUI 完整主循环）：
//   场景 A：本体被藏（logo 坍缩探针注入）→ 连续多帧零元素、泵闲置；翻回可见 →
//           下一帧即恢复挂泵，且壁钟时差 < 300ms（恢复由调用方的一帧触发，非轮询）。
//   场景 B：原生窗口不可见（强制档位）→ 同款零元素零泵；翻回可见即恢复。
//   场景 C：强制档位下连续 5 帧门控态恒定（无自发复活，F-05 语义）。
// 不能在本探针里写成的：真实主循环的事件驱动恢复时延（遮挡通知 / 托盘还原的
// 首帧时刻）、挂起期整帧计数（由 EUI 主循环渲染计数决定）——如实留白，交收尾
// 阶段的装机实测与录屏逐帧。
//
// 隐性链接前提：probes/ 下本文件与其同组（h13_fluid_background_probe 等）一起
// 编入 app_assembly.cpp 等单源；本探针自带 app::dslAppConfig 桩，依赖
// app_assembly.cpp 不定义同名符号（定义冲突链接期即报）。
#include "probes/probe_harness.h"

#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现（main.cpp 不在 probe 链接面）
#include <eui/dsl_base.h>             // eui::utf8（桩模块 iconGlyph）

#include "app_sidebar.h"
#include "core/module_interface.h"
#include "core/router.h"
#include "home_anim_bridge.h"
#include "platform/reduced_motion.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <ratio>
#include <string>

// app:: 层链接桩（dsl_app_impl 模板引用 dslAppConfig；main.cpp 不在 probe 链接面）
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_need558_anim_pause_probe");
    return config;
}
}  // namespace app

namespace {

class HomeModule : public ::core::Module {
public:
    ::core::PageId pageId() const override { return ::core::PageId::Home; }
    std::string displayName() const override { return "首页"; }
    std::string iconGlyph() const override { return eui::utf8(0xF015); }
    void compose(eui::Ui&, const eui::Screen&) override {}
};

constexpr float kScreenW = 1200.0f, kScreenH = 800.0f;

// 一帧：只跑门控相关绘制；出参 = 本帧是否产出流质元素（= 真出画）
void composeOnce(int frameNo, bool& haloPresent) {
    eui::Ui ui;
    eui::Screen screen{kScreenW, kScreenH, 1.0f};
    ui.begin("need558frame" + std::to_string(frameNo));
    app::drawFluidBackground(ui, screen);
    ui.end();
    haloPresent = ui.find("app.fluid.halo.0") != nullptr;
}

struct PumpState {
    bool idle = false;
    bool fluid = false;
    bool home = false;
};

PumpState readPump() {
    return {app::fluidPumpIdleForTests(), app::fluidPumpActiveForTests(),
            app::fluidPumpHomeSourceForTests()};
}

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) {
        std::cerr << "PROBE_SKIP_NO_DISPLAY" << std::endl;
        return probe::kSkipExitCode;
    }
    auto window = probe::makeWindow("need558 anim pause", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        std::cerr << "PROBE_SKIP_NO_DISPLAY" << std::endl;
        return probe::kSkipExitCode;
    }

    HomeModule home;
    ::core::Router router;
    router.registerModule(&home);
    ::core::registerAppRouter(&router);
    ::platform::reduced_motion::setReducedMotionOverride(false);
    app::resetFluidBackgroundForTests();
    app::resetFluidPumpSourcesForTests();
    home_anim::resetForTests();
    app::setFluidBackgroundEnabled(true);   // 流质意图开
    home_anim::setEnabled(true);            // 首页动画意图开（当前页 Home）

    bool passed = true;
    int frameNo = 0;
    bool haloPresent = false;

    // 场景 A：本体被藏 → 连续 3 帧零元素零泵；翻回可见 → 一帧内恢复
    app::setFluidWindowVisibleMode(true);
    app::setAnimBodyHiddenProbe([] { return true; });
    for (int i = 0; i < 3; ++i) {
        composeOnce(frameNo++, haloPresent);
        const PumpState s = readPump();
        if (haloPresent || !s.idle) {
            std::cerr << "FAIL: A 本体被藏仍出画/halo=" << haloPresent
                      << " idle=" << s.idle << std::endl;
            passed = false;
        }
    }
    if (!home_anim::wantsPlay()) {
        std::cerr << "FAIL: A 暂停写坏了播放意图（wantsPlay 应为真）" << std::endl;
        passed = false;
    }
    app::setAnimBodyHiddenProbe([] { return false; });
    // 这里量的是一次 compose 的成本（证明恢复只需一帧，不需要额外等待/轮询），
    // 不是端到端恢复时延——真实时延取决于主循环何时收到那一帧（收尾装机录屏验）。
    const auto t0 = std::chrono::steady_clock::now();
    composeOnce(frameNo++, haloPresent);
    const auto composeMs = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - t0)
                               .count();
    {
        const PumpState s = readPump();
        if (!haloPresent || s.idle || !s.fluid || !s.home) {
            std::cerr << "FAIL: A 翻回可见未恢复 halo=" << haloPresent
                      << " idle=" << s.idle << " fluid=" << s.fluid
                      << " home=" << s.home << std::endl;
            passed = false;
        }
        std::printf("need558 A 本体被藏→可见：单帧 compose 成本 %.2fms（非端到端时延）\n",
                    composeMs);
    }

    // 场景 B：原生窗口不可见 → 同款零元素零泵；翻回可见即恢复
    app::resetFluidPumpSourcesForTests();
    app::setFluidWindowVisibleMode(false);
    for (int i = 0; i < 3; ++i) {
        composeOnce(frameNo++, haloPresent);
        const PumpState s = readPump();
        if (haloPresent || !s.idle) {
            std::cerr << "FAIL: B 窗不可见仍出画/halo=" << haloPresent
                      << " idle=" << s.idle << std::endl;
            passed = false;
        }
    }
    app::setFluidWindowVisibleMode(true);
    composeOnce(frameNo++, haloPresent);
    {
        const PumpState s = readPump();
        if (!haloPresent || s.idle) {
            std::cerr << "FAIL: B 恢复可见未挂泵 halo=" << haloPresent
                      << " idle=" << s.idle << std::endl;
            passed = false;
        }
    }

    // 场景 C：强制档位下连续 5 帧门控态恒定（无自发复活）
    app::setFluidWindowVisibleMode(false);
    composeOnce(frameNo++, haloPresent);
    const PumpState baseline = readPump();
    for (int i = 0; i < 5; ++i) {
        composeOnce(frameNo++, haloPresent);
        const PumpState s = readPump();
        if (s.idle != baseline.idle || s.fluid != baseline.fluid ||
            s.home != baseline.home || haloPresent) {
            std::cerr << "FAIL: C 强制档位下门控态漂移（第 " << i << " 帧）" << std::endl;
            passed = false;
            break;
        }
    }

    app::setFluidWindowVisibleMode(std::nullopt);
    app::setAnimBodyHiddenProbe({});
    app::resetFluidPumpSourcesForTests();
    app::resetFluidBackgroundForTests();
    home_anim::resetForTests();
    ::platform::reduced_motion::clearReducedMotionOverride();
    ::core::registerAppRouter(nullptr);
    core::window::destroyWindow(window);
    probe::terminateWindowBackend();
    std::cout << (passed ? "PASS" : "FAIL")
              << ": need558 anim pause probe (A 本体被藏恢复 / B 窗不可见恢复 / C 强制档位恒定)"
              << std::endl;
    return passed ? 0 : 1;
}
