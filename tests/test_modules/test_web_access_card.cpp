// 「网页终端」设置卡（need#490 W6 / need#2 整改 / need#583 绑定面板重设计）无头
// compose 断言：面板状态机 S0-S5 渲染 + 纯函数（sanitize/classify/confirmError）+
// 布局断点 672 + 倒计时/内联确认行退役负向契约 + QR 接缝合并与像素网格回归锁。
// 断言节点存在/不存在，不退回状态枚举；二维码矩阵用真实编码器产出（与探针同源）。
#include "doctest.h"

#include <eui/dsl_base.h>
#include <eui/detail/dsl_app_state.h>  // dslAppState（contentScale 注入；独立头无 impl 全套定义）
// app:: 其余运行时符号由同 exe 的 test_settings.cpp（impl include 唯一 TU）供给；
// 本 TU 再 include impl 会生成第二份 header 强符号（devdesk_tests 链接 ODR 撞）。

#include "frame_env.h"
#include "test_support.h"

#include "core/database.h"  // appDatabase()（S4 收起标志持久化往返）
#include "core/theme.h"
#include "core/time.h"
#include "core/web_terminal_service.h"
#include "module_terminal/web/qr/qr_encode.h"
#include "settings_config.h"
#include "settings_ui_cards.h"
#include "web_access_card.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace {

namespace ms = module::settings;

// S1 面板 QR 载荷 = otpauth URI（need#583 F1：QR 直扫添加，旧 URL 流程退役）
const char* kOtpauthPayload =
    "otpauth://totp/DevDesk:cardtest?secret=cardtest-token-0123456789"
    "&issuer=DevDesk";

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
    return s;
}

core::WebAccessSnapshot errorSnapshot() {
    core::WebAccessSnapshot s;
    s.configuredPort = 7878;
    s.bindState = core::WebBindState::Error;
    s.error = "端口 7878 被占用，请更换端口后重试";
    return s;
}

// S1 未绑定展开（面板状态机三槽由模块覆写——测试镜像模块采样口径）
core::WebAccessSnapshot unboundSnapshot() {
    module::terminal::web::QrMatrix qr;
    if (!module::terminal::web::encode(
            kOtpauthPayload, module::terminal::web::QrEcLevel::L, qr)) {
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
    s.bindPanel = core::WebBindPanelState::Unbound;
    s.bindRemainingAttempts = ms::kWebBindMaxAttempts;
    return s;
}

// S2 = S1 + 错码（剩余 4 次 → 错误行可见）
core::WebAccessSnapshot wrongCodeSnapshot(int remaining) {
    auto s = unboundSnapshot();
    s.bindRemainingAttempts = remaining;
    return s;
}

// S3 锁定（截止 = now + 300s）
core::WebAccessSnapshot lockedSnapshot() {
    auto s = unboundSnapshot();
    s.bindPanel = core::WebBindPanelState::Locked;
    s.bindRemainingAttempts = 0;
    s.bindLockUntil = core::time::nowUnix() + ms::kWebBindLockSec;
    return s;
}

// S4 未绑定收起（暂不绑定/解绑后落点）
core::WebAccessSnapshot collapsedSnapshot() {
    core::WebAccessSnapshot s;
    s.running = true;
    s.port = 7878;
    s.configuredPort = 7878;
    s.bindState = core::WebBindState::Listening;
    s.addresses = {"192.168.1.23"};
    s.tokenRemainingSec = 272;
    s.bindPanel = core::WebBindPanelState::UnboundCollapsed;
    s.bindRemainingAttempts = ms::kWebBindMaxAttempts;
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
    s.bindPanel = core::WebBindPanelState::Bound;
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
        DOCTEST_CHECK(bind->text.find("开启网页终端后可在此绑定") != std::string::npos);
        const auto* diag = ui.find("web.closed.diag.title");
        DOCTEST_REQUIRE(diag != nullptr);
        DOCTEST_CHECK(diag->text.find("自诊信息") != std::string::npos);
        return true;
    }));
    return true;
})

REGISTER_TEST(web_access_card_unbound_state,
              "web_access_card: 未绑定态二维码矩阵/步骤列/确认行/自诊两列式"
              "（need583：倒计时与刷新钮退役）", {
    CardFixture fx;
    const auto snap = unboundSnapshot();
    test_support::HeadlessFrame f("webaccessunbound");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.unbound", snap);
        DOCTEST_CHECK(ui.find("web.unbound.addr.0.text") == nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.addr.1.chip") == nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.qr.bg") != nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.qr.m.0.0") != nullptr);
        // need583：步骤列替换旧倒计时/刷新/说明列（负向 + 正向双锁）
        DOCTEST_CHECK(ui.find("web.unbound.qr.countdown") == nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.qr.refresh") == nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.qr.desc") == nullptr);
        const auto* step1 = ui.find("web.unbound.step1.text");
        DOCTEST_REQUIRE(step1 != nullptr);
        DOCTEST_CHECK(step1->text.find("扫二维码") != std::string::npos);
        const auto* step2 = ui.find("web.unbound.step2.text");
        DOCTEST_REQUIRE(step2 != nullptr);
        DOCTEST_CHECK(step2->text.find("6 位数字") != std::string::npos);
        const auto* note = ui.find("web.unbound.step.note");
        DOCTEST_REQUIRE(note != nullptr);
        DOCTEST_CHECK(note->text.find("均可") != std::string::npos);
        // 确认行：六位码 input + 确认绑定主钮（快照剩余次数满 → 无错误行）
        DOCTEST_CHECK(ui.find("web.unbound.code.input") != nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.bind.confirm") != nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.bind.err") == nullptr);
        DOCTEST_CHECK(ui.find("web.unbound.bind.skip") != nullptr);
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
              "web_access_card: QR 横向相邻暗模块同 rect + 纵向段连续 + 面积守恒"
              "（bug#567/576 接缝与合并回归锁）", {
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
    // 期望矩阵：fixture 同载荷重编（encode 确定性，与 unboundSnapshot 同源；
    // 载荷 = otpauth URI，need583 F1 QR 直扫）
    module::terminal::web::QrMatrix expect;
    DOCTEST_REQUIRE(module::terminal::web::encode(
        kOtpauthPayload, module::terminal::web::QrEcLevel::L, expect));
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
    // bug#576 回归锁二（纵向连续性）：段半开区每一行的 [c0,c1) 必须整段为暗。
    // 纵向合并若把不连续的行误连成一段（隔行同宽段误并成大黑块），中间的亮
    // 模块会落进段内 → 本断言红；coverOk 只证覆盖数、不证「段不跨亮行」。
    bool contOk = true;
    for (const auto& s : segs)
        for (int r = s[0]; r < s[2]; ++r)
            for (int c = s[1]; c < s[3]; ++c)
                if (!dark(r, c)) contOk = false;
    // bug#576 回归锁三（面积守恒）：段面积和 == 暗模块总数。合并只允许重组
    // 覆盖、不允许吞/漏/重叠模块；与 coverOk 互补——cover 逐格核对，本断言按
    // 总量钉值，口径与渲染 rect 的 (r1-r0)*(c1-c0) 同式（模块半开区）。
    std::int64_t segArea = 0;
    for (const auto& s : segs)
        segArea += static_cast<std::int64_t>(s[2] - s[0]) *
                   static_cast<std::int64_t>(s[3] - s[1]);
    std::int64_t darkCount = 0;
    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c)
            if (dark(r, c)) ++darkCount;
    const bool areaOk = segArea == darkCount;
    // 回归锁一（bug#567，横向合并）：横向相邻暗模块必须同段覆盖（含定位图形
    // 7 模块连续边框）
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
    // 检查序 = 特异性降序：DOCTEST_CHECK 是 fail-fast（失败即 return false），
    // 且 coverOk 严格蕴含 contOk/areaOk——coverOk 排最前会把后两条变成不可达
    // 的恒真装饰（会红性铁律），段级断言必须先于格级覆盖断言红。
    DOCTEST_CHECK(contOk);
    DOCTEST_CHECK(areaOk);
    DOCTEST_CHECK(coverOk);
    DOCTEST_CHECK(mergedOk);
    return contOk && areaOk && coverOk && mergedOk;
})

REGISTER_TEST(web_access_card_qr_pixel_grid,
              "web_access_card: QR 码盒/段边界×contentScale 落物理整像素（网格对齐）", {
    // 防「手机扫不出」回归：逻辑模块宽 box/total 必为小数，各模块边界落在小数
    // 物理坐标 → 每条边界 AA 一道灰边，解码器对定位图形连续性极敏感。对齐契约：
    // 码盒与段 rect 的每条边界在物理坐标（逻辑 × contentScale）上为整数；
    // contentScale=1.354 经 dslAppState 注入（无头默认 1.0 验不出该路径）。
    CardFixture fx;
    const auto snap = unboundSnapshot();
    test_support::HeadlessFrame f("webaccessqrgrid");
    app::detail::dslAppState().contentScale = 1.354f;
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.grid", snap);
        return true;
    }));
    app::detail::dslAppState().contentScale =
        1.0f;  // 进程级单例：测完还原，防污染同二进制其余用例
    eui::Ui& ui = *f.ui;
    const auto* bg = ui.find("web.grid.qr.bg");
    DOCTEST_REQUIRE(bg != nullptr);
    const float scale = 1.354f;
    auto onGrid = [scale](float logical) {
        const float phys = logical * scale;
        return std::abs(phys - std::round(phys)) < 0.01f;
    };
    DOCTEST_CHECK(onGrid(bg->frame.x));
    DOCTEST_CHECK(onGrid(bg->frame.y));
    DOCTEST_CHECK(onGrid(bg->frame.x + bg->frame.width));
    DOCTEST_CHECK(onGrid(bg->frame.y + bg->frame.height));
    // 全部 qr.m 段的四面边界同口径（段共享边界同一物理值 → 相邻段零缝隙）
    int segCount = 0;
    int edgesOff = 0;
    std::function<void(const core::dsl::Element*)> walk =
        [&](const core::dsl::Element* e) {
            if (e == nullptr) return;
            if (e->id.find("web.grid.qr.m.") != std::string::npos) {
                ++segCount;
                if (!onGrid(e->frame.x) || !onGrid(e->frame.y) ||
                    !onGrid(e->frame.x + e->frame.width) ||
                    !onGrid(e->frame.y + e->frame.height)) {
                    ++edgesOff;
                }
            }
            for (const auto& ch : e->children) walk(ch.get());
        };
    for (const auto& root : ui.roots()) walk(root.get());
    DOCTEST_CHECK(segCount > 0);
    DOCTEST_CHECK_EQ(edgesOff, 0);
    return segCount > 0 && edgesOff == 0;
})

REGISTER_TEST(web_access_card_bound_state,
              "web_access_card: 已绑定态状态点/时间行/解绑钮且内联确认行退役"
              "（need583：D1 弹窗替代 + 最近登录行去重）", {
    CardFixture fx;
    const auto snap = boundSnapshot();
    test_support::HeadlessFrame f("webaccessbound");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.bound", snap);
        const auto* state = ui.find("web.bound.bind.state");
        DOCTEST_REQUIRE(state != nullptr);
        DOCTEST_CHECK(state->text.find("验证器已绑定") != std::string::npos);
        DOCTEST_CHECK(ui.find("web.bound.bind.dot") != nullptr);
        const auto* time = ui.find("web.bound.bind.time");
        DOCTEST_REQUIRE(time != nullptr);
        DOCTEST_CHECK(time->text.find("绑定时间：") != std::string::npos);
        const auto* hint = ui.find("web.bound.bind.hint");
        DOCTEST_REQUIRE(hint != nullptr);
        DOCTEST_CHECK(hint->text.find("6 位码") != std::string::npos);
        // need583 §4.6 删除项：左列「最近登录」行删（右列自诊同名去重）
        DOCTEST_CHECK(ui.find("web.bound.bind.last") == nullptr);
        const auto* unbindBtn = ui.find("web.bound.unbind");
        DOCTEST_REQUIRE(unbindBtn != nullptr);
        // EUI components::button 文案恒为逐态实现 .text.normal（core::Color 默认
        // alpha=1 → 必走 states 变体，无裸 .text 子节点）——同 test_agent_ui 口径
        const auto* unbindLabel = ui.find("web.bound.unbind.text.normal");
        DOCTEST_REQUIRE(unbindLabel != nullptr);
        DOCTEST_CHECK(unbindLabel->text.find("解绑") != std::string::npos);
        DOCTEST_CHECK(ui.find("web.bound.qr.bg") == nullptr);
        // need583：旧内联确认行（confirm.*）由 D1 弹窗替代——本卡零 confirm.* 节点
        DOCTEST_CHECK(ui.find("web.bound.confirm.text") == nullptr);
        DOCTEST_CHECK(ui.find("web.bound.confirm.yes") == nullptr);
        DOCTEST_CHECK(ui.find("web.bound.confirm.no") == nullptr);
        // 收起态入口不渲染（S5 无开始绑定/跳过）
        DOCTEST_CHECK(ui.find("web.bound.s4.start") == nullptr);
        DOCTEST_CHECK(ui.find("web.bound.bind.skip") == nullptr);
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

// ── need#583 绑定面板状态机 ──

REGISTER_TEST(web_bind_panel_state_flow,
              "web_bind: sanitize 六位码过滤 + classify 状态流 + 错码计数/锁定迁移", {
    // sanitize：非数字拒收（粘贴滤净）、超 6 位截断
    DOCTEST_CHECK(ms::sanitizeWebBindCode("12a3￥4f") == "1234");
    DOCTEST_CHECK(ms::sanitizeWebBindCode("12345678") == "123456");
    DOCTEST_CHECK(ms::sanitizeWebBindCode("abc").empty());

    const std::int64_t now = 1763900000;
    core::WebAccessSnapshot s;  // running=false：服务真值槽 0
    ms::WebBindPanelState panel;  // 默认：未收起、满次数、未锁
    // 未绑 → 已绑（bindTime 置位即 Bound，服务真值优先于 dismiss/lock）
    DOCTEST_CHECK(ms::classifyWebBindPanel(s, panel, now) ==
                  core::WebBindPanelState::Unbound);
    s.bindTime = now;
    DOCTEST_CHECK(ms::classifyWebBindPanel(s, panel, now) ==
                  core::WebBindPanelState::Bound);
    // 解绑回未绑（模块动作置 dismissed=true → S4 收起落点，设计 §3）
    s.bindTime = 0;
    panel.dismissed = true;
    DOCTEST_CHECK(ms::classifyWebBindPanel(s, panel, now) ==
                  core::WebBindPanelState::UnboundCollapsed);
    panel.dismissed = false;

    // 错码重试计数：bad_code 递减（5→4→3），非面板错误码不动
    ms::applyWebBindConfirmError(panel, "bad_code", now);
    DOCTEST_CHECK(panel.remainingAttempts == 4);
    DOCTEST_CHECK(panel.lockUntil == 0);
    ms::applyWebBindConfirmError(panel, "bad_code", now);
    DOCTEST_CHECK(panel.remainingAttempts == 3);
    ms::applyWebBindConfirmError(panel, "persist_failed", now);
    DOCTEST_CHECK(panel.remainingAttempts == 3);
    // 锁定：bind_invalid → 次数归零 + lockUntil = now + 300（设计 §14 策略参数）
    ms::applyWebBindConfirmError(panel, "bind_invalid", now);
    DOCTEST_CHECK(panel.remainingAttempts == 0);
    DOCTEST_CHECK(panel.lockUntil == now + ms::kWebBindLockSec);
    DOCTEST_CHECK(ms::classifyWebBindPanel(s, panel, now) ==
                  core::WebBindPanelState::Locked);
    // 锁定到期（now 越过截止）→ 回未绑定（模块采样沿重置次数+重生成密钥）
    DOCTEST_CHECK(ms::classifyWebBindPanel(s, panel,
                                           now + ms::kWebBindLockSec) ==
                  core::WebBindPanelState::Unbound);
    return true;
})

REGISTER_TEST(web_access_card_wrong_code_state,
              "web_access_card: S2 错码错误行含剩余次数（N=1 最后一次变体）", {
    CardFixture fx;
    const auto snap4 = wrongCodeSnapshot(4);
    test_support::HeadlessFrame f("webaccesswrongcode");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.wrong", snap4);
        const auto* err = ui.find("web.wrong.bind.err");
        DOCTEST_REQUIRE(err != nullptr);
        DOCTEST_CHECK(err->text.find("验证码不对") != std::string::npos);
        DOCTEST_CHECK(err->text.find("还剩 4 次") != std::string::npos);
        DOCTEST_CHECK(ui.find("web.wrong.code.input") != nullptr);
        DOCTEST_CHECK(ui.find("web.wrong.bind.confirm") != nullptr);
        return true;
    }));
    const auto snap1 = wrongCodeSnapshot(1);
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.lasttry", snap1);
        const auto* err = ui.find("web.lasttry.bind.err");
        DOCTEST_REQUIRE(err != nullptr);
        DOCTEST_CHECK(err->text.find("最后 1 次尝试") != std::string::npos);
        return true;
    }));
    return true;
})

REGISTER_TEST(web_access_card_locked_state,
              "web_access_card: S3 锁定 input 禁用同构盒 + 锁定文案 + 跳过行隐藏", {
    CardFixture fx;
    const auto snap = lockedSnapshot();
    test_support::HeadlessFrame f("webaccesslocked");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.locked", snap);
        // input 无 disabled 态 → 静态同构盒（非交互即不可输入）
        DOCTEST_CHECK(ui.find("web.locked.code.input") == nullptr);
        DOCTEST_CHECK(ui.find("web.locked.code.lockbox") != nullptr);
        const auto* lockText = ui.find("web.locked.bind.lock");
        DOCTEST_REQUIRE(lockText != nullptr);
        DOCTEST_CHECK(lockText->text.find("尝试次数过多，已锁定") !=
                      std::string::npos);
        DOCTEST_CHECK(ui.find("web.locked.bind.err") == nullptr);
        DOCTEST_CHECK(ui.find("web.locked.bind.skip") == nullptr);
        return true;
    }));
    return true;
})

REGISTER_TEST(web_access_card_collapsed_state,
              "web_access_card: S4 收起态两行 + 开始绑定入口且不渲染二维码", {
    CardFixture fx;
    const auto snap = collapsedSnapshot();
    test_support::HeadlessFrame f("webaccesscollapsed");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.collapsed", snap);
        const auto* text = ui.find("web.collapsed.s4.text");
        DOCTEST_REQUIRE(text != nullptr);
        DOCTEST_CHECK(text->text.find("尚未绑定") != std::string::npos);
        DOCTEST_CHECK(ui.find("web.collapsed.s4.start") != nullptr);
        const auto* hint = ui.find("web.collapsed.s4.hint");
        DOCTEST_REQUIRE(hint != nullptr);
        DOCTEST_CHECK(hint->text.find("6 位码") != std::string::npos);
        DOCTEST_CHECK(ui.find("web.collapsed.qr.bg") == nullptr);
        DOCTEST_CHECK(ui.find("web.collapsed.code.input") == nullptr);
        DOCTEST_CHECK(ui.find("web.collapsed.bind.confirm") == nullptr);
        return true;
    }));
    return true;
})

REGISTER_TEST(web_access_card_geometry,
              "web_access_card: 面板几何按设计 §4 钉值——QR 160/主钮 96×40/"
              "input 200×40/各态行高（66/146/278 均含行距）", {
    CardFixture fx;
    // 设计 §4.3：六位码宽 clamp(左列宽−104, 120, 200)；540 卡堆叠 innerW=484 → 200
    const auto s1 = unboundSnapshot();
    test_support::HeadlessFrame f("webaccessgeometry");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.geo", s1);
        return true;
    }));
    eui::Ui& ui = *f.ui;  // 帧后读 frame（seam 用例同前提：layout 已完成）
    const auto* qrBg = ui.find("web.geo.qr.bg");
    DOCTEST_REQUIRE(qrBg != nullptr);
    // QR 盒按物理整模块对齐（floor）：渲染盒 = modPx×total，恒 ≤ 160 槽、差 < total；
    // 有效 QR 版本的 total（qrSize+8 静区）都除不尽 160，「恰好 160」在对齐口径下不成立
    const int qrTotal = s1.qrSize + 8;
    DOCTEST_CHECK(qrBg->frame.width <= 160.0f);
    DOCTEST_CHECK(qrBg->frame.width > 160.0f - static_cast<float>(qrTotal));
    DOCTEST_CHECK(std::fabs(qrBg->frame.width - qrBg->frame.height) < 0.01f);
    const auto* confirmBtn = ui.find("web.geo.bind.confirm");
    DOCTEST_REQUIRE(confirmBtn != nullptr);
    DOCTEST_CHECK(std::fabs(confirmBtn->frame.width - 96.0f) < 0.5f);
    DOCTEST_CHECK(std::fabs(confirmBtn->frame.height - 40.0f) < 0.5f);
    const auto* codeInput = ui.find("web.geo.code.input");
    DOCTEST_REQUIRE(codeInput != nullptr);
    DOCTEST_CHECK(std::fabs(codeInput->frame.width - 200.0f) < 0.5f);
    DOCTEST_CHECK(std::fabs(codeInput->frame.height - 40.0f) < 0.5f);

    // 卡高派生（设计 §14：S4 66 / S5 146 / S1 252 / S2 278；S0 32）——
    // 堆叠档两态的差值 = 左列内容高差，与平台 fw 提示行无关（跨双平台可断言）
    const float hS0 = ms::webAccessCardHeight(closedSnapshot(), 540.0f);
    const float hS4 = ms::webAccessCardHeight(collapsedSnapshot(), 540.0f);
    const float hS5 = ms::webAccessCardHeight(boundSnapshot(), 540.0f);
    const float hS1 = ms::webAccessCardHeight(unboundSnapshot(), 540.0f);
    const float hS2 = ms::webAccessCardHeight(wrongCodeSnapshot(4), 540.0f);
    DOCTEST_CHECK(std::fabs((hS4 - hS0) - 34.0f) < 0.5f);   // S4 66 − S0 32
    DOCTEST_CHECK(std::fabs((hS5 - hS0) - 114.0f) < 0.5f);  // S5 146 − S0 32
    DOCTEST_CHECK(std::fabs((hS2 - hS1) - 26.0f) < 0.5f);  // 错误行 8+18
    DOCTEST_CHECK(std::fabs((hS1 - hS0) - 220.0f) < 0.5f);  // S1 252 − S0 32
    return true;
})

REGISTER_TEST(web_access_card_band_breakpoint,
              "web_access_card: 并排断点 672（need583 §4.2 上调自 560）"
              "——≥672 并排两列 / <672 上下堆叠", {
    CardFixture fx;
    const auto snap = unboundSnapshot();
    test_support::HeadlessFrame f("webaccessband");
    // 730 卡（含边口径）→ innerW=674 ≥672：并排，两分组标题同基线顶对齐
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        fx.draw(ui, "web.parallel", snap, 730.0f);
        return true;
    }));
    eui::Ui& ui = *f.ui;
    const auto* bindTitle = ui.find("web.parallel.bind.title");
    const auto* diagTitle = ui.find("web.parallel.diag.title");
    DOCTEST_REQUIRE(bindTitle != nullptr);
    DOCTEST_REQUIRE(diagTitle != nullptr);
    DOCTEST_CHECK(std::fabs(bindTitle->frame.y - diagTitle->frame.y) < 0.5f);
    DOCTEST_CHECK(diagTitle->frame.x > bindTitle->frame.x);  // 右列右移
    // 540 卡 → innerW=484 <672：堆叠，自诊分组标题下移到左列内容之下
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui2) {
        fx.draw(ui2, "web.stacked", snap, 540.0f);
        return true;
    }));
    const auto* bindTitle2 = ui.find("web.stacked.bind.title");
    const auto* diagTitle2 = ui.find("web.stacked.diag.title");
    DOCTEST_REQUIRE(bindTitle2 != nullptr);
    DOCTEST_REQUIRE(diagTitle2 != nullptr);
    DOCTEST_CHECK(diagTitle2->frame.y > bindTitle2->frame.y);
    return true;
})

REGISTER_TEST(web_access_card_unbind_dialog,
              "web_bind: D1 解绑弹窗标准壳（420 紧凑档）两正文 + 双按钮；"
              "open=false 零渲染", {
    test_support::HeadlessFrame f("webaccessdialog");
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui) {
        const eui::Screen screen{1600.0f, 1000.0f};
        ms::drawWebUnbindConfirmDialog(
            ui, screen, core::theme::current(), /*open=*/true,
            [] {}, [] {});
        return true;
    }));
    eui::Ui& ui = *f.ui;
    const auto* title = ui.find("settings.web.unbind.title");
    DOCTEST_REQUIRE(title != nullptr);
    DOCTEST_CHECK(title->text.find("解绑验证器") != std::string::npos);
    const auto* body1 = ui.find("settings.web.unbind.body1");
    DOCTEST_REQUIRE(body1 != nullptr);
    DOCTEST_CHECK(body1->text.find("立即失效") != std::string::npos);
    DOCTEST_CHECK(ui.find("settings.web.unbind.body2") != nullptr);
    DOCTEST_CHECK(ui.find("settings.web.unbind.cancel") != nullptr);
    const auto* confirm = ui.find("settings.web.unbind.confirm");
    DOCTEST_REQUIRE(confirm != nullptr);
    // 同上：弹窗壳按钮走 EUI components::button，文案在 .text.normal
    const auto* confirmLabel = ui.find("settings.web.unbind.confirm.text.normal");
    DOCTEST_REQUIRE(confirmLabel != nullptr);
    DOCTEST_CHECK(confirmLabel->text.find("解绑") != std::string::npos);
    // open=false：整弹窗零渲染
    DOCTEST_CHECK(f.frame([&](eui::Ui& ui2) {
        const eui::Screen screen{1600.0f, 1000.0f};
        ms::drawWebUnbindConfirmDialog(
            ui2, screen, core::theme::current(), /*open=*/false,
            [] {}, [] {});
        return true;
    }));
    DOCTEST_CHECK(ui.find("settings.web.unbind.title") == nullptr);
    return true;
})

// S4 收起标志持久化（设计 §3「S4 状态落库」）：暂不绑定 → 落库收起；
// 开始绑定/绑定成功 → 落库展开。跨重启保留用户意图（need583）。
REGISTER_TEST(web_bind_dismissed_persist_roundtrip,
              "web_bind: S4 收起标志 SettingsStore 持久化往返 + 键缺失默认展开", {
    test_support::TestEnv env("devdesk_test_web_bind_", "roundtrip", true);
    module::settings::SettingsStore store(::core::appDatabase());

    // 默认：键缺失（存量库/旧版本升级）→ 展开态
    const auto fresh = store.load();
    DOCTEST_CHECK_FALSE(fresh.webBindDismissed);

    {
        module::settings::SettingsConfig cfg = fresh;
        cfg.webBindDismissed = true;  // 暂不绑定/解绑后落点
        DOCTEST_REQUIRE(store.save(cfg).isOk());
    }
    const auto collapsed = store.load();
    DOCTEST_CHECK(collapsed.webBindDismissed);

    {
        module::settings::SettingsConfig cfg = collapsed;
        cfg.webBindDismissed = false;  // 开始绑定/绑定成功回展开
        DOCTEST_REQUIRE(store.save(cfg).isOk());
    }
    const auto expanded = store.load();
    DOCTEST_CHECK_FALSE(expanded.webBindDismissed);
    return true;
})
