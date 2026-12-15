// 「网页终端」设置卡（need#490 W6；need#661 剥除验证链）无头 compose 断言：
// 服务开关 / 端口行 / 地址列表 / 错误行 / 卡高派生。原绑定面板（QR / 六位码 /
// 解绑 / 状态机）用例随验证链保删，不恢复。
#include "doctest.h"

#include <eui/detail/dsl_app_state.h>  // dslAppState（contentScale 注入；独立头无 impl 全套定义）
// app:: 其余运行时符号由同 exe 的 test_settings.cpp（impl include 唯一 TU）供给；
// 本 TU 再 include impl 会生成第二份 header 强符号（devdesk_tests 链接 ODR 撞）。

#include "frame_env.h"
#include "test_support.h"

#include "core/theme.h"
#include "core/web_terminal_service.h"
#include "settings_config.h"
#include "settings_ui_cards.h"
#include "web_access_card.h"

#include <cmath>
#include <cstddef>

namespace {

namespace ms = module::settings;

struct CardFixture {
    ms::SettingsConfig cfg;
    std::string proxyDraft;
    std::vector<std::string> logTail;
    ms::SettingsCardsIn in{cfg, proxyDraft, logTail};
    ms::SettingsCardActions a;

    void draw(eui::Ui& ui, const std::string& id,
              const core::WebAccessSnapshot& snap, float cardW = 540.0f) {
        in.webAccess = snap;
        ms::CardDrawArgs args{
            ui, id, cardW, ms::webAccessCardHeight(snap, cardW),
            core::theme::current(), 0.0f, 900.0f, in, a, /*narrow=*/false};
        ms::drawWebAccessCard(args);
    }
};

core::WebAccessSnapshot closedSnapshot() {
    core::WebAccessSnapshot s;
    s.configuredPort = 7878;
    s.addresses = {"192.168.1.23"};
    return s;
}

core::WebAccessSnapshot errorSnapshot() {
    core::WebAccessSnapshot s;
    s.configuredPort = 7878;
    s.bindState = core::WebBindState::Error;
    s.error = "端口 7878 被占用，请更换端口后重试";
    s.addresses = {"192.168.1.23"};
    return s;
}

core::WebAccessSnapshot runningSnapshot() {
    core::WebAccessSnapshot s;
    s.running = true;
    s.port = 7878;
    s.configuredPort = 7878;
    s.bindState = core::WebBindState::Listening;
    s.addresses = {"192.168.1.23", "10.0.0.5", "172.16.0.8", "192.168.10.2"};
    return s;
}

} // namespace

REGISTER_TEST(web_access_card_closed_state,
              "web_access_card: 关闭态显示开关/端口输入/访问地址标题", {
    CardFixture fx;
    const auto snap = closedSnapshot();
    test_support::HeadlessFrame f("webaccessclosed");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.closed", snap);
        DOCTEST_REQUIRE_FIND(title, ui.find("web.closed.title"));
        DOCTEST_CHECK(title->text.find("网页终端") != std::string::npos);
        DOCTEST_REQUIRE_FIND(swLabel, ui.find("web.closed.switch.label"));
        DOCTEST_CHECK(swLabel->text.find("启用网页终端") != std::string::npos);
        DOCTEST_CHECK(ui.find("web.closed.sw.track") != nullptr);
        DOCTEST_CHECK(ui.find("web.closed.port.input") != nullptr);
        DOCTEST_REQUIRE_FIND(addrTitle, ui.find("web.closed.addr.title"));
        DOCTEST_CHECK(addrTitle->text.find("访问地址") != std::string::npos);
        // 关闭态也逐条画地址（快照给出局域网地址）
        DOCTEST_CHECK(ui.find("web.closed.addr.0") != nullptr);
        DOCTEST_CHECK(ui.find("web.closed.addr.empty") == nullptr);
        return true;
    }));
    return true;
})

REGISTER_TEST(web_access_card_running_state,
              "web_access_card: 运行态端口只读 + 地址行带端口与协议前缀", {
    CardFixture fx;
    const auto snap = runningSnapshot();
    test_support::HeadlessFrame f("webaccessrunning");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.running", snap);
        DOCTEST_CHECK(ui.find("web.running.port.readonly") != nullptr);
        DOCTEST_CHECK(ui.find("web.running.port.input") == nullptr);
        DOCTEST_REQUIRE_FIND(addr0, ui.find("web.running.addr.0"));
        DOCTEST_CHECK(addr0->text.find("http://192.168.1.23:7878/") != std::string::npos);
        // 地址条数 = 快照条数（4 条）
        DOCTEST_CHECK(ui.find("web.running.addr.3") != nullptr);
        DOCTEST_CHECK(ui.find("web.running.addr.4") == nullptr);
        return true;
    }));
    return true;
})

REGISTER_TEST(web_access_card_error_state,
              "web_access_card: 错误态红字原因含端口提示", {
    CardFixture fx;
    const auto snap = errorSnapshot();
    test_support::HeadlessFrame f("webaccesserror");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.error", snap);
        DOCTEST_REQUIRE_FIND(err, ui.find("web.error.error"));
        DOCTEST_CHECK(err->text.find("端口") != std::string::npos);
        return true;
    }));
    return true;
})

REGISTER_TEST(web_access_card_address_click_opens_browser,
              "web_access_card: 点击访问地址回调携带完整 URL（打开浏览器）", {
    CardFixture fx;
    std::string opened;
    fx.a.openWebAddress = [&](const std::string& u) { opened = u; };
    test_support::HeadlessFrame f("webaccessclick");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.click", runningSnapshot());
        DOCTEST_REQUIRE_FIND(addr0, ui.find("web.click.addr.0"));
        DOCTEST_CHECK(addr0->text.find("http://192.168.1.23:7878/") != std::string::npos);
        DOCTEST_REQUIRE(addr0->onClick != nullptr);
        DOCTEST_CHECK(addr0->cursor == eui::CursorShape::Hand);
        addr0->onClick();
        return true;
    }));
    DOCTEST_CHECK_EQ(opened, std::string("http://192.168.1.23:7878/"));
    return true;
})

REGISTER_TEST(web_access_card_geometry,
              "web_access_card: 卡高随地址条数派生（运行态 4 条 vs 关闭态 1 条）"
              "——地址行数变 → 卡高变，防卡高与内容漂移", {
    CardFixture fx;
    test_support::HeadlessFrame f("webaccessgeometry");
    const float hClosed = ms::webAccessCardHeight(closedSnapshot(), 540.0f);
    const float hRunning = ms::webAccessCardHeight(runningSnapshot(), 540.0f);
    // 地址行高 32 + 行距 8 = 40；4 条比 1 条高 120
    DOCTEST_CHECK(std::fabs((hRunning - hClosed) - 120.0f) < 0.5f);
    auto three = runningSnapshot();
    three.addresses = {"192.168.1.23", "10.0.0.5", "172.16.0.8"};
    DOCTEST_CHECK(std::fabs((hRunning - ms::webAccessCardHeight(three, 540.0f)) - 40.0f) < 0.5f);
    // 卡高必须随地址条数单调增（条数减少 → 卡高降）
    auto one = runningSnapshot();
    one.addresses = {"192.168.1.23"};
    DOCTEST_CHECK(ms::webAccessCardHeight(one, 540.0f) < hRunning);
    return true;
})
