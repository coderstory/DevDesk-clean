// 「网页终端」设置卡实现（need#490 W6；need#661 剥除验证链）。
// 卡高由 webAccessCardHeight 单一来源派生，卡片绘制按同一 layout() 摆位，防卡高与内容漂移。
// 对齐体系（need#2 设计 §3）：标签列 x=28 宽 110 / 值列 x=146 / 右缘锚点 w−28；
// 行高 44（表单）/32（信息）/28（分组标题），组内 8 / 组间 24。
// 垂直对齐一律 bug#565 口径：textH = fs×1.15 真实行高居中，禁 lineHeight(容器高)
// 撑满（EUI-NEO 行内基线自线盒顶排布，撑满会把字钉盒顶）。
#include "web_access_card.h"

#include "settings_ui_logic.h"

#include <core/component_theme.h>
#include <core/render/text.h>

#include <components/button.h>
#include <components/input.h>

#include <ui_kit/card.h>
#include <ui_kit/form_row.h>
#include <ui_kit/wswitch.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace module::settings {

namespace {

inline constexpr float kPadX = 28.0f;      // 内容左轨（与其余卡同口径）
inline constexpr float kSwitchW = 44.0f;
inline constexpr float kSwitchH = 24.0f;
inline constexpr float kRowForm = 44.0f;    // 表单/开关行
inline constexpr float kRowInfo = 32.0f;    // 信息行
inline constexpr float kRowGroup = 28.0f;   // 分组标题行
inline constexpr float kGapIn = 8.0f;       // 组内间距
inline constexpr float kGapGroup = 24.0f;   // 分组间距

// 卡内全部带位的单一来源（高度与绘制共用；后续调参只改这里）。
struct Layout {
    bool running = false;
    bool errorShown = false;
    float titleY = 0.0f;
    float hintY = 0.0f;
    float switchY = 0.0f;
    float errorY = -1.0f;
    float portY = 0.0f;
    float addrTitleY = 0.0f;
    float addrY = 0.0f;
    float height = 0.0f;
};

Layout layout(const core::WebAccessSnapshot& s, float cardW) {
    Layout l;
    l.running = s.running;
    l.errorShown = !s.error.empty() || s.bindState == core::WebBindState::Error;

    float y = roundFs(24.0f);
    l.titleY = y;
    y += roundFs(26.0f) + roundFs(8.0f);
    l.hintY = y;
    y += roundFs(18.0f) + roundFs(16.0f);
    l.switchY = y;
    y += roundFs(kRowForm);
    if (l.errorShown) {
        l.errorY = y;
        y += roundFs(kRowInfo);
    }
    l.portY = y;
    y += roundFs(kRowForm) + roundFs(kGapGroup);
    l.addrTitleY = y;
    y += roundFs(kRowGroup) + roundFs(kGapIn);
    l.addrY = y;
    // 地址行：每条地址一行（信息行高），最后一条下留 24 收底
    const std::size_t addrRows = s.addresses.empty() ? 1 : s.addresses.size();
    y += static_cast<float>(addrRows) * roundFs(kRowInfo) +
         static_cast<float>(addrRows - 1) * roundFs(kGapIn);
    l.height = y + roundFs(24.0f);
    return l;
}

void textLine(eui::Ui& ui, const std::string& id, float x, float y, float w,
              const std::string& text, float fontSize, float lineH,
              eui::Color color, bool wrap = false, int weight = 400) {
    ui.text(id)
        .position(x, y)
        .size(w, lineH)
        .text(text)
        .fontSize(fs(fontSize))
        .lineHeight(lineH)
        .fontWeight(weight)
        .wrap(wrap)
        .color(color)
        .maxWidth(w)
        .overflow(core::TextOverflow::Ellipsis)
        .clip()
        .build();
}

}  // namespace

float webAccessCardHeight(const core::WebAccessSnapshot& snapshot, float cardW) {
    return layout(snapshot, cardW).height;
}

void drawWebAccessCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();
    (void)h;
    const core::WebAccessSnapshot& s = in.webAccess;
    const Layout l = layout(s, w);
    const auto compTheme = core::theme::componentTokensWeChat(t);
    const float innerW = std::max(0.0f, w - 2.0f * kPadX);
    const float rightX = kPadX + innerW;  // 右缘锚点 = 卡宽 − 28

    ui.stack(id).size(w, args.h).content([&] {
        ui.rect(id + ".bg")
            .position(0.0f, 0.0f)
            .size(w, args.h)
            .color(ui_kit::cardSurface(t))
            .radius(t.sizes.radiusLarge)
            .shadow(components::theme::shadow(compTheme, 3.0f, 1.0f, 0.04f,
                                              0.02f))
            .border(1.0f, t.colors.borderDefault)
            .build();

        textLine(ui, id + ".title", kPadX, roundFs(l.titleY), innerW - 56.0f,
                 "网页终端", 19.0f, roundFs(26.0f), t.colors.textPrimary,
                 false, 600);
        textLine(ui, id + ".hint", kPadX, roundFs(l.hintY), innerW,
                 "开启后，同一局域网内的设备可访问本机终端。", 12.0f,
                 roundFs(18.0f), t.colors.textTertiary);

        // 开关行：label 15/500 落标签列 + 右缘锚定开关（开关只看服务真值，启动失败自动回弹）
        textLine(ui, id + ".switch.label", kPadX,
                 roundFs(l.switchY) + (roundFs(kRowForm) - roundFs(20.0f)) * 0.5f,
                 innerW - kSwitchW - 12.0f,
                 in.webStarting ? "正在开启…" : "启用网页终端", 15.0f,
                 roundFs(20.0f), t.colors.textPrimary, false, 500);
        ui_kit::wswitch(ui, id + ".sw", s.running, rightX - kSwitchW,
                        roundFs(l.switchY) +
                            (roundFs(kRowForm) - kSwitchH) * 0.5f,
                        kSwitchW, kSwitchH, t,
                        [f = a.applyWebAccessEnabled](bool v) { f(v); });

        // 错误行：服务启动失败（端口占用 / 无权限）透出人话原因
        if (l.errorShown) {
            textLine(ui, id + ".error", kPadX, roundFs(l.errorY), innerW,
                     s.error.empty() ? "服务启动失败，请查看日志"
                                     : s.error,
                     13.0f, roundFs(kRowInfo), t.colors.errorText);
        }

        // 端口行：110 栅格（formRow 内建）+ 右轨锚定；运行中只读，停止时可编辑 + 应用
        const std::string portText =
            in.webPortDraft.empty()
                ? (s.port > 0 ? std::to_string(s.port)
                              : (s.configuredPort > 0
                                     ? std::to_string(s.configuredPort)
                                     : std::string("7878")))
                : in.webPortDraft;
        ui_kit::formRow(
            ui, id + ".port", "端口", kPadX, roundFs(l.portY), innerW,
            roundFs(kRowForm),
            [&](eui::Ui& inner, float cx, float cy, float cw, float ch) {
                const float inputW = 96.0f;
                const float applyW = 64.0f;
                const float gap = 8.0f;
                const float ctlH = 32.0f;
                const float ctlY = cy + (ch - ctlH) * 0.5f;
                if (s.running) {
                    // bug#565：真实行高居中（lineHeight(ctlH) 撑满把字钉盒顶）
                    const float roH = fs(14.0f) * 1.15f;
                    const float hintH = fs(12.0f) * 1.15f;
                    textLine(inner, id + ".port.readonly", cx,
                             ctlY + (ctlH - roH) * 0.5f, 140.0f, portText,
                             14.0f, roH, t.colors.textPrimary);
                    textLine(inner, id + ".port.hint", cx + 148.0f,
                             ctlY + (ctlH - hintH) * 0.5f,
                             std::max(0.0f, cw - 148.0f),
                             "服务运行时不可修改", 12.0f, hintH,
                             t.colors.textTertiary);
                } else {
                    const float applyX = cx + cw - applyW;
                    const float inputX = applyX - gap - inputW;
                    components::input(inner, id + ".port.input")
                        .position(inputX, ctlY)
                        .size(inputW, ctlH)
                        .value(portText)
                        .placeholder("7878")
                        .fontSize(fs(13.0f))
                        .theme(compTheme)
                        .onChange([f = a.setWebPortDraft](const std::string& v) {
                            f(v);
                        })
                        .onEnter([f = a.applyWebPort] { f(); })
                        .onCancel([f = a.discardWebPortDraft] { f(); })
                        .build();
                    components::button(inner, id + ".port.apply")
                        .position(applyX, ctlY)
                        .size(applyW, ctlH)
                        .text("应用")
                        .fontSize(fs(13.0f))
                        .theme(compTheme, /*primary=*/true)
                        .radius(t.sizes.radius)
                        .onClick([f = a.applyWebPort] { f(); })
                        .build();
                    const bool hasFeedback = !in.webPortFeedback.empty();
                    const float fbH = fs(12.0f) * 1.15f;  // bug#565 真实行高居中
                    textLine(inner, id + ".port.feedback", cx,
                             ctlY + (ctlH - fbH) * 0.5f,
                             std::max(0.0f, inputX - gap - cx),
                             hasFeedback ? in.webPortFeedback
                                         : std::string("端口范围 1024–65535"),
                             12.0f, fbH,
                             hasFeedback && in.webPortFeedbackError
                                 ? t.colors.errorText
                                 : t.colors.textTertiary);
                }
            },
            t);

        // 地址列表（局域网地址；点击用系统浏览器打开）
        textLine(ui, id + ".addr.title", kPadX, roundFs(l.addrTitleY), innerW,
                 "访问地址", 13.0f, roundFs(kRowGroup), t.colors.textSecondary,
                 false, 600);
        const float lh = roundFs(kRowInfo);
        const float step = roundFs(kRowInfo + kGapIn);
        if (s.addresses.empty()) {
            textLine(ui, id + ".addr.empty", kPadX, roundFs(l.addrY), innerW,
                     s.running ? "未检测到局域网地址" : "开启后显示可访问地址", 13.0f,
                     lh, t.colors.textTertiary);
        } else {
            for (std::size_t i = 0; i < s.addresses.size(); ++i) {
                const std::string url = "http://" + s.addresses[i] + ":" +
                                        std::to_string(s.port > 0 ? s.port : s.configuredPort) +
                                        "/";
                const std::string addrId = id + ".addr." + std::to_string(i);
                ui.text(addrId)
                    .position(kPadX, roundFs(l.addrY) + step * static_cast<float>(i))
                    .size(innerW, lh)
                    .text(url)
                    .fontSize(fs(13.0f))
                    .lineHeight(lh)
                    .color(t.colors.primaryText)
                    .maxWidth(innerW)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .onClick([f = a.openWebAddress, url] {
                        if (f) f(url);
                    })
                    .build();
            }
        }
    }).build();
}

}  // namespace module::settings
