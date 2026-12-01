// src/ui_kit/confirm_window_shell.cpp
// 独立置顶确认子窗壳实现（契约见 confirm_window_shell.h）。
#include "ui_kit/confirm_window_shell.h"

#include <components/button.h>
#include <core/render/text.h>
#include <core/window/window_backend.h>

#include "core/theme.h"
#include "ui_kit/dialog_form.h"
#include "ui_kit/metrics.h"

#include <algorithm>

namespace ui_kit {

namespace {
constexpr float kShellButtonFontSize = 14.0f;
constexpr float kShellButtonH = 40.0f;
constexpr float kShellButtonPadX = 24.0f;
constexpr float kDialogHeightMin = 212.0f;
}  // namespace

float confirmWindowButtonWidth(const std::string& label) {
    const float textW = core::TextPrimitive::measureTextWidth(
        label, "", core::theme::scaled(kShellButtonFontSize), 400);
    return std::max(dialogButtonMinW(), textW + kShellButtonPadX * 2.0f);
}

void composeConfirmWindowShell(eui::Ui& ui, const eui::Screen& screen,
                               const ConfirmWindowContentSpec& spec) {
    const core::theme::Tokens& t = core::theme::current();
    const float w = screen.width;
    const float h = screen.height;

    ui.rect(spec.idPrefix + ".bg")
        .position(0.0f, 0.0f)
        .size(w, h)
        .color(t.colors.surface)
        .build();

    drawDialogTitle(ui, spec.idPrefix + ".title", w, spec.title,
                    kDialogTitleFontSize, t.colors.errorText);
    ui.rect(spec.idPrefix + ".title.line")
        .position(0.0f, core::theme::scaled(52.0f))
        .size(w, 1.0f)
        .color(t.colors.borderDefault)
        .build();

    const float areaY = dialogHeaderH();
    drawDialogText(ui, spec.mainTextId, w, spec.mainText,
                   t.sizes.fontSizeBody, t.colors.textPrimary,
                   {.y = areaY, .height = 20.0f, .lineHeight = 20.0f});
    drawDialogText(ui, spec.subTextId, w, spec.subText,
                   t.sizes.fontSizeSmall, t.colors.textTertiary,
                   {.y = areaY + 30.0f, .height = 18.0f, .lineHeight = 18.0f});

    ui.rect(spec.idPrefix + ".footer.line")
        .position(0.0f, h - dialogFooterH())
        .size(w, 1.0f)
        .color(t.colors.borderMuted)
        .build();

    const float rowY = h - dialogFooterH() + core::theme::scaled(17.0f);
    float xRight = w - kDialogInsetX;

    const float confirmW = confirmWindowButtonWidth(spec.confirmLabel);
    auto confirmBtn = components::button(ui, spec.idPrefix + ".confirm");
    confirmBtn.position(xRight - confirmW, rowY)
        .size(confirmW, kShellButtonH)
        .text(spec.confirmLabel)
        .fontSize(core::theme::scaled(kShellButtonFontSize))
        .radius(t.sizes.radius)
        .textColor(t.colors.onPrimary);
    if (spec.confirmDanger) {
        confirmBtn.colors(t.colors.error, t.colors.error, t.colors.error);
    } else {
        confirmBtn.colors(t.colors.primary, t.colors.primaryHover,
                          t.colors.primaryPressed);
    }
    if (spec.onConfirm) {
        confirmBtn.onClick(spec.onConfirm);
    }
    confirmBtn.build();
    xRight -= confirmW + dialogButtonGap();

    const float cancelW = confirmWindowButtonWidth(spec.cancelLabel);
    auto cancelBtn = components::button(ui, spec.idPrefix + ".cancel");
    cancelBtn.position(xRight - cancelW, rowY)
        .size(cancelW, kShellButtonH)
        .text(spec.cancelLabel)
        .fontSize(core::theme::scaled(kShellButtonFontSize))
        .radius(t.sizes.radius)
        .colors(t.colors.surfaceElevated, t.colors.hover, t.colors.active)
        .textColor(t.colors.textPrimary)
        .border(1.0f, t.colors.borderDefault);
    if (spec.onCancel) {
        cancelBtn.onClick(spec.onCancel);
    }
    cancelBtn.build();
}

app::DslWindowConfig makeConfirmWindowConfig(const std::string& title,
                                             const std::string& pageId) {
    const core::theme::Tokens& t = core::theme::current();
    const int winW = static_cast<int>(dialogWidthPx(DialogWidth::Standard));
    const int winH = static_cast<int>(std::max(
        kDialogHeightMin, dialogHeaderH() + core::theme::scaled(54.0f) +
                              dialogFooterH() + dialogContentBottomGap()));

    int ax = 0, ay = 0, aw = 0, ah = 0;
    core::window::getPrimaryMonitorWorkArea(ax, ay, aw, ah);

    app::DslWindowConfig config{};
    config.title(title)
        .pageId(pageId)
        .clearColor(t.colors.surface)
        .windowSize(winW, winH)
        .resizable(false)
        .alwaysOnTop(true)
        .focusOnShow(true)
        .hideFromTaskbar(true)
        .titlebarExtendContent(false);
    if (aw > 0 && ah > 0) {
        config.windowPosition(ax + (aw - winW) / 2, ay + (ah - winH) / 2);
    }
    return config;
}

}  // namespace ui_kit
