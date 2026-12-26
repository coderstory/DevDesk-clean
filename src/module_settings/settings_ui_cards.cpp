// settings 模块 7 张卡（+ GitHub Sync 卡在 github_sync_card.cpp，共 8 卡）：每个可见
// 区域一个自由函数，吃 CardDrawArgs。元素 event 回调一律按值捕获 std::function——
// 元素树比一帧活得久，捕引用会悬垂。
// 卡内容直接铺页面底：关档靠主窗 clearColor 当底，半透/磨砂档露出窗口背景。
// UAT5：目录卡（数据目录/忽略规则展示）整卡删除，相关 includes 一并清退。
#include "settings_ui_cards.h"

#include <platform/wallpaper_capability.h>  // wallpaper::supported()（第 7 格可见性）

#include <core/component_theme.h>
#include <core/render/text.h>  // core::TextPrimitive::measureTextWidth

#include <eui/app.h>
#include <eui/dsl_layout.h>
#include <eui/dsl_shapes.h>
#include <eui/dsl_text.h>

#include <components/button.h>
#include <components/dropdown.h>
#include <components/input.h>
#include <components/scrollview.h>
#include <components/switch.h>
#include <components/tooltip.h>

#include <components/theme.h>
#include <ui_kit/card.h>
#include <ui_kit/columns.h>
#include <ui_kit/form_row.h>
#include <ui_kit/slider.h>
#include <ui_kit/wswitch.h>

#include <algorithm>
#include <string>
#include <vector>

namespace module::settings {

namespace {

// need321：主题档 → 下拉索引（0 跟随系统 / 1 浅色 / 2 深色，与 kThemeModePresets 同序）
int themeModeIndex(const std::string& mode) {
    if (mode == kThemeModeLight) return 1;
    if (mode == kThemeModeDark) return 2;
    return 0;  // auto（跟随系统）
}

int windowEffectIndex(const std::string& mode) {
    if (mode == kWindowEffectTranslucent) return 1;
    if (mode == kWindowEffectFrosted) return 2;
    return 0;
}

int logLevelIndex(const std::string& level) {
    if (level == kLogLevelDebug) return 0;
    if (level == kLogLevelWarn) return 2;
    if (level == kLogLevelError) return 3;
    return 1;  // INFO 默认档
}

// 字号行右侧实时百分比文本盒宽（"130%" fs(13) ≈ 33px，余量防手滑拖出四位数）
constexpr float kFontScalePctLabelW = 44.0f;

// 端口输入框聚焦 = 全选既有值（池 #652③）：96px 窄框里光标处插入会追加出混值
//（"8931" 聚焦后打 "9" → "89319"），全选后敲键即替换。EUI input 无
// selectOnFocus 开关（EUI-NEO 禁碰），经 onFocus 回调直接写 InputState 选区：
// 回调由 Runtime::setFocusedId 在帧内调用，&ui 是 Runtime 成员（跨帧稳定）。
void selectPortInputOnFocus(eui::Ui& ui, const std::string& inputId) {
    using InputState = components::input_detail::InputModel::InputState;
    auto& st = ui.state<InputState>(inputId);
    st.selectionStart = 0;
    st.selectionEnd = static_cast<int>(st.text.size());
    st.cursor = st.selectionEnd;
    st.horizontalScroll = 0.0f;
}

// 卡内标题 / 描述行 helper：左缩进 28、字体与颜色在所有调用点一致；标题字重 600。
// ⚠️ 入参 y / h / lineHeight 一律是**未缩放字面基准**：本 helper 内部统一走 roundFs
// （= round(基准 × fontScale)）派生，调用点传 t.sizes.fontSize* 会双乘。
// B6/F-69-3：此前标题字号走 token（已缩放）而行盒走字面 22、描述行 y 固定 40 ——
// 放大档出现「标题不变 / 描述变大且上压」，是设置页「全乱」的根因，改 helper 一次修全卡。

void cardTitle(eui::Ui& ui, const std::string& id, const core::theme::Tokens& t,
               float y, float w, float h, float lineHeight,
               const std::string& text) {
    const float boxY = roundFs(y);
    const float boxH = roundFs(h);
    const float lh = roundFs(lineHeight);
    ui.text(id + ".title")
        .position(28.0f, boxY)
        .size(w, boxH)
        .text(text)
        .fontSize(t.sizes.fontSizeLarge)   // 令牌在 token 重建时已乘 fontScale，勿再包
        .lineHeight(lh)
        .fontWeight(600)
        .color(t.colors.textPrimary)
        .build();
}

// 卡描述行：与标题同左缘(28)、同行高口径（lineHeight 恒 = 盒高 h）。
// UAT3 多列分栏：卡宽可收窄到半宽列，desc 超宽一律省略号兜底（放得下时视觉不变）。
void cardDesc(eui::Ui& ui, const std::string& id, const core::theme::Tokens& t,
              float y, float w, float h, const std::string& text) {
    const float boxY = roundFs(y);
    const float boxH = roundFs(h);
    ui.text(id + ".desc")
        .position(28.0f, boxY)
        .size(w, boxH)
        .text(text)
        .fontSize(fs(12.0f))
        .lineHeight(boxH)
        .color(t.colors.textTertiary)
        // 单行省略号三件套（wrap 默认 false）：ellipsis 管排版宽、clip 管绘制范围。
        .maxWidth(w)
        .overflow(core::TextOverflow::Ellipsis)
        .clip()
        .build();
}

// 状态胶囊（need155 §5.1 L3）：默认高 22（全站胶囊规范），字 fs(11)/600、
// radiusPill，左置 6px 圆点（点色 = 字色：success 态绿点、中性态灰点）。宽 =
// 左右 10 + 点 6 + 点距 6 + 文本实宽（运行期测量，同开关文字口径）。
// heightBase 供局部例外（如代理卡标题行 28 等高对齐）覆写，不改全站默认高。
void statusPill(eui::Ui& ui, const std::string& id, const core::theme::Tokens& t,
                float x, float y, const std::string& text, const core::Color& bg,
                const core::Color& fg, float* outW, float heightBase = 22.0f) {
    const float pillH = roundFs(heightBase);
    const float textW =
        core::TextPrimitive::measureTextWidth(text, {}, fs(11.0f), 600);
    const float pillW = 10.0f + 6.0f + 6.0f + textW + 10.0f;
    // 字高真居中（与 dot 同构）：lineHeight(容器高) 撑满是假居中——EUI-NEO 行内
    // 基线自线盒顶排布，容器高被拉成行高会把字钉在盒顶；文本盒收成字高
    // textH = fs×1.15（ascent+descent 口径）后 y 居中放置才是真居中。
    const float textH = fs(11.0f) * 1.15f;
    ui.stack(id)
        .position(x, y)
        .size(pillW, pillH)
        .content([&] {
            ui.rect(id + ".bg")
                .position(0.0f, 0.0f)
                .size(pillW, pillH)
                .color(bg)
                .radius(t.sizes.radiusPill)
                .build();
            ui.rect(id + ".dot")
                .position(10.0f, (pillH - 6.0f) * 0.5f)
                .size(6.0f, 6.0f)
                .color(fg)
                .radius(3.0f)
                .build();
            ui.text(id + ".label")
                .position(10.0f + 6.0f + 6.0f, (pillH - textH) * 0.5f)
                .size(textW + 4.0f, textH)
                .text(text)
                .fontSize(fs(11.0f))
                .fontWeight(600)
                .lineHeight(textH)
                .color(fg)
                .build();
        })
        .build();
    if (outW) *outW = pillW;
}

} // namespace

void drawCardBg(eui::Ui& ui, const std::string& id, float w, float h,
                const core::theme::Tokens& t,
                const components::theme::ThemeColorTokens& compTheme) {
    ui.rect(id + ".bg")
        .position(0.0f, 0.0f)
        .size(w, h)
        .color(ui_kit::cardSurface(t))
        .radius(t.sizes.radiusLarge)
        .shadow(components::theme::shadow(compTheme, 3.0f, 1.0f, 0.04f, 0.02f))
        .border(1.0f, t.colors.borderDefault)
        .build();
}

// zIndex(40)：下拉弹层需整卡抬层才能盖过下方卡片（zIndex 只在兄弟间排序），同一 tab 带下拉的卡靠前者必须 z 更高。
void drawAppearanceCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();

    const auto compTheme = core::theme::componentTokensWeChat(t);
    // E 批布局统一：标题 16/22 + 内容起始 y=68（全卡统一口径，roundFs 派生见
    // settings_ui_logic.h；标题顶 16 = 字面锚）。
    // 152 批：「动态背景」开关迁「通用」卡（settings.card.editor.fluid，行 2），
    // 本卡标题带右贴位与 desc 槽随之清退。
    // need321：卡内三行 = 字号缩放 / 主题 / 窗口效果（FormRow 自带标签，desc 槽留白）；
    // 主题行撑高卡高 184→226，零滚动预算见 kAppearanceCardHeight 注释。
    const float descH = roundFs(16.0f);
    const float hintH = roundFs(16.0f);
    ui.stack(id)
        .size(w, h)
        .zIndex(40)
        .content([&] {
            // S6.1 玻璃退役→白卡 + Sm 阴影 + H10 描边 + H15 轻微半透（kCardGlassAlpha）
            drawCardBg(ui, id, w, h, t, compTheme);

            cardTitle(ui, id, t, 16.0f, w - 56.0f, 22.0f, 22.0f, "外观");

            // need321：主题三档行恢复（D-12/E3 移除后按老板裁决①补齐）。
            // 三行统一 FormRow 排列（§6 item 3/5 语汇）。
            const float rowH = logFieldHeight();  // 36px（与日志卡同口径）
            const float fontRowY = roundFs(40.0f) + descH + roundFs(12.0f);  // 100% = 68
            const float themeRowY = fontRowY + rowH + roundFs(6.0f);   // 100% = 110
            const float effectRowY = themeRowY + rowH + roundFs(6.0f);  // 100% = 152
            const float formX = 28.0f;
            const float formW = w - 56.0f;  // 卡内左右各 28 padding

            // 字号缩放 FormRow：label 110px + dropdown control
            ui_kit::formRow(ui, id + ".font", "字号缩放", formX, fontRowY,
                            formW, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    // UAT6.2 无级调节：四档下拉 → 滑杆（80-130% 连续取值，1% 分辨率
                    // 量化落 cfg）+ 右侧实时百分比文本。行几何不变 → 卡高公式不受档位影响。
                    const float wrapW = cw;
                    const float pctW = kFontScalePctLabelW;
                    const float sliderW = wrapW - pctW - roundFs(8.0f);
                    const float ratio =
                        static_cast<float>(in.cfg.fontScalePercent - kMinFontScalePercent) /
                        static_cast<float>(kMaxFontScalePercent - kMinFontScalePercent);
                    ui.stack(id + ".font.ddwrap")
                        .position(cx, cy)
                        .size(wrapW, ch)
                        .content([&] {
                            ui_kit::slider(ui, id + ".font.slider", 0.0f, 0.0f,
                                           sliderW, ch, ratio, t,
                                [f = a.applyFontScalePercent](float v) {
                                    f(fontScalePercentFromRatio(v));
                                });
                            const float pctTextH = fs(13.0f) * 1.15f;  // 字高真居中（同 statusPill）
                            ui.text(id + ".font.pct")
                                .position(sliderW + roundFs(8.0f), (ch - pctTextH) * 0.5f)
                                .size(pctW, pctTextH)
                                .text(std::to_string(in.cfg.fontScalePercent) + "%")
                                .fontSize(fs(13.0f))
                                .lineHeight(pctTextH)
                                .color(t.colors.textSecondary)
                                .build();
                        })
                        .build();
                }, t);

            // 主题三档 FormRow（「跟随系统」= 启动/回本页取系统值即时解析；EUI-NEO 无
            // 系统外观变更回调，运行中不热切——见 settings_module::onPageEnter 的 auto 注释）
            ui_kit::formRow(ui, id + ".theme", "主题", formX, themeRowY,
                            formW, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    const float ddW = cw;
                    ui.stack(id + ".theme.ddwrap")
                        .position(cx, cy)
                        .size(ddW, ch)
                        .content([&] {
                            components::dropdown(ui, id + ".theme.dd")
                                .size(ddW, ch)
                                .theme(compTheme)
                                .items(std::vector<std::string>(
                                    kThemeModePresetLabels,
                                    kThemeModePresetLabels +
                                        kThemeModePresetCount))
                                .selected(themeModeIndex(in.cfg.themeMode))
                                .open(isDropdownOpen(in.openDropdown,
                                                     Dropdown::Theme))
                                .onOpenChange([f = a.setDropdownOpen](bool v) {
                                    f(Dropdown::Theme, v);
                                })
                                .onChange([f = a.applyThemeMode](int idx) {
                                    f(idx);
                                })
                                .build();
                        })
                        .build();
                }, t);

            // 窗口效果 FormRow
            ui_kit::formRow(ui, id + ".effect", "窗口效果", formX, effectRowY,
                            formW, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    const float ddW = cw;
                    ui.stack(id + ".effect.ddwrap")
                        .position(cx, cy)
                        .size(ddW, ch)
                        .content([&] {
                            components::dropdown(ui, id + ".effect.dd")
                                .size(ddW, ch)
                                .theme(compTheme)
                                .items(std::vector<std::string>(
                                    kWindowEffectPresetLabels,
                                    kWindowEffectPresetLabels +
                                        kWindowEffectPresetCount))
                                .selected(windowEffectIndex(in.cfg.windowEffect))
                                .open(isDropdownOpen(in.openDropdown, Dropdown::Effect))
                                .onOpenChange([f = a.setDropdownOpen](bool v) {
                                    f(Dropdown::Effect, v);
                                })
                                .onChange([f = a.applyWindowEffect](int idx) { f(idx); })
                                .build();
                        })
                        .build();
                }, t);

            // 不透明度滑杆行（need560）：值域随当前档变——半透 [88,100] / 磨砂
            // [30,100]（下限 = 对比度护栏锚，只许更不许透）；拖动实时生效（量化 1%
            // 落 cfg 按档持久化 + applyWindowVisuals 重挂两层）。off 档渲染置灰说明
            // 行保卡高恒定（行几何不随档位变，卡高公式不受档位影响）。
            // 行盒 30 = 编辑器卡开关行同款（36 会破最小窗零滚动预算，见
            // kAppearanceCardHeight 注释）。
            const float opacityRowH = autostartRowHeight();
            const float opacityRowY = effectRowY + rowH + roundFs(6.0f);  // 100% = 194
            ui_kit::formRow(ui, id + ".opacity", "不透明度", formX, opacityRowY,
                            formW, opacityRowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    if (in.cfg.windowEffect != kWindowEffectTranslucent &&
                        in.cfg.windowEffect != kWindowEffectFrosted) {
                        // 字高真居中（同 statusPill：lineHeight(行盒高) 是假居中）
                        const float textH = fs(12.0f) * 1.15f;
                        ui.text(id + ".opacity.off")
                            .position(cx, cy + (ch - textH) * 0.5f)
                            .size(cw, textH)
                            .text("关闭档无透明度可调")
                            .fontSize(fs(12.0f))
                            .lineHeight(textH)
                            .color(t.colors.textTertiary)
                            .build();
                        return;
                    }
                    const bool frosted =
                        in.cfg.windowEffect == kWindowEffectFrosted;
                    const int minPct = frosted
                                           ? kMinWindowFrostedOpacityPercent
                                           : kMinWindowTranslucentOpacityPercent;
                    const int pct = frosted
                                        ? in.cfg.windowFrostedOpacityPercent
                                        : in.cfg.windowTranslucentOpacityPercent;
                    const float pctW = kFontScalePctLabelW;
                    const float sliderW = cw - pctW - roundFs(8.0f);
                    const float ratio =
                        static_cast<float>(pct - minPct) /
                        static_cast<float>(kMaxWindowOpacityPercent - minPct);
                    ui.stack(id + ".opacity.wrap")
                        .position(cx, cy)
                        .size(cw, ch)
                        .content([&] {
                            ui_kit::slider(ui, id + ".opacity.slider", 0.0f, 0.0f,
                                           sliderW, ch, ratio, t,
                                [f = a.applyWindowOpacityPercent,
                                 minPct](float v) {
                                    f(windowOpacityPercentFromRatio(v, minPct));
                                });
                            const float pctTextH = fs(13.0f) * 1.15f;  // 字高真居中（同 statusPill）
                            ui.text(id + ".opacity.pct")
                                .position(sliderW + roundFs(8.0f), (ch - pctTextH) * 0.5f)
                                .size(pctW, pctTextH)
                                .text(std::to_string(pct) + "%")
                                .fontSize(fs(13.0f))
                                .lineHeight(pctTextH)
                                .color(t.colors.textSecondary)
                                .build();
                        })
                        .build();
                }, t);

            // 降级提示 y（条件渲染——仅窗口效果不支持时显示；恒空串 → 整行不建，
            // 几何上排在滑杆行之下即可）
            const float hintY = opacityRowY + opacityRowH + roundFs(6.0f);
            const std::string degraded = windowEffectDegradedHint(
                in.cfg.windowEffect, app::activeWindowEffect());
            if (!degraded.empty()) {
                const float hintW = w - formX - 16.0f - 28.0f;
                // 图标 / 文字拆两个元素（FA 图标字体通道）
                ui.text(id + ".effect.hint.icon")
                    .position(formX, hintY)
                    .size(14.0f, hintH)
                    .icon(0xF071)  // fa-triangle-exclamation
                    .fontSize(fs(11.0f))
                    .lineHeight(hintH)
                    .color(t.colors.warning)
                    .build();
                ui.text(id + ".effect.hint")
                    .position(formX + 16.0f, hintY)
                    .size(hintW, hintH)
                    .text(degraded)
                    .fontSize(fs(11.0f))
                    .lineHeight(hintH)
                    .color(t.colors.warning)
                    // 单行省略号需 overflow==Ellipsis && maxWidth>0 && !wrap 三件套；clip 作几何兜底（ellipsis 管排版宽、clip 管绘制范围）。
                    .maxWidth(hintW)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
            }
        })
        .build();
}

// 151/152 批：卡内两行 = 「开机自启动（行 1） + 动态背景（行 2）」。
// 「字号」行删除（151）：设置侧写 editorFontSize 通道的 UI 入口随老板令退场
//（被字号缩放替代；md 编辑器经 mdEditorFontSize() 仍消费该通道，持久化键与
// core::theme 通道保留，池163 B4 批在 md 编辑器页内重建设置复用同键）。
// 「动态背景」自外观卡标题带迁入（152），两行同款行几何（label + 说明 + 右贴
// 44×24 wswitch，autostart 行先例）；need568 与外观卡统一 240 → 通用 tab 零滚动
// 预算逐值保持；need575 增行 4（防系统休眠）吃卡底呼吸位。need578 增行 3（动态
// 背景浓度滑杆）+ 对齐统一（label/desc 墨迹居中口径）→ 卡高 240→263（两卡统一，
// 预算取舍见 kEditorFontCardHeight 注释）。
void drawEditorFontCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();

    const auto compTheme = core::theme::componentTokensWeChat(t);
    const float row1Y = editorFontRowY();   // 内容起始 68 锚（100% 档）
    const float rowH = autostartRowHeight();
    const float row2Y = in.autostartSupported
                            ? row1Y + rowH + roundFs(6.0f)
                            : row1Y;   // POSIX 无行 1 → 动态背景顶到行 1 位
    // 行 3 = 动态背景浓度滑杆（need#578，紧跟开关行分组）；行 4 起顺移。
    const float fluidIntRowY = row2Y + rowH + roundFs(6.0f);
    const float row3Y = fluidIntRowY + rowH + roundFs(6.0f);  // 留白动画（行 4）
    // 两行共用行绘制：label（112）+ 说明（省略号兜底）+ 右贴 44×24 wswitch，
    // 行盒内垂直居中、开关右贴卡内边距 28（原 autostart 行同款）
    const auto toggleRow = [&](const char* suffix, const char* label,
                               const char* desc, float rowY, bool value,
                               const std::function<void(bool)>& on) {
        // need578：label 列宽 92→112——6 字标签（如「防止系统休眠」78px 标称）贴
        // 92 右缘，系统字体 fallback 的实际 advance 略宽即触发省略号（用户验收
        // 「设置项名字显示不全」）；112 = 8 字（13px）+ 8px 余量，desc 列起点同步右移。
        const float labelW = roundFs(112.0f);
        const float descX = 28.0f + labelW + roundFs(8.0f);
        const float descW = w - 28.0f - kAutostartSwitchW - roundFs(12.0f) - descX;
        // need578 对齐统一：label/desc 同用「行盒 + verticalAlign(Center) 墨迹
        // 居中」单一口径（EUI-NEO 文本默认按 lineHeight 从盒顶起排——旧两行分支
        // desc 顶锚 rowY 而 label 手工居中盒，宽列下 desc 只渲染一行时贴行顶，
        // 一贴顶一居中视觉错乱）。墨迹居中与 wswitch 行盒居中同锚，单行/双行分支
        // 不再各算各的居中位。
        const float descTextH = fs(12.0f) * 1.15f;
        ui.text(id + suffix + ".label")
            .position(28.0f, rowY)
            .size(labelW, rowH)
            .text(label)
            .fontSize(t.sizes.fontSizeBody - 1.0f)
            .fontWeight(600)
            .verticalAlign(core::VerticalAlign::Center)
            .color(t.colors.textPrimary)
            .maxWidth(labelW)
            .overflow(core::TextOverflow::Ellipsis)
            .clip()
            .build();
        // D-11（#152 附带）：列宽放不下描述全文（旧省略号截断丢语义）→ 2 行全文
        // （行高 15 × 2 = 行盒 30，不拖高卡高）。仅列宽 ≥120 启用；820 档通用
        // 半宽卡列宽只剩 36（3 字/行，2 行反而不成句）→ 回退单行省略原行为。
        // 单行/两行只差 wrap/行距/截断方式，垂直居中同走 verticalAlign(Center)。
        const bool descTwoLine = descW >= roundFs(120.0f);
        ui.text(id + suffix + ".desc")
            .position(descX, rowY)
            .size(std::max(0.0f, descW), rowH)
            .text(desc)
            .fontSize(fs(12.0f))
            .lineHeight(descTwoLine ? roundFs(15.0f) : descTextH)
            .wrap(descTwoLine)
            .verticalAlign(core::VerticalAlign::Center)
            .color(t.colors.textTertiary)
            .maxWidth(std::max(0.0f, descW))
            .overflow(descTwoLine ? core::TextOverflow::Clip
                                  : core::TextOverflow::Ellipsis)
            .clip()
            .build();
        // wswitch 命中元素 = <id>.track（回调断言按此定位）
        ui_kit::wswitch(ui, id + suffix + ".sw", value,
                        w - 28.0f - kAutostartSwitchW,
                        rowY + std::max(0.0f, (rowH - kAutostartSwitchH) * 0.5f),
                        kAutostartSwitchW, kAutostartSwitchH, t, on);
    };
    ui.stack(id)
        .size(w, h)
        .content([&] {
            // S6.1 玻璃退役→白卡 + Sm 阴影 + H10 描边 + H15 轻微半透（kCardGlassAlpha）
            drawCardBg(ui, id, w, h, t, compTheme);

            cardTitle(ui, id, t, 16.0f, w - 56.0f, 22.0f, 22.0f, "通用");
            // 行 1：开机自启动（POSIX 不支持整行不建，卡高不变，阴影留白）
            if (in.autostartSupported) {
                toggleRow(".autostart", "开机自启动",
                          "开机后自动运行并最小化到托盘", row1Y,
                          in.autostartRegistered,
                          [f = a.applyAutostartEnabled](bool v) { f(v); });
                // 裸行分隔（规范 §4.4-1）：行间 1px borderMuted、首行不画——
                // 行 1 存在才画（POSIX 无行 1 → 行 2 即首行，无分隔对象）
                ui.rect(id + ".rowdiv")
                    .position(28.0f, row1Y + rowH +
                                  (row2Y - row1Y - rowH) * 0.5f)
                    .size(w - 56.0f, 1.0f)
                    .color(t.colors.borderMuted)
                    .build();
            }
            // 行 2：动态背景（自外观卡迁入；值/回调同原 applyFluidBackgroundEnabled 链路）
            toggleRow(".fluid", "动态背景", "主窗口背景液态流质动画；关闭恢复静态",
                      row2Y, in.cfg.fluidBackgroundEnabled,
                      [f = a.applyFluidBackgroundEnabled](bool v) { f(v); });

            // 行 3：动态背景浓度滑杆（need#578）：80-170% 连续取值 1% 量化落 cfg
            // + 右侧实时百分比，拖动实时生效（apply 回调写 app 侧运行时镜像 +
            // requestUiUpdate 下一帧重画晕层，照 applyFluidBackgroundEnabled 链路）。
            // 浓度即晕层 alpha 链乘数（app_fluid 读 cfg 驱动，无平台固定值）。
            // label 列宽/对齐与开关行同款（112 列 + verticalAlign 墨迹居中）；滑杆
            // 行盒 30 = 开关行同款（卡高公式见 kEditorFontCardHeight 注释）。
            {
                const float labelW = roundFs(112.0f);
                const float pctW = kFontScalePctLabelW;
                const float sliderX = 28.0f + labelW + roundFs(8.0f);
                const float sliderW =
                    std::max(0.0f, w - 28.0f - sliderX - pctW - roundFs(8.0f));
                const float ratio =
                    static_cast<float>(
                        in.cfg.fluidBackgroundIntensityPercent -
                        kMinFluidBackgroundIntensityPercent) /
                    static_cast<float>(
                        kMaxFluidBackgroundIntensityPercent -
                        kMinFluidBackgroundIntensityPercent);
                ui.text(id + ".fluidint.label")
                    .position(28.0f, fluidIntRowY)
                    .size(labelW, rowH)
                    .text("动态背景浓度")
                    .fontSize(t.sizes.fontSizeBody - 1.0f)
                    .fontWeight(600)
                    .verticalAlign(core::VerticalAlign::Center)
                    .color(t.colors.textPrimary)
                    .maxWidth(labelW)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                ui_kit::slider(ui, id + ".fluidint.slider", sliderX, fluidIntRowY,
                               sliderW, rowH, ratio, t,
                               [f = a.applyFluidBackgroundIntensityPercent](
                                   float v) {
                                   f(fluidIntensityPercentFromRatio(v));
                               });
                ui.text(id + ".fluidint.pct")
                    .position(sliderX + sliderW + roundFs(8.0f), fluidIntRowY)
                    .size(pctW, rowH)
                    .text(std::to_string(in.cfg.fluidBackgroundIntensityPercent) +
                          "%")
                    .fontSize(fs(13.0f))
                    .verticalAlign(core::VerticalAlign::Center)
                    .color(t.colors.textSecondary)
                    .build();
            }

            // 行 4：留白动画开关（need506 定稿：组合动效，默认开）
            toggleRow(".homeanim", "留白动画", "点阵波纹 + 打字机组合动效；关闭恢复静态",
                      row3Y, in.cfg.homeAnimEnabled,
                      [f = a.applyHomeAnimEnabled](bool v) { f(v); });
            // 行 5：防系统休眠（need575）：仅 Windows 真实生效——不支持平台整行
            //不建（与开机自启动行同款策略，池 #652②），卡高不变、阴影留白。
            if (in.preventSleepSupported) {
                toggleRow(".sleep", "防止系统休眠",
                          "阻止系统自动休眠（仅 Windows 生效）",
                          row3Y + rowH + roundFs(6.0f),
                          in.cfg.preventSleepEnabled,
                          [f = a.applyPreventSleepEnabled](bool v) { f(v); });
            }
        })
        .build();
}

// 各模块一格开关（UAT3 多列分栏：半宽卡 + 卡内两列网格，行数随开关数派生）；关闭 = 下次启动不注册进
// Router。home/settings 恒启用，不提供开关。格内 name/desc 在窄列（最小窗 colW=348）
// 必然超宽 → 省略号兜底（标准降级，用户拍板接受）。
void drawModulesCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();

    struct ModuleMeta {
        const char* moduleId;
        const char* name;
        const char* desc;
    };
    static const ModuleMeta kToggleable[] = {
        {kModuleIdMarkdown, "Markdown",
         "本地文件存储 + SQLite FTS5 全文搜索"},
        // 池#371：git/终端开关补位（门控键、持久化、即时生效桥此前均齐备，
        // 独缺模块卡格——登记表 kModuleRegistry 已有 gatingKey 行）
        {kModuleIdGit, "Git",
         "Git 仓库状态与变更 diff 查看（只读）"},
        {kModuleIdTodo, "Todo 看板", "待办任务管理，多列卡片看板"},
        {kModuleIdPool, "池台账", "需求 / 缺陷 / 待办池的可视化台账"},
        {kModuleIdSchedule, "定时",
         "定时调度任务，到点自动触发动作与通知"},
        {kModuleIdClaudeProxy, "Claude 配置切换器",
         "Profile 管理 + 本地代理（关闭后 8888 不再监听）"},
        // 池151：MCP 开关从标题行归位常规格（第 8 格）
        {kModuleIdMcp, "MCP", "MCP 服务器接入配置与管理"},
        // 池#371：终端开关（与 git 格同批补位）
        {kModuleIdTerminal, "终端",
         "内嵌本地终端，支持历史回看与搜索定位"},
    };
    constexpr int kToggleCount = static_cast<int>(sizeof(kToggleable) / sizeof(kToggleable[0]));
    static_assert(kToggleCount == kModuleToggleBaseCount,
                  "kToggleable 行数必须与 settings_ui_logic.h::kModuleToggleBaseCount 一致");
    // 壁纸末格可见性与 platform::wallpaper::supported() 同源，元素根 id 保留 settings.card.wallpaper.*。
    static const ModuleMeta kWallpaperToggle = {
        kModuleIdWallpaper, "壁纸",
        "动态桌面壁纸（视频 / 图片），开启后随 DevDesk 启动"};
    const bool wallpaperCell = ::platform::wallpaper::supported();
    const int cellCount = kToggleCount + (wallpaperCell ? 1 : 0);
    ui.stack(id)
        .size(w, h)
        .content([&] {
            const auto compThemeTop = core::theme::componentTokensWeChat(t);
            // S6.1 玻璃退役→白卡 + Sm 阴影 + H10 描边 + H15 轻微半透（kCardGlassAlpha）
            drawCardBg(ui, id, w, h, t, compThemeTop);

            cardTitle(ui, id, t, 16.0f, w - 56.0f, 22.0f, 22.0f, "模块");
            cardDesc(ui, id, t, 40.0f, w - 56.0f, 16.0f,
                     "开关即时生效：关闭后该模块代码不再执行，侧边栏入口与"
                     "页面当帧更新");

            // 开关格列数/格高与 modulesCardCols 同源：>8 格 5 列、>6 格 4 列、≤6 格 2 列，窄窗 2 列，>1.15 档单列。
            const bool narrow = args.narrow;
            const int gridCols = modulesCardCols(cellCount, narrow);
            const float nameH = modulesNameH();
            const float rowDescDy = modulesRowDescDy();
            const float rowDescH = modulesRowDescH(narrow);
            const float rowPitch = modulesRowPitch(narrow);
            const float switchW = 44.0f;
            const float switchH = 24.0f;
            const float switchGap = 12.0f;   // 格内文案与右贴开关的间距
            float cellW = 0.0f;
            float cell2X = 0.0f;
            ui_kit::columnX(w - 56.0f, 16.0f, &cellW, &cell2X);
            if (gridCols == 1) {
                cellW = w - 56.0f;
            } else if (gridCols >= 3) {
                // ≥3 列等分 + gap 16 直算（池#371 修起常规 4 列）
                cellW = ((w - 56.0f) -
                         static_cast<float>(gridCols - 1) * 16.0f) /
                        static_cast<float>(gridCols);
            }
            for (int i = 0; i < cellCount; ++i) {
                const bool isWallpaper = wallpaperCell && i >= kToggleCount;
                const ModuleMeta& meta =
                    isWallpaper ? kWallpaperToggle : kToggleable[i];
                const int col = i % gridCols;   // 行主序
                const int row = i / gridCols;
                // 2 列沿用 columnX 单一来源；1/≥3 列等分 + gap 16 直算
                const float cellX =
                    28.0f + (gridCols == 2 ? (col == 0 ? 0.0f : cell2X)
                                           : static_cast<float>(col) *
                                                 (cellW + 16.0f));
                const float rowY = modulesGridTopY() +
                                   static_cast<float>(row) * rowPitch;
                // #309②（review 260 P3）：末行落单（行数>1 且余 1 格）时末格扩
                // 全行宽——消除 9 项 2 列末行右格 236 宽空置；完整行几何不动。
                const bool orphanLast =
                    i == cellCount - 1 && gridCols >= 2 &&
                    (cellCount % gridCols) == 1 && cellCount > gridCols;
                const float effCellW = orphanLast ? (w - 56.0f) : cellW;
                const float textW = effCellW - switchW - switchGap;
                // 壁纸格格元素根 id 独立于宿主卡 id（探针/测试锚不变），格内
                // 子元素命名跟随常规格惯例（name/rowdesc/sw）。
                const std::string cellId =
                    isWallpaper ? std::string("settings.card.wallpaper") : id;
                const std::string suffix =
                    isWallpaper ? "" : "." + std::to_string(i);
                const std::string nameId =
                    cellId + (isWallpaper ? ".name" : ".name" + suffix);
                const std::string descId = cellId + (isWallpaper
                                                         ? ".rowdesc"
                                                         : ".rowdesc" + suffix);
                // bug372：开关锚改用模块 id（.sw.<moduleId>.track），不再用格序
                // ——kToggleable 插行（池#371 git/终端补位）会让 sw.<n> 指到隔壁
                // 格，探针/场景按旧序号点到别的模块。name/rowdesc 维持格序：
                // 它们是格阵几何锚（测试按 cell i 量 x/y/行距），按身份寻址反而
                // 要把表序重数一遍，且几何断言本就与模块身份无关。
                const std::string switchId =
                    cellId + ".sw" +
                    (isWallpaper ? std::string()
                                 : "." + std::string(meta.moduleId));
                ui.text(nameId)
                    .position(cellX, rowY)
                    .size(textW, nameH)
                    .text(meta.name)
                    .fontSize(t.sizes.fontSizeBody - 1.0f)
                    .lineHeight(nameH)
                    .fontWeight(600)
                    .color(t.colors.textPrimary)
                    .maxWidth(textW)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                ui.text(descId)
                    .position(cellX, rowY + rowDescDy)
                    .size(textW, rowDescH)
                    .text(meta.desc)
                    .fontSize(fs(12.0f))
                    .lineHeight(roundFs(narrow ? 18.0f : 16.0f))
                    .wrap(narrow)   // 窄窗 2 行（review 260 P3-2）
                    .color(t.colors.textTertiary)
                    .maxWidth(textW)
                    .overflow(narrow ? core::TextOverflow::Clip
                                     : core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                // 超长承载全文（review 260 P3-2）：实测宽超格宽才挂，锚点取
                // 文案块中心；hover 触发沿用 EUI tooltip 既有通道（git 页同款）。
                const float nameTextW = core::TextPrimitive::measureTextWidth(
                    meta.name, {}, t.sizes.fontSizeBody - 1.0f, 600);
                if (nameTextW > textW) {
                    components::tooltip(ui, nameId + ".tip")
                        .theme(compThemeTop)
                        .source(nameId)
                        .value(meta.name)
                        .anchor(cellX + textW * 0.5f, rowY + nameH * 0.5f)
                        .bounds(w, h)
                        .minWidth(120.0f)
                        .maxWidth(std::max(160.0f, w * 0.6f))
                        .zIndex(40)
                        .build();
                }
                const float descTextW = core::TextPrimitive::measureTextWidth(
                    meta.desc, {}, fs(12.0f), 400);
                if (descTextW > textW) {
                    components::tooltip(ui, descId + ".tip")
                        .theme(compThemeTop)
                        .source(descId)
                        .value(meta.desc)
                        .anchor(cellX + textW * 0.5f, rowY + rowDescDy + 8.0f)
                        .bounds(w, h)
                        .minWidth(160.0f)
                        .maxWidth(std::max(200.0f, w * 0.6f))
                        .zIndex(40)
                        .build();
                }
                // 开关换微信绿 wswitch（§6 item 7）：绿轨道+白滑块（§4.4）。
                // wswitch 的 clickable 元素 id = <id>.track（probe 按 .track 定位）。
                // UAT3：80×32 显示过大 → 44×24（agent_module 详情弹窗同款）；
                // 格视觉块 = name 18 + 2 + desc 16 = 36 高，24 开关居中偏移 +6。
                ui_kit::wswitch(ui, switchId,
                    moduleEnabled(in.cfg, meta.moduleId),
                    cellX + effCellW - switchW, rowY + 6.0f, switchW, switchH, t,
                    [f = a.applyModuleEnabled,
                     mid = meta.moduleId](bool v) {
                        f(mid, v);
                    });
            }
        })
        .build();
}

void drawProxyCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();

    // 三带几何（need155 重设计，单一来源 settings_ui_logic.h）：带1 标题+状态胶囊
    //（y=16、行盒 28）→ 带2 配置行（y=56、FormRow 行高 36）→ 条件带3 警告染底容器
    //（y=102 起）。接管行撤除（D7）：状态并入带1 胶囊、路径/机制收 tooltip。
    const float band1Y = proxyBand1Y();
    const float band1H = proxyBand1H();
    const float band2Y = proxyBand2Y();
    const float warnBandY = proxyWarnBandY();
    const float rowH = logFieldHeight();
    const float hintH = roundFs(16.0f);
    const float warnH = proxyWarnRowHeight();

    // H18 横向弹性锚（S4.1）：固定控件（开关/输入/按钮/胶囊）各持定宽，控件组右缘
    // 钉卡内容右缘（w − 28）；说明列宽 = 卡内可用宽 − label 宽 − 控件宽 − 间距，
    // 宽窗增量只进说明列，不产生右侧死区（设计 §9：挤压顺序说明列先饿）。
    constexpr float kPortInputW = 96.0f;         // 端口输入框（数值定宽）
    constexpr float kPortApplyW = 64.0f;         // 「应用」按钮
    constexpr float kPortCtrlGap = 8.0f;         // 输入框 → 按钮
    constexpr float kPortHintGap = 12.0f;        // 说明列 → 控件组
    constexpr float kPillGap = 8.0f;             // 运行胶囊 → 接管胶囊

    ui.stack(id)
        .size(w, h)
        .content([&] {
            const auto compTheme = core::theme::componentTokensWeChat(t);
            // S6.1 玻璃退役→白卡 + Sm 阴影 + H10 描边 + H15 轻微半透（kCardGlassAlpha）
            drawCardBg(ui, id, w, h, t, compTheme);

            auto* svc = in.proxy;

            // 带1 左链：标题 →12→ 运行胶囊 →8→ 接管胶囊（R1 显式常量）；中缝 =
            // 分组留白（设计 §2.1② R2 豁免：该行确无高频内容可挂）。
            const float titleW = core::TextPrimitive::measureTextWidth(
                "Claude 代理", {}, t.sizes.fontSizeLarge, 600);
            cardTitle(ui, id, t, 16.0f, titleW + 8.0f, 28.0f, 28.0f,
                      "Claude 代理");

            // 随应用启动代理（默认关）降入带1 右锚（D2）：SwitchBuilder 盒内左排
            //（轨左字右）且不感知盒宽，盒宽须=内容实宽（左内距+轨道+间距+文字实宽），
            // 文字右缘才恰钉卡内容右缘 28（H18）。文字实宽随生效字号缩放，须运行期
            // 测量（同 SwitchBuilder 度量口径）。
            const float autoStartTextW = core::TextPrimitive::measureTextWidth(
                "随应用启动代理", {}, fs(13.0f), 400);
            const float autoStartBoxW = compTheme.metrics.spacing.control
                + compTheme.metrics.control.switchWidth
                + compTheme.metrics.spacing.control
                + autoStartTextW;
            components::toggleSwitch(ui, id + ".autostart")
                .position(w - 28.0f - autoStartBoxW,
                          band1Y + (band1H - 28.0f) * 0.5f)
                .size(autoStartBoxW, 28.0f)
                .text("随应用启动代理")
                .fontSize(fs(13.0f))
                .checked(in.cfg.claudeProxyAutoStart)
                .theme(compTheme)
                .onChange([f = a.applyProxyAutoStart](bool v) { f(v); })
                .build();

            // 带1 状态胶囊（D2/D4）：运行状态（含实际端口）+ 接管状态。
            // bug#524 老板裁决（局部例外）：全站胶囊默认高 22，仅代理卡标题行两胶囊
            // 与标题行（band1H = 28）等高且上下边对齐（pillY = band1Y），消除视觉偏矮。
            const bool running = svc && svc->isProxyRunning();
            const bool managed = in.takeoverManaged;
            constexpr float kProxyPillH = 28.0f;
            const float pillH = roundFs(kProxyPillH);
            const float pillY = band1Y;
            const float runX = 28.0f + titleW + 12.0f;
            float runW = 0.0f;
            statusPill(ui, id + ".pill.run", t, runX, pillY,
                       running
                           ? ("运行中 :" + std::to_string(svc->proxyPort()))
                           : std::string("未运行"),
                       running
                           ? eui::mixColor(t.colors.surface, t.colors.success,
                                           0.12f)
                           : t.colors.hover,
                       running ? t.colors.success : t.colors.textTertiary,
                       &runW, kProxyPillH);
            float takeW = 0.0f;
            statusPill(ui, id + ".pill.takeover", t, runX + runW + kPillGap,
                       pillY, managed ? "已接管" : "未接管",
                       managed
                           ? eui::mixColor(t.colors.surface, t.colors.success,
                                           0.12f)
                           : t.colors.hover,
                       managed ? t.colors.success : t.colors.textTertiary,
                       &takeW, kProxyPillH);
            // 接管路径/机制收 tooltip（D4，不入版面）：已接管=接管文件路径；
            // 未接管=接管机制一句话。锚=胶囊中心（同 stack 作用域坐标）、
            // bounds=卡盒（气泡钳卡内），写法=claude_ui_list 名称 tooltip 先例。
            components::tooltip(ui, id + ".pill.takeover.tooltip")
                .theme(compTheme)
                .source(id + ".pill.takeover")
                .value(managed
                           ? ("接管文件：" +
                              (svc ? svc->settingsFilePath() : std::string()))
                           : std::string(
                                 "开启代理期间接管 Claude Code，关闭即还原原配置"))
                .anchor(runX + runW + kPillGap + takeW * 0.5f,
                        pillY + pillH * 0.5f)
                .bounds(w, h)
                .minWidth(200.0f)
                .maxWidth(360.0f)
                .build();

            // ── 带2 配置行（y=56）：FormRow label 110 + 说明列（兼反馈位）+ 右锚
            // 控件组（input 96 + 8 + 「应用」64）。
            const std::string portText = in.proxyPortDraft.empty()
                ? std::to_string(in.cfg.proxyPort)
                : in.proxyPortDraft;
            ui_kit::formRow(ui, id + ".port", "代理端口", 28.0f, band2Y,
                            w - 56.0f, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    const float inputH = 28.0f;
                    const float ctrlY = cy + (ch - inputH) * 0.5f;
                    // H18：固定控件组（输入 96 + 间距 8 + 应用 64）右锚控件区
                    // 右缘（cx+cw = 卡内容右缘 w−28）；说明列 flex 从 label 右缘
                    // 起，宽 = cw − 96 − 8 − 64 − 12。
                    const float applyX = cx + cw - kPortApplyW;
                    const float inputX = applyX - kPortCtrlGap - kPortInputW;
                    components::input(ui, id + ".port.input")
                        .position(inputX, ctrlY)
                        .size(kPortInputW, inputH)
                        .value(portText)
                        .placeholder("8888")
                        .fontSize(fs(13.0f))
                        .theme(compTheme)
                        .onChange([f = a.setProxyPortDraft](const std::string& v) {
                            f(v);
                        })
                        .onEnter([f = a.applyProxyPort] { f(); })
                        // Esc=丢弃端口草稿（回落已应用端口，不触发 applyProxyPort）
                        .onCancel([f = a.discardProxyPortDraft] { f(); })
                        .build();
                    // D5：「应用」降次按钮（主按钮同视口唯一=github 卡「立即同步」）；
                    // 家族实锚=日志卡刷新按钮（surfaceElevated 底 + borderDefault）。
                    components::button(ui, id + ".port.apply")
                        .position(applyX, ctrlY)
                        .size(kPortApplyW, inputH)
                        .text("应用")
                        .fontSize(fs(13.0f))
                        .theme(compTheme, /*primary=*/false)
                        .colors(t.colors.surfaceElevated, t.colors.hover,
                                t.colors.active)
                        .textColor(t.colors.textPrimary)
                        .radius(t.sizes.radiusSmall)
                        .border(1.0f, t.colors.borderDefault)
                        .onClick([f = a.applyProxyPort] { f(); })
                        .build();
                    // 说明列兼反馈位（三态：静默提示/红字错误/「端口未变化」，
                    // 机制=MCP 卡先例）；省略号三件套（G2 挤压时说明列先饿）。
                    // D-8（#153）：静态说明「改后回车或点「应用」；运行中自动重启」
                    // 与 MCP 端口行重复，按老板令删除——无反馈时空串（列位保留）。
                    const float hintX = cx;
                    const float hintW =
                        std::max(0.0f, inputX - kPortHintGap - hintX);
                    const bool hasFeedback = !in.proxyPortFeedback.empty();
                    ui.text(id + ".port.hint")
                        .position(hintX, cy + (ch - hintH) * 0.5f)
                        .size(hintW, hintH)
                        .text(hasFeedback ? in.proxyPortFeedback
                                          : std::string())
                        .fontSize(fs(12.0f))
                        .lineHeight(hintH)
                        .color(hasFeedback && in.proxyPortFeedbackError
                                   ? t.colors.errorText
                                   : t.colors.textTertiary)
                        .maxWidth(hintW)
                        .overflow(core::TextOverflow::Ellipsis)
                        .clip()
                        .build();
                }, t);

            // ── 带3 条件警告带（D6 治理）：染底容器（mix surface/warning 12%、
            // radiusSmall、内边距 6）+ 图标/短标签固定左列 + 正文省略号三件套。
            // 渲染门与卡高计算同源（svc 而非 managed）：未接管但警告非空时带必须
            // 画出来，否则卡高留了位。最多 2 条、条距 2（更多在模块页/日志可查）。
            if (svc) {
                // 按值快照（写者可能是 agent 线程），不是活引用
                const std::vector<std::string> warns = svc->lastSyncWarnings();
                const size_t shown = std::min<size_t>(warns.size(), 2);
                if (shown > 0) {
                    const float contX = 28.0f;
                    const float contW = w - 56.0f;
                    const float contH = proxyWarnContainerH(shown);
                    const float pad = roundFs(6.0f);
                    ui.rect(id + ".warn.bg")
                        .position(contX, warnBandY)
                        .size(contW, contH)
                        .color(eui::mixColor(t.colors.surface, t.colors.warning,
                                             0.12f))
                        .radius(t.sizes.radiusSmall)
                        .build();
                    const float iconX = contX + pad;
                    // 字高真居中（同 statusPill）：icon/label 与带内首行文字基线对齐
                    const float warnIconTextH = fs(12.0f) * 1.15f;
                    ui.text(id + ".warn.icon")
                        .position(iconX, warnBandY + (contH - warnIconTextH) * 0.5f)
                        .size(12.0f, warnIconTextH)
                        .icon(0xF071)  // fa-triangle-exclamation
                        .fontSize(fs(12.0f))
                        .fontWeight(600)
                        .lineHeight(warnIconTextH)
                        .color(t.colors.warning)
                        .build();
                    const float labelX = iconX + 12.0f + 4.0f;
                    const float warnLabelTextH = fs(11.0f) * 1.15f;
                    ui.text(id + ".warn.label")
                        .position(labelX, warnBandY + (contH - warnLabelTextH) * 0.5f)
                        .size(48.0f, warnLabelTextH)
                        .text("同步警告")
                        .fontSize(fs(11.0f))
                        .fontWeight(600)
                        .lineHeight(warnLabelTextH)
                        .color(t.colors.warning)
                        .build();
                    // 正文行 flex：宽窗增量只进正文列（R2）；条距 2。
                    const float textX = labelX + 48.0f + 8.0f;
                    const float textW =
                        std::max(0.0f, contX + contW - pad - textX);
                    for (size_t i = 0; i < shown; ++i) {
                        const float rowY =
                            warnBandY + pad +
                            static_cast<float>(i) *
                                (warnH + proxyWarnRowGap());
                        ui.text(id + ".warn.text." + std::to_string(i))
                            .position(textX, rowY)
                            .size(textW, warnH)
                            .text(warns[i])
                            .fontSize(fs(12.0f))
                            .lineHeight(warnH)
                            .color(t.colors.textSecondary)
                            .maxWidth(textW)
                            .overflow(core::TextOverflow::Ellipsis)
                            .clip()
                            .build();
                    }
                }
            }
        })
        .build();
}

// MCP 服务配置卡（通用 tab，kModuleIdMcp 门控在注册表——模块关整卡不建）。
// 行序/几何单一来源 settings_ui_logic.h（mcpPortRowY/mcpStatusRowHeight/
// mcpCommandRowY/mcpCommandRowHeight/mcpCardHeightFor）；端口行 = 草稿 + 提交
//（回车 /「应用」/ Esc 丢弃），反馈位在端口行说明列，不经 setStatus。
void drawMcpCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();

    const auto compTheme = core::theme::componentTokensWeChat(t);
    const float rowH = logFieldHeight();
    const float portRowY = mcpPortRowY();
    const float statusY = portRowY + rowH;
    const float statusH = mcpStatusRowHeight();
    const float cmdY = mcpCommandRowY();
    const float cmdH = mcpCommandRowHeight();
    const float hintH = roundFs(16.0f);

    // 固定控件组右锚（与代理端口行同款口径）：输入 96 + 间距 8 + 应用 64
    constexpr float kPortInputW = 96.0f;
    constexpr float kPortApplyW = 64.0f;
    constexpr float kPortCtrlGap = 8.0f;
    constexpr float kPortHintGap = 12.0f;
    constexpr float kStatusLabelW = 110.0f;  // formRow label 同宽列
    constexpr float kStatusLabelGap = 12.0f;

    ui.stack(id)
        .size(w, h)
        .content([&] {
            drawCardBg(ui, id, w, h, t, compTheme);

            cardTitle(ui, id, t, 16.0f, w - 56.0f, 22.0f, 22.0f, "MCP 服务");
            // 153 批：desc 说明文本按老板令删除（【本机 127.0.0.1 提供 MCP 工具
            // 服务…】），其 40~56 槽位随 D-12 回收（mcpPortRowY 68→50）；接入
            // 命令串（.command 行）非说明文本，保留。

            // 状态三态：running / 停止（无错误）/ 启动失败（lastError 透出）
            const bool running = in.mcpRunning;
            const std::string statusText =
                running
                    ? "运行中 127.0.0.1:" + std::to_string(in.mcpLivePort)
                    : (in.mcpLastError.empty()
                           ? std::string("已停止")
                           : "启动失败：" + in.mcpLastError);

            // 端口行：FormRow label「MCP 端口」+ 说明列（兼反馈位）+ 右锚控件组
            const std::string portText = in.mcpPortDraft.empty()
                ? std::to_string(in.cfg.mcpPort)
                : in.mcpPortDraft;
            ui_kit::formRow(ui, id + ".port", "MCP 端口", 28.0f, portRowY,
                            w - 56.0f, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    const float inputH = 28.0f;
                    const float ctrlY = cy + (ch - inputH) * 0.5f;
                    const float applyX = cx + cw - kPortApplyW;
                    const float inputX = applyX - kPortCtrlGap - kPortInputW;
                    components::input(ui, id + ".port.input")
                        .position(inputX, ctrlY)
                        .size(kPortInputW, inputH)
                        .value(portText)
                        .placeholder("8931")
                        .fontSize(fs(13.0f))
                        .theme(compTheme)
                        .onChange([f = a.setMcpPortDraft](const std::string& v) {
                            f(v);
                        })
                        .onEnter([f = a.applyMcpPort] { f(); })
                        // Esc = 丢弃草稿（回落已应用端口，不触发提交）
                        .onCancel([f = a.discardMcpPortDraft] { f(); })
                        // 聚焦 = 全选既有值（池 #652③）
                        .onFocus([&ui, inputId = id + ".port.input"](bool focused) {
                            if (focused) selectPortInputOnFocus(ui, inputId);
                        })
                        .build();
                    components::button(ui, id + ".port.apply")
                        .position(applyX, ctrlY)
                        .size(kPortApplyW, inputH)
                        .text("应用")
                        .fontSize(fs(13.0f))
                        // D5：与代理端口「应用」同档（主按钮同视口唯一=github 卡
                        //「立即同步」）——同职能不得双视觉权重（池 #652①）。
                        .theme(compTheme, /*primary=*/false)
                        .colors(t.colors.surfaceElevated, t.colors.hover,
                                t.colors.active)
                        .textColor(t.colors.textPrimary)
                        .radius(t.sizes.radiusSmall)
                        .border(1.0f, t.colors.borderDefault)
                        .onClick([f = a.applyMcpPort] { f(); })
                        .build();
                    // 说明列兼反馈位：红字错误 / 三级「端口未变化」，直接由卡片状态渲染
                    //（setStatus 无页头渲染面，不作反馈通道）。
                    // D-8（#153）：静态说明「改后回车或点「应用」；运行中自动重启」
                    // 与代理端口行重复，按老板令删除——无反馈时空串（列位保留）。
                    const float hintX = cx;
                    const float hintW =
                        std::max(0.0f, inputX - kPortHintGap - hintX);
                    const bool hasFeedback = !in.mcpPortFeedback.empty();
                    ui.text(id + ".port.feedback")
                        .position(hintX, cy + (ch - hintH) * 0.5f)
                        .size(hintW, hintH)
                        .text(hasFeedback ? in.mcpPortFeedback
                                          : std::string())
                        .fontSize(fs(12.0f))
                        .lineHeight(hintH)
                        .color(hasFeedback && in.mcpPortFeedbackError
                                   ? t.colors.errorText
                                   : t.colors.textTertiary)
                        .maxWidth(hintW)
                        .overflow(core::TextOverflow::Ellipsis)
                        .clip()
                        .build();
                }, t);

            // 状态行：label 定宽 110 + 值
            const float statusValueX = 28.0f + kStatusLabelW + kStatusLabelGap;
            ui.text(id + ".status.label")
                .position(28.0f, statusY)
                .size(kStatusLabelW, statusH)
                .text("运行状态")
                .fontSize(fs(12.0f))
                .lineHeight(statusH)
                .color(t.colors.textSecondary)
                .build();
            ui.text(id + ".status")
                .position(statusValueX, statusY)
                .size(w - statusValueX - 28.0f, statusH)
                .text(statusText)
                .fontSize(fs(12.0f))
                .lineHeight(statusH)
                .color(running ? t.colors.success
                               : (in.mcpLastError.empty() ? t.colors.textTertiary
                                                          : t.colors.warning))
                .maxWidth(w - statusValueX - 28.0f)
                .overflow(core::TextOverflow::Ellipsis)
                .clip()
                .build();

            // 接入命令行：端口取运行中实际端口，未运行取已配置端口
            const int commandPort = running ? in.mcpLivePort : in.cfg.mcpPort;
            const std::string command = "claude mcp add --transport http devdesk http://127.0.0.1:" +
                                        std::to_string(commandPort) + "/mcp";
            ui.text(id + ".command")
                .position(28.0f, cmdY)
                .size(w - 56.0f, cmdH)
                .text(fitControlLabel(command, w - 56.0f, fs(12.0f)))
                .fontSize(fs(12.0f))
                .lineHeight(cmdH)
                .color(t.colors.textTertiary)
                .maxWidth(w - 56.0f)
                .overflow(core::TextOverflow::Ellipsis)
                .clip()
                .build();
        })
        .build();
}

// 提醒弹窗卡（模块 tab 半宽配对左卡）：#532 后仅留「调度全屏弹窗」单开关行（默认关）。
// 全屏置顶提醒窗曾压住主窗标题栏致「无法最小化」，默认关 = 无入口不自动弹。
// 三带格律：标题 y16 / 说明 y40 / 开关行 y64（窄窗说明 2 行→y80）；开关左锚 label 列
// 112 + 16（半宽/堆叠宽卡下右锚会让标签与开关脱开成纯空白）。B6：行 y/行盒随 roundFs
// 派生，开关 44×24 字面值不缩放（放大档行盒高过开关 → 居中补位）。
void drawReminderCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();
    const auto compTheme = core::theme::componentTokensWeChat(t);

    ui.stack(id)
        .size(w, h)
        .content([&] {
            drawCardBg(ui, id, w, h, t, compTheme);
            cardTitle(ui, id, t, 16.0f, w - 56.0f, 22.0f, 22.0f, "提醒弹窗");
            // 说明带左对齐挂 28 左轨（cardDesc 同款，废除右对齐挂标题行）。
            // 窄窗（review 260 P2-2）：改 2 行（行高 18、盒 36）不单行省略——
            // 820 档旧单行断在「默认…」语义关键处；开关行随之下移 16。
            const bool narrow = args.narrow;
            if (narrow) {
                const float descW = std::max(0.0f, w - 56.0f);
                const float descH = roundFs(36.0f);
                ui.text(id + ".desc")
                    .position(28.0f, roundFs(40.0f))
                    .size(descW, descH)
                    .text("到期与调度事项弹全屏置顶窗，默认关闭")
                    .fontSize(fs(12.0f))
                    .lineHeight(roundFs(18.0f))
                    .wrap(true)
                    .color(t.colors.textTertiary)
                    .maxWidth(descW)
                    .clip()
                    .build();
            } else {
                cardDesc(ui, id, t, 40.0f, std::max(0.0f, w - 56.0f), 16.0f,
                         "到期与调度事项弹全屏置顶窗，默认关闭");
            }
            // D-4（#132）：开关列不再钉卡右缘（半宽/堆叠宽卡下标签与开关被 150~360
            // 纯空白脱开）。改 label 列（112）+ 行内距 16 → 开关列，两行同一内距/
            // 分栏对齐，行尾余白 = 惰性空间；行距取全站 16 刻度（行盒 28 + 16）。
            const float swW = kAutostartSwitchW;
            const float swH = kAutostartSwitchH;
            const float labelW = roundFs(112.0f);
            const float swX = 28.0f + labelW + roundFs(16.0f);
            const auto drawSwitchRow = [&](const std::string& rowId,
                                           const char* labelText,
                                           float rowYBase,
                                           bool value,
                                           const std::function<void(bool)>& on) {
                const float rowY = roundFs(rowYBase);
                const float rowH = roundFs(28.0f);
                // label 列定宽（窄档省略号兜底，label 不缩挤压开关）。
                // 字高真居中（同 statusPill）：开关已按行盒居中，label 须同口径。
                const float labelTextH = fs(13.0f) * 1.15f;
                ui.text(rowId + ".label")
                    .position(28.0f, rowY + (rowH - labelTextH) * 0.5f)
                    .size(labelW, labelTextH)
                    .text(labelText)
                    .fontSize(fs(13.0f))
                    .lineHeight(labelTextH)
                    .fontWeight(600)
                    .color(t.colors.textPrimary)
                    .maxWidth(labelW)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                // 开关 44×24 字面值：放大档行盒高于开关 → 居中（85% 档行盒更矮
                // 则贴顶，max 语义）
                ui_kit::wswitch(ui, rowId + ".sw", value, swX,
                                rowY + std::max(0.0f, (rowH - swH) * 0.5f),
                                swW, swH, t, on);
            };
            const float row1Y = narrow ? 80.0f : 64.0f;
            // 行随 schedule 开关：关则该行不建
            float rowY = row1Y;
            // 单行开关：卡高 = 行底（64+28=92 / 窄窗 80+28=108）+ 16 下边距 = 108 / 124
            if (moduleEnabled(in.cfg, kModuleIdSchedule)) {
                drawSwitchRow(id + ".fs", "调度全屏弹窗", rowY,
                              in.cfg.fullscreenPopup,
                              [f = a.applyFullscreenPopup](bool v) { f(v); });
            }
        })
        .build();
}

// 下拉出界则 openUp 向上；UAT3 多列分栏：两行改卡内双列同排（日志保留 | 日志级别，
// 列几何走 ui_kit::columnX），hint 从行内尾注并一行下移（hintRowBelowY），
// 卡高 170→144。行 y 单一来源 settings_ui_logic.h（logRow1LabelY，100% = 68）。
void drawLogCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();
    const float pageY = args.pageY;
    const float screenH = args.screenH;

    const auto compTheme = core::theme::componentTokensWeChat(t);
    const float hintFontSize = fs(12.0f);
    const float rowH = logFieldHeight();
    const float hintH = roundFs(16.0f);
    const float row1Y = logRow1LabelY();        // 两下拉同排行锚
    const float hintY = hintRowBelowY(row1Y);   // hint 并一行（两 hint 同 y）
    const float innerX = 28.0f;
    float colW = 0.0f;
    float col2X = 0.0f;
    ui_kit::columnX(w - 56.0f, 16.0f, &colW, &col2X);
    ui.stack(id)
        .size(w, h)
        .zIndex(30)
        .content([&] {
            // S6.1 玻璃退役→白卡 + Sm 阴影（日志卡原本无 bg，新增）+ H10 描边 + H15 轻微半透（kCardGlassAlpha）
            drawCardBg(ui, id, w, h, t, compTheme);

            cardTitle(ui, id, t, 16.0f, w - 56.0f, 22.0f, 22.0f, "日志");

            // 档位标签（0 = 永久）；存的是原始天数 int，清理任务按值读取
            static const char* kRetentionLabels[] = {"永久保留", "30 天", "365 天"};
            // 左列：日志保留
            ui_kit::formRow(ui, id, "日志保留", innerX, row1Y, colW, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    // UAT4 自适应：下拉填满控件区（kLogFieldWidth 240 固定帽退位）——
                    // 窄列 cw 已让位收缩，宽窗填满列内可用宽（与同步卡撑满同原则）。
                    const float ddW = cw;
                    ui.stack(id + ".ddwrap")
                        .position(cx, cy)
                        .size(ddW, ch)
                        .content([&] {
                            const bool openUp = dropdownPopupOverflows(
                                pageY, row1Y, rowH,
                                kRetentionPresetCount, screenH);
                            components::dropdown(ui, id + ".dd")
                                .size(ddW, ch)
                                .theme(compTheme)
                                .items(std::vector<std::string>(
                                    kRetentionLabels,
                                    kRetentionLabels + kRetentionPresetCount))
                                .selected(nearestIndex(in.cfg.logRetentionDays,
                                                       kRetentionPresets,
                                                       kRetentionPresetCount))
                                .open(isDropdownOpen(in.openDropdown,
                                                     Dropdown::Retention))
                                .openUp(openUp)
                                .onOpenChange([f = a.setDropdownOpen](bool v) {
                                    f(Dropdown::Retention, v);
                                })
                                .onChange([f = a.applyRetentionPreset](int idx) {
                                    f(idx);
                                })
                                .build();
                        })
                        .build();
                }, t);

            // 右列：日志级别（切档即时 core::log::setLevel，DEBUG 起打详录；重启由 onStart 恢复持久化档）
            ui_kit::formRow(ui, id + ".level", "日志级别", innerX + col2X,
                            row1Y, colW, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    // UAT4 自适应：同左列——填满控件区，固定帽退位（两下拉同宽口径不变）。
                    const float ddW = cw;
                    ui.stack(id + ".level.ddwrap")
                        .position(cx, cy)
                        .size(ddW, ch)
                        .content([&] {
                            const bool levelOpenUp = dropdownPopupOverflows(
                                pageY, row1Y, rowH,
                                kLogLevelPresetCount, screenH);
                            components::dropdown(ui, id + ".level.dd")
                                .size(ddW, ch)
                                .theme(compTheme)
                                .items(std::vector<std::string>(
                                    kLogLevelPresetLabels,
                                    kLogLevelPresetLabels + kLogLevelPresetCount))
                                .selected(logLevelIndex(in.cfg.logLevel))
                                .openUp(levelOpenUp)
                                .open(isDropdownOpen(in.openDropdown,
                                                     Dropdown::LogLevel))
                                .onOpenChange([f = a.setDropdownOpen](bool v) {
                                    f(Dropdown::LogLevel, v);
                                })
                                .onChange([f = a.applyLogLevelPreset](int idx) {
                                    f(idx);
                                })
                                .build();
                        })
                        .build();
                }, t);

            // hint 并一行下移：各随其列、同一行 y（窄列超宽省略号兜底）。
            ui.text(id + ".hint")
                .position(innerX, hintY)
                .size(colW, hintH)
                .text("0 = 永久保留；30 天为默认。切换档位立即清理一次。")
                .fontSize(hintFontSize)
                .lineHeight(hintH)
                .color(t.colors.textTertiary)
                .maxWidth(colW)
                .overflow(core::TextOverflow::Ellipsis)
                .clip()
                .build();
            ui.text(id + ".level.hint")
                .position(innerX + col2X, hintY)
                .size(colW, hintH)
                .text("DEBUG 最详尽（排障）；默认 INFO。切档即时生效。")
                .fontSize(hintFontSize)
                .lineHeight(hintH)
                .color(t.colors.textTertiary)
                .maxWidth(colW)
                .overflow(core::TextOverflow::Ellipsis)
                .clip()
                .build();
        })
        .build();
}

// 数据库自动备份卡（need455，日志 tab 首卡之后）：单开关行，默认开。
// 落点理由：通用/模块 tab 卡区高度已贴最小窗零滚动上限，本 tab 查看卡是
// FillRemainder，新增固定高卡只缩小查看区不产生页级滚动。
void drawDatabaseBackupCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();

    const auto compTheme = core::theme::componentTokensWeChat(t);
    const float rowY = roundFs(64.0f);
    const float rowH = roundFs(28.0f);
    const float labelW = roundFs(112.0f);
    ui.stack(id)
        .size(w, h)
        .zIndex(30)
        .content([&] {
            drawCardBg(ui, id, w, h, t, compTheme);
            cardTitle(ui, id, t, 16.0f, w - 56.0f, 22.0f, 22.0f, "数据备份");
            cardDesc(ui, id, t, 40.0f, std::max(0.0f, w - 56.0f), 16.0f,
                     "每小时整点备份数据库，滚动保留最近 24 份");
            // 行盒整高承载 + 垂直居中（need#549）：字高盒 13×1.15≈15 小于 CJK 字面高，
            // 配 clip 会截掉字底。
            ui.text(id + ".label")
                .position(28.0f, rowY)
                .size(labelW, rowH)
                .text("自动备份")
                .fontSize(fs(13.0f))
                .lineHeight(rowH)
                .fontWeight(600)
                .color(t.colors.textPrimary)
                .verticalAlign(core::VerticalAlign::Center)
                .maxWidth(labelW)
                .overflow(core::TextOverflow::Ellipsis)
                .build();
            ui_kit::wswitch(ui, id + ".sw", in.cfg.hourlyBackupEnabled,
                            28.0f + labelW + roundFs(16.0f),
                            rowY + std::max(0.0f, (rowH - kAutostartSwitchH) * 0.5f),
                            kAutostartSwitchW, kAutostartSwitchH, t,
                            [f = a.applyHourlyBackup](bool v) { f(v); });
        })
        .build();
}

// logTail 是内存快照（读盘在后台线程），本方法只渲染；刷新按钮只置 dirty 标记。
void drawLogViewCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();

    const auto compTheme = core::theme::componentTokensWeChat(t);
    // 日志行距随字号派生（B6）：行盒 16 固定 + 字号放大 = 行行叠印
    const float lineH = roundFs(16.0f);
    ui.stack(id)
        .size(w, h)
        .content([&] {
            // S6.1 玻璃退役→白卡 + Sm 阴影（日志查看卡原本无 bg，新增）+ H10 描边 + H15 轻微半透（kCardGlassAlpha）
            drawCardBg(ui, id, w, h, t, compTheme);

            const float btnW = 96.0f;
            cardTitle(ui, id, t, 16.0f, w - 56.0f - (btnW + 8.0f) * 2.0f, 22.0f, 22.0f,
                      "运行日志（末尾 100 行）");
            components::button(ui, id + ".refresh")
                .position(w - 28.0f - btnW, 14.0f)
                .size(btnW, 28.0f)
                .text("刷新")
                .icon(0xF021)  // fa-arrows-rotate
                .fontSize(fs(12.0f))
                .theme(compTheme, /*primary=*/false)
                .colors(t.colors.surfaceElevated, t.colors.hover,
                        t.colors.active)
                .textColor(t.colors.textPrimary)
                .radius(t.sizes.radiusSmall)
                .border(1.0f, t.colors.borderDefault)
                .onClick([f = a.requestLogTailReload] { f(); })
                .build();
            // 清理日志（need#549）：清空日志文件，与刷新同排同规格
            components::button(ui, id + ".clear")
                .position(w - 28.0f - (btnW + 8.0f) * 2.0f, 14.0f)
                .size(btnW, 28.0f)
                .text("清理日志")
                .icon(0xF2ED)  // fa-trash-can
                .fontSize(fs(12.0f))
                .theme(compTheme, /*primary=*/false)
                .colors(t.colors.surfaceElevated, t.colors.hover,
                        t.colors.active)
                .textColor(t.colors.textPrimary)
                .radius(t.sizes.radiusSmall)
                .border(1.0f, t.colors.borderDefault)
                .onClick([f = a.clearLogFile] { f(); })
                .build();
            const float areaTop = roundFs(48.0f);
            components::scrollView(ui, id + ".scroll")
                .position(28.0f, areaTop)
                .size(w - 56.0f, h - areaTop - 16.0f)
                .gap(0.0f)
                .step(lineH)
                .theme(compTheme)
                // contentKey 带 tail 版本号：刷新重读后内容高缓存失效重测
                .contentKey(id + ".scroll.v" +
                            std::to_string(in.logTailVersion))
                .offset(in.logViewScrollOffset)
                .onChange([f = a.logViewScrolled](float v) { f(v); })
                .content([&](eui::Ui& inner, float cw, float vh) {
                    (void)vh;
                    if (in.logTail.empty()) {
                        inner.text(id + ".empty")
                            .position(8.0f, 8.0f)
                            .size(cw - 16.0f, roundFs(20.0f))
                            .text("（暂无日志内容，或日志文件尚未生成，或均低于所选级别）")
                            .fontSize(fs(12.0f))
                            .lineHeight(roundFs(20.0f))
                            .color(t.colors.textTertiary)
                            .build();
                        return;
                    }
                    for (size_t i = 0; i < in.logTail.size(); ++i) {
                        inner.text(id + ".line." + std::to_string(i))
                            .position(
                                8.0f, static_cast<float>(i) * lineH)
                            .size(cw - 16.0f, lineH)
                            .text(in.logTail[i])
                            .fontSize(fs(11.0f))
                            .lineHeight(lineH)
                            // 日志行可能远超卡宽：放大档不裁会画到窗口右缘被硬切
                            .maxWidth(cw - 16.0f)
                            .overflow(core::TextOverflow::Clip)
                            .clip()
                            .color(t.colors.textSecondary)
                            .build();
                    }
                })
                .build();
        })
        .build();
}

// need:31 多显示器卡（模块 tab 全宽）：Win+D 接管开关 + 当前屏判定单选 +
// 任务栏按屏模式下拉/应用 + 提示/重启确认行。仅 Windows 能力支持时整卡可见
//（visible 门控在 settings_module 注册表）。
void drawShowDesktopCard(const CardDrawArgs& args) {
    auto [ui, id, w, h, t, in, a] = args.ctx();
    const float pageY = args.pageY;
    const float screenH = args.screenH;
    const auto compTheme = core::theme::componentTokensWeChat(t);

    const float row1Y = roundFs(50.0f);
    const float switchRowH = autostartRowHeight();
    const float rowH = logFieldHeight();
    const float row2Y = row1Y + switchRowH + roundFs(6.0f);
    const float row3Y = row2Y + rowH + roundFs(6.0f);
    const float row4Y = row3Y + rowH + roundFs(6.0f);
    const float hintY = row4Y + rowH + roundFs(6.0f);
    const float hintH = roundFs(28.0f);
    const float formX = 28.0f;
    const float formW = w - 56.0f;

    ui.stack(id)
        .size(w, h)
        .zIndex(30)  // 下拉弹层压在卡上方（同日志卡）
        .content([&] {
            drawCardBg(ui, id, w, h, t, compTheme);
            cardTitle(ui, id, t, 16.0f, w - 56.0f, 22.0f, 22.0f, "多显示器");

            // 行 1：Win+D 接管开关（wswitch 行盒居中，说明列省略号兜底）
            {
                const float labelW = roundFs(112.0f);
                const float descX = formX + labelW + roundFs(8.0f);
                const float descW = std::max(
                    0.0f,
                    w - 28.0f - kAutostartSwitchW - roundFs(12.0f) - descX);
                ui.text(id + ".takeover.label")
                    .position(formX, row1Y)
                    .size(labelW, switchRowH)
                    .text("Win+D 接管")
                    .fontSize(t.sizes.fontSizeBody - 1.0f)
                    .fontWeight(600)
                    .verticalAlign(core::VerticalAlign::Center)
                    .color(t.colors.textPrimary)
                    .maxWidth(labelW)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                ui.text(id + ".takeover.desc")
                    .position(descX, row1Y)
                    .size(descW, switchRowH)
                    .text("拦截系统 Win+D，仅最小化当前显示器窗口")
                    .fontSize(fs(12.0f))
                    .lineHeight(fs(12.0f) * 1.15f)
                    .verticalAlign(core::VerticalAlign::Center)
                    .color(t.colors.textTertiary)
                    .maxWidth(descW)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                ui_kit::wswitch(
                    ui, id + ".takeover.sw", in.showDesktopTakeover,
                    w - 28.0f - kAutostartSwitchW,
                    row1Y + std::max(0.0f,
                                     (switchRowH - kAutostartSwitchH) * 0.5f),
                    kAutostartSwitchW, kAutostartSwitchH, t,
                    [f = a.applyShowDesktopTakeover](bool v) { f(v); });
            }

            // 行 2：当前屏判定单选（两按钮分段，主色 = 当前选中）
            ui_kit::formRow(
                ui, id + ".target", "当前屏判定", formX, row2Y, formW, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    const float btnW = 128.0f;
                    const float gap = 8.0f;
                    const float ctlH = 28.0f;
                    const float ctlY = cy + (ch - ctlH) * 0.5f;
                    const int selected = in.cfg.showDesktopTargetMode;
                    components::button(ui, id + ".target.fg")
                        .position(cx, ctlY)
                        .size(btnW, ctlH)
                        .text("前台窗口所在屏")
                        .fontSize(fs(12.0f))
                        .theme(compTheme, selected == 0)
                        .radius(t.sizes.radiusSmall)
                        .onClick([f = a.applyShowDesktopTargetMode] { f(0); })
                        .build();
                    components::button(ui, id + ".target.mouse")
                        .position(cx + btnW + gap, ctlY)
                        .size(btnW, ctlH)
                        .text("始终鼠标所在屏")
                        .fontSize(fs(12.0f))
                        .theme(compTheme, selected == 1)
                        .radius(t.sizes.radiusSmall)
                        .onClick([f = a.applyShowDesktopTargetMode] { f(1); })
                        .build();
                },
                t);

            // 行 3：任务栏模式下拉（0 所有 / 1 主+窗口所在屏 / 2 仅窗口所在屏）+ 应用
            ui_kit::formRow(
                ui, id + ".taskbar", "任务栏按屏", formX, row3Y, formW, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    const float applyW = 64.0f;
                    const float gap = 8.0f;
                    const float ddW = std::max(120.0f, cw - applyW - gap);
                    static const char* kTaskbarLabels[] = {
                        "所有任务栏", "主任务栏 + 窗口所在屏", "仅窗口所在屏"};
                    const int selected =
                        (in.taskbarModeDraft >= 0 && in.taskbarModeDraft <= 2)
                            ? in.taskbarModeDraft
                            : in.cfg.taskbarPerMonitorMode;
                    ui.stack(id + ".taskbar.ddwrap")
                        .position(cx, cy)
                        .size(ddW, ch)
                        .content([&] {
                            const bool openUp = dropdownPopupOverflows(
                                pageY, row3Y, rowH, 3, screenH);
                            components::dropdown(ui, id + ".taskbar.dd")
                                .size(ddW, ch)
                                .theme(compTheme)
                                .items(std::vector<std::string>(
                                    kTaskbarLabels, kTaskbarLabels + 3))
                                .selected(selected >= 0 && selected <= 2
                                              ? selected
                                              : 0)
                                .openUp(openUp)
                                .open(isDropdownOpen(in.openDropdown,
                                                     Dropdown::TaskbarMode))
                                .onOpenChange([f = a.setDropdownOpen](bool v) {
                                    f(Dropdown::TaskbarMode, v);
                                })
                                .onChange([f = a.setTaskbarModeDraft](int idx) {
                                    f(idx);
                                })
                                .build();
                        })
                        .build();
                    components::button(ui, id + ".taskbar.apply")
                        .position(cx + cw - applyW,
                                  cy + (ch - 28.0f) * 0.5f)
                        .size(applyW, 28.0f)
                        .text("应用")
                        .fontSize(fs(12.0f))
                        .theme(compTheme, /*primary=*/false)
                        .colors(t.colors.surfaceElevated, t.colors.hover,
                                t.colors.active)
                        .textColor(t.colors.textPrimary)
                        .radius(t.sizes.radiusSmall)
                        .border(1.0f, t.colors.borderDefault)
                        .onClick([f = a.applyTaskbarMode] { f(); })
                        .build();
                },
                t);

            // 行 4：副屏按钮模式（MMTaskbarGlomLevel，0/1/2 三档）+ 应用
            ui_kit::formRow(
                ui, id + ".glom", "副屏按钮模式", formX, row4Y, formW, rowH,
                [&](eui::Ui& ui, float cx, float cy, float cw, float ch) {
                    const float applyW = 64.0f;
                    const float gap = 8.0f;
                    const float ddW = std::max(120.0f, cw - applyW - gap);
                    static const char* kGlomLabels[] = {
                        "始终合并隐藏标签", "任务栏满时合并隐藏标签",
                        "从不合并显示标题"};
                    const int selected =
                        (in.taskbarGlomDraft >= 0 && in.taskbarGlomDraft <= 2)
                            ? in.taskbarGlomDraft
                            : in.cfg.taskbarGlomLevel;
                    ui.stack(id + ".glom.ddwrap")
                        .position(cx, cy)
                        .size(ddW, ch)
                        .content([&] {
                            const bool openUp = dropdownPopupOverflows(
                                pageY, row4Y, rowH, 3, screenH);
                            components::dropdown(ui, id + ".glom.dd")
                                .size(ddW, ch)
                                .theme(compTheme)
                                .items(std::vector<std::string>(
                                    kGlomLabels, kGlomLabels + 3))
                                .selected(selected >= 0 && selected <= 2
                                              ? selected
                                              : 0)
                                .openUp(openUp)
                                .open(isDropdownOpen(in.openDropdown,
                                                     Dropdown::TaskbarGlom))
                                .onOpenChange([f = a.setDropdownOpen](bool v) {
                                    f(Dropdown::TaskbarGlom, v);
                                })
                                .onChange([f = a.setTaskbarGlomDraft](int idx) {
                                    f(idx);
                                })
                                .build();
                        })
                        .build();
                    components::button(ui, id + ".glom.apply")
                        .position(cx + cw - applyW,
                                  cy + (ch - 28.0f) * 0.5f)
                        .size(applyW, 28.0f)
                        .text("应用")
                        .fontSize(fs(12.0f))
                        .theme(compTheme, /*primary=*/false)
                        .colors(t.colors.surfaceElevated, t.colors.hover,
                                t.colors.active)
                        .textColor(t.colors.textPrimary)
                        .radius(t.sizes.radiusSmall)
                        .border(1.0f, t.colors.borderDefault)
                        .onClick([f = a.applyTaskbarMode] { f(); })
                        .build();
                },
                t);

            // 提示行 / 重启确认行：重启接口只由用户点「确认重启」后调用
            if (!in.taskbarRestartConfirm) {
                const std::string text =
                    in.showDesktopHint.empty()
                        ? std::string("任务栏按屏显示需重启资源管理器后生效")
                        : in.showDesktopHint;
                ui.text(id + ".hint")
                    .position(formX, hintY)
                    .size(formW, hintH)
                    .text(text)
                    .fontSize(fs(12.0f))
                    .lineHeight(hintH)
                    .verticalAlign(core::VerticalAlign::Center)
                    .color(in.showDesktopHintError ? t.colors.errorText
                                                   : t.colors.textTertiary)
                    .maxWidth(formW)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
            } else {
                const float btnW = 88.0f;
                const float btnH = 28.0f;
                const float btnY = hintY + (hintH - btnH) * 0.5f;
                const float cancelX = w - 28.0f - btnW;
                const float okX = cancelX - 8.0f - btnW;
                const float textW = std::max(0.0f, okX - 8.0f - formX);
                ui.text(id + ".confirm.text")
                    .position(formX, hintY)
                    .size(textW, hintH)
                    .text("已写入注册表，立即重启资源管理器生效？")
                    .fontSize(fs(12.0f))
                    .lineHeight(hintH)
                    .verticalAlign(core::VerticalAlign::Center)
                    .color(t.colors.textSecondary)
                    .maxWidth(textW)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                components::button(ui, id + ".confirm.ok")
                    .position(okX, btnY)
                    .size(btnW, btnH)
                    .text("确认重启")
                    .fontSize(fs(12.0f))
                    .theme(compTheme, /*primary=*/true)
                    .radius(t.sizes.radiusSmall)
                    .onClick([f = a.confirmTaskbarRestart] { f(); })
                    .build();
                components::button(ui, id + ".confirm.cancel")
                    .position(cancelX, btnY)
                    .size(btnW, btnH)
                    .text("稍后")
                    .fontSize(fs(12.0f))
                    .theme(compTheme, /*primary=*/false)
                    .radius(t.sizes.radiusSmall)
                    .onClick([f = a.cancelTaskbarRestart] { f(); })
                    .build();
            }
        })
        .build();
}

} // namespace module::settings
