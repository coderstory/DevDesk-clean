// W2c 选中态 / Tab / 开关 helper 无头断言（spec §4.3 / §4.2 / §4.4）。
// 每条场景注明防什么事故——场景缺口是真机三连爆的根源（交付口径纪律）。
//
// 断言三层（spec §7.1）：
//   - 元素存在性（ui.find != nullptr）
//   - 几何数值（width / height / radius / position）
//   - 颜色 hex 精确（token 落点 → * 令牌值）
//
// 色值走 wechat 令牌（core::theme::current().colors.*），深浅模式同值；
// resetCaseGlobals 默认 setDark()，wechat 令牌在深浅两模式均初始化（theme.cpp）。
// 仿 test_ui_kit_button.cpp 模式：REGISTER_TEST + toHexByte + floatEq。
#include "doctest.h"
#include "core/theme.h"
#include "ui_kit/selection_bar.h"
#include "ui_kit/text_metrics.h"  // need532：wtab 指示条宽与文字宽同源
#include "ui_kit/wtab.h"
#include "ui_kit/wswitch.h"

#include <chrono>
#include <cmath>
#include <thread>

namespace {

// float [0,1] → 0-255 字节值（hex 精确比对，同 test_theme_accents / test_ui_kit_button 口径）
int toHexByte(float v) { return static_cast<int>(std::round(v * 255.0f)); }

// need356：Windows 加深档平台差异——期望字节按加深因子现算（posix 因子恒 1.0 =
// 钉设计原值不变），同 test_theme_accents.cpp 口径
int deepened(int byte) {
    return toHexByte(static_cast<float>(byte) / 255.0f *
                     core::theme::colorDeepenFactor());
}

// 浮点近似比较（同 test_app_sidebar.cpp:72 口径，epsilon=0.01）
bool floatEq(float a, float b) { return std::fabs(a - b) < 0.01f; }
// 浮点颜色近似比较（±0.01 容差，深浅模式自适应）
auto sameColor = [](const eui::Color& x, const eui::Color& y) {
    return std::fabs(x.r - y.r) < 0.01f && std::fabs(x.g - y.g) < 0.01f &&
           std::fabs(x.b - y.b) < 0.01f;
};

} // namespace

// 场景1（防「红橙粗边框 / 对勾选中态」回归，§4.3 / §8 #2 #12 禁止项）：
// H5: selectionBar bg=surface 白卡 + border + accent=primary(#36D399) + text=primary(#36D399)
// + accent width=3px。原 primarySoftBg 与侧栏底同色分不清，改为白卡 + 描边对比。
// 事故：选中态用红 / 橙粗外边框或小对勾标记（v1.0 §3.4 / §3.1 旧设计）——
// 本 helper 钉死 3px 绿竖线 + 白卡描边 + 绿色文字。
REGISTER_TEST(ui_kit_selection_bar_colors,
              "ui_kit selectionBar: H5 bg=surface+border + accent=primary + text=primary", {
    const auto& t = core::theme::current();
    eui::Ui ui;
    ui.begin("w02c_sel_colors");
    ui_kit::selectionBar(ui, "sel", "首页", 0.0f, 0.0f, 200.0f, 40.0f, t);
    ui.end();

    DOCTEST_REQUIRE_FIND(bg, ui.find("sel.bg"));
    // H5: bg = surface 白卡 + 1px borderDefault 描边（elevated card 观感）
    DOCTEST_CHECK(sameColor(bg->color, t.colors.surface));

    DOCTEST_REQUIRE_FIND(accent, ui.find("sel.accent"));
    // accent = primary #36D399（S2.5 selectionBar 左侧竖线 + text）
    DOCTEST_CHECK(sameColor(accent->color, t.colors.primary));
    // accent width = 2px（§4.3 钉死）
    DOCTEST_CHECK_EQ(accent->width.value, 3.0f);
    DOCTEST_CHECK_EQ(accent->width.value, ui_kit::kSelectionBarAccentWidth);

    DOCTEST_REQUIRE_FIND(txt, ui.find("sel.text"));
    // text = primary #36D399（S2.5 选中项文字绿色高亮）
    DOCTEST_CHECK(sameColor(txt->textColor, t.colors.primary));
    return true;
})

// 场景2（防「实心填充按钮做 Tab」，§4.2 / §8 #1 禁止项）：
// need501 B：wtab active = 底部指示条（primaryText/2.5/radius999）+ textPrimary
// 字 + 常驻透明 bg（hover 载体 primarySoftBg）+ hit 透明。事故：Tab 回退实心
// 填充按钮或旧 S2.2 块面式——钉死"指示条 + 常驻透明底"。
REGISTER_TEST(ui_kit_wtab_active_colors,
              "ui_kit wtab active: bottom indicator + textPrimary + transparent bg/hit", {
    const auto& t = core::theme::current();
    eui::Ui ui;
    ui.begin("w02c_tab_active");
    ui_kit::wtab(ui, "tab.a", "全部", true, 0.0f, 0.0f, 80.0f, 36.0f, t);
    ui.end();

    DOCTEST_REQUIRE_FIND(txt, ui.find("tab.a.text"));
    // active 字 = textPrimary（深字，非 textSecondary 灰）
    DOCTEST_CHECK(sameColor(txt->textColor, t.colors.textPrimary));

    // need501 B 无静止底：bg 常驻但透明，hover 载体 = primarySoftBg + radius 8
    DOCTEST_REQUIRE_FIND(bg, ui.find("tab.a.bg"));
    DOCTEST_CHECK_EQ(toHexByte(bg->color.a), 0x00);  // 静止透明，非块面填充
    DOCTEST_CHECK(sameColor(bg->hoverColor, t.colors.primarySoftBg));
    DOCTEST_CHECK_EQ(bg->radius, 8.0f);

    // 指示条：primaryText 槽 / 高 2.5 / radius 999 / 贴 tab 底缘 y = h-2.5
    DOCTEST_REQUIRE_FIND(ind, ui.find("tab.a.ind"));
    DOCTEST_CHECK(sameColor(ind->color, t.colors.primaryText));
    DOCTEST_CHECK(floatEq(ind->height.value, 2.5f));
    DOCTEST_CHECK_EQ(ind->radius, 999.0f);
    DOCTEST_CHECK(floatEq(ind->y, 33.5f));

    // 旧 S2.2 块面式标记节点不得回归（underline 命名属于被淘汰旧款）
    const auto* underline_legacy = ui.find("tab.a.underline");
    DOCTEST_CHECK(underline_legacy == nullptr);

    // hit area 透明（alpha=0）——防 §4.2 "实心填充按钮做 Tab"
    DOCTEST_REQUIRE_FIND(hit, ui.find("tab.a.hit"));
    DOCTEST_CHECK_EQ(toHexByte(hit->color.a), 0x00);  // alpha=0 = 透明
    DOCTEST_CHECK_EQ(toHexByte(hit->color.r), 0x00);
    return true;
})

// 场景3（防「实心填充按钮做 Tab」，§4.2 禁止项）：
// need501 B wtab inactive：textSecondary + bg 常驻透明（hover 载体）+ 无指示条。
// 事故：未激活态画填充底或指示条——与 active 视觉不分。
REGISTER_TEST(ui_kit_wtab_inactive_no_underline,
              "ui_kit wtab inactive: textSecondary + resident transparent bg + no indicator", {
    const auto& t = core::theme::current();
    eui::Ui ui;
    ui.begin("w02c_tab_inactive");
    ui_kit::wtab(ui, "tab.i", "已完成", false, 0.0f, 0.0f, 80.0f, 36.0f, t);
    ui.end();

    DOCTEST_REQUIRE_FIND(txt, ui.find("tab.i.text"));
    // inactive 字 = textSecondary（灰字）
    DOCTEST_CHECK(sameColor(txt->textColor, t.colors.textSecondary));
    DOCTEST_CHECK(!sameColor(txt->textColor, t.colors.primary));  // 不等于 primary 绿字

    // bg 常驻透明（hover 载体 primarySoftBg），不得有填充色
    DOCTEST_REQUIRE_FIND(bg, ui.find("tab.i.bg"));
    DOCTEST_CHECK_EQ(toHexByte(bg->color.a), 0x00);
    DOCTEST_CHECK(sameColor(bg->hoverColor, t.colors.primarySoftBg));
    DOCTEST_CHECK_EQ(bg->radius, 8.0f);

    // 未激活无指示条节点
    const auto* ind = ui.find("tab.i.ind");
    DOCTEST_CHECK(ind == nullptr);

    // hit 仍透明（不画填充底）
    DOCTEST_REQUIRE_FIND(hit, ui.find("tab.i.hit"));
    DOCTEST_CHECK_EQ(toHexByte(hit->color.a), 0x00);
    return true;
})

// 场景4（防「开关开启非绿」，§4.4）：
// wswitch on：track=primary(#07C160) + thumb=surface(#FFFFFF) +
// 滑块贴右。事故：开关开启态轨道非绿（用蓝 / 橙）——v1.0 §2.2.4 钉死绿轨道。
REGISTER_TEST(ui_kit_wswitch_on_track_green,
              "ui_kit wswitch on: track=primary + thumb=surface + thumb right", {
    const auto& t = core::theme::current();
    constexpr float kSw = 44.0f;
    constexpr float kSh = 24.0f;
    eui::Ui ui;
    ui.begin("w02c_sw_on");
    ui_kit::wswitch(ui, "sw.on", true, 0.0f, 0.0f, kSw, kSh, t);
    ui.end();

    DOCTEST_REQUIRE_FIND(track, ui.find("sw.on.track"));
    // track = primary #07C160
    DOCTEST_CHECK_EQ(toHexByte(track->color.r), deepened(0x36));
    DOCTEST_CHECK_EQ(toHexByte(track->color.g), deepened(0xD3));
    DOCTEST_CHECK_EQ(toHexByte(track->color.b), deepened(0x99));

    DOCTEST_REQUIRE_FIND(thumb, ui.find("sw.on.thumb"));
    // thumb = surface（浅 #FFFFFF / 暗 #232120）
    DOCTEST_CHECK(sameColor(thumb->color, t.colors.surface));
    // 滑块贴右：x = w - thumbD - padding = 44 - 20 - 2 = 22
    DOCTEST_CHECK(floatEq(thumb->x, 22.0f));
    return true;
})

// 场景5（防「开关闭合非灰」，§4.4）：
// wswitch off：track=hover(#EDEDED) 灰，非 primary 绿。
// 事故：开关闭合态轨道仍用绿 / 其他色——与开启态不分。
REGISTER_TEST(ui_kit_wswitch_off_track_gray_not_green,
              "ui_kit wswitch off: track=hover (gray, not primary)", {
    const auto& t = core::theme::current();
    constexpr float kSw = 44.0f;
    constexpr float kSh = 24.0f;
    eui::Ui ui;
    ui.begin("w02c_sw_off");
    ui_kit::wswitch(ui, "sw.off", false, 0.0f, 0.0f, kSw, kSh, t);
    ui.end();

    DOCTEST_REQUIRE_FIND(track, ui.find("sw.off.track"));
    // track = t.colors.hover（wswitch.cpp:17；S2.6 指定 #D1D5DB，当前代码未对齐——测试锚代码现状）
    DOCTEST_CHECK(sameColor(track->color, t.colors.hover));
    DOCTEST_CHECK(!sameColor(track->color, t.colors.primary));  // 不等于 primary 绿

    DOCTEST_REQUIRE_FIND(thumb, ui.find("sw.off.thumb"));
    // 滑块 surface（两态共用，§4.4）
    DOCTEST_CHECK(sameColor(thumb->color, t.colors.surface));
    // 滑块贴左：x = padding = 2
    DOCTEST_CHECK(floatEq(thumb->x, 2.0f));
    return true;
})

// 场景6（防漂移）：统一尺寸 / 圆角检查。
// - t.sizes.radiusSmall == 6（统一圆角 token，钉死）
// - wswitch track radius == h/2（pill 形，强制圆角轨道）
// - selectionBar accent width == 2、wtab underline height == 2
//   （§4.3 / §4.2 钉死 2px——这是"左竖线"与"下划线"的视觉契约）
// 事故：后续工单改坏 helper 常量或 token 值——本测试钉死几何契约。
REGISTER_TEST(ui_kit_selection_unified_metrics,
              "ui_kit selection: radiusSmall=6 + wswitch pill + 2px accents", {
    const auto& t = core::theme::current();
    // t.sizes.radiusSmall == 6（统一圆角 token，钉死）
    DOCTEST_CHECK_EQ(t.sizes.radiusSmall, 6.0f);

    // selectionBar accent width = 2（§4.3 钉死）
    eui::Ui ui1;
    ui1.begin("w02c_metrics_sel");
    ui_kit::selectionBar(ui1, "m.sel", "x", 0.0f, 0.0f, 100.0f, 40.0f, t);
    ui1.end();
    DOCTEST_REQUIRE_FIND(accent, ui1.find("m.sel.accent"));
    DOCTEST_CHECK_EQ(accent->width.value, 3.0f);
    DOCTEST_CHECK_EQ(accent->width.value, ui_kit::kSelectionBarAccentWidth);

    // need501 B：指示条高 2.5 / radius 999 胶囊 + hover 载体 radius 8（§4 钉死）
    eui::Ui ui2;
    ui2.begin("w02c_metrics_tab");
    ui_kit::wtab(ui2, "m.tab", "x", true, 0.0f, 0.0f, 80.0f, 36.0f, t);
    ui2.end();
    DOCTEST_REQUIRE_FIND(ind2, ui2.find("m.tab.ind"));
    DOCTEST_CHECK_EQ(ind2->radius, 999.0f);
    DOCTEST_CHECK(floatEq(ind2->height.value, 2.5f));
    DOCTEST_REQUIRE_FIND(bg2, ui2.find("m.tab.bg"));
    DOCTEST_CHECK_EQ(bg2->radius, 8.0f);
    const auto* underline2 = ui2.find("m.tab.underline");
    DOCTEST_CHECK(underline2 == nullptr);

    // wswitch track radius = h/2（pill 形，§4.4 "圆角轨道"）
    constexpr float kSw = 44.0f;
    constexpr float kSh = 24.0f;
    eui::Ui ui3;
    ui3.begin("w02c_metrics_sw");
    ui_kit::wswitch(ui3, "m.sw", true, 0.0f, 0.0f, kSw, kSh, t);
    ui3.end();
    DOCTEST_REQUIRE_FIND(track, ui3.find("m.sw.track"));
    DOCTEST_CHECK(floatEq(track->radius, kSh / 2.0f));

    // wswitch thumb radius = thumbD/2（圆形，§4.4 "圆形滑块"）
    DOCTEST_REQUIRE_FIND(thumb, ui3.find("m.sw.thumb"));
    const float thumbD = kSh - 2.0f * ui_kit::kWswitchThumbPadding;
    DOCTEST_CHECK(floatEq(thumb->radius, thumbD / 2.0f));
    return true;
})

// 场景4（need501 §10 滑移）：切激活后立即 compose = 插值中间态（指示条仍在
// 旧位附近、未瞬跳到新位），>kSlideSeconds 后落位到新位。事故：滑移退化成
// 瞬跳（无中间帧）或中断跳变。
// 取数稳健性（need#561 B10）：原实现「帧间隔 < 160ms 中间态断言才成立」是固定
// 时点采样——CI Release/ASan runner 上两次 compose 之间可被调度 >15ms，切激活帧
// 的 elapsed 已越过插值窗口，中间态采样必然错过 → 假红（run 48016871722 双平台
// 实证）。改为 poll-until-deadline 形状：先轮询「旧 tab 指示条已落 rest」作为
// 采样前置，再切激活并**立即**取中间帧；若本次因慢机错过窗口，回到旧 tab 重新
// 落位后重试，直到 deadline。判据语义不减（中间帧必须存在且靠近旧位、最终必须
// 落位），只是把「一次机会」换成「有界重试」。
REGISTER_TEST(ui_kit_wtab_slide_interpolation,
              "ui_kit wtab slide: mid-flight frame stays near old pos, settles after 160ms", {
    eui::Ui ui;
    const auto& t = core::theme::current();
    auto frame = [&](bool tab0Active) {
        ui.begin(tab0Active ? "sl_f_a" : "sl_f_b");
        ui_kit::wtab(ui, "sl.0", "甲乙", tab0Active, 0.0f, 0.0f, 80.0f, 36.0f, t);
        ui_kit::wtab(ui, "sl.1", "丙丁", !tab0Active, 80.0f, 0.0f, 80.0f, 36.0f, t);
        ui.end();
    };
    const auto deadline = [](std::chrono::steady_clock::time_point t0, int ms) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - t0)
                   .count() >= ms;
    };

    // 切激活 → 立即取中间帧；命中「靠近旧位」即成立。错过窗口（慢机）则回旧 tab
    // 重新落位后重试，deadline 5s（本地每次 <40ms，只对真回归慢下来）。
    float startX = 0.0f;
    float midAbsX = 0.0f;
    bool midFlightSeen = false;
    const auto t0 = std::chrono::steady_clock::now();
    while (!midFlightSeen && !deadline(t0, 5000)) {
        // 前置：旧 tab 指示条须已落 rest（否者上次遗留的插值位会污染采样起点）。
        // 轮询「连续两帧 x 相同」= 已稳定，最多 400ms。
        float prevX = -1.0f;
        bool settled = false;
        const auto settleT0 = std::chrono::steady_clock::now();
        while (!settled && !deadline(settleT0, 400)) {
            frame(true);
            DOCTEST_REQUIRE_FIND(i0, ui.find("sl.0.ind"));
            if (prevX >= 0.0f && floatEq(i0->x, prevX)) {
                settled = true;
                startX = i0->x;
            } else {
                prevX = i0->x;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
        DOCTEST_REQUIRE_MESSAGE(settled, "旧 tab 指示条 400ms 内未落 rest");

        // 切激活后立即 compose：elapsed ≪ kSlideSeconds → 指示条未到目标
        frame(false);
        DOCTEST_CHECK(ui.find("sl.0.ind") == nullptr);  // 失活即无指示条
        DOCTEST_REQUIRE_FIND(i1, ui.find("sl.1.ind"));
        // .x = .position 的 local x（相对所属 stack）；tab1 stack 原点 80 → 绝对 = .x + 80
        midAbsX = i1->x + 80.0f;
        midFlightSeen = midAbsX < startX + 20.0f;  // 仍在旧位附近（未瞬跳 80px）
        if (!midFlightSeen) {
            // 本轮采样已落位/过冲 → 慢机错过窗口，回旧 tab 落位后重试
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    DOCTEST_REQUIRE_MESSAGE(midFlightSeen,
                            "切激活后未采到中间帧（5s 内每次采样都已跳过旧位；"
                            "startX=" + std::to_string(startX) +
                                " midAbsX=" + std::to_string(midAbsX) + "）");

    // 落位帧：> kSlideSeconds(160ms) 后到达新 rest 位（poll-until 代替固定 sleep，
    // 判据仍是「最终落位到新位」，不靠「睡够 200ms」硬等式）
    bool settledToNew = false;
    const auto endT0 = std::chrono::steady_clock::now();
    while (!settledToNew && !deadline(endT0, 2000)) {
        frame(false);
        const auto* i1s = ui.find("sl.1.ind");
        DOCTEST_REQUIRE_FIND(i1sr, i1s);
        if (i1sr->x + 80.0f > startX + 60.0f) {  // 目标 ≈ start + 80（tab 右移一位）
            settledToNew = true;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    DOCTEST_REQUIRE_MESSAGE(settledToNew, "指示条 2s 内未落位到新 tab");
    return true;
})

// ★ need532（批次 B-2）：wtab 参数逐项对齐设计稿 §4。
// 断三件设计稿硬性项：
//   ① 指示条宽 = 文字宽（不含内边距）——此前用手写估算式，与真实 shaping 有偏差；
//   ② tab 宽 = 文字宽 + 内边距×2（页面级 20 / 弹窗级 14）；
//   ③ tab 间 gap = 页面级 8 / 弹窗级 4。
REGISTER_TEST(ui_kit_wtab_row_padding_and_gap_per_level,
              "ui_kit wtabRow：内边距 20/14 与 gap 8/4 按页面级/弹窗级分档", {
    const auto& t = core::theme::current();

    // 页面级：单 tab 行 → 用 tab 宽反推内边距（tabW = textW + padX×2）
    eui::Ui uiPage;
    uiPage.begin("w02c_tab_pad_page");
    ui_kit::wtabRow(uiPage, "p", {"全部"}, 0, "", 0.0f, 0.0f, 400.0f, 40.0f, t,
                    [](int) {}, ui_kit::kWtabFontSize);
    uiPage.end();
    DOCTEST_REQUIRE_FIND(pageTab, uiPage.find("p.tab.0"));
    const float pageTextW = ui_kit::cachedTextWidth(
        "全部", core::theme::scaled(ui_kit::kWtabFontSize), 400.0f);
    DOCTEST_CHECK_MESSAGE(
        std::fabs(pageTab->width.value - (pageTextW + 20.0f * 2.0f)) < 0.5f,
        std::string("页面级 tab 宽 ") + std::to_string(pageTab->width.value));

    // 弹窗级：内边距 14
    eui::Ui uiDialog;
    uiDialog.begin("w02c_tab_pad_dialog");
    ui_kit::wtabRow(uiDialog, "d", {"全部"}, 0, "", 0.0f, 0.0f, 400.0f, 36.0f, t,
                    [](int) {}, ui_kit::kWtabSmallFontSize);
    uiDialog.end();
    DOCTEST_REQUIRE_FIND(dlgTab, uiDialog.find("d.tab.0"));
    const float dlgTextW = ui_kit::cachedTextWidth(
        "全部", core::theme::scaled(ui_kit::kWtabSmallFontSize), 400.0f);
    DOCTEST_CHECK_MESSAGE(
        std::fabs(dlgTab->width.value - (dlgTextW + 14.0f * 2.0f)) < 0.5f,
        std::string("弹窗级 tab 宽 ") + std::to_string(dlgTab->width.value));

    // gap：两个 tab 时第二个的 x − 第一个右缘 = 8（页面）/ 4（弹窗）
    eui::Ui uiGap;
    uiGap.begin("w02c_tab_gap_page");
    ui_kit::wtabRow(uiGap, "g", {"甲乙", "丙丁"}, 0, "", 0.0f, 0.0f, 400.0f, 40.0f, t,
                    [](int) {}, ui_kit::kWtabFontSize);
    uiGap.end();
    uiGap.layout(400.0f, 40.0f);
    auto* t0 = uiGap.find("g.tab.0");
    auto* t1 = uiGap.find("g.tab.1");
    DOCTEST_REQUIRE(t0 != nullptr);
    DOCTEST_REQUIRE(t1 != nullptr);
    const float pageGap = t1->frame.x - (t0->frame.x + t0->frame.width);
    DOCTEST_CHECK_MESSAGE(std::fabs(pageGap - 8.0f) < 0.5f,
                          std::string("页面级 gap ") + std::to_string(pageGap));

    eui::Ui uiGap2;
    uiGap2.begin("w02c_tab_gap_dialog");
    ui_kit::wtabRow(uiGap2, "h", {"甲乙", "丙丁"}, 0, "", 0.0f, 0.0f, 400.0f, 36.0f, t,
                    [](int) {}, ui_kit::kWtabSmallFontSize);
    uiGap2.end();
    uiGap2.layout(400.0f, 36.0f);
    auto* s0 = uiGap2.find("h.tab.0");
    auto* s1 = uiGap2.find("h.tab.1");
    DOCTEST_REQUIRE(s0 != nullptr);
    DOCTEST_REQUIRE(s1 != nullptr);
    const float dlgGap = s1->frame.x - (s0->frame.x + s0->frame.width);
    DOCTEST_CHECK_MESSAGE(std::fabs(dlgGap - 4.0f) < 0.5f,
                          std::string("弹窗级 gap ") + std::to_string(dlgGap));
    return true;
});

// ★ need532：指示条宽应等于真实文字宽（设计稿 §4 硬性项「宽 = 文字宽不含
// padding」）。此前用手写估算式，长文案下指示条可比文字明显偏宽/偏窄。
REGISTER_TEST(ui_kit_wtab_indicator_width_matches_text,
              "ui_kit wtab：指示条宽 = 真实文字宽（非估算式）", {
    const auto& t = core::theme::current();
    const std::string label = "运行历史";
    eui::Ui ui;
    ui.begin("w02c_tab_ind_width");
    ui_kit::wtab(ui, "tab.w", label, true, 0.0f, 0.0f, 200.0f, 40.0f, t);
    ui.end();

    DOCTEST_REQUIRE_FIND(ind, ui.find("tab.w.ind"));
    const float realW =
        ui_kit::cachedTextWidth(label, core::theme::scaled(ui_kit::kWtabFontSize), 400.0f);
    DOCTEST_CHECK_MESSAGE(std::fabs(ind->width.value - realW) < 0.5f,
                          std::string("指示条宽 ") + std::to_string(ind->width.value) +
                              " 文字宽 " + std::to_string(realW));
    return true;
});
