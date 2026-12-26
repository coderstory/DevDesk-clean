#include "pool_overlays.h"

#include <components/scrollview.h>

#include <core/component_theme.h>

#include <algorithm>

namespace module::pool {

namespace {
// 2026-12-26 用户可用性令：弹层加大（宽 380/行 56/底行 52/按钮点击区 ≥44/内边距 12 对称）。
constexpr float kPopoverMaxW = 380.0f;
constexpr float kPopoverRowH = 56.0f;
constexpr float kPopoverFooterH = 52.0f;
constexpr float kPopoverPad = 12.0f;
constexpr float kPopoverButtonH = 44.0f;
} // namespace

void composePopover(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float pageH,
                    const PopoverAnchor& anchor, const PopoverRenderModel& model,
                    const PopoverCallbacks& cb) {
    const float width = std::min(kPopoverMaxW, pageW - 24.0f);
    const float rowsTotalH = static_cast<float>(model.rows.size()) * kPopoverRowH;
    const float contentH = rowsTotalH + kPopoverFooterH + kPopoverPad * 2.0f;
    const float belowY = anchor.y + anchor.h + 4.0f;
    const float availBelow = std::max(0.0f, pageH - belowY);
    bool openUp = availBelow < contentH;
    float height = contentH;
    float px = std::clamp(anchor.x + anchor.w - width, 0.0f, std::max(0.0f, pageW - width));
    float py = belowY;
    if (openUp) {
        height = std::min(contentH, std::max(0.0f, anchor.y - 4.0f));
        py = std::max(0.0f, anchor.y - 4.0f - height);
    } else {
        py = std::min(belowY, std::max(0.0f, pageH - height));
    }

    // 点外部关闭遮罩（根级，位于弹层之下）。
    ui.rootStack("pool.popover.backdrop")
        .position(0.0f, 0.0f)
        .size(pageW, pageH)
        .onClick([cb] {
            if (cb.onClose) cb.onClose();
        })
        .build();

    ui.rootStack("pool.popover.root").position(px, py).size(width, height).clip(true).content([&] {
        ui.rect("pool.popover.bg")
            .position(0.0f, 0.0f)
            .size(width, height)
            .radius(12.0f)
            .color(t.colors.surfaceElevated)
            .border(1.0f, t.colors.borderDefault)
            .build();

        const float innerW = width - kPopoverPad * 2.0f;
        const float footerY = height - kPopoverFooterH - kPopoverPad;
        const float rowsViewH = std::max(0.0f, footerY - kPopoverPad);
        components::scrollView(ui, "pool.popover.rows")
            .position(kPopoverPad, kPopoverPad)
            .size(innerW, rowsViewH)
            .gap(0.0f)
            .step(kPopoverRowH)
            .scrollbarWidth(8.0f)
            .scrollbarGap(0.0f)
            .scrollbarOverlay(true)
            .theme(core::theme::componentTokens(t))
            .offset(model.rowsScrollOffset)
            .contentHeightProvider([rowsTotalH](float, float) { return rowsTotalH; })
            .onChange([cb](float v) {
                if (cb.onRowsScroll) cb.onRowsScroll(v);
            })
            .content([&](eui::Ui& inner, float contentWidth, float /*vh*/) {
                for (size_t i = 0; i < model.rows.size(); ++i) {
                    const RecentRowData& row = model.rows[i];
                    const std::string rid = "pool.popover.row." + std::to_string(i);
                    inner.stack(rid)
                        .size(contentWidth, kPopoverRowH)
                        .onClick([cb, i, unavailable = row.unavailable] {
                            if (!unavailable && cb.onPickRow) cb.onPickRow(static_cast<int>(i));
                        })
                        .content([&] {
                            inner.rect(rid + ".bg")
                                .position(0.0f, 0.0f)
                                .size(contentWidth, kPopoverRowH)
                                .color(row.current ? t.colors.active : t.colors.surfaceElevated)
                                .build();
                            if (row.current) {
                                inner.rect("pool.popover.currentMarker")
                                    .position(0.0f, 0.0f)
                                    .size(2.0f, kPopoverRowH)
                                    .color(t.colors.primary)
                                    .build();
                            }
                            inner.text(rid + ".name")
                                .position(10.0f, 10.0f)
                                .size(contentWidth - 20.0f - (row.unavailable ? 56.0f : 16.0f), 20.0f)
                                .text(row.name)
                                .fontSize(core::theme::scaled(14.0f))
                                .fontWeight(600)
                                .wrap(false)
                                .color(row.unavailable ? t.colors.textTertiary : t.colors.textPrimary)
                                .build();
                            inner.text(rid + ".path")
                                .position(10.0f, 32.0f)
                                .size(contentWidth - 20.0f - (row.unavailable ? 56.0f : 0.0f), 18.0f)
                                .text(row.path)
                                .fontSize(core::theme::scaled(12.0f))
                                .fontFamily("monospace")
                                .wrap(false)
                                .color(t.colors.textTertiary)
                                .build();
                            if (row.current) {
                                inner.text(rid + ".check")
                                    .position(contentWidth - 22.0f, 18.0f)
                                    .size(16.0f, 20.0f)
                                    .icon(0xF00C)
                                    .fontSize(core::theme::scaled(12.0f))
                                    .horizontalAlign(eui::HorizontalAlign::Right)
                                    .color(t.colors.primary)
                                    .build();
                            }
                            if (row.unavailable) {
                                const float bw = 48.0f;
                                const float bx = contentWidth - bw - 8.0f;
                                inner.stack(rid + ".unavailableBadge")
                                    .position(bx, 18.0f)
                                    .size(bw, 20.0f)
                                    .content([&] {
                                        inner.rect(rid + ".unavailableBadge.bg")
                                            .position(0.0f, 0.0f)
                                            .size(bw, 20.0f)
                                            .radius(6.0f)
                                            .color(t.colors.error)
                                            .opacity(0.12f)
                                            .build();
                                        inner.text(rid + ".unavailableBadge.text")
                                            .position(0.0f, 0.0f)
                                            .size(bw, 20.0f)
                                            .text("不可用")
                                            .fontSize(core::theme::scaled(12.0f))
                                            .fontWeight(500)
                                            .horizontalAlign(eui::HorizontalAlign::Center)
                                            .verticalAlign(eui::VerticalAlign::Center)
                                            .color(t.colors.errorText)
                                            .build();
                                    })
                                    .build();
                            }
                        })
                        .build();
                }
            })
            .build();

        {
            ui.stack("pool.popover.footer")
                .position(kPopoverPad, footerY)
                .size(innerW, kPopoverFooterH)
                .content([&] {
                    ui.rect("pool.popover.footer.border")
                        .position(0.0f, 0.0f)
                        .size(innerW, 1.0f)
                        .color(t.colors.borderMuted)
                        .build();
                    ui.stack("pool.popover.browseBtn")
                        .position(0.0f, 4.0f)
                        .size(88.0f, kPopoverButtonH)
                        .onClick([cb] {
                            if (cb.onBrowse) cb.onBrowse();
                        })
                        .content([&] {
                            ui.text("pool.popover.browseBtn.text")
                                .position(0.0f, 0.0f)
                                .size(88.0f, kPopoverButtonH)
                                .text("浏览目录…")
                                .fontSize(core::theme::scaled(12.0f))
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(t.colors.primaryText)
                                .build();
                        })
                        .build();
                    {
                        const std::string label =
                            "清理失效项（" + std::to_string(model.unavailableCount) + "）";
                        ui.stack("pool.popover.cleanupBtn")
                            .position(innerW - 136.0f, 4.0f)
                            .size(132.0f, kPopoverButtonH)
                            .onClick([cb] {
                                if (cb.onCleanup) cb.onCleanup();
                            })
                            .content([&] {
                                ui.text("pool.popover.cleanupBtn.text")
                                    .position(0.0f, 0.0f)
                                    .size(132.0f, kPopoverButtonH)
                                    .text(label)
                                    .fontSize(core::theme::scaled(12.0f))
                                    .horizontalAlign(eui::HorizontalAlign::Right)
                                    .verticalAlign(eui::VerticalAlign::Center)
                                    .color(t.colors.errorText)
                                    .build();
                            })
                            .build();
                    }
                })
                .build();
        }
    }).build();
}

void composeErrorBar(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float y,
                     const ErrorView& view, std::function<void()> onAction,
                     std::function<void()> onClose, std::function<void()> onSecondary) {
    const float barH = 44.0f;
    ui.rootStack("pool.bar.pageError").position(0.0f, y).size(pageW, barH).content([&] {
        ui.rect("pool.bar.pageError.bg")
            .position(0.0f, 0.0f)
            .size(pageW, barH)
            .color(t.colors.error)
            .opacity(0.12f)
            .build();
        ui.text("pool.bar.primary")
            .position(16.0f, 4.0f)
            .size(pageW - 220.0f, 18.0f)
            .text(view.primary)
            .fontSize(core::theme::scaled(13.0f))
            .fontWeight(600)
            .wrap(false)
            .color(t.colors.errorText)
            .build();
        ui.text("pool.bar.guide")
            .position(16.0f, 22.0f)
            .size(pageW - 220.0f, 16.0f)
            .text(view.guide)
            .fontSize(core::theme::scaled(12.0f))
            .wrap(false)
            .color(t.colors.textSecondary)
            .build();
        float bx = pageW - 16.0f;
        if (view.action[0] != '\0') {
            const float bw = 72.0f;
            bx -= bw;
            ui.stack("pool.bar.actionBtn")
                .position(bx, 8.0f)
                .size(bw, 28.0f)
                .onClick([onAction] {
                    if (onAction) onAction();
                })
                .content([&] {
                    ui.rect("pool.bar.actionBtn.bg")
                        .position(0.0f, 0.0f)
                        .size(bw, 28.0f)
                        .radius(8.0f)
                        .color(t.colors.surface)
                        .build();
                    ui.text("pool.bar.actionBtn.text")
                        .position(0.0f, 0.0f)
                        .size(bw, 28.0f)
                        .text(view.action)
                        .fontSize(core::theme::scaled(12.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(t.colors.textPrimary)
                        .build();
                })
                .build();
            bx -= 8.0f;
        }
        if (view.secondaryAction[0] != '\0') {
            const float bw = 72.0f;
            bx -= bw;
            ui.stack("pool.bar.secondaryBtn")
                .position(bx, 8.0f)
                .size(bw, 28.0f)
                .onClick([onSecondary] {
                    if (onSecondary) onSecondary();
                })
                .content([&] {
                    ui.rect("pool.bar.secondaryBtn.bg")
                        .position(0.0f, 0.0f)
                        .size(bw, 28.0f)
                        .radius(8.0f)
                        .color(t.colors.surface)
                        .build();
                    ui.text("pool.bar.secondaryBtn.text")
                        .position(0.0f, 0.0f)
                        .size(bw, 28.0f)
                        .text(view.secondaryAction)
                        .fontSize(core::theme::scaled(12.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(t.colors.textPrimary)
                        .build();
                })
                .build();
            bx -= 8.0f;
        }
        if (view.closeable) {
            ui.stack("pool.bar.closeBtn")
                .position(bx - 24.0f, 10.0f)
                .size(24.0f, 24.0f)
                .onClick([onClose] {
                    if (onClose) onClose();
                })
                .content([&] {
                    ui.text("pool.bar.closeBtn.text")
                        .position(0.0f, 0.0f)
                        .size(24.0f, 24.0f)
                        .icon(0xF00D)
                        .fontSize(core::theme::scaled(11.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(t.colors.textTertiary)
                        .build();
                })
                .build();
        }
    }).build();
}

} // namespace module::pool