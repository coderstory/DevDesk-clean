// src/module_settings/hotkey_card.cpp
// 「快捷键」卡实现（need556 F5）：卡壳/区头/动作行/提示槽/恢复默认。
// 布局基线 = docs/mockups/hotkey-settings-design.md v3 + 2026-12-02 实现偏离记录
//（模块 tab 零滚动收口 538→418）：卡内 padding 28（kCardPadX），左对齐同一左缘
//（§1.5）；单行区头（标题 19/600 + 行内副标 + 右侧「恢复默认」，去重复底钮）；
// 动作行高 34（85% 档兜底 30 + y 取整防半像素发虚；提示槽展开 56，冲突钮 +26）；
// 组合框与录制/清除钮统一高 28，动作名/按钮字号 13。
//
// 录制交互（方案卡 §二.9）：组合框 = 普通 input + onKeyEvent 透传（B2 已证
// input.h:262 用户回调先于内置编辑）；onFocus 进入录制，录制态吞全部按键
// 交模块层 hotkeyRecordKey 裁决（六态文案/禁绑/冲突提示在快照渲染）。
// 本卡是哑渲染，状态机纯逻辑在 hotkey_card.h（headless 可测）。
#include "hotkey_card.h"

#include "settings_ui_cards.h"  // CardDrawArgs 完整定义（hotkey_card.h 只前置声明）
#include "settings_ui_logic.h"

#include <core/component_theme.h>  // componentTokensWeChat（卡壳阴影/按钮主题）
#include <core/render/text.h>      // TextPrimitive::measureTextWidth（标题右排副标）

#include <components/button.h>
#include <components/input.h>

#include <ui_kit/card.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace module::settings {
namespace {

inline constexpr float kCardPadX = 28.0f;
inline constexpr float kTitleY = 16.0f;         // 单行区头 y（标题 + 行内副标 + 右侧「恢复默认」）
inline constexpr float kRowGap = 8.0f;          // 区头与首行间距（38+8=46）
inline constexpr float kRowH = 34.0f;           // 常规动作行高基准（偏离记录 2026-12-02）
inline constexpr float kRowHMin = 30.0f;        // 85% 档兜底行高（相对 28 控件上下各 1px，避免半像素发虚）
inline constexpr float kRowHintBand = 22.0f;    // 提示槽文案带高（100% 档展开行 = 34+22=56）
inline constexpr float kHintBtnH = 22.0f;       // 冲突内嵌钮最小高（85%/100% = 22，放大档随 roundFs）
inline constexpr float kComboW = 216.0f;        // 组合框宽（宽沿用设计稿 §十一，高按 2026-12-02 实现偏离记录收紧为 28）
inline constexpr float kComboWNarrow = 176.0f;
inline constexpr float kComboH = 28.0f;         // 与代理卡输入框同高（28）
inline constexpr float kBtnH = 28.0f;           // 与组合框等高（28）
inline constexpr float kBtnWRec = 64.0f;
inline constexpr float kBtnWClear = 56.0f;

float hotkeyBaseRowH() { return std::max(kRowHMin, roundFs(kRowH)); }
float hotkeyHintBtnH() { return std::max(kHintBtnH, roundFs(kHintBtnH)); }

float hotkeyRowHeightFor(const HotkeyCardRow& row) {
    // 从 hotkeyBaseRowH() 同源累加，防止 85% 档 base 抬底到 30 后与固定 56+26 脱节溢出
    const float base = hotkeyBaseRowH();
    const bool hasHintBtns =
        !row.hint.empty() && (row.hintBlocked || !row.pendingCombo.empty());
    if (hasHintBtns) {
        return base + roundFs(kRowHintBand) + hotkeyHintBtnH() + 4.0f;
    }
    if (row.capturing || !row.hint.empty()) {
        return base + roundFs(kRowHintBand);
    }
    return base;
}

} // namespace

// ── 状态机（header 声明实现）──────────────────────────────
bool hotkeyCaptureFeed(HotkeyCapture& capture, const eui::KeyEvent& key) {
    if (!key.isDown()) return false;
    const uint32_t mods = [&] {
        uint32_t m = 0;
        if (key.modifiers.shortcut()) m |= core::kGlobalHotKeyModControl;
        if (key.modifiers.alt) m |= core::kGlobalHotKeyModAlt;
        if (key.modifiers.shift) m |= core::kGlobalHotKeyModShift;
        if (key.modifiers.super) m |= core::kGlobalHotKeyModSuper;
        return m;
    }();
    // 修饰键本身（LeftControl 等）不入主键位，只刷新 mods
    const bool isModifierKey =
        key.key == eui::InputKey::LeftControl ||
        key.key == eui::InputKey::RightControl ||
        key.key == eui::InputKey::LeftAlt ||
        key.key == eui::InputKey::RightAlt ||
        key.key == eui::InputKey::LeftShift ||
        key.key == eui::InputKey::RightShift ||
        key.key == eui::InputKey::LeftSuper ||
        key.key == eui::InputKey::RightSuper;
    if (isModifierKey) {
        capture.mods = mods;
        return true;
    }
    // 主键捕获（Enter 由上层提交、Esc 由上层取消、Backspace 由上层清除——
    // 本层只记录；提交裁决（禁绑/冲突）在模块层）
    if (key.key != eui::InputKey::Enter && key.key != eui::InputKey::Escape &&
        key.key != eui::InputKey::Backspace) {
        capture.mods = mods;
        capture.pendingKey = static_cast<int>(key.key);
        return true;
    }
    return false;
}

std::string hotkeyCaptureComboText(const HotkeyCapture& capture) {
    if (capture.pendingKey <= 0) return {};
    return core::globalHotkeyComboFromParts(capture.mods, capture.pendingKey);
}

float hotkeyCardHeightFor(const HotkeyCardSnapshot& snap) {
    // 密度预算（零滚动收口）：单行区头（标题+行内副标+右侧「恢复默认」去重底钮）
    // + 动作行 ×(34 / 56 提示 / +26 冲突钮) + ≥16 下边距。各分量已包 roundFs，
    // 不可二次 roundFs（避免 85%/130% 档缩放平方漂移）。
    float h = roundFs(kTitleY) + roundFs(22.0f) + roundFs(kRowGap);
    for (const auto& row : snap.rows) {
        h += hotkeyRowHeightFor(row);
    }
    h += std::max(16.0f, roundFs(16.0f));
    return h;
}

void drawHotkeyCard(const CardDrawArgs& args) {
    eui::Ui& ui = args.ui;
    const std::string& id = args.id;
    const float w = args.w;
    const float h = args.h;
    const auto& in = args.in;
    const auto& a = args.a;
    const auto& t = args.t;
    const HotkeyCardSnapshot snap = in.hotkey;
    const auto compTheme = core::theme::componentTokensWeChat(t);

    ui.stack(id)
        .size(w, h)
        .content([&] {
        // 卡壳（§3.1：surface + radiusLarge + Sm 阴影 + 1px borderDefault）
        ui.rect(id + ".bg")
            .position(0.0f, 0.0f)
            .size(w, h)
            .color(ui_kit::cardSurface(t))
            .radius(t.sizes.radiusLarge)
            .shadow(components::theme::shadow(compTheme, 3.0f, 1.0f, 0.04f,
                                              0.02f))
            .border(1.0f, t.colors.borderDefault)
            .build();

        const float padX = kCardPadX;
        const float innerW = std::max(0.0f, w - 2.0f * padX);

        // 单行区头：标题左对齐 padX + 行内副标 + 右侧「恢复默认」（去除原重复底钮）
        const float titleY = roundFs(kTitleY);
        const float titleH = roundFs(22.0f);
        const float titleW = core::TextPrimitive::measureTextWidth(
            "快捷键", {}, t.sizes.fontSizeLarge, 600);
        const float restoreW = roundFs(76.0f);
        const float restoreX = w - padX - restoreW;
        ui.text(id + ".title")
            .position(padX, titleY)
            .size(titleW + 4.0f, titleH)
            .text("快捷键")
            .fontSize(t.sizes.fontSizeLarge)
            .lineHeight(titleH)
            .fontWeight(600)
            .color(t.colors.textPrimary)
            .build();
        const float hintX = padX + titleW + 12.0f;
        const float hintW = std::max(0.0f, restoreX - 12.0f - hintX);
        ui.text(id + ".hint")
            .position(hintX, titleY)
            .size(hintW, titleH)
            .text("全局快捷键在任意应用中按下即可生效")
            .fontSize(fs(12.0f))
            .lineHeight(titleH)
            .color(t.colors.textTertiary)
            .maxWidth(hintW)
            .overflow(core::TextOverflow::Ellipsis)
            .clip()
            .build();
        components::button(ui, id + ".restore")
            .position(restoreX, titleY)
            .size(restoreW, titleH)
            .text("恢复默认")
            .fontSize(fs(12.0f))
            .theme(compTheme, /*primary=*/false)
            .colors(t.colors.surfaceElevated, t.colors.hover,
                    t.colors.active)
            .textColor(t.colors.primaryText)
            .radius(t.sizes.radiusSmall)
            .onClick([f = a.restoreHotkeyDefaults] { f(); })
            .build();

        // 动作行（2 行平铺，无组头；主行控件居中于 baseRowH 并整像素对齐，提示槽展开不推偏主行）
        const float baseRowH = hotkeyBaseRowH();
        float rowY = titleY + titleH + roundFs(kRowGap);
        for (std::size_t i = 0; i < snap.rows.size(); ++i) {
            const HotkeyCardRow& row = snap.rows[i];
            const float rowH = hotkeyRowHeightFor(row);
            const std::string rid = id + ".row" + std::to_string(i);
            const bool disabled = !row.moduleEnabled;

            ui.rect(rid + ".bg")
                .position(0.0f, rowY)
                .size(w, rowH)
                .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                .radius(t.sizes.radius)
                .build();

            // 动作名（弹性列：组合框 + 按钮组占位扣除；§1.5 左缘 = padX）
            const float comboW = args.narrow ? kComboWNarrow : kComboW;
            const float nameW = std::max(
                0.0f, innerW - comboW - 12.0f - kBtnWRec - 8.0f -
                          (row.canClear && !row.combo.empty() ? kBtnWClear + 8.0f : 0.0f));
            const float nameH = roundFs(20.0f);
            ui.text(rid + ".name")
                .position(padX, rowY + std::floor((baseRowH - nameH) * 0.5f))
                .size(nameW, nameH)
                .text(disabled ? std::string(row.displayName) + "  ⛔模块已禁用"
                               : row.displayName)
                .fontSize(fs(13.0f))
                .lineHeight(nameH)
                .color(disabled ? t.colors.textTertiary : t.colors.textPrimary)
                .overflow(core::TextOverflow::Ellipsis)
                .clip()
                .build();

            // 组合框（onFocus 进入录制；录制态吞键；§3.4 六态文案在 value/placeholder）
            // y 向下取整落整像素，避免非 Retina 下奇数行高差致 1px 边框半像素发虚
            const float comboY = rowY + std::floor((baseRowH - kComboH) * 0.5f);
            const float comboXDisp = w - padX - comboW;
            const bool capturing = row.capturing;
            const std::string comboLabel = capturing
                ? (row.capture.pendingKey > 0
                       ? hotkeyCaptureComboText(row.capture)
                       : "")
                : row.combo;

            components::input(ui, rid + ".combo")
                .position(comboXDisp, comboY)
                .size(comboW, kComboH)
                .value(capturing && row.capture.pendingKey > 0
                           ? hotkeyCaptureComboText(row.capture)
                           : "")
                .placeholder(capturing
                                 ? (row.capture.pendingKey > 0
                                        ? hotkeyCaptureComboText(row.capture)
                                        : "按下组合键…  Esc 取消")
                                 : (row.combo.empty() ? "未设置" : comboLabel))
                .readOnly(true)
                .theme(compTheme)
                .onFocus([f = a.hotkeyToggleRecord,
                          index = static_cast<int>(i)](bool focused) {
                    if (focused) f(index);
                })
                .onKeyEvent([f = a.hotkeyRecordKey,
                             index = static_cast<int>(i),
                             capturing](const core::KeyEvent& key) -> bool {
                    if (capturing) {
                        f(index, key);
                        return true;  // 录制态吞全部按键（含中间态）
                    }
                    return false;
                })
                .build();
            // 禁用态：组合框上叠不可点拦截（灰化 + 点击 toast 归模块层）
            if (disabled) {
                ui.rect(rid + ".disable")
                    .position(comboXDisp, comboY)
                    .size(comboW, kComboH)
                    .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                    .onPress([f = a.hotkeyDisabledRowTapped,
                             index = static_cast<int>(i)](const eui::PointerEvent&, const eui::Rect&) { f(index); })
                    .build();
            }

            // 录制/清除按钮组（与组合框等高 28 且整像素居中；清除仅可清空行 + 未录制）
            const float btnY = rowY + std::floor((baseRowH - kBtnH) * 0.5f);
            const float recX = comboXDisp - 8.0f - kBtnWRec;
            components::button(ui, rid + ".rec")
                .position(recX, btnY)
                .size(kBtnWRec, kBtnH)
                .text(row.capturing ? "取消" : "录制")
                .fontSize(fs(13.0f))
                .theme(compTheme, /*primary=*/false)
                .textColor(t.colors.primaryText)
                .radius(t.sizes.radius)
                .onClick([f = a.hotkeyToggleRecord,
                          index = static_cast<int>(i)] { f(index); })
                .build();
            if (row.canClear && !row.combo.empty() && !row.capturing &&
                !disabled) {
                const float clrX = recX - 8.0f - kBtnWClear;
                components::button(ui, rid + ".clr")
                    .position(clrX, btnY)
                    .size(kBtnWClear, kBtnH)
                    .text("清除")
                    .fontSize(fs(13.0f))
                    .theme(compTheme, /*primary=*/false)
                    .textColor(t.colors.textSecondary)
                    .radius(t.sizes.radius)
                    .onClick([f = a.hotkeyClearCombo,
                              index = static_cast<int>(i)] { f(index); })
                    .build();
            }

            // 提示槽（行内第二行，左对齐 padX；§3.5 红字/灰字 + 可选「换个组合」）
            if (!row.hint.empty()) {
                ui.text(rid + ".hint")
                    .position(padX, rowY + baseRowH + 2.0f)
                    .size(innerW, roundFs(18.0f))
                    .text(row.hint)
                    .fontSize(fs(12.0f))
                    .lineHeight(roundFs(18.0f))
                    .color(row.hintError ? t.colors.errorText
                                         : t.colors.textTertiary)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                const float hintBtnY = rowY + baseRowH + roundFs(kRowHintBand);
                const float hintBtnH = hotkeyHintBtnH();
                if (row.hintBlocked) {
                    // OS 域硬冲突：仅 [换个组合]（无覆盖权）
                    components::button(ui, rid + ".alt")
                        .position(padX, hintBtnY)
                        .size(roundFs(96.0f), hintBtnH)
                        .text("换个组合")
                        .fontSize(fs(12.0f))
                        .theme(compTheme, /*primary=*/false)
                        .textColor(t.colors.primaryText)
                        .radius(t.sizes.radiusSmall)
                        .onClick([f = a.hotkeyCancelRecord,
                                  index = static_cast<int>(i)] { f(index); })
                        .build();
                } else if (!row.pendingCombo.empty()) {
                    // 应用内冲突：双按钮 [仍要使用]（覆盖应用内域）[换个组合]
                    components::button(ui, rid + ".force")
                        .position(padX, hintBtnY)
                        .size(roundFs(96.0f), hintBtnH)
                        .text("仍要使用")
                        .fontSize(fs(12.0f))
                        .theme(compTheme, /*primary=*/false)
                        .textColor(t.colors.primaryText)
                        .radius(t.sizes.radiusSmall)
                        .onClick([f = a.hotkeyForceUse,
                                  index = static_cast<int>(i)] { f(index); })
                        .build();
                    components::button(ui, rid + ".alt")
                        .position(padX + roundFs(104.0f), hintBtnY)
                        .size(roundFs(96.0f), hintBtnH)
                        .text("换个组合")
                        .fontSize(fs(12.0f))
                        .theme(compTheme, /*primary=*/false)
                        .textColor(t.colors.textSecondary)
                        .radius(t.sizes.radiusSmall)
                        .onClick([f = a.hotkeyCancelRecord,
                                  index = static_cast<int>(i)] { f(index); })
                        .build();
                }
            }
            rowY += rowH;
        }
    });
}

} // namespace module::settings