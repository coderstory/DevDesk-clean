// web_access_card_probe.cpp — 网页终端设置卡：局域网访问地址 + 点击打开浏览器
//
// 形态 = 卡直绘（不经真模块）：构造 WebAccessSnapshot 直调 drawWebAccessCard。
// 覆盖判据：
//   - 地址行文案 = http://<局域网IP>:<端口>/（不回环/localhost）
//   - 地址行可点击：onClick 非空、手型光标、回调携带完整 URL
//   - --screenshot 落图（目视证据）
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）
#include "test_support.h"

#include "web_access_card.h"
#include "settings_config.h"
#include "settings_ui_cards.h"

#include "platform/net_interfaces.h"

#include <core/theme.h>

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

// app:: 层实现随 dsl_app_impl.h 自给（glfw_app_main.cpp 只编进主程序）；
// 探针直绘卡片不走 app::compose，空实现仅为满足链接。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_web_access_card_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

constexpr const char* kCardId = "settings.card.web_access";
constexpr float kCardW = 540.0f;

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("web_access_card_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }
    test_support::TestEnv env("devdesk_web_access_card_probe_", "cfg", true);

    core::dsl::Runtime runtime;
    runtime.initialize(window);

    // 快照：运行态 + 局域网地址（真机枚举优先；无网卡时用样例地址保证截图可读）
    core::WebAccessSnapshot snap;
    snap.running = true;
    snap.port = 7878;
    snap.configuredPort = 7878;
    snap.bindState = core::WebBindState::Listening;
    for (const std::string& ip : platform::localIpv4Addresses()) {
        if (!platform::isLoopbackAddress(ip)) snap.addresses.push_back(ip);
    }
    if (snap.addresses.empty()) snap.addresses.push_back("192.168.1.23");

    module::settings::SettingsConfig cfg;
    std::string noDraft;
    std::vector<std::string> noLog;
    module::settings::SettingsCardsIn in{cfg, noDraft, noLog};
    in.webAccess = snap;
    module::settings::SettingsCardActions a;
    std::string clicked;
    a.openWebAddress = [&](const std::string& url) { clicked = url; };

    const float h = module::settings::webAccessCardHeight(snap, kCardW);
    bool passed = true;
    const auto expect = [&](bool ok, const std::string& what) {
        if (!ok) {
            std::cerr << "web_access_card_probe: FAIL " << what << "\n";
            passed = false;
        }
    };

    eui::Ui* uiPtr = nullptr;
    const auto [w, hh] = probe::windowLogicalSize(window);
    (void)hh;
    (void)w;
    probe::composeModuleFrame(
        runtime, window, "web_access_card_probe",
        static_cast<float>(args.windowW), static_cast<float>(args.windowH),
        [&](eui::Ui& ui, const eui::Screen& screen) {
            (void)screen;
            uiPtr = &ui;
            core::theme::Tokens t = core::theme::current();
            module::settings::CardDrawArgs cardArgs{ui, kCardId, kCardW, h, t,
                                                    0.0f, 0.0f, in, a};
            module::settings::drawWebAccessCard(cardArgs);
        });

    const std::string id0 = std::string(kCardId) + ".addr.0";
    const core::dsl::Element* addr0 = uiPtr != nullptr ? uiPtr->find(id0) : nullptr;
    expect(addr0 != nullptr, "地址行元素缺失");
    if (addr0 != nullptr) {
        const std::string want = "http://" + snap.addresses[0] + ":7878/";
        expect(addr0->text == want, "地址文案应为局域网 URL: " + want + " 实际: " +
                                         addr0->text);
        expect(addr0->text.find("127.") == std::string::npos &&
                   addr0->text.find("localhost") == std::string::npos &&
                   addr0->text.find("[::1]") == std::string::npos,
               "地址文案不得含回环地址");
        expect(addr0->onClick != nullptr, "地址行缺少 onClick（不可点击）");
        expect(addr0->cursor == eui::CursorShape::Hand, "地址行光标应为手型");
        if (addr0->onClick) addr0->onClick();
        expect(clicked == want, "点击回调 URL 不符: " + clicked);
    }

    probe::captureIfRequested(args, window, runtime, &passed);
    probe::terminateWindowBackend();
    std::cout << (passed ? "web_access_card_probe: PASS\n"
                         : "web_access_card_probe: FAIL\n");
    return passed ? 0 : 1;
}
