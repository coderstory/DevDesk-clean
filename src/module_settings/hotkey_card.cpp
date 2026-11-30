// src/module_settings/hotkey_card.cpp
// 「快捷键」卡实现（need556 F5）：卡壳/区头/动作行/提示槽/恢复默认键位。
// 布局遵循设计文档 v3：卡内 padding 28（kCardPadX），全部内容左对齐同一左缘
//（§1.5 硬约束，行内容无水平 padding）；区头 40 高（标题 19/600 + 副标 12 +
// 右侧「恢复默认」ghost）；动作行高 48（提示槽展开 66），行网格
// minmax(0,1fr) auto auto 列距 12；组合框固定宽（216/窄窗 176）高 36。
//
// 录制交互（方案卡 §二.9）：组合框 = 普通 input + onKeyEvent 透传（B2 已证
// input.h:262 用户回调先于内置编辑）；onFocus 进入录制，录制态吞全部按键
// 交模块层 hotkeyRecordKey 裁决（六态文案/禁绑/冲突提示在快照渲染）。
// 本卡是哑渲染，状态机纯逻辑在 hotkey_card.h（headless 可测）。
#include "hotkey_card.h"

#include "settings_ui_cards.h"  // CardDrawArgs 完整定义（hotkey_card.h 只前置声明）
#include "settings_ui_logic.h"

#include <core/component_theme.h>  // componentTokensWeChat（卡壳阴影/按钮主题）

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
inline constexpr float kTitleY = 16.0f;    // 标题带 y（19/600 盒 22）
inline constexpr float kHintY = 40.0f;     // 副标带 y（12 盒 16）
inline constexpr float kRowGap = 8.0f;     // 副标与首行动距
inline constexpr float kRowH = 48.0f;      // 动作行高（§3.3）
inline constexpr float kRowHExpanded = 66.0f;  // 提示槽展开行高（§3.5）
inline constexpr float kComboW = 216.0f;   // 组合框宽（§3.3 三档 216/192/176）
inline constexpr float kComboWNarrow = 176.0f;
inline constexpr float kComboH = 36.0f;
inline constexpr float kBtnH = 32.0f;      // 录制/清除钮高
inline constexpr float kBtnWRec = 64.0f;
inline constexpr float kBtnWClear = 56.0f;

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
    // §1.3 密度预算：标题 22 + 副标 16 + 8 距 + 行 ×(48 或 66 提示槽) + 卡底钮带
    float h = roundFs(kTitleY) + roundFs(22.0f) + roundFs(16.0f) +
              roundFs(kRowGap);
    for (const auto& row : snap.rows) {
        h += (row.capturing || !row.hint.empty()) ? roundFs(kRowHExpanded)
                                                  : roundFs(kRowH);
    }
    // 卡底恢复默认按钮带（12 距 + 32 + 12）
    h += roundFs(12.0f) + roundFs(kBtnH) + roundFs(12.0f);
    return roundFs(h);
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

        // 区头：标题 + 副标（左对齐同一左缘 = padX；§1.5）
        ui.text(id + ".title")
            .position(padX, roundFs(kTitleY))
            .size(innerW, roundFs(22.0f))
            .text("快捷键")
            .fontSize(t.sizes.fontSizeLarge)
            .lineHeight(roundFs(22.0f))
            .fontWeight(600)
            .color(t.colors.textPrimary)
            .build();
        ui.text(id + ".hint")
            .position(padX, roundFs(kHintY))
            .size(std::max(0.0f, innerW - roundFs(96.0f) - 8.0f),
                  roundFs(16.0f))
            .text("全局快捷键在任意应用中按下即可生效")
            .fontSize(fs(12.0f))
            .lineHeight(roundFs(16.0f))
            .color(t.colors.textTertiary)
            .overflow(core::TextOverflow::Ellipsis)
            .clip()
            .build();
        // 区头右侧「恢复默认」（ghost，按钮左缘位于副标区右——§1.5 只约束左缘）
        components::button(ui, id + ".restore")
            .position(w - padX - roundFs(96.0f), roundFs(kHintY) - 2.0f)
            .size(roundFs(96.0f), roundFs(22.0f))
            .text("恢复默认")
            .fontSize(fs(12.0f))
            .theme(compTheme, /*primary=*/false)
            .colors(t.colors.surfaceElevated, t.colors.hover,
                    t.colors.active)
            .textColor(t.colors.primaryText)
            .radius(t.sizes.radiusSmall)
            .onClick([f = a.restoreHotkeyDefaults] { f(); })
            .build();

        // 动作行（2 行平铺，无组头；§1.3 行距 0 + 行高 48）
        float rowY = roundFs(kHintY) + roundFs(16.0f) + roundFs(kRowGap);
        for (std::size_t i = 0; i < snap.rows.size(); ++i) {
            const HotkeyCardRow& row = snap.rows[i];
            const bool expanded = row.capturing || !row.hint.empty();
            const float rowH = expanded ? roundFs(kRowHExpanded)
                                        : roundFs(kRowH);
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
            ui.text(rid + ".name")
                .position(padX, rowY + (rowH - roundFs(24.0f)) * 0.5f)
                .size(nameW, roundFs(24.0f))
                .text(disabled ? std::string(row.displayName) + "  ⛔模块已禁用"
                               : row.displayName)
                .fontSize(fs(15.0f))
                .lineHeight(roundFs(24.0f))
                .color(disabled ? t.colors.textTertiary : t.colors.textPrimary)
                .overflow(core::TextOverflow::Ellipsis)
                .clip()
                .build();

            // 组合框（onFocus 进入录制；录制态吞键；§3.4 六态文案在 value/placeholder）
            const float comboY = rowY + (rowH - kComboH) * 0.5f;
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

            // 录制/清除按钮组（§3.3：高 32 圆角 10；ghost；清除仅可清空行 + 未录制）
            const float btnY = rowY + (rowH - kBtnH) * 0.5f;
            const float recX = comboXDisp - 8.0f - kBtnWRec;
            components::button(ui, rid + ".rec")
                .position(recX, btnY)
                .size(kBtnWRec, kBtnH)
                .text(row.capturing ? "取消" : "录制")
                .fontSize(fs(14.0f))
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
                    .fontSize(fs(14.0f))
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
                    .position(padX, rowY + roundFs(kRowH) + 4.0f)
                    .size(innerW, roundFs(18.0f))
                    .text(row.hint)
                    .fontSize(fs(12.0f))
                    .lineHeight(roundFs(18.0f))
                    .color(row.hintError ? t.colors.errorText
                                         : t.colors.textTertiary)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                if (row.hintBlocked) {
                    // OS 域硬冲突：仅 [换个组合]（无覆盖权）
                    components::button(ui, rid + ".alt")
                        .position(padX, rowY + roundFs(kRowH) + 26.0f)
                        .size(roundFs(96.0f), 24.0f)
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
                        .position(padX, rowY + roundFs(kRowH) + 26.0f)
                        .size(roundFs(96.0f), 24.0f)
                        .text("仍要使用")
                        .fontSize(fs(12.0f))
                        .theme(compTheme, /*primary=*/false)
                        .textColor(t.colors.primaryText)
                        .radius(t.sizes.radiusSmall)
                        .onClick([f = a.hotkeyForceUse,
                                  index = static_cast<int>(i)] { f(index); })
                        .build();
                    components::button(ui, rid + ".alt")
                        .position(padX + roundFs(104.0f),
                                  rowY + roundFs(kRowH) + 26.0f)
                        .size(roundFs(96.0f), 24.0f)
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

        // 卡底「恢复默认键位」：与动作行同左缘（§1.5）
        components::button(ui, id + ".footer")
            .position(padX, rowY + roundFs(12.0f))
            .size(roundFs(128.0f), kBtnH)
            .text("恢复默认键位")
            .fontSize(fs(14.0f))
            .theme(compTheme, /*primary=*/false)
            .colors(t.colors.surfaceElevated, t.colors.hover,
                    t.colors.active)
            .textColor(t.colors.primaryText)
            .radius(t.sizes.radius)
            .onClick([f = a.restoreHotkeyDefaults] { f(); })
            .build();
    });
}

} // namespace module::settings