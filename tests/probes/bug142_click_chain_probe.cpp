// bug142_click_chain_probe.cpp — bug142 复现判定探针：mac 全 UI 点击无反应
//
// 背景（2026-11-06 21:43 老板实测）：mac 全 UI 点击无反应，疑 #140 标题栏重挂
// （euiChromeReapply 挂 NSWindowDidUpdateNotification 每事件循环 setStyleMask）。
// 根因考古结论：EUI-NEO 9d34e79 已双重修复（幂等闩 window_effect_macos.mm:105-115
// + DidUpdate 钩子移除 :1051-1055），DevDesk 7a6eb7ea 已推进 submodule 指针。
// 本探针在**当前 HEAD 构建**上实操验证点击链路真实响应（不是静态走读下结论）：
//
//   链路1 侧栏页切换：app.sidebar.item.Settings.hit 真点击 → 设置页当帧入 DOM
//   链路2 页内按钮：settings.tabs.1.hit（模块 tab）真点击 → 模块卡片当帧入 DOM
//   链路3 侧栏返回：app.sidebar.item.Home.hit 真点击 → 设置页内容当帧退出
//
// 证据：每步元素 frame dump 到 stdout + 三张状态截图落 --out 目录。
// 链接面同 bug148_167_sweep_probe（真 app::compose + app_assembly 全真模块）。
#include "probes/probe_harness.h"

#include <eui/detail/dsl_app_impl.h>
#include "app_assembly.h"
#include "app_registry.h"
#include "app_sidebar.h"
#include "module_toggle_bridge.h"
#include "test_support.h"

#include "core/module_interface.h"
#include "core/router.h"
#include "core/theme.h"
#include "module_settings/settings_config.h"  // applyWindowVisuals

#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_bug142_click_chain_probe");
    return config;
}
}  // namespace app

namespace {

constexpr int kStableFrames = 24;          // 过渡/稳帧门槛（skill 24 帧口径）
constexpr int kCaptureRenderPasses = 17;   // bug185 retained layer 稳帧门槛

// id 前缀计数（模块卡片当帧入 DOM 的判据：模块 tab 点开后 settings.card.modules.* 出现）
// ⚠️ 元素 id 存的是 Ui::resolveId 解析后的全名（pageId 前缀已拼上，本探针 compose
// 传 "app" → 实存 "app.settings.card.modules"）。Ui::find 会自动补前缀所以直觉上
// 能对上，但手工遍历树走的是裸 id 比较 → 必须调用方给全名前缀（池 bug232）。
int countIdPrefix(core::dsl::Ui& ui, const std::string& prefix) {
    int count = 0;
    for (const auto& root : ui.roots()) {
        std::vector<const core::dsl::Element*> stack{root.get()};
        while (!stack.empty()) {
            const core::dsl::Element* node = stack.back();
            stack.pop_back();
            if (node->id.rfind(prefix, 0) == 0) ++count;
            for (const auto& child : node->children) {
                stack.push_back(child.get());
            }
        }
    }
    return count;
}

void dumpElement(core::dsl::Ui& ui, const std::string& id) {
    const auto* e = ui.find(id);
    if (e == nullptr) {
        std::cout << "DUMP " << id << " MISSING\n";
        return;
    }
    std::cout << "DUMP " << id << " frame{x=" << e->frame.x
              << ",y=" << e->frame.y << ",w=" << e->frame.width
              << ",h=" << e->frame.height << "}\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    std::string outDir = "bug142-click-chain";
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--out" && i + 1 < argc) outDir = argv[++i];
    }

    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("bug142_click_chain", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }

    test_support::MdHeadlessEnv mdEnv("bug142chain_", "shots", "shots.db");
    core::Router router;
    std::vector<std::unique_ptr<::core::Module>> mods;
    for (const auto& e : ::app::registry::kModuleRegistry) {
        std::unique_ptr<::core::Module> m(e.factory());
        if (m == nullptr) continue;  // 分组父项行工厂为空（uat62 同口径跳过）
        router.registerModule(m.get());
        mods.push_back(std::move(m));
    }
    test_support::ScopedAppRouter scopedRouter(&router);
    router.startAll();
    core::theme::setLight();
    module::settings::applyWindowVisuals(module::settings::SettingsConfig{});  // 默认 cfg = off 档实色

    core::dsl::Runtime runtime;
    runtime.initialize(window);
    app::requestUpdate();
    app::requestShow();

    probe::FrameCapture capture(window);
    if (!capture.ok()) {
        std::cerr << "bug142_click_chain_probe: FrameCapture 建失败: "
                  << capture.error() << "\n";
        router.stopAll();
        runtime.shutdown(false);
        core::releaseInputQueue(window);
        core::window::destroyWindow(window);
        probe::terminateWindowBackend();
        return 3;
    }
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    const auto [w, h] = probe::windowLogicalSize(window);

    core::dsl::Ui* ui = nullptr;
    auto composeFrame = [&]() {
        probe::composeModuleFrame(runtime, window, "app", w, h,
                                  [&](eui::Ui& u, const eui::Screen& screen) {
                                      ui = &u;
                                      app::compose(u, screen);
                                  });
    };
    auto pump = [&](int frames) {
        for (int i = 0; i < frames; ++i) composeFrame();
    };
    // 过渡收敛泵（bug285①，口径同 uat62/bug185）：点击导航若带过渡，固定 3 帧可能
    // 断在过渡中段。≥24 帧且 isAnimating 归零（封顶 240 帧虚拟时）再断言。
    auto pumpSettle = [&]() {
        for (int f = 0; f < 240; ++f) {
            composeFrame();
            if (f + 1 >= 24 && !runtime.isAnimating()) break;
        }
    };
    auto shotAt = [&](const std::string& path) {
        std::vector<unsigned char> rgba;
        int pw = 0, ph = 0;
        if (!capture.readFrame(runtime, rgba, pw, ph, kCaptureRenderPasses) ||
            !probe::writeRgbaToPng(path, rgba.data(), pw, ph)) {
            std::cerr << "bug142_click_chain_probe: 落图失败 " << path << "\n";
            return false;
        }
        std::cout << "shot " << path << " " << pw << "x" << ph << "\n";
        return true;
    };
    // 真点击（bug285① 可见区保真版）：点击点=frame 中心，但半可见行（滚动视口
    // 裁掉一部分的行）的中心可能落在滚动根 clip 外——EUI hitTestElement 对 clip
    // 外子树整体拒绝（runtime_input.h contains 判定），这是正确的滚动列表语义
    // 而非缺陷。bug285① 根因：1d4f55f6 wallpaper 入册 +1 行后，首页态侧栏 nav
    // 内容高（617）首次超过钳窗后视口高（541.9，探针 1200x1000 请求被工作区钳
    // 到 ~726 逻辑高），Settings 行成半可见行，探针点中心 y=681 落在不可见半区
    // → 命中管线返回空 → onClick 从未触发。修法=点击点自校验：
    // hitTestInteractiveAt 不回指本元素时，在 frame 内自上而下扫描真实可命中点
    //（=用户肉眼可见可点区域，滚动列表上半可见即点上半），全找不到才回退中心
    // 并如实 DIAG。断言本身零改动。
    auto clickElement = [&](const core::dsl::Element& element) {
        double cx = element.frame.x + element.frame.width * 0.5f;
        double cy = element.frame.y + element.frame.height * 0.5f;
        const std::string expect = element.id;
        if (runtime.hitTestInteractiveAt(cx, cy, 1.0f) != expect) {
            bool found = false;
            for (float t = 0.12f; t <= 0.88f && !found; t += 0.08f) {
                const double ty = element.frame.y + element.frame.height * t;
                for (float s = 0.12f; s <= 0.88f; s += 0.08f) {
                    const double tx = element.frame.x + element.frame.width * s;
                    if (runtime.hitTestInteractiveAt(tx, ty, 1.0f) == expect) {
                        cx = tx;
                        cy = ty;
                        found = true;
                        break;
                    }
                }
            }
            std::cout << "DIAG click-point visible-region adjust (" << cx << ","
                      << cy << ") found=" << found << "\n";
        }
        probe::click(window, runtime, cx, cy);
    };

    bool passed = true;
    auto check = [&](bool cond, const std::string& what) {
        std::cout << (cond ? "PASS " : "FAIL ") << what << "\n";
        if (!cond) passed = false;
    };

    // §0 初始稳帧：首页整 app compose
    pump(kStableFrames);
    check(ui != nullptr && ui->find("app.sidebar.item.Settings.hit") != nullptr,
          "§0 侧栏 Settings 条目 hit 区应存在");
    check(ui != nullptr && ui->find("settings.tabs.wrap") == nullptr,
          "§0 初始首页：设置页内容不应在 DOM");
    dumpElement(*ui, "app.sidebar.item.Settings.hit");
    shotAt(outDir + "/01-home-initial.png");

    // 链路1：侧栏页切换（真点击 Settings 条目）
    if (const auto* item = ui->find("app.sidebar.item.Settings.hit")) {
        std::cout << "DIAG page before=" <<
            static_cast<int>(router.currentPage()) << "\n";
        clickElement(*item);
        pumpSettle();
        std::cout << "DIAG page after=" <<
            static_cast<int>(router.currentPage()) << "\n";
    }
    check(ui != nullptr && ui->find("settings.tabs.wrap") != nullptr,
          "链路1 真点击侧栏 Settings：设置页应当帧入 DOM（点击响应）");
    dumpElement(*ui, "settings.tabs.wrap");
    shotAt(outDir + "/02-settings-after-sidebar-click.png");

    // 链路2：页内按钮（真点击「模块」tab → 模块卡片入 DOM）
    // 树遍历用全名前缀（pageId="app"，见 countIdPrefix 注释）
    const int cardsBefore =
        ui != nullptr ? countIdPrefix(*ui, "app.settings.card.") : -1;
    if (const auto* tab = ui->find("settings.tabs.1.hit")) {
        dumpElement(*ui, "settings.tabs.1.hit");
        clickElement(*tab);
        pumpSettle();
    }
    const int cardsAfter =
        ui != nullptr ? countIdPrefix(*ui, "app.settings.card.") : -1;
    const int moduleCards =
        ui != nullptr ? countIdPrefix(*ui, "app.settings.card.modules") : 0;
    std::cout << "DIAG cardsBefore=" << cardsBefore
              << " cardsAfter=" << cardsAfter
              << " modulesCard=" << moduleCards << "\n";
    check(cardsBefore >= 0 && cardsAfter != cardsBefore,
          "链路2a 真点击「模块」tab：卡区 id 集应变化（点击响应：tab 切换生效）");
    check(moduleCards > 0,
          "链路2b 真点击设置页「模块」tab：模块卡片应入 DOM（点击响应，命中 " +
              std::to_string(moduleCards) + " 个 settings.card.modules* 元素）");
    shotAt(outDir + "/03-settings-modules-tab.png");

    // 链路3：侧栏返回首页（真点击 Home 条目 → 设置页内容当帧退出）
    if (const auto* home = ui->find("app.sidebar.item.Home.hit")) {
        clickElement(*home);
        pumpSettle();
    }
    check(ui != nullptr && ui->find("settings.tabs.wrap") == nullptr,
          "链路3 真点击侧栏 Home：应返回首页（设置页内容退出 DOM）");

    // 收尾
    router.stopAll();
    runtime.shutdown(false);
    core::releaseInputQueue(window);
    core::window::destroyWindow(window);
    probe::terminateWindowBackend();
    if (!passed) {
        std::cerr << "FAIL\n";
    } else {
        std::cout << "bug142_click_chain_probe: PASS（三条点击链路全部真实响应）\n";
    }
    return passed ? 0 : 1;
}
