// 「网页终端」设置卡（need#490 W6，need#2 整改）无头 compose 断言：四态 + 并排带 + 倒计时 + 自诊字段。
// 断言节点存在/不存在，不退回状态枚举；二维码矩阵用真实编码器产出（与探针同源）。
#include "doctest.h"

#include <eui/dsl_base.h>

#include "frame_env.h"
#include "test_support.h"

#include "core/theme.h"
#include "core/web_terminal_service.h"
#include "module_terminal/web/qr/qr_encode.h"
#include "settings_config.h"
#include "settings_ui_cards.h"
#include "web_access_card.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace {

namespace ms = module::settings;

struct CardFixture {
    ms::SettingsConfig cfg;
    std::string proxyDraft;
    std::vector<std::string> logTail;
    ms::SettingsCardsIn in{cfg, proxyDraft, logTail};
    ms::SettingsCardActions a;

    void draw(eui::Ui& ui, const std::string& id, const core::WebAccessSnapshot& snap,
              bool confirm = false) {
        in.webAccess = snap;
        in.webBindingConfirm = confirm;
        ms::CardDrawArgs args{ui, id, 540.0f,
                              ms::webAccessCardHeight(snap, confirm, 540.0f),
                              core::theme::current(), 0.0f, 900.0f, in, a, /*narrow=*/false};
        ms::drawWebAccessCard(args);
    }
};

core::WebAccessSnapshot closedSnapshot() {
    core::WebAccessSnapshot s;
    s.configuredPort = 7878;
    return s;
}

core::WebAccessSnapshot errorSnapshot() {
    core::WebAccessSnapshot s;
    s.configuredPort = 7878;
    s.bindState = core::WebBindState::Error;
    s.error = "端口 7878 被占用，请更换端口后重试";
    return s;
}

core::WebAccessSnapshot unboundSnapshot() {
    module::terminal::web::QrMatrix qr;
    if (!module::terminal::web::encode(
            "http://192.168.1.23:7878/#b=cardtest-token-0123456789",
            module::terminal::web::QrEcLevel::L, qr)) {
        throw std::runtime_error("card fixture: QR encode failed");
    }
    core::WebAccessSnapshot s;
    s.running = true;
    s.port = 7878;
    s.configuredPort = 7878;
    s.bindState = core::WebBindState::Listening;
    s.addresses = {"192.168.1.23", "127.0.0.1"};
    s.qrSize = qr.size;
    s.qrMatrix = qr.modules;
    s.tokenRemainingSec = 272;
    return s;
}

core::WebAccessSnapshot boundSnapshot() {
    core::WebAccessSnapshot s;
    s.running = true;
    s.port = 7878;
    s.configuredPort = 7878;
    s.bindState = core::WebBindState::Listening;
    s.addresses = {"192.168.1.23"};
    s.bindTime = 1763900000;
    s.lastLogin = 1763903600;
    s.onlineCount = 2;
    s.tokenRemainingSec = 0;
    return s;
}

} // namespace

REGISTER_TEST(web_access_card_closed_state,
              "web_access_card: 关闭态显示开关/端口/占位二维码与自诊标题", {
    CardFixture fx;
    const auto snap = closedSnapshot();
    test_support::HeadlessFrame f("webaccessclosed");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.closed", snap);
        const auto* title = ui.find("web.closed.title");
        DOCTEST_REQUIRE(title != nullptr);
        DOCTEST_CHECK(title->text.find("网页终端") != std::string::npos);
        const auto* swLabel = ui.find("web.closed.switch.label");
        DOCTEST_REQUIRE(swLabel != nullptr);
        DOCTEST_CHECK(swLabel->text.find("启用网页终端") != std::string::npos);
        DOCTEST_CHECK(ui.find("web.closed.sw.track") != nullptr);
        DOCTEST_CHECK(ui.find("web.closed.port.input") != nullptr);
        DOCTEST_CHECK(ui.find("web.closed.addr.empty") == nullptr);
        DOCTEST_CHECK(ui.find("web.closed.diag.logdir") == nullptr);
        const auto* bind = ui.find("web.closed.bind.empty");
        DOCTEST_REQUIRE(bind != nullptr);
        DOCTEST_CHECK(bind->text.find("开启后在此显示二维码") != std::string::npos);
        const auto* diag = ui.find("web.closed.diag.title");
        DOCTEST_REQUIRE(diag != nullptr);
        DOCTEST_CHECK(diag->text.find("自诊信息") != std::string::npos);
        return true;
    }));
    return true;
})

REGISTER_TEST(web_access_card_unbound_state,
              "web_access_card: 未绑定态二维码矩阵/倒计时/自诊两列式且地址块已删", {
    CardFixture fx;
    const auto snap = unboundSnapshot();
    test_support::HeadlessFrame f("webaccessunbound");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.unbound", snap);
        DOCTEST_CHECK(ui.find("web.unbound.addr.0.text") == nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.addr.1.chip") == nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.qr.bg") != nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.qr.m.0.0") != nullptr);
        const auto* countdown = ui.find("web.unbound.qr.countdown");
        DOCTEST_REQUIRE(countdown != nullptr);
        DOCTEST_CHECK(countdown->text.find("剩余") != std::string::npos);
        const auto* portLabel = ui.find("web.unbound.diag.port.label");
        DOCTEST_REQUIRE(portLabel != nullptr);
        DOCTEST_CHECK(portLabel->text.find("监听地址") != std::string::npos);
        DOCTEST_CHECK(ui.find("web.unbound.diag.port") != nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.diag.online.label") != nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.diag.last.label") != nullptr);
        return true;
    }));
    return true;
})

REGISTER_TEST(web_access_card_qr_seam_merge,
              "web_access_card: QR 横向相邻暗模块并入同一 rect（bug#567 接缝回归锁）", {
    // 防「手机扫不识别」回归：逐模块独立 rect 在相邻模块共享边各留一道 AA
    // 羽化，定位图形连续暗边出现周期性浅色缺口（135% DPI 实测 63~123 灰度），
    // 手机解码器对定位图形连续性极敏感。契约：横向相邻暗模块必须由**同一个**
    // rect 覆盖——回退成逐模块绘制时相邻对被拆进两个 rect，本用例必红。
    CardFixture fx;
    const auto snap = unboundSnapshot();
    test_support::HeadlessFrame f("webaccessqrmerge");
    // compose 只建树不排版：Runtime::compose 在 body 返回后才统一 layout（dsl
    // 帧序 begin→body→end→layout），frame 读取必须在帧外——帧内读全是 0
    //（test_app_sidebar.cpp 头注同款前提）
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.unbound", snap);
        return true;
    }));
    eui::Ui& ui = *f.ui;  // 帧后元素树存活（下一次 begin 才清空），frame 已 layout
    // 期望矩阵：fixture 同载荷重编（encode 确定性，与 unboundSnapshot 同源）
    module::terminal::web::QrMatrix expect;
    DOCTEST_REQUIRE(module::terminal::web::encode(
        "http://192.168.1.23:7878/#b=cardtest-token-0123456789",
        module::terminal::web::QrEcLevel::L, expect));
    const int n = expect.size;
    const auto dark = [&expect, n](int r, int c) {
        return expect.modules[static_cast<std::size_t>(r) * static_cast<std::size_t>(n) +
                                   static_cast<std::size_t>(c)] != 0;
    };
    // 收集树里全部 qr.m rect，frame 反推模块半开区段（r0,c0,r1,c1）
    const auto* bg = ui.find("web.unbound.qr.bg");
    DOCTEST_REQUIRE(bg != nullptr);
    const float mod = bg->frame.width / static_cast<float>(n + 8);  // +8=两侧静区
    std::vector<std::array<int, 4>> segs;
    std::function<void(const core::dsl::Element*)> walk =
        [&](const core::dsl::Element* e) {
            if (e == nullptr) return;
            if (e->id.find("web.unbound.qr.m.") != std::string::npos) {
                const int r0 = static_cast<int>(
                                  std::lround((e->frame.y - bg->frame.y) / mod)) - 4;
                const int c0 = static_cast<int>(
                                  std::lround((e->frame.x - bg->frame.x) / mod)) - 4;
                const int r1 = r0 + static_cast<int>(std::lround(e->frame.height / mod));
                const int c1 = c0 + static_cast<int>(std::lround(e->frame.width / mod));
                segs.push_back({r0, c0, r1, c1});
            }
            for (const auto& ch : e->children) walk(ch.get());
        };
    for (const auto& root : ui.roots()) walk(root.get());
    DOCTEST_CHECK(!segs.empty());
    // 覆盖矩阵：暗模块恰好覆盖 1 次、亮模块 0 次（防漏画/越界画亮/重叠）
    std::vector<std::vector<int>> cover(static_cast<std::size_t>(n),
                                        std::vector<int>(static_cast<std::size_t>(n), 0));
    for (const auto& s : segs) {
        for (int r = s[0]; r < s[2]; ++r) {
            for (int c = s[1]; c < s[3]; ++c) {
                DOCTEST_CHECK(r >= 0 && c >= 0 && r < n && c < n);
                if (r >= 0 && c >= 0 && r < n && c < n)
                    cover[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] += 1;
            }
        }
    }
    bool coverOk = true;
    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c)
            if (cover[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] !=
                (dark(r, c) ? 1 : 0))
                coverOk = false;
    DOCTEST_CHECK(coverOk);
    // 回归锁核心：横向相邻暗模块必须同段覆盖（含定位图形 7 模块连续边框）
    //（segs 行主序 {r0,c0,r1,c1}——r 界取 s[0]/s[2]、c 界取 s[1]/s[3]）
    auto segOf = [&segs](int r, int c) -> const std::array<int, 4>* {
        for (const auto& s : segs)
            if (r >= s[0] && r < s[2] && c >= s[1] && c < s[3]) return &s;
        return nullptr;
    };
    bool mergedOk = true;
    for (int r = 0; r < n; ++r) {
        for (int c = 0; c + 1 < n; ++c) {
            if (!dark(r, c) || !dark(r, c + 1)) continue;
            const auto* a = segOf(r, c);
            const auto* b = segOf(r, c + 1);
            if (a == nullptr || b == nullptr || a != b) mergedOk = false;
        }
    }
    DOCTEST_CHECK(mergedOk);
    return coverOk && mergedOk;
})

REGISTER_TEST(web_access_card_bound_state,
              "web_access_card: 已绑定态显示状态字/删除按钮/确认行且不再渲染二维码", {
    CardFixture fx;
    const auto snap = boundSnapshot();
    test_support::HeadlessFrame f("webaccessbound");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.bound", snap, /*confirm=*/true);
        const auto* state = ui.find("web.bound.bind.state");
        DOCTEST_REQUIRE(state != nullptr);
        DOCTEST_CHECK(state->text.find("验证器已绑定") != std::string::npos);
        DOCTEST_CHECK(ui.find("web.bound.unbind") != nullptr);
        DOCTEST_CHECK(ui.find("web.bound.qr.bg") == nullptr);
        const auto* confirm = ui.find("web.bound.confirm.text");
        DOCTEST_REQUIRE(confirm != nullptr);
        DOCTEST_CHECK(confirm->text.find("确认删除绑定") != std::string::npos);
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
        const auto* err = ui.find("web.error.error");
        DOCTEST_REQUIRE(err != nullptr);
        DOCTEST_CHECK(err->text.find("端口") != std::string::npos);
        return true;
    }));
    return true;
})
