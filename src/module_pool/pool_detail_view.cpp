#include "pool_detail_view.h"

#include <components/markdown.h>
#include <components/scrollview.h>
#include <core/component_theme.h>
#include <ui_kit/density.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace module::pool {

namespace {

constexpr float kSectionHeaderH = 36.0f;
constexpr float kSectionCap = 240.0f;

std::string sectionLabel(int idx) {
    switch (idx) {
        case 0: return "缺陷子记录";
        case 1: return "文档";
        case 2: return "线索";
        case 3: return "验收证据";
        case 4: return "事件时间线";
    }
    return "";
}

std::string sectionEmptyLabel(int idx) {
    switch (idx) {
        case 0: return "暂无缺陷";
        case 1: return "暂无文档";
        case 2: return "暂无线索";
        case 3: return "暂无验收证据";
        case 4: return "暂无事件";
    }
    return "";
}

void drawBadge(eui::Ui& ui, const core::theme::Tokens& t, const std::string& id, int count,
               float x, float y) {
    const std::string text = std::to_string(count);
    const float w = 26.0f;
    const float h = 18.0f;
    ui.stack(id).position(x, y).size(w, h).content([&] {
        ui.rect(id + ".bg")
            .position(0.0f, 0.0f)
            .size(w, h)
            .radius(10.0f)
            .color(count > 0 ? t.colors.primarySoftBg : t.colors.hover)
            .build();
        ui.text(id + ".text")
            .position(0.0f, 0.0f)
            .size(w, h)
            .text(text)
            .fontSize(core::theme::scaled(11.0f))
            .horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(count > 0 ? t.colors.primaryText : t.colors.textTertiary)
            .build();
    }).build();
}

void clickRow(eui::Ui& ui, const core::theme::Tokens& t, const std::string& id, float x, float y,
              float w, float h, std::function<void()> onClick,
              std::function<void(bool)> onHover = {}) {
    ui.stack(id).position(x, y).ignoreLayout(true).size(w, h).onClick(std::move(onClick))
        .hoverDelay(0.6f)
        .onHover(std::move(onHover))
        .content([&] {
            ui.rect(id + ".bg")
                .position(0.0f, 0.0f)
                .size(w, h)
                .radius(8.0f)
                .color(t.colors.surface)
                .build();
        }).build();
}

} // namespace

void composeDetailView(eui::Ui& ui, const core::theme::Tokens& t, float x, float y, float w,
                       float h, const DetailViewState& state, const DetailCallbacks& cb) {
    ui.stack("pool.detail.root").position(x, y).size(w, h).content([&] {
        ui.rect("pool.detail.bg").position(0.0f, 0.0f).size(w, h).color(t.colors.background).build();
        if (state.notFound) {
            ui.stack("pool.detail.entryError").position(0.0f, h * 0.35f).size(w, 80.0f).content([&] {
                ui.text("pool.detail.entryError.text")
                    .position(0.0f, 0.0f).size(w, 24.0f).text(state.errorText)
                    .fontSize(core::theme::scaled(13.0f))
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .color(t.colors.errorText).build();
                ui.stack("pool.detail.backBtn").position(w * 0.5f - 36.0f, 36.0f).size(72.0f, 28.0f)
                    .onClick([cb] { if (cb.onBack) cb.onBack(); })
                    .content([&] {
                        ui.rect("pool.detail.backBtn.bg").position(0.0f, 0.0f).size(72.0f, 28.0f)
                            .radius(8.0f).color(t.colors.surface).build();
                        ui.text("pool.detail.backBtn.text").position(0.0f, 0.0f).size(72.0f, 28.0f)
                            .text("返回").fontSize(core::theme::scaled(12.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(t.colors.textPrimary).build();
                    }).build();
            }).build();
            return;
        }
        if (!state.hasSelection) {
            ui.text("pool.detail.empty").position(0.0f, h * 0.42f).size(w, 24.0f)
                .text("从左侧选一条查看详情与关联").fontSize(core::theme::scaled(14.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .color(t.colors.textSecondary).build();
            ui.text("pool.detail.emptyDesc").position(0.0f, h * 0.42f + 28.0f).size(w, 20.0f)
                .text("包含属性、全文，以及缺陷 / 文档 / 线索 / 验收证据 / 事件五个关联分区")
                .fontSize(core::theme::scaled(12.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .color(t.colors.textTertiary).build();
            return;
        }

        // 子详情：文档 / 线索
        if (state.subKind != DetailSubKind::None) {
            const float pad = ui_kit::density::cardPadV();
            ui.text("pool.detail.subTitle").position(pad, 12.0f).size(w - pad * 2.0f, 24.0f)
                .text(state.subKind == DetailSubKind::Doc ? state.doc.title : state.clue.domain)
                .fontSize(core::theme::scaled(16.0f)).fontWeight(700).wrap(false)
                .color(t.colors.textPrimary).build();
            ui.stack("pool.detail.backBar").position(pad, 44.0f).size(160.0f, 24.0f)
                .onClick([cb] { if (cb.onBack) cb.onBack(); }).content([&] {
                    ui.text("pool.detail.backBar.text").position(0.0f, 0.0f).size(160.0f, 24.0f)
                        .text(!state.subStack.empty()
                                  ? std::string("返回上一级")
                                  : (state.originEntryId > 0
                                         ? ("返回 #" + std::to_string(state.originEntryId) + " 详情")
                                         : std::string("返回线索列表")))
                        .fontSize(core::theme::scaled(12.0f))
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(t.colors.primaryText).build();
                }).build();
            const float bodyY = 76.0f;
            const float bodyH = std::max(0.0f, h - bodyY - pad);
            ui.stack("pool.detail.subScroll").position(pad, bodyY).size(w - pad * 2.0f, bodyH)
                .clip(true).content([&] {
                    if (state.subKind == DetailSubKind::Doc) {
                        ui.text("pool.detail.docMeta").position(0.0f, 0.0f)
                            .size(w - pad * 2.0f, 20.0f)
                            .text(state.doc.type + " · v" + std::to_string(state.doc.version) +
                                  " · " + state.doc.slug)
                            .fontSize(core::theme::scaled(12.0f))
                            .color(t.colors.textTertiary).build();
                        if (state.doc.needId > 0) {
                            ui.stack("pool.detail.docRelatedEntry").position(0.0f, 24.0f)
                                .size(64.0f, 20.0f)
                                .onClick([cb, needId = state.doc.needId] {
                                    if (cb.onOpenEntry) cb.onOpenEntry(needId);
                                })
                                .content([&] {
                                    ui.text("pool.detail.docRelatedEntry.text").position(0.0f, 0.0f)
                                        .size(64.0f, 20.0f)
                                        .text("#" + std::to_string(state.doc.needId))
                                        .fontSize(core::theme::scaled(12.0f))
                                        .color(t.colors.primaryText).build();
                                }).build();
                        }
                        components::scrollView(ui, "pool.detail.docBody")
                            .position(0.0f, 52.0f)
                            .size(w - pad * 2.0f, std::max(0.0f, bodyH - 52.0f))
                            .gap(8.0f)
                            .step(120.0f)
                            .scrollbarOverlay(true)
                            .composeOnScrollOffsetChange(true)
                            .theme(core::theme::componentTokens(t))
                            .offset(state.docScrollOffset)
                            .contentKey("pool.doc." + std::to_string(state.doc.id) + ".v" +
                                        std::to_string(state.doc.version))
                            .contentHeightProvider([&state, &t](float contentWidth, float) {
                                return components::MarkdownBuilder::viewportHeight(
                                    state.doc.content, contentWidth,
                                    components::MarkdownStyle(core::theme::componentTokens(t)));
                            })
                            .onChange([cb](float v) {
                                if (cb.onDocScroll) cb.onDocScroll(v);
                            })
                            .content([&state, &t](eui::Ui& inner, float contentWidth,
                                                  float viewportH) {
                                components::markdown(inner, "pool.detail.docBody.markdown")
                                    .markdown(state.doc.content)
                                    .width(contentWidth)
                                    .wrapContentHeight()
                                    .viewport(state.docScrollOffset, viewportH,
                                              std::max(viewportH, 240.0f))
                                    .style(components::MarkdownStyle(core::theme::componentTokens(t)))
                                    .build();
                            })
                            .build();
                    } else {
                        ui.text("pool.detail.clueMeta").position(0.0f, 0.0f)
                            .size(w - pad * 2.0f, 20.0f)
                            .text((state.clue.isCurrent ? "有效" : "已失效") +
                                  std::string(" · ") + state.clue.domain)
                            .fontSize(core::theme::scaled(12.0f))
                            .color(t.colors.textTertiary).build();
                        if (state.clue.supersededBy > 0) {
                            const std::string label =
                                "已被 #" + std::to_string(state.clue.supersededBy) + " 取代";
                            if (state.clueSupersedeDegraded) {
                                ui.text("pool.detail.clueSupersede").position(0.0f, 24.0f)
                                    .size(w - pad * 2.0f, 22.0f)
                                    .text(label + "（不可达）")
                                    .fontSize(core::theme::scaled(12.0f))
                                    .color(t.colors.textTertiary).build();
                            } else {
                                ui.stack("pool.detail.clueSupersede").position(0.0f, 24.0f)
                                    .size(160.0f, 22.0f)
                                    .onClick([cb, srcId = state.clue.id,
                                              target = state.clue.supersededBy] {
                                        if (cb.onSupersedeClick)
                                            cb.onSupersedeClick(srcId, target);
                                    })
                                    .content([&] {
                                        ui.text("pool.detail.clueSupersede.text")
                                            .position(0.0f, 0.0f).size(160.0f, 22.0f).text(label)
                                            .fontSize(core::theme::scaled(12.0f))
                                            .color(t.colors.warningText).build();
                                    }).build();
                            }
                        }
                        ui.text("pool.detail.clueBody").position(0.0f, 52.0f)
                            .size(w - pad * 2.0f, std::max(0.0f, bodyH - 52.0f))
                            .text(state.clue.fact).fontSize(core::theme::scaled(14.0f))
                            .lineHeight(core::theme::scaled(22.0f)).wrap(true)
                            .color(t.colors.textPrimary).build();
                    }
                }).build();
            return;
        }

        // 条目详情 R0 属性头
        const DetailProjection& p = state.proj;
        const float pad = ui_kit::density::cardPadV();
        const float contentW = std::max(0.0f, w - pad * 2.0f);
        const int titleLines = std::min(2, estimateTextLines(p.title, contentW, 16.0f, 700));
        const int attrs = detailAttrCount(p);
        const float r0H = r0Height(titleLines, attrs);
        ui.rect("pool.detail.r0.bg").position(0.0f, 0.0f).size(w, r0H)
            .color(t.colors.surface).build();
        ui.text("pool.detail.attr.id").position(pad, 12.0f).size(contentW, 20.0f)
            .text("#" + std::to_string(p.id) + " · " + p.pool + " · " + p.status + " · " +
                  p.priority)
            .fontSize(core::theme::scaled(12.0f)).fontFamily("monospace")
            .wrap(false).color(t.colors.textTertiary).build();
        const std::string detailTitleId = "pool.detail.title";
        if (cb.onTipAnchor) cb.onTipAnchor(detailTitleId, p.title, x + pad, y + 36.0f, 6);
        ui.text("pool.detail.title").position(pad, 36.0f)
            .size(contentW, 24.0f * static_cast<float>(titleLines))
            .text(p.title).fontSize(core::theme::scaled(16.0f)).fontWeight(700).wrap(true)
            .maxLines(2).lineHeight(core::theme::scaled(24.0f))
            .overflow(core::TextOverflow::Ellipsis)
            .interactive(true).hoverDelay(0.6f)
            .onHover([cb, detailTitleId](bool on) {
                if (cb.onHoverTip) cb.onHoverTip(detailTitleId, on);
            })
            .color(t.colors.textPrimary).build();
        float attrY = 36.0f + 24.0f * static_cast<float>(titleLines) + 8.0f;
        auto attrRow = [&](const char* key, const std::string& label, const std::string& value) {
            if (value.empty()) return;
            ui.text(std::string("pool.detail.attr.") + key + ".label")
                .position(pad, attrY).size(72.0f, 24.0f).text(label)
                .fontSize(core::theme::scaled(12.0f))
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.textTertiary).build();
            ui.text(std::string("pool.detail.attr.") + key)
                .position(pad + 72.0f, attrY).size(contentW - 72.0f, 24.0f).text(value)
                .fontSize(core::theme::scaled(13.0f))
                .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                .color(t.colors.textPrimary).build();
            attrY += 24.0f;
        };
        attrRow("pool", "池种", p.pool);
        attrRow("status", "状态", p.status);
        attrRow("priority", "优先级", p.priority);
        attrRow("owner", "负责人", p.owner);
        attrRow("iteration", "迭代", p.iteration);
        attrRow("blocker", "阻塞原因", p.blocker);
        attrRow("created", "创建时间", formatDetailTime(p.created));
        attrRow("updated", "更新时间", formatDetailTime(p.updated));

        const float r1Y = r0H;
        const float r1H = std::max(0.0f, h - r1Y);
        if (state.loading) {
            // 方案卡 §6.3：加载态保留 R0 旧行字段，R1 显示正在读取…+指示器
            ui.stack("pool.detail.loading").position(0.0f, r1Y).size(w, r1H).content([&] {
                const float loadTop = std::max(0.0f, (r1H - 42.0f) * 0.5f);
                ui.text("pool.detail.loadingText").position(0.0f, loadTop).size(w, 24.0f)
                    .text("正在读取…").fontSize(core::theme::scaled(13.0f))
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .color(t.colors.textTertiary).build();
                ui.stack("pool.detail.loadingIndicator").position(w * 0.5f - 7.0f, loadTop + 28.0f)
                    .size(14.0f, 14.0f).content([&] {
                        ui.rect("pool.detail.loadingIndicator.bg").position(0.0f, 0.0f)
                            .size(14.0f, 14.0f).radius(7.0f).color(t.colors.primary).build();
                    }).build();
            }).build();
            return;
        }
        if (!state.errorText.empty()) {
            // trace/第二调用失败：保留 R0 属性头，R1 显示错误 + 重试/返回（方案卡 §6.3）
            ui.stack("pool.detail.entryError").position(0.0f, r1Y + 24.0f).size(w, 80.0f).content([&] {
                ui.text("pool.detail.entryError.text").position(0.0f, 0.0f).size(w, 24.0f)
                    .text(state.errorText).fontSize(core::theme::scaled(13.0f))
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .color(t.colors.errorText).build();
                ui.stack("pool.detail.retryBtn").position(w * 0.5f - 120.0f, 36.0f).size(72.0f, 28.0f)
                    .onClick([cb] { if (cb.onRetryDetail) cb.onRetryDetail(); })
                    .content([&] {
                        ui.rect("pool.detail.retryBtn.bg").position(0.0f, 0.0f).size(72.0f, 28.0f)
                            .radius(8.0f).color(t.colors.surface).build();
                        ui.text("pool.detail.retryBtn.text").position(0.0f, 0.0f).size(72.0f, 28.0f)
                            .text("重试").fontSize(core::theme::scaled(12.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(t.colors.textPrimary).build();
                    }).build();
                ui.stack("pool.detail.backBtn").position(w * 0.5f + 48.0f, 36.0f).size(72.0f, 28.0f)
                    .onClick([cb] { if (cb.onBack) cb.onBack(); })
                    .content([&] {
                        ui.rect("pool.detail.backBtn.bg").position(0.0f, 0.0f).size(72.0f, 28.0f)
                            .radius(8.0f).color(t.colors.surface).build();
                        ui.text("pool.detail.backBtn.text").position(0.0f, 0.0f).size(72.0f, 28.0f)
                            .text("返回").fontSize(core::theme::scaled(12.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(t.colors.textPrimary).build();
                    }).build();
            }).build();
            return;
        }
        const std::string r1Key = "pool.r1." + std::to_string(p.id) + "." + p.updated + "." +
            std::to_string(p.detail.size()) + "." + std::to_string(p.bugs.size()) + "." +
            std::to_string(p.docs.size()) + "." + std::to_string(p.cluesActive.size()) + "." +
            std::to_string(p.cluesStale.size()) + "." + std::to_string(p.acceptance.size()) + "." +
            std::to_string(p.eventsTotal) + "." + std::to_string(state.expandedMask) + "." +
            (state.showStaleClues ? "1" : "0") + "." +
            std::to_string(state.supersedeUnavailable.size());
        components::scrollView(ui, "pool.detail.r1").position(0.0f, r1Y).size(w, r1H)
            .gap(8.0f).step(120.0f).theme(core::theme::componentTokens(t))
            .offset(state.r1ScrollOffset)
            .contentKey(r1Key)
            .onChange([cb](float v) {
                if (cb.onR1Scroll) cb.onR1Scroll(v);
            })
            .content([&](eui::Ui& inner, float contentWidth, float /*vh*/) {
            eui::Ui& ui = inner;
            const float contentW = contentWidth;
            ui.rect("pool.detail.r1.bg").position(0.0f, 0.0f).ignoreLayout(true).size(w, r1H)
                .color(t.colors.background).build();
            ui.rect("pool.detail.r0.border").position(0.0f, 0.0f).ignoreLayout(true).size(w, 1.0f)
                .color(t.colors.borderDefault).build();
            float cy = 8.0f;
            ui.text("pool.detail.bodyHeader").position(pad, cy).ignoreLayout(true).size(contentW, 24.0f)
                .text("详情").fontSize(core::theme::scaled(14.0f)).fontWeight(600)
                .color(t.colors.textPrimary).build();
            cy += 24.0f;
            if (p.detail.empty()) {
                ui.text("pool.detail.body.empty").position(pad, cy).ignoreLayout(true).size(contentW, 20.0f)
                    .text("暂无详情").fontSize(core::theme::scaled(12.0f))
                    .color(t.colors.textTertiary).build();
                cy += 20.0f;
            } else {
                const int detailLines = estimateTextLines(p.detail, contentW, 14.0f, 400);
                const float detailH = std::max(22.0f, 22.0f * static_cast<float>(detailLines));
                ui.text("pool.detail.body").position(pad, cy).ignoreLayout(true).size(contentW, detailH)
                    .text(p.detail).fontSize(core::theme::scaled(14.0f))
                    .lineHeight(core::theme::scaled(22.0f)).wrap(true)
                    .color(t.colors.textPrimary).build();
                cy += detailH;
            }
            cy += 12.0f;

            const int counts[5] = {
                static_cast<int>(p.bugs.size()), static_cast<int>(p.docs.size()),
                static_cast<int>(p.cluesActive.size()),
                static_cast<int>(p.acceptance.size()), p.eventsTotal,
            };
            for (int idx = 0; idx < 5; ++idx) {
                const std::string name = idx == 0   ? "bugs"
                                         : idx == 1 ? "docs"
                                         : idx == 2 ? "clues"
                                         : idx == 3 ? "acceptance"
                                                    : "events";
                const std::string base = "pool.detail.section." + name;
                const bool expanded = (state.expandedMask & (1u << idx)) != 0;
                const bool hasRows = counts[idx] > 0;
                float contentH = 0.0f;
                if (expanded) {
                    if (!hasRows) {
                        contentH = 36.0f;
                    } else if (idx == 0) {
                        contentH = 28.0f * static_cast<float>(p.bugs.size());
                    } else if (idx == 1) {
                        contentH = 32.0f * static_cast<float>(p.docs.size());
                    } else if (idx == 2) {
                        contentH = 32.0f * static_cast<float>(p.cluesActive.size()) + 28.0f +
                                   (state.showStaleClues
                                        ? 32.0f * static_cast<float>(p.cluesStale.size())
                                        : 0.0f);
                    } else if (idx == 3) {
                        contentH = 32.0f * static_cast<float>(p.acceptance.size());
                    } else {
                        for (const auto& ev : p.events) {
                            contentH += static_cast<float>(
                                eventRowHeight(ev.text, contentW - 24.0f, 12.0f));
                        }
                        if (p.events.empty()) contentH = 36.0f;
                    }
                }
                const float bodyH = expanded ? std::min(contentH, kSectionCap) : 0.0f;

                ui.stack(base).position(pad, cy).ignoreLayout(true).size(contentW, kSectionHeaderH + bodyH).content([&] {
                    ui.stack(base + ".header").position(0.0f, 0.0f).size(contentW, kSectionHeaderH)
                        .onClick([cb, idx] { if (cb.onToggleSection) cb.onToggleSection(idx); })
                        .content([&] {
                            ui.text(base + ".arrow").position(0.0f, 0.0f).size(16.0f, kSectionHeaderH)
                                .text(expanded ? "▾" : "▸")
                                .fontSize(core::theme::scaled(11.0f))
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(t.colors.textTertiary).build();
                            ui.text(base + ".title").position(18.0f, 0.0f)
                                .size(contentW - 70.0f, kSectionHeaderH).text(sectionLabel(idx))
                                .fontSize(core::theme::scaled(14.0f)).fontWeight(600)
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(t.colors.textPrimary).build();
                        }).build();
                    drawBadge(ui, t, base + ".badge", counts[idx], contentW - 34.0f, 9.0f);
                    components::scrollView(ui, base + ".body")
                        .position(0.0f, kSectionHeaderH)
                        .size(contentW, bodyH)
                        .gap(0.0f)
                        .step(32.0f)
                        .scrollbarWidth(8.0f)
                        .scrollbarOverlay(true)
                        .theme(core::theme::componentTokens(t))
                        .contentHeightProvider([contentH](float, float) { return contentH; })
                        .offset(state.sectionScrollOffset[idx])
                        .onChange([cb, idx](float v) {
                            if (cb.onSectionScroll) cb.onSectionScroll(idx, v);
                        })
                        .content([&](eui::Ui& ui, float, float) {
                            if (expanded && !hasRows) {
                                ui.text(base + ".empty.text").position(12.0f, 8.0f)
                                    .ignoreLayout(true)
                                    .size(contentW - 24.0f, 20.0f).text(sectionEmptyLabel(idx))
                                    .fontSize(core::theme::scaled(12.0f))
                                    .color(t.colors.textTertiary).build();
                                ui.stack(base + ".flow").size(contentW, contentH).build();
                                return;
                            }
                            if (!expanded) return;
                            float ry = 0.0f;
                            if (idx == 0) {
                                for (const auto& b : p.bugs) {
                                    const std::string rid = "pool.detail.bug." + std::to_string(b.id);
                                    ui.stack(rid).position(0.0f, ry).ignoreLayout(true).size(contentW, 28.0f)
                                        .content([&] {
                                        ui.rect(rid + ".dot").position(12.0f, 11.0f).size(6.0f, 6.0f)
                                            .radius(3.0f)
                                            .color(b.resolved ? t.colors.success : t.colors.error).build();
                                        ui.text(rid + ".time").position(24.0f, 0.0f).size(96.0f, 28.0f)
                                            .text(formatListTime(b.time))
                                            .fontSize(core::theme::scaled(12.0f))
                                            .fontFamily("monospace")
                                            .verticalAlign(eui::VerticalAlign::Center)
                                            .color(t.colors.textTertiary).build();
                                        ui.text(rid + ".note").position(128.0f, 0.0f)
                                            .size(contentW - 140.0f, 28.0f).text(b.note)
                                            .fontSize(core::theme::scaled(13.0f)).wrap(false)
                                            .verticalAlign(eui::VerticalAlign::Center)
                                            .color(t.colors.textPrimary).build();
                                    }).build();
                                    ry += 28.0f;
                                }
                            } else if (idx == 1) {
                                for (const auto& d : p.docs) {
                                    const std::string rid = "pool.detail.doc." + std::to_string(d.id);
                                    const std::string docText = d.type + " · " + d.title + " · v" +
                                                                std::to_string(d.version);
                                    if (cb.onTipAnchor && cb.hoverTipSource == rid)
                                        cb.onTipAnchor(rid, docText, x + pad + 12.0f,
                                                       y + r1Y + cy + kSectionHeaderH + ry -
                                                           state.r1ScrollOffset -
                                                           state.sectionScrollOffset[idx] + 12.0f,
                                                       4);
                                    clickRow(ui, t, rid, 0.0f, ry, contentW - 12.0f, 32.0f,
                                             [cb, id = d.id] { if (cb.onDocClick) cb.onDocClick(id); },
                                             [cb, rid](bool on) {
                                                 if (cb.onHoverTip) cb.onHoverTip(rid, on);
                                             });
                                    ui.text(rid + ".title").position(12.0f, ry)
                                        .ignoreLayout(true)
                                        .size(contentW - 24.0f, 32.0f)
                                        .text(docText)
                                        .fontSize(core::theme::scaled(13.0f)).wrap(false)
                                        .overflow(core::TextOverflow::Ellipsis)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .color(t.colors.textPrimary).build();
                                    ry += 32.0f;
                                }
                            } else if (idx == 2) {
                                for (const auto& c : p.cluesActive) {
                                    const std::string rid = "pool.detail.clue." + std::to_string(c.id);
                                    if (cb.onTipAnchor && cb.hoverTipSource == rid)
                                        cb.onTipAnchor(rid, c.fact, x + pad + 24.0f,
                                                       y + r1Y + cy + kSectionHeaderH + ry -
                                                           state.r1ScrollOffset -
                                                           state.sectionScrollOffset[idx] + 12.0f,
                                                       8);
                                    ui.stack(rid).position(0.0f, ry).ignoreLayout(true)
                                        .size(contentW - 12.0f, 32.0f)
                                        .onClick([cb, id = c.id] {
                                            if (cb.onClueClick) cb.onClueClick(id);
                                        })
                                        .hoverDelay(0.6f)
                                        .onHover([cb, rid](bool on) {
                                            if (cb.onHoverTip) cb.onHoverTip(rid, on);
                                        })
                                        .content([&] {
                                            ui.rect(rid + ".bg").position(0.0f, 0.0f)
                                                .size(contentW - 12.0f, 32.0f).radius(8.0f)
                                                .color(t.colors.surface).build();
                                            ui.rect(rid + ".dot").position(12.0f, 13.0f).size(6.0f, 6.0f)
                                                .radius(3.0f).color(t.colors.primary).build();
                                            ui.text(rid + ".domain").position(24.0f, 0.0f)
                                                .size(80.0f, 32.0f).text(c.domain)
                                                .fontSize(core::theme::scaled(12.0f))
                                                .verticalAlign(eui::VerticalAlign::Center)
                                                .color(t.colors.textSecondary).build();
                                            ui.text(rid + ".fact").position(108.0f, 0.0f)
                                                .size(contentW - 240.0f, 32.0f).text(c.fact)
                                                .fontSize(core::theme::scaled(13.0f)).wrap(false)
                                                .overflow(core::TextOverflow::Ellipsis)
                                                .verticalAlign(eui::VerticalAlign::Center)
                                                .color(t.colors.textPrimary).build();
                                            if (c.supersededBy > 0) {
                                                const std::string label = "已被 #" +
                                                    std::to_string(c.supersededBy) + " 取代";
                                                const bool degraded =
                                                    state.supersedeUnavailable.count(c.id) > 0;
                                                ui.stack(rid + ".supersede")
                                                    .position(contentW - 130.0f, 6.0f)
                                                    .size(120.0f, 20.0f)
                                                    .onClick([cb, src = c.id, target = c.supersededBy,
                                                              degraded] {
                                                        if (!degraded && cb.onSupersedeClick)
                                                            cb.onSupersedeClick(src, target);
                                                    })
                                                    .content([&] {
                                                        ui.text(rid + ".supersede.text")
                                                            .position(0.0f, 0.0f).size(120.0f, 20.0f)
                                                            .text(degraded
                                                                      ? ("#" + std::to_string(c.supersededBy))
                                                                      : label)
                                                            .fontSize(core::theme::scaled(11.0f))
                                                            .horizontalAlign(eui::HorizontalAlign::Right)
                                                            .verticalAlign(eui::VerticalAlign::Center)
                                                            .color(degraded ? t.colors.textTertiary
                                                                            : t.colors.warningText)
                                                            .build();
                                                    }).build();
                                            }
                                        }).build();
                                    ry += 32.0f;
                                }
                                if (!p.cluesStale.empty()) {
                                    const std::string label = state.showStaleClues
                                        ? ("收起已失效（" + std::to_string(p.cluesStale.size()) + "）")
                                        : ("显示已失效（" + std::to_string(p.cluesStale.size()) + "）");
                                    ui.stack("pool.detail.clueStaleToggle").position(12.0f, ry)
                                        .ignoreLayout(true)
                                        .size(contentW - 24.0f, 28.0f)
                                        .onClick([cb] {
                                            if (cb.onToggleStaleClues) cb.onToggleStaleClues();
                                        })
                                        .content([&] {
                                            ui.text("pool.detail.clueStaleToggle.text")
                                                .position(0.0f, 0.0f).size(contentW - 24.0f, 28.0f)
                                                .text(label).fontSize(core::theme::scaled(12.0f))
                                                .verticalAlign(eui::VerticalAlign::Center)
                                                .color(t.colors.warningText).build();
                                        }).build();
                                    ry += 28.0f;
                                    if (state.showStaleClues) {
                                        for (const auto& c : p.cluesStale) {
                                            const std::string rid =
                                                "pool.detail.clueStale." + std::to_string(c.id);
                                            if (cb.onTipAnchor && cb.hoverTipSource == rid)
                                                cb.onTipAnchor(rid, c.fact, x + pad + 12.0f,
                                                               y + r1Y + cy + kSectionHeaderH + ry -
                                                                   state.r1ScrollOffset -
                                                                   state.sectionScrollOffset[idx] + 12.0f,
                                                               8);
                                            ui.stack(rid).position(0.0f, ry)
                                                .ignoreLayout(true)
                                                .size(contentW - 12.0f, 32.0f)
                                                .onClick([cb, id = c.id] {
                                                    if (cb.onClueClick) cb.onClueClick(id);
                                                })
                                                .hoverDelay(0.6f)
                                                .onHover([cb, rid](bool on) {
                                                    if (cb.onHoverTip) cb.onHoverTip(rid, on);
                                                })
                                                .content([&] {
                                                    ui.text(rid + ".fact").position(12.0f, 0.0f)
                                                        .size(contentW - 24.0f, 32.0f).text(c.fact)
                                                        .fontSize(core::theme::scaled(13.0f)).wrap(false)
                                                        .overflow(core::TextOverflow::Ellipsis)
                                                        .verticalAlign(eui::VerticalAlign::Center)
                                                        .color(t.colors.textTertiary).build();
                                                }).build();
                                            ry += 32.0f;
                                        }
                                    }
                                }
                            } else if (idx == 3) {
                                for (const auto& a : p.acceptance) {
                                    const std::string rid =
                                        "pool.detail.acceptance." + std::to_string(a.id);
                                    ui.stack(rid).position(0.0f, ry).ignoreLayout(true)
                                        .size(contentW - 12.0f, 32.0f)
                                        .content([&] {
                                            ui.text(rid + ".time").position(12.0f, 0.0f)
                                                .size(120.0f, 32.0f).text(formatListTime(a.time))
                                                .fontSize(core::theme::scaled(12.0f))
                                                .fontFamily("monospace")
                                                .verticalAlign(eui::VerticalAlign::Center)
                                                .color(t.colors.textTertiary).build();
                                            ui.text(rid + ".evidence").position(140.0f, 0.0f)
                                                .size(contentW - 152.0f, 32.0f).text(a.evidence)
                                                .fontSize(core::theme::scaled(13.0f)).wrap(false)
                                                .verticalAlign(eui::VerticalAlign::Center)
                                                .color(t.colors.textPrimary).build();
                                        }).build();
                                    ry += 32.0f;
                                }
                            } else {
                                for (const auto& ev : p.events) {
                                    const std::string rid = "pool.event.row." + std::to_string(ev.id);
                                    const float rowH = static_cast<float>(
                                        eventRowHeight(ev.text, contentW - 24.0f, 12.0f));
                                    ui.stack(rid).position(0.0f, ry).ignoreLayout(true)
                                        .size(contentW - 12.0f, rowH)
                                        .content([&] {
                                            ui.text(rid + ".time").position(12.0f, 4.0f)
                                                .size(160.0f, 20.0f).text(formatDetailTime(ev.time))
                                                .fontSize(core::theme::scaled(12.0f))
                                                .fontFamily("monospace")
                                                .color(t.colors.textTertiary).build();
                                            ui.stack(rid + ".typeBadge").position(180.0f, 5.0f)
                                                .size(44.0f, 18.0f).content([&] {
                                                    ui.rect(rid + ".typeBadge.bg")
                                                        .position(0.0f, 0.0f).size(44.0f, 18.0f)
                                                        .radius(4.0f)
                                                        .color(ev.kind == "bug"
                                                                   ? t.colors.error
                                                                   : (ev.kind == "progress"
                                                                          ? t.colors.primarySoftBg
                                                                          : t.colors.hover))
                                                        .build();
                                                    ui.text(rid + ".typeBadge.text")
                                                        .position(0.0f, 0.0f).size(44.0f, 18.0f)
                                                        .text(eventKindLabel(ev.kind))
                                                        .fontSize(core::theme::scaled(11.0f))
                                                        .horizontalAlign(eui::HorizontalAlign::Center)
                                                        .verticalAlign(eui::VerticalAlign::Center)
                                                        .color(ev.kind == "bug"
                                                                   ? t.colors.errorText
                                                                   : (ev.kind == "progress"
                                                                          ? t.colors.primaryText
                                                                          : t.colors.textSecondary))
                                                        .build();
                                                }).build();
                                            if (eventHasFromTo(ev)) {
                                                ui.text(rid + ".fromTo").position(232.0f, 4.0f)
                                                    .size(120.0f, 20.0f).text(eventFromToText(ev))
                                                    .fontSize(core::theme::scaled(12.0f))
                                                    .color(t.colors.textSecondary).build();
                                            }
                                            ui.text(rid + ".text").position(12.0f, 24.0f)
                                                .size(contentW - 24.0f, rowH - 24.0f).text(ev.text)
                                                .fontSize(core::theme::scaled(12.0f))
                                                .lineHeight(core::theme::scaled(20.0f)).wrap(true)
                                                .color(t.colors.textPrimary).build();
                                        }).build();
                                    ry += rowH;
                                }
                            }
                            ui.stack(base + ".flow").size(contentW, contentH).build();
                        }).build();
                }).build();
                cy += kSectionHeaderH + bodyH;
                ui.rect(base + ".divider").position(pad, cy).ignoreLayout(true).size(contentW, 1.0f)
                    .color(t.colors.borderMuted).build();
            }
            // 列内容高：全是绝对定位子件，靠唯一流式占位撑开滚动高度
            ui.stack("pool.detail.r1.flow").size(contentW, cy + 1.0f).build();
        }).build();
    }).build();
}

} // namespace module::pool
