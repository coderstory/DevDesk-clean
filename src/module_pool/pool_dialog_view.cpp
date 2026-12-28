#include "module_pool/pool_dialog_view.h"

#include <algorithm>
#include <functional>
#include <string>
#include <utility>

#include <components/input.h>
#include <core/component_theme.h>

namespace module::pool {

namespace {

void button(eui::Ui& ui, const core::theme::Tokens& t, const std::string& id,
            const std::string& label, float x, float y, float w, float h, bool disabled,
            std::function<void()> on, const char* slot = "") {
    ui.stack(id)
        .position(x, y)
        .size(w, h)
        .disabled(disabled)
        .onClick(std::move(on))
        .content([&] {
            ui.rect(id + ".bg")
                .position(0.0f, 0.0f)
                .size(w, h)
                .radius(8.0f)
                .color(std::string(slot) == "primary" ? t.colors.primary : t.colors.surface)
                .border(1.0f, t.colors.borderDefault)
                .build();
            ui.text(id + ".text")
                .position(0.0f, 0.0f)
                .size(w, h)
                .text(label)
                .fontSize(core::theme::scaled(12.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(std::string(slot) == "primary" ? t.colors.onPrimary : t.colors.textPrimary)
                .build();
        })
        .build();
}

} // namespace

void composeDialog(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float pageH,
                   float dialogW, const DialogRenderModel& m, const DialogCallbacks& cb) {
    const float dw = dialogW > 0.0f ? dialogW : 504.0f;
    const bool compact = pageH < 560.0f;  // 小窗（探针 420/最小窗）压紧行距保证错误条与按钮可点
    // 多行详情输入：compact 3 行可视，常规 5 行；更高由内滚与软换行承接
    const float detailBoxH = compact ? 60.0f : 96.0f;
    const float detailLabelH = compact ? 12.0f : 18.0f;
    const float dh = compact ? std::max(320.0f, pageH - 8.0f) : 540.0f;
    const float dx = (pageW - dw) * 0.5f;
    const float dy = (pageH - dh) * 0.5f > 0.0f ? (pageH - dh) * 0.5f : 4.0f;
    const bool dis = m.form.submitting;
    ui.stack("pool.dialog.root")
        .position(dx, dy)
        .size(dw, dh)
        .zIndex(70)
        .accessible(::core::AccessibleRole::Dialog, "新增条目")
        .content([&] {
            ui.rect("pool.dialog.bg")
                .position(0.0f, 0.0f)
                .size(dw, dh)
                .radius(12.0f)
                .color(t.colors.surface)
                .border(1.0f, t.colors.borderDefault)
                .build();
            float y = compact ? 8.0f : 12.0f;
            ui.text("pool.dialog.title")
                .position(16.0f, y)
                .size(dw - 32.0f, 24.0f)
                .text("新增条目")
                .fontSize(core::theme::scaled(15.0f))
                .fontWeight(600)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.textPrimary)
                .build();
            y += compact ? 24.0f : 30.0f;
            // 迭代说明条（绿=当前；橙=无当前/已过期）
            ui.stack("pool.dialog.iterBar")
                .position(16.0f, y)
                .size(dw - 32.0f, compact ? 22.0f : 26.0f)
                .accessibleChecked(m.iterBar.kind == IterBarKind::GreenCurrent)
                .content([&] {
                    ui.rect("pool.dialog.iterBar.bg")
                        .position(0.0f, 0.0f)
                        .size(dw - 32.0f, compact ? 22.0f : 26.0f)
                        .radius(6.0f)
                        .color(m.iterBar.kind == IterBarKind::GreenCurrent ? t.colors.success
                                                                            : t.colors.warning)
                        .opacity(0.12f)
                        .build();
                    ui.text("pool.dialog.iterBarText")
                        .position(8.0f, 0.0f)
                        .size(dw - 48.0f, compact ? 22.0f : 26.0f)
                        .text(m.iterBar.text)
                        .fontSize(core::theme::scaled(12.0f))
                        .verticalAlign(eui::VerticalAlign::Center)
                        .wrap(false)
                        .color(m.iterBar.kind == IterBarKind::GreenCurrent ? t.colors.successText
                                                                            : t.colors.warningText)
                        .build();
                })
                .build();
            y += compact ? 28.0f : 34.0f;

            auto fieldFrame = [&](const std::string& name, const std::string& label, bool required,
                                  bool error, bool focused) {
                const std::string id = "pool.dialog.field." + name;
                ui.stack(id)
                    .position(16.0f, y)
                    .size(dw - 32.0f, compact ? 40.0f : 56.0f)
                    .accessible(::core::AccessibleRole::TextInput, label, std::string(required ? "required" : "") + (error ? " error" : "") + (focused ? " focused" : ""))
                    .content([&] {
                        ui.text(id + ".label")
                            .position(0.0f, 0.0f)
                            .size(dw - 32.0f, compact ? 12.0f : 16.0f)
                            .text(required ? (label + " *") : label)
                            .fontSize(core::theme::scaled(11.0f))
                            .color(t.colors.textTertiary)
                            .build();
                        ui.rect(id + ".box")
                            .position(0.0f, compact ? 12.0f : 18.0f)
                            .size(dw - 32.0f, compact ? 26.0f : 30.0f)
                            .radius(6.0f)
                            .color(t.colors.background)
                            .border(1.0f, error ? t.colors.errorText : t.colors.borderDefault)
                            .build();
                    })
                    .build();
            };

            // ① 池种分段（需求/缺陷/技术债/临时）
            fieldFrame("pool", "池种", true, m.form.poolError, m.form.focusedField == "pool");
            {
                static const char* vals[] = {"need", "bug", "debt", "temp"};
                static const char* labels[] = {"需求", "缺陷", "技术债", "临时"};
                for (int i = 0; i < 4; ++i) {
                    const std::string oid = "pool.dialog.field.pool.option." + std::to_string(i);
                    const bool sel = m.form.pool == vals[i];
                    ui.stack(oid)
                        .position(20.0f + static_cast<float>(i) * ((dw - 40.0f) / 4.0f), y + (compact ? 12.0f : 18.0f))
                        .size((dw - 40.0f) / 4.0f - 4.0f, compact ? 26.0f : 30.0f)
                        .accessibleChecked(sel)
                        .accessible(::core::AccessibleRole::Button, labels[i], labels[i])
                        .onClick([cb, v = std::string(vals[i])] {
                            if (cb.onPool) cb.onPool(v);
                        })
                        .content([&] {
                            ui.rect(oid + ".bg")
                                .position(0.0f, 0.0f)
                                .size((dw - 40.0f) / 4.0f - 4.0f, compact ? 26.0f : 30.0f)
                                .radius(6.0f)
                                .color(sel ? t.colors.primary : t.colors.surface)
                                .border(1.0f, t.colors.borderDefault)
                                .build();
                            ui.text(oid + ".text")
                                .position(0.0f, 0.0f)
                                .size((dw - 40.0f) / 4.0f - 4.0f, compact ? 26.0f : 30.0f)
                                .text(labels[i])
                                .fontSize(core::theme::scaled(12.0f))
                                .horizontalAlign(eui::HorizontalAlign::Center)
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(sel ? t.colors.onAccent : t.colors.textPrimary)
                                .build();
                        })
                        .build();
                }
            }
            if (m.form.poolError) {
                ui.text("pool.dialog.fieldError.pool")
                    .position(16.0f, y + (compact ? 34.0f : 50.0f))
                    .size(dw - 32.0f, 16.0f)
                    .text(m.form.poolErrorText)
                    .fontSize(core::theme::scaled(11.0f))
                    .color(t.colors.errorText)
                    .build();
            }
            y += compact ? 44.0f : 62.0f;

            // ② 标题
            fieldFrame("title", "标题", true, m.form.titleError, m.form.focusedField == "title");
            ui.text("pool.dialog.field.title.text")
                .position(24.0f, y + (compact ? 16.0f : 24.0f))
                .size(dw - 64.0f, compact ? 18.0f : 20.0f)
                .text(m.form.title)
                .fontSize(core::theme::scaled(12.0f))
                .wrap(false)
                .color(t.colors.textPrimary)
                .build();
            components::input(ui, "pool.dialog.field.title.input")
                .position(20.0f, y + (compact ? 13.0f : 20.0f))
                .size(dw - 40.0f, compact ? 24.0f : 26.0f)
                .value(m.form.title)
                .placeholder("标题")
                .fontSize(core::theme::scaled(12.0f))
                .theme(core::theme::componentTokens(t))
                .onChange([cb](const std::string& v) {
                    if (cb.onTitle) cb.onTitle(v);
                })
                .build();
            if (m.form.titleError) {
                ui.text("pool.dialog.fieldError.title")
                    .position(16.0f, y + (compact ? 34.0f : 50.0f))
                    .size(dw - 32.0f, 16.0f)
                    .text(m.form.titleErrorText)
                    .fontSize(core::theme::scaled(11.0f))
                    .color(t.colors.errorText)
                    .build();
            }
            y += compact ? 44.0f : 62.0f;

            // ③ 优先级分段
            fieldFrame("priority", "优先级", true, m.form.priorityError,
                       m.form.focusedField == "priority");
            {
                static const char* vals[] = {"P0", "P1", "P2", "P3"};
                for (int i = 0; i < 4; ++i) {
                    const std::string oid = "pool.dialog.field.priority.option." + std::to_string(i);
                    const bool sel = m.form.priority == vals[i];
                    ui.stack(oid)
                        .position(20.0f + static_cast<float>(i) * ((dw - 40.0f) / 4.0f), y + (compact ? 12.0f : 18.0f))
                        .size((dw - 40.0f) / 4.0f - 4.0f, compact ? 26.0f : 30.0f)
                        .accessibleChecked(sel)
                        .accessible(::core::AccessibleRole::Button, vals[i], vals[i])
                        .onClick([cb, v = std::string(vals[i])] {
                            if (cb.onPriority) cb.onPriority(v);
                        })
                        .content([&] {
                            ui.rect(oid + ".bg")
                                .position(0.0f, 0.0f)
                                .size((dw - 40.0f) / 4.0f - 4.0f, compact ? 26.0f : 30.0f)
                                .radius(6.0f)
                                .color(sel ? t.colors.primary : t.colors.surface)
                                .border(1.0f, t.colors.borderDefault)
                                .build();
                            ui.text(oid + ".text")
                                .position(0.0f, 0.0f)
                                .size((dw - 40.0f) / 4.0f - 4.0f, compact ? 26.0f : 30.0f)
                                .text(vals[i])
                                .fontSize(core::theme::scaled(12.0f))
                                .horizontalAlign(eui::HorizontalAlign::Center)
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(sel ? t.colors.onAccent : t.colors.textPrimary)
                                .build();
                        })
                        .build();
                }
            }
            if (m.form.priorityError) {
                ui.text("pool.dialog.fieldError.priority")
                    .position(16.0f, y + (compact ? 34.0f : 50.0f))
                    .size(dw - 32.0f, 16.0f)
                    .text(m.form.priorityErrorText)
                    .fontSize(core::theme::scaled(11.0f))
                    .color(t.colors.errorText)
                    .build();
            }
            y += compact ? 44.0f : 62.0f;

            // ④ 负责人（临时池豁免 + 说明）
            fieldFrame("owner", "负责人", formOwnerRequired(m.form.pool), m.form.ownerError,
                       m.form.focusedField == "owner");
            ui.text("pool.dialog.field.owner.text")
                .position(24.0f, y + (compact ? 16.0f : 24.0f))
                .size(dw - 64.0f, compact ? 18.0f : 20.0f)
                .text(m.form.owner)
                .fontSize(core::theme::scaled(12.0f))
                .wrap(false)
                .color(t.colors.textPrimary)
                .build();
            components::input(ui, "pool.dialog.field.owner.input")
                .position(20.0f, y + (compact ? 13.0f : 20.0f))
                .size(dw - 40.0f, compact ? 24.0f : 26.0f)
                .value(m.form.owner)
                .placeholder(formOwnerRequired(m.form.pool) ? "负责人（必填）" : "负责人（可空）")
                .fontSize(core::theme::scaled(12.0f))
                .theme(core::theme::componentTokens(t))
                .onChange([cb](const std::string& v) {
                    if (cb.onOwner) cb.onOwner(v);
                })
                .build();
            if (!formOwnerRequired(m.form.pool)) {
                ui.text("pool.dialog.tempOwnerHint")
                    .position(16.0f, y + (compact ? 34.0f : 48.0f))
                    .size(dw - 32.0f, 16.0f)
                    .text(kTempOwnerHintText)
                    .fontSize(core::theme::scaled(11.0f))
                    .color(t.colors.textTertiary)
                    .build();
            }
            if (m.form.ownerError) {
                ui.text("pool.dialog.fieldError.owner")
                    .position(16.0f, y + (compact ? 34.0f : 50.0f))
                    .size(dw - 32.0f, 16.0f)
                    .text(m.form.ownerErrorText)
                    .fontSize(core::theme::scaled(11.0f))
                    .color(t.colors.errorText)
                    .build();
            }
            y += compact ? 44.0f : 62.0f;

            // ⑤ 详情（多行输入：换行 + 内滚）
            ui.stack("pool.dialog.field.detail")
                .position(16.0f, y)
                .size(dw - 32.0f, detailLabelH + detailBoxH)
                .accessible(::core::AccessibleRole::TextInput, "详情", "")
                .content([&] {
                    ui.text("pool.dialog.field.detail.label")
                        .position(0.0f, 0.0f)
                        .size(dw - 32.0f, detailLabelH)
                        .text("详情")
                        .fontSize(core::theme::scaled(11.0f))
                        .color(t.colors.textTertiary)
                        .build();
                    ui.rect("pool.dialog.field.detail.box")
                        .position(0.0f, detailLabelH)
                        .size(dw - 32.0f, detailBoxH)
                        .radius(6.0f)
                        .color(t.colors.background)
                        .border(1.0f, t.colors.borderDefault)
                        .build();
                })
                .build();
            components::input(ui, "pool.dialog.field.detail.input")
                .position(20.0f, y + detailLabelH)
                .size(dw - 40.0f, detailBoxH)
                .value(m.form.detail)
                .placeholder("详情（可选）")
                .fontSize(core::theme::scaled(12.0f))
                .multiline(true)
                .scrollbar(true)
                .theme(core::theme::componentTokens(t))
                .onChange([cb](const std::string& v) {
                    if (cb.onDetail) cb.onDetail(v);
                })
                .build();
            y += detailLabelH + detailBoxH + (compact ? 6.0f : 10.0f);

            ui.text("pool.dialog.statusNote")
                .position(16.0f, y)
                .size(dw - 32.0f, 18.0f)
                .text(kStatusNoteText)
                .fontSize(core::theme::scaled(11.0f))
                .color(t.colors.textTertiary)
                .build();
            y += compact ? 16.0f : 22.0f;

            if (m.hasError) {
                const float eh = compact ? 42.0f : 68.0f;
                ui.stack("pool.dialog.errorBar")
                    .position(16.0f, y)
                    .size(dw - 32.0f, eh)
                    .content([&] {
                        ui.rect("pool.dialog.errorBar.bg")
                            .position(0.0f, 0.0f)
                            .size(dw - 32.0f, eh)
                            .radius(6.0f)
                            .color(t.colors.background)
                            .build();
                        ui.text("pool.dialog.errorBar.text")
                            .position(10.0f, compact ? 4.0f : 6.0f)
                            .size(dw - 140.0f, eh - (compact ? 8.0f : 12.0f))
                            .text(m.error.primary + " " + m.error.guide +
                                  (m.error.action.empty() ? std::string() : " [" + m.error.action + "]"))
                            .fontSize(core::theme::scaled(11.0f))
                            .wrap(false)
                            .color(t.colors.errorText)
                            .build();
                        ui.stack("pool.dialog.errorBarClose")
                            .position(dw - 56.0f, compact ? 4.0f : 8.0f)
                            .size(36.0f, compact ? 18.0f : 22.0f)
                            .onClick([cb] {
                                if (cb.onCloseError) cb.onCloseError();
                            })
                            .content([&] {
                                ui.text("pool.dialog.errorBarClose.text")
                                    .position(0.0f, 0.0f)
                                    .size(40.0f, 22.0f)
                                    .text("关闭")
                                    .fontSize(core::theme::scaled(11.0f))
                                    .horizontalAlign(eui::HorizontalAlign::Center)
                                    .verticalAlign(eui::VerticalAlign::Center)
                                    .color(t.colors.errorText)
                                    .build();
                            })
                            .build();
                        if (!m.error.action.empty()) {
                            ui.stack("pool.dialog.errorBarAction")
                                .position(dw - 180.0f, compact ? 4.0f : 8.0f)
                                .size(110.0f, compact ? 18.0f : 22.0f)
                                .onClick([cb] {
                                    if (cb.onErrorAction) cb.onErrorAction();
                                })
                                .content([&] {
                                    ui.text("pool.dialog.errorBarAction.text")
                                        .position(0.0f, 0.0f)
                                        .size(124.0f, 22.0f)
                                        .text(m.error.action)
                                        .fontSize(core::theme::scaled(11.0f))
                                        .horizontalAlign(eui::HorizontalAlign::Center)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .color(t.colors.errorText)
                                        .build();
                                })
                                .build();
                        }
                    })
                    .build();
                y += eh + 6.0f;
            }

            // 底部按钮
            const float by = compact ? dh - 34.0f : dh - 46.0f;
            button(ui, t, "pool.dialog.cancelBtn", "取消", dw - 216.0f, by, 84.0f, compact ? 26.0f : 32.0f, dis,
                   [cb] {
                       if (cb.onCancel) cb.onCancel();
                   });
            button(ui, t, "pool.dialog.submitBtn", m.form.submitting ? "读取中…" : "提交", dw - 120.0f,
                   by, 104.0f, compact ? 26.0f : 32.0f, dis,
                   [cb] {
                       if (cb.onSubmit) cb.onSubmit();
                   },
                   "primary");
            if (m.form.submitting) {
                ui.stack("pool.dialog.busyIndicator")
                    .position(dw - 140.0f, by + 9.0f)
                    .size(14.0f, 14.0f)
                    .content([&] {
                        ui.rect("pool.dialog.busyIndicator.bg")
                            .position(0.0f, 0.0f)
                            .size(14.0f, 14.0f)
                            .radius(7.0f)
                            .color(t.colors.onPrimary)
                            .build();
                    })
                    .build();
            }
        })
        .build();
}

} // namespace module::pool