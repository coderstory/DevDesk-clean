// src/module_settings/web_access_card.cpp
// 「网页终端」设置卡实现（need#490 W6，need#2 整改，need#583 绑定面板重设计）。
// 面板状态机（need583 设计 §3）：S0 服务关 / S1 未绑定展开 / S2=S1+错误行 /
// S3 错码锁定 / S4 未绑定收起 / S5 已绑定；D1 解绑弹窗为模块级 overlay
//（drawWebUnbindConfirmDialog，由 settings_module compose 调）。
// 卡高由 webAccessCardHeight 单一来源派生，卡片绘制按同一 layout() 摆位，
// 防卡高与内容漂移。面板状态只读快照三槽（bindPanel/bindRemainingAttempts/
// bindLockUntil，模块每帧覆写），卡内除锁定剩余秒数展示外不读时钟。
// 对齐体系（need#2 设计 §3）：标签列 x=28 宽 110 / 值列 x=146 / 右缘锚点 w−28；
// 行高 44（表单）/32（信息）/28（分组标题），组内 8 / 组间 24。
// 垂直对齐一律 bug#565 口径：textH = fs×1.15 真实行高居中，禁 lineHeight(容器高)
// 撑满（EUI-NEO 行内基线自线盒顶排布，撑满会把字钉盒顶）。
#include "web_access_card.h"

#include "settings_ui_logic.h"

#include <core/component_theme.h>
#include <core/platform_info.h>
#include <core/render/text.h>
#include <core/time.h>

#include <eui/app.h>  // app::contentScale（QR 模块网格物理对齐；物理=逻辑×scale）

#include <components/button.h>
#include <components/input.h>

#include <ui_kit/card.h>
#include <ui_kit/dialog_form.h>
#include <ui_kit/dialog_shell.h>
#include <ui_kit/form_row.h>
#include <ui_kit/wswitch.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace module::settings {

namespace {

inline constexpr float kPadX = 28.0f;      // 内容左轨（与其余卡同口径）
inline constexpr float kQrBox = 160.0f;    // 二维码边长（设计 §3）
inline constexpr float kSwitchW = 44.0f;
inline constexpr float kSwitchH = 24.0f;
inline constexpr float kLabelW = ui_kit::kFormRowLabelWidth;  // 110 标签列
inline constexpr float kRowForm = 44.0f;    // 表单/开关行
inline constexpr float kRowInfo = 32.0f;    // 信息行
inline constexpr float kRowGroup = 28.0f;   // 分组标题行
inline constexpr float kGapIn = 8.0f;       // 组内间距
inline constexpr float kGapGroup = 24.0f;   // 分组间距
// need583 设计 §4.2：并排断点 560→672、左列下限 208→360（左列 360 + 右列 ≥280 + 列距 32）
inline constexpr float kBandMinW = 672.0f;  // 并排带最小内容宽（低于回落堆叠）
inline constexpr float kBandGap = 32.0f;    // 并排两列列距
inline constexpr float kLeftColMin = 360.0f;  // 左列（验证器绑定）下限
inline constexpr float kLeftColMax = 480.0f;  // 左列收缩上限
inline constexpr float kRightColMin = 280.0f; // 右列（自诊信息）min-width
// need583 设计 §4.3/§4.5/§4.6 几何
inline constexpr float kStepGapX = 20.0f;     // QR 右缘 → 步骤列左缘
inline constexpr float kStepRowH = 32.0f;   // 步骤行 / 说明行 / 跳过行高
inline constexpr float kStepCircle = 16.0f; // 序号圆直径
inline constexpr float kConfirmGapY = 12.0f; // QR 下缘 → 确认行
inline constexpr float kConfirmRowH = 40.0f; // 确认行 / 主钮高（§4.3）
inline constexpr float kBindBtnW = 96.0f;   // 确认绑定/开始绑定/解绑钮宽
inline constexpr float kErrRowH = 18.0f;    // 错误行 / 说明行高（§4.3）
inline constexpr float kBindInputMin = 120.0f;  // 六位码宽下限
inline constexpr float kBindInputMax = 200.0f;  // 六位码宽上限

std::string formatUnixTime(std::int64_t sec, const std::string& zeroText) {
    if (sec <= 0) return zeroText;
    std::tm tm{};
    ::core::time::localTime(static_cast<std::time_t>(sec), &tm);
    char buf[32] = {};
    if (std::strftime(buf, sizeof(buf), "%m-%d %H:%M", &tm) == 0) return "—";
    return buf;
}

std::string formatCountdown(int sec) {
    if (sec <= 0) return "00:00";
    char buf[16] = {};
    std::snprintf(buf, sizeof(buf), "%02d:%02d", sec / 60, sec % 60);
    return buf;
}

// 卡内全部带位的单一来源（高度与绘制共用；后续调参只改这里）。
struct Layout {
    bool running = false;
    bool errorShown = false;
    bool fwHint = false;
    bool stacked = false;      // 并排带回落上下堆叠（innerW < 672）
    bool qrPanel = false;      // S1/S3：QR+步骤+确认行
    bool bindErr = false;      // S2 错误行（错码可重试）
    bool locked = false;       // S3 锁定（锁定文案行替换错误行）
    bool s4 = false;           // S4 收起
    bool s5 = false;           // S5 已绑定
    float titleY = 0.0f;
    float hintY = 0.0f;
    float switchY = 0.0f;
    float errorY = -1.0f;
    float portY = 0.0f;
    float bandY = 0.0f;        // 并排带顶（两分组标题基线）
    float leftW = 0.0f;        // 左列宽（并排 clamp[360,480]；堆叠 = 全宽）
    float bindTitleY = 0.0f;
    float qrY = -1.0f;
    float step1Y = -1.0f;
    float step2Y = -1.0f;
    float stepNoteY = -1.0f;
    float confirmY = -1.0f;    // 确认行（input+主钮）
    float bindErrY = -1.0f;    // 错误行 / 锁定文案行（互斥同位）
    float skipY = -1.0f;       // 跳过行
    float s4RowY = -1.0f;      // S4 状态行
    float s4HintY = -1.0f;     // S4 说明行
    float s5Y = -1.0f;         // S5 状态行（三行+解绑钮自此派生）
    float bindEmptyY = -1.0f;  // 服务关闭占位
    float leftH = 0.0f;        // 左列内容高
    float diagTitleY = 0.0f;
    float diagY = 0.0f;
    float fwY = -1.0f;
    float diagH = 0.0f;
    float height = 0.0f;
};

float infoRowsH(int rows) {
    return static_cast<float>(rows) * roundFs(kRowInfo) +
           static_cast<float>(rows - 1) * roundFs(kGapIn);
}

Layout layout(const core::WebAccessSnapshot& s, float cardW) {
    Layout l;
    l.running = s.running;
    l.errorShown = !s.error.empty() || s.bindState == core::WebBindState::Error;
    l.fwHint = core::platform_info::osName() == "Windows";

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
    l.bandY = y;

    // 并排/堆叠分支（need583 设计 §4.2）：innerW = 卡宽−56，<672 回落上下堆叠
    const float innerW = std::max(0.0f, cardW - 2.0f * kPadX);
    l.stacked = innerW < kBandMinW;
    l.leftW = l.stacked
                  ? innerW
                  : std::clamp(innerW - kBandGap - kRightColMin, kLeftColMin,
                               kLeftColMax);

    l.bindTitleY = l.bandY;
    float contentY = l.bandY + roundFs(kRowGroup) + roundFs(kGapIn);

    // 左列：验证器绑定（面板状态机三槽由模块覆写；running=false → S0 单行）
    l.locked = l.running && s.bindPanel == core::WebBindPanelState::Locked;
    l.bindErr = l.running &&
                s.bindPanel == core::WebBindPanelState::Unbound &&
                (s.bindRemainingAttempts < kWebBindMaxAttempts ||
                 s.bindCodeIncomplete);
    l.qrPanel = (l.running &&
                 s.bindPanel == core::WebBindPanelState::Unbound) || l.locked;
    l.s4 = l.running && !l.qrPanel &&
           s.bindPanel == core::WebBindPanelState::UnboundCollapsed;
    l.s5 = l.running && s.bindPanel == core::WebBindPanelState::Bound;

    if (l.qrPanel) {
        // S1/S3 几何同构（§4.3/§4.4）：QR(160)+步骤列并排，确认行/错误行顺排
        l.qrY = contentY;
        l.step1Y = contentY;
        l.step2Y = l.step1Y + roundFs(kStepRowH) + roundFs(kGapIn);
        l.stepNoteY = l.step2Y + roundFs(kStepRowH) + roundFs(kGapIn);
        l.confirmY = l.qrY + roundFs(kQrBox) + roundFs(kConfirmGapY);
        float y2 = l.confirmY + roundFs(kConfirmRowH);
        if (l.bindErr || l.locked) {
            l.bindErrY = y2 + roundFs(kGapIn);
            y2 = l.bindErrY + roundFs(kErrRowH);
        }
        l.skipY = y2 + roundFs(kGapIn);
        y2 = l.skipY + roundFs(kStepRowH);
        l.leftH = y2 - contentY;
    } else if (l.s4) {
        // S4（§4.5）：状态行 40 + 说明行 18
        l.s4RowY = contentY;
        l.s4HintY = l.s4RowY + roundFs(kConfirmRowH) + roundFs(kGapIn);
        l.leftH = l.s4HintY + roundFs(kErrRowH) - contentY;
    } else if (l.s5) {
        // S5（§4.6）：状态行 32 + 时间行 32 + 说明行 18 + 解绑钮 40（146 含行距）
        l.s5Y = contentY;
        const float y2 = contentY + roundFs(kRowInfo) + roundFs(kGapIn) +
                        roundFs(kRowInfo) + roundFs(kGapIn) + roundFs(kErrRowH) +
                        roundFs(kGapIn) + roundFs(kConfirmRowH);
        l.leftH = y2 - contentY;
    } else {
        l.bindEmptyY = contentY;
        l.leftH = roundFs(kRowInfo);
    }

    // 右列：自诊信息（堆叠时下移一个左列高 + 组间 24）
    if (l.stacked) {
        l.diagTitleY = l.bandY + roundFs(kRowGroup) + roundFs(kGapIn) +
                       l.leftH + roundFs(kGapGroup);
        l.diagY = l.diagTitleY + roundFs(kRowGroup) + roundFs(kGapIn);
    } else {
        l.diagTitleY = l.bandY;
        l.diagY = contentY;
    }
    float y3 = l.diagY + infoRowsH(3);
    if (l.fwHint) {
        l.fwY = y3 + roundFs(kGapIn);
        y3 = l.fwY + roundFs(18.0f) * 2.0f;  // 12px 提示最多 2 行
    }
    l.diagH = y3 - l.diagY;

    l.height = l.stacked
                   ? l.diagY + l.diagH + roundFs(24.0f)
                   : l.bandY + roundFs(kRowGroup) + roundFs(kGapIn) +
                         std::max(l.leftH, l.diagH) + roundFs(24.0f);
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

// bug#565 口径：真实行高（fs×1.15）在 rowH 行盒内垂直居中——lineHeight(行盒高)
// 撑满是假居中（EUI-NEO 行内基线自线盒顶排布，字被钉顶）。
void textLineCentered(eui::Ui& ui, const std::string& id, float x,
                      float rowTop, float w, const std::string& text,
                      float fontSize, float rowH, eui::Color color,
                      int weight = 400) {
    const float textH = fs(fontSize) * 1.15f;
    textLine(ui, id, x, rowTop + (roundFs(rowH) - textH) * 0.5f, w, text,
             fontSize, textH, color, false, weight);
}

} // namespace

std::string sanitizeWebBindCode(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char c : raw) {
        if (c >= '0' && c <= '9' && out.size() < 6) out.push_back(c);
    }
    return out;
}

core::WebBindPanelState classifyWebBindPanel(const core::WebAccessSnapshot& s,
                                             const WebBindPanelState& panel,
                                             std::int64_t nowSec) {
    if (s.bindTime > 0) return core::WebBindPanelState::Bound;
    if (panel.lockUntil > nowSec) return core::WebBindPanelState::Locked;
    return panel.dismissed ? core::WebBindPanelState::UnboundCollapsed
                           : core::WebBindPanelState::Unbound;
}

void applyWebBindConfirmError(WebBindPanelState& panel,
                              const std::string& errorCode, std::int64_t nowSec) {
    if (errorCode == "bad_code") {
        panel.remainingAttempts = std::max(0, panel.remainingAttempts - 1);
        return;
    }
    if (errorCode == "bind_invalid") {
        panel.remainingAttempts = 0;
        panel.lockUntil = nowSec + kWebBindLockSec;
    }
    // 其余错误码（bad_token/no_token/persist_failed）：面板不动——调用方走头区
    // 服务错误行 + 重新生成密钥（设计 §6 S1：面板内不设独立错误分支）。
}

float webAccessCardHeight(const core::WebAccessSnapshot& snapshot,
                          float cardW) {
    return layout(snapshot, cardW).height;
}

void drawWebAccessCard(const CardDrawArgs& args) {
    eui::Ui& ui = args.ui;
    const std::string& id = args.id;
    const float w = args.w;
    const core::theme::Tokens& t = args.t;
    const SettingsCardsIn& in = args.in;
    const SettingsCardActions& a = args.a;
    const core::WebAccessSnapshot& s = in.webAccess;
    const Layout l = layout(s, w);
    const auto compTheme = core::theme::componentTokensWeChat(t);
    const float innerW = std::max(0.0f, w - 2.0f * kPadX);
    const float rightX = kPadX + innerW;  // 右缘锚点 = 卡宽 − 28

    const float leftRight = kPadX + l.leftW;  // 左列右缘（带内右轨）
    const float diagX = l.stacked ? kPadX : leftRight + kBandGap;
    const float diagW = l.stacked ? innerW : innerW - l.leftW - kBandGap;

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

        // 并排带：验证器绑定（左列）｜ 自诊信息（右列），分组标题同基线顶对齐
        textLine(ui, id + ".bind.title", kPadX, roundFs(l.bindTitleY), l.leftW,
                 "验证器绑定", 13.0f, roundFs(kRowGroup), t.colors.textSecondary,
                 false, 600);
        textLine(ui, id + ".diag.title", diagX, roundFs(l.diagTitleY), diagW,
                 "自诊信息", 13.0f, roundFs(kRowGroup), t.colors.textSecondary,
                 false, 600);

        if (l.qrPanel) {
            const bool hasQr = s.qrSize > 0 &&
                               s.qrMatrix.size() >=
                                   static_cast<std::size_t>(s.qrSize) *
                                       static_cast<std::size_t>(s.qrSize);
            if (hasQr) {
                // 模块网格对齐物理像素（物理 = 逻辑 × app::contentScale()，EUI-NEO
                // app.h 契约）：模块宽取整物理像素，段 rect 边界一律按「物理整数 ÷
                // scale」回逻辑——模块边界全落物理整像素，AA 面积最小化；相邻段共享
                // 边界取同一物理值，除回逻辑后浮点相同 → 零缝隙。逻辑模块宽（box/
                // total）必为小数，边界各 AA 一道灰边，解码器对定位图形连续性极敏
                // 感而拒识。盒宽取 floor（整盒 ≤ 预留 160 槽，四舍五入可上溢吃掉右
                // 侧说明列）；取整方向不影响对齐性质。
                const float qrScale = app::contentScale();
                constexpr int kQuiet = 4;  // 4 模块静区
                const int total = s.qrSize + kQuiet * 2;
                const float boxPx = std::floor(kQrBox * qrScale);
                const int modPx =
                    std::max(1, static_cast<int>(boxPx) / total);
                const float box = static_cast<float>(modPx * total) / qrScale;
                const float mod = static_cast<float>(modPx) / qrScale;
                // 码盒角点同口径对齐（kPadX×scale 必为小数）：整盒落网格
                const float qrX = std::round(kPadX * qrScale) / qrScale;
                const float qrY = std::round(roundFs(l.qrY) * qrScale) / qrScale;
                ui.rect(id + ".qr.bg")
                    .position(qrX, qrY)
                    .size(box, box)
                    .color(eui::Color{1.0f, 1.0f, 1.0f, 1.0f})
                    .radius(t.sizes.radiusSmall)
                    .border(1.0f, t.colors.borderDefault)
                    .build();
                // 相邻暗模块必须合并为一个 rect 再绘制（行游程 + 纵向同宽段合
                // 并）。逐模块独立 rect 在共享边上各留一道 AA 羽化，alpha 叠合
                // 成后定位图形的连续暗边每模块出现一个浅色缺口，手机解码器对定位
                // 图形连续性极敏感而拒识。rect id 取暗块首模块 r0.c0——(0,0) 是
                // 定位图形角点恒为暗，探针/单测的 qr.m.0.0 断言依赖此契约。
                const auto darkAt = [&s](int r, int c) {
                    return s.qrMatrix[static_cast<std::size_t>(r) *
                                         static_cast<std::size_t>(s.qrSize) +
                                     static_cast<std::size_t>(c)] != 0;
                };
                struct DarkSeg { int r0, c0, r1, c1; };  // 模块半开区
                struct OpenSeg { int r0, c0, c1; };       // 延续中的段（r1=闭合行）
                std::vector<OpenSeg> open;
                std::vector<DarkSeg> segs;
                for (int r = 0; r < s.qrSize; ++r) {
                    std::vector<std::pair<int, int>> runs;  // 本行暗游程 (c0,c1)
                    int c = 0;
                    while (c < s.qrSize) {
                        if (darkAt(r, c)) {
                            const int c0 = c;
                            while (c < s.qrSize && darkAt(r, c)) ++c;
                            runs.emplace_back(c0, c);
                        } else {
                            ++c;
                        }
                    }
                    for (auto it = open.begin(); it != open.end();) {
                        const bool cont = std::any_of(
                            runs.begin(), runs.end(),
                            [&it](const std::pair<int, int>& k) {
                                return k.first == it->c0 && k.second == it->c1;
                            });
                        if (!cont) {
                            segs.push_back(DarkSeg{it->r0, it->c0, r, it->c1});
                            it = open.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    for (const auto& k : runs) {
                        const bool known = std::any_of(
                            open.begin(), open.end(),
                            [&k](const OpenSeg& o) {
                                return o.c0 == k.first && o.c1 == k.second;
                            });
                        if (!known)
                            open.push_back(OpenSeg{r, k.first, k.second});
                    }
                }
                for (const OpenSeg& o : open)
                    segs.push_back(DarkSeg{o.r0, o.c0, s.qrSize, o.c1});
                for (const DarkSeg& d : segs) {
                    // 边界按物理整数回逻辑（qrX + k×modPx ÷ scale）：同一 k 必同值
                    ui.rect(id + ".qr.m." + std::to_string(d.r0) + "." +
                            std::to_string(d.c0))
                        .position(qrX + static_cast<float>(d.c0 + kQuiet) * mod,
                                  qrY + static_cast<float>(d.r0 + kQuiet) * mod)
                        .size(static_cast<float>(d.c1 - d.c0) * mod,
                              static_cast<float>(d.r1 - d.r0) * mod)
                        .color(eui::Color{0.0f, 0.0f, 0.0f, 1.0f})
                        .build();
                }
            } else {
                ui.rect(id + ".qr.placeholder")
                    .position(kPadX, roundFs(l.qrY))
                    .size(roundFs(kQrBox), roundFs(kQrBox))
                    .color(t.colors.hover)
                    .radius(t.sizes.radiusSmall)
                    .border(1.0f, t.colors.borderDefault)
                    .build();
                textLine(ui, id + ".qr.placeholder.text", kPadX + 16.0f,
                         roundFs(l.qrY) + roundFs(64.0f),
                         roundFs(kQrBox) - 32.0f, "二维码生成中…", 12.0f,
                         roundFs(20.0f), t.colors.textTertiary, true);
            }
            // 步骤列（§4.3）：QR 右缘+20；序号圆 16 淡底 + 步骤文字 13/500
            const float colX = kPadX + roundFs(kQrBox) + kStepGapX;
            const float colW = std::max(0.0f, leftRight - colX);
            const auto stepRow = [&](const std::string& suffix, float rowY,
                                      const std::string& num,
                                      const std::string& text) {
                ui.rect(id + ".step" + suffix + ".circle")
                    .position(colX,
                              roundFs(rowY) + (roundFs(kStepRowH) -
                                               roundFs(kStepCircle)) * 0.5f)
                    .size(roundFs(kStepCircle), roundFs(kStepCircle))
                    .color(t.colors.primarySoftBg)
                    .radius(roundFs(kStepCircle) * 0.5f)
                    .build();
                textLineCentered(ui, id + ".step" + suffix + ".num", colX,
                                 roundFs(rowY), roundFs(kStepCircle), num,
                                 11.0f, kStepCircle, t.colors.accentText, 600);
                textLineCentered(ui, id + ".step" + suffix + ".text",
                                 colX + roundFs(kStepCircle) + kGapIn,
                                 roundFs(rowY),
                                 std::max(0.0f, colW - kStepCircle - kGapIn),
                                 text, 13.0f, kStepRowH, t.colors.textPrimary,
                                 500);
            };
            stepRow("1", l.step1Y, "1", "用验证器 App 扫二维码");
            stepRow("2", l.step2Y, "2", "输入 App 上显示的 6 位数字");
            textLineCentered(ui, id + ".step.note", colX, roundFs(l.stepNoteY),
                             colW, "微信、Google 等验证器 App 均可", 12.0f,
                             kStepRowH, t.colors.textTertiary);

            // 确认行（§4.3）：六位码 input + 确认绑定主钮（右锚列右轨）
            const float inputW =
                std::clamp(l.leftW - kBindBtnW - kGapIn, kBindInputMin,
                           kBindInputMax);
            const float btnX = leftRight - kBindBtnW;
            const bool codeReady = in.webBindCode.size() == 6;
            if (l.locked) {
                // S3（§4.4）：input 同 disabled 规格——input 无 disabled 态，
                // 以静态同构盒呈现（灰底/淡边/禁字，非交互即不可输入）
                ui.rect(id + ".code.lockbox")
                    .position(kPadX, roundFs(l.confirmY))
                    .size(inputW, roundFs(kConfirmRowH))
                    .color(t.colors.surfaceElevated)
                    .radius(t.sizes.radius)
                    .border(1.0f, t.colors.borderMuted)
                    .build();
                textLineCentered(ui, id + ".code.locktext", kPadX,
                                 roundFs(l.confirmY), inputW, "已锁定", 16.0f,
                                 kConfirmRowH, t.colors.textDisabled);
            } else {
                components::input(ui, id + ".code.input")
                    .position(kPadX, roundFs(l.confirmY))
                    .size(inputW, roundFs(kConfirmRowH))
                    .value(in.webBindCode)
                    .placeholder("输入 6 位数字")
                    .fontSize(fs(16.0f))
                    .theme(compTheme)
                    .onChange([f = a.setWebBindCode](const std::string& v) {
                        f(sanitizeWebBindCode(v));
                    })
                    .onEnter([f = a.confirmWebBinding] { f(); })
                    .onCancel([f = a.discardWebBindCode] { f(); })
                    .build();
            }
            const bool confirmEnabled = !l.locked && codeReady;
            auto confirmBtn = components::button(ui, id + ".bind.confirm")
                                  .position(btnX, roundFs(l.confirmY))
                                  .size(kBindBtnW, roundFs(kConfirmRowH))
                                  .text("确认绑定")
                                  .fontSize(fs(14.0f))
                                  .radius(t.sizes.radius);
            if (confirmEnabled) {
                confirmBtn.theme(compTheme, /*primary=*/true);
            } else {
                // 未就绪档（§4.3 视觉：底 surfaceElevated、边 borderMuted、字
                // textDisabled）——只降视觉不置 element disabled：禁用元素点击
                // 零派发，用户点了没反应即报障「啥提示都没」；保持可点让
                // confirmWebBinding 的短码守卫给出可见提示（bug#588）。
                confirmBtn
                    .colors(t.colors.surfaceElevated, t.colors.surfaceElevated,
                            t.colors.surfaceElevated)
                    .border(1.0f, t.colors.borderMuted)
                    .textColor(t.colors.textDisabled)
                    .disabledTextColor(t.colors.textDisabled);
            }
            confirmBtn.onClick([f = a.confirmWebBinding] { f(); }).build();

            // 错误行（S2）/ 锁定文案行（S3）：同位互斥
            if (l.locked) {
                const int lockRem = static_cast<int>(std::max<std::int64_t>(
                    0, s.bindLockUntil - ::core::time::nowUnix()));
                textLineCentered(
                    ui, id + ".bind.lock", kPadX, roundFs(l.bindErrY), l.leftW,
                    "尝试次数过多，已锁定 · " + formatCountdown(lockRem),
                    12.0f, kErrRowH, t.colors.errorText);
            } else if (l.bindErr) {
                const int n = s.bindRemainingAttempts;
                // bug#588：短码守卫提示与错码行同位互斥呈现
                if (s.bindCodeIncomplete && n >= kWebBindMaxAttempts) {
                    textLineCentered(ui, id + ".bind.err", kPadX,
                                     roundFs(l.bindErrY), l.leftW,
                                     "请输入 6 位数字后再确认", 12.0f, kErrRowH,
                                     t.colors.errorText);
                } else {
                    const std::string tail =
                        n <= 1 ? std::string("（最后 1 次尝试）")
                                : "（还剩 " + std::to_string(n) + " 次）";
                    textLineCentered(ui, id + ".bind.err", kPadX,
                                     roundFs(l.bindErrY), l.leftW,
                                     "验证码不对，请对照 App 重输" + tail, 12.0f,
                                     kErrRowH, t.colors.errorText);
                }
            }

            // 跳过行（§4.3）：文字钮——透明底、hover 浅染 + 字色 accentText
            if (!l.locked) {
                components::ButtonStyle skipStyle(compTheme, /*primary=*/false);
                skipStyle.normal = eui::Color{0.0f, 0.0f, 0.0f, 0.0f};
                skipStyle.hover = t.colors.hover;
                skipStyle.pressed = t.colors.active;
                skipStyle.text = t.colors.textSecondary;
                skipStyle.textHover = t.colors.accentText;
                skipStyle.border = {};
                skipStyle.radius = t.sizes.radius;
                components::button(ui, id + ".bind.skip")
                    .position(kPadX, roundFs(l.skipY))
                    .size(150.0f, roundFs(kStepRowH))
                    .text("暂不绑定，稍后再说")
                    .fontSize(fs(13.0f))
                    .style(skipStyle)
                    .onClick([f = a.skipWebBinding] { f(); })
                    .build();
            }
        } else if (l.s4) {
            // S4（§4.5）：状态行（文字 13 居中 + 右锚「开始绑定」次钮）+ 说明行
            textLineCentered(ui, id + ".s4.text", kPadX, roundFs(l.s4RowY),
                             std::max(0.0f, l.leftW - kBindBtnW - kGapIn),
                             "尚未绑定——网页登录暂不需要动态码", 13.0f,
                             kConfirmRowH, t.colors.textSecondary);
            components::button(ui, id + ".s4.start")
                .position(leftRight - kBindBtnW, roundFs(l.s4RowY))
                .size(kBindBtnW, roundFs(kConfirmRowH))
                .text("开始绑定")
                .fontSize(fs(14.0f))
                .theme(compTheme, /*primary=*/false)
                .radius(t.sizes.radius)
                .onClick([f = a.startWebBinding] { f(); })
                .build();
            textLineCentered(ui, id + ".s4.hint", kPadX, roundFs(l.s4HintY),
                             l.leftW, "绑定后，网页登录需输入验证器 6 位码",
                             12.0f, kErrRowH, t.colors.textTertiary);
        } else if (l.s5) {
            // S5（§4.6）：状态点+状态字 / 绑定时间 / 说明 / 解绑钮（右锚列右轨）。
            // 左列「最近登录」行已删（右列自诊同名字段去重，need583 §4.6 删除项）
            const float dotY =
                roundFs(l.s5Y) + (roundFs(kRowInfo) - 8.0f) * 0.5f;
            ui.rect(id + ".bind.dot")
                .position(kPadX, dotY)
                .size(8.0f, 8.0f)
                .color(t.colors.success)
                .radius(4.0f)
                .build();
            textLineCentered(ui, id + ".bind.state", kPadX + 8.0f + kGapIn,
                             roundFs(l.s5Y),
                             std::max(0.0f, l.leftW - 16.0f - kGapIn),
                             "验证器已绑定", 13.0f, kRowInfo,
                             t.colors.successText, 500);
            textLineCentered(ui, id + ".bind.time", kPadX,
                             roundFs(l.s5Y) + roundFs(kRowInfo + kGapIn),
                             l.leftW,
                             "绑定时间：" + formatUnixTime(s.bindTime, "—"),
                             13.0f, kRowInfo, t.colors.textSecondary);
            textLineCentered(
                ui, id + ".bind.hint", kPadX,
                roundFs(l.s5Y) + roundFs(2.0f * (kRowInfo + kGapIn)), l.leftW,
                "网页登录时需输入验证器 6 位码", 12.0f, kErrRowH,
                t.colors.textTertiary);
            const float unbindY =
                roundFs(l.s5Y) +
                roundFs(2.0f * (kRowInfo + kGapIn) + kErrRowH + kGapIn);
            // 解绑（危险钮三态：底 error / hover errorActionHover / 按下
            // errorActionPressed，need583 §4.6）
            components::button(ui, id + ".unbind")
                .position(leftRight - kBindBtnW, unbindY)
                .size(kBindBtnW, roundFs(kConfirmRowH))
                .text("解绑")
                .fontSize(fs(13.0f))
                .colors(t.colors.error, t.colors.errorActionHover,
                        t.colors.errorActionPressed)
                .textColor(eui::Color{1.0f, 1.0f, 1.0f, 1.0f})
                .radius(t.sizes.radius)
                .onClick([f = a.requestRevokeBinding] { f(); })
                .build();
            // 旧内联确认行（confirm.text/yes/no）已由 D1 弹窗替代（need583 §4.8），
            // 本卡不再渲染 confirm.* 节点（探针/单测负向契约）
        } else {
            // S0（§4.7）：服务关闭单行占位（旧文案「开启后在此显示二维码」退役）
            textLine(ui, id + ".bind.empty", kPadX, roundFs(l.bindEmptyY),
                     l.leftW, "开启网页终端后可在此绑定", 13.0f,
                     roundFs(kRowInfo), t.colors.textTertiary);
        }

        // 自诊区：label-value 两列式（label 落 110 列，值列随右列栅格）
        const float diagLabelW = kLabelW;
        const float diagValueX = diagX + diagLabelW + kGapIn;
        const float diagValueW = std::max(0.0f, diagW - diagLabelW - kGapIn);
        const float d1 = roundFs(l.diagY);
        const float lh = roundFs(kRowInfo);
        const float step = roundFs(kRowInfo + kGapIn);
        textLine(ui, id + ".diag.port.label", diagX, d1, diagLabelW,
                 "监听地址", 13.0f, lh, t.colors.textSecondary);
        textLine(ui, id + ".diag.port", diagValueX, d1, diagValueW,
                 s.running ? "0.0.0.0:" + std::to_string(s.port) +
                                 "（局域网可见）"
                           : std::string("未监听"),
                 13.0f, lh, t.colors.textPrimary);
        textLine(ui, id + ".diag.online.label", diagX, d1 + step, diagLabelW,
                 "在线设备", 13.0f, lh, t.colors.textSecondary);
        textLine(ui, id + ".diag.online", diagValueX, d1 + step, diagValueW,
                 std::to_string(s.onlineCount), 13.0f, lh,
                 t.colors.textPrimary);
        textLine(ui, id + ".diag.last.label", diagX, d1 + step * 2.0f,
                 diagLabelW, "最近登录", 13.0f, lh, t.colors.textSecondary);
        textLine(ui, id + ".diag.last", diagValueX, d1 + step * 2.0f,
                 diagValueW, formatUnixTime(s.lastLogin, "从未登录"), 13.0f,
                 lh, t.colors.textPrimary);
        if (l.fwHint) {
            textLine(ui, id + ".diag.firewall", diagX, roundFs(l.fwY), diagW,
                     "手机连不上？若为首次启动，请在 Windows 防火墙中允许 "
                     "DevDesk 访问专用网络。",
                     12.0f, roundFs(18.0f) * 2.0f, t.colors.warningText, true);
        }
    }).build();
}

void drawWebUnbindConfirmDialog(eui::Ui& ui, const eui::Screen& screen,
                                const core::theme::Tokens& t, bool open,
                                const std::function<void()>& onConfirm,
                                const std::function<void()>& onCancel) {
    if (!open) return;
    // D1（need583 设计 §4.8）：标准壳 Compact 420×240；Esc/遮罩/取消三路径同效
    //（壳 onOpenChange(false) 与 cancel.onClick 都走 onCancel）
    ui_kit::DialogShellSpec shell;
    shell.id = "settings.web.unbind";
    shell.width = ui_kit::DialogWidth::Compact;
    shell.height = 240.0f;
    shell.open = true;
    shell.title = "解绑验证器？";
    shell.cancel = {"取消", onCancel};
    shell.confirm = {"解绑", onConfirm};
    shell.dangerConfirm = true;
    shell.onOpenChange = [onCancel](bool v) {
        if (!v) onCancel();
    };
    ui_kit::drawDialogShell(
        ui, screen, shell, t, core::theme::componentTokensWeChat(t),
        [&](const ui_kit::DialogContentArea& area) {
            const float bodyH = roundFs(28.0f);
            ui_kit::drawDialogText(
                ui, "settings.web.unbind.body1",
                area.w + ui_kit::kDialogBodyInsetX,
                "解绑后所有网页登录立即失效，需要重新绑定才能继续使用动态码。",
                fs(14.0f), t.colors.textPrimary,
                {.x = area.x, .y = area.y, .height = bodyH, .lineHeight = bodyH,
                 .wrap = true});
            ui_kit::drawDialogText(
                ui, "settings.web.unbind.body2",
                area.w + ui_kit::kDialogBodyInsetX,
                "下次绑定将生成新密钥，手机验证器里的旧条目自动作废。",
                fs(14.0f), t.colors.textSecondary,
                {.x = area.x, .y = area.y + bodyH + roundFs(kGapIn),
                 .height = bodyH, .lineHeight = bodyH, .wrap = true});
        });
}

} // namespace module::settings
