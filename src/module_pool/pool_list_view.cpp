#include "pool_list_view.h"

#include <components/virtuallist.h>
#include <core/component_theme.h>
#include <eui/types.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace module::pool {

namespace {

float rowHeightFor(const ListRenderState& s) {
    if (s.kind == PoolViewKind::Entries) return kRowHeightEntries;
    if (s.kind == PoolViewKind::Docs) return s.searching ? kRowHeightDocsSearch : kRowHeightDocs;
    return kRowHeightClues;
}

void textButton(eui::Ui& ui, const core::theme::Tokens& t, const std::string& id,
                const std::string& label, float x, float y, float w, float h,
                std::function<void()> onClick, bool reduceMotion) {
    ui.stack(id)
        .position(x, y)
        .size(w, h)
        .visualStateFrom(id + ".bg", reduceMotion ? 1.0f : 0.96f)
        .content([&] {
            ui.rect(id + ".bg")
                .position(0.0f, 0.0f)
                .size(w, h)
                .radius(6.0f)
                .states(eui::Color(0.0f, 0.0f, 0.0f, 0.0f), t.colors.primarySoftBg,
                        t.colors.active)
                .accessible(::core::AccessibleRole::Button, label, "")
                .onClick(std::move(onClick))
                .build();
            ui.text(id + ".text")
                .position(0.0f, 0.0f)
                .size(w, h)
                .text(label)
                .fontSize(core::theme::scaled(12.0f))
                .fontWeight(500)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .wrap(false)
                .color(t.colors.primaryText)
                .build();
            if (ui.isFocused(id + ".bg") && ui.isFocusVisible()) {
                ui.rect(id + ".focus")
                    .position(1.0f, 1.0f)
                    .size(w - 2.0f, h - 2.0f)
                    .radius(5.0f)
                    .border(2.0f, t.colors.primary)
                    .build();
            }
        })
        .build();
}

// 相位由页面时钟供给，EUI 无原生循环动画须 onTimer 空转驱动重排
void ringIndicator(eui::Ui& ui, const core::theme::Tokens& t, const std::string& id, float x,
                   float y, float spin, bool reduceMotion) {
    ui.text(id)
        .position(x, y)
        .size(14.0f, 14.0f)
        .icon(0xF110)
        .fontSize(core::theme::scaled(12.0f))
        .horizontalAlign(eui::HorizontalAlign::Center)
        .verticalAlign(eui::VerticalAlign::Center)
        .color(t.colors.primary)
        .transformOrigin(0.5f, 0.5f)
        .rotate(reduceMotion ? 0.0f : spin)
        .transition(reduceMotion ? 0.0f : 0.08f, core::Ease::Linear)
        .animate(core::AnimProperty::Transform)
        .onTimer(reduceMotion ? 0.0f : 0.08f,
                 reduceMotion ? std::function<void()>{} : std::function<void()>([] {}))
        .build();
}

} // namespace

void composeListView(eui::Ui& ui, const core::theme::Tokens& t, float x, float y, float w, float h,
                     const ListRenderState& state, const ListCallbacks& cb, bool reduceMotion) {
    const bool paginated = state.kind == PoolViewKind::Entries;
    const float rowH = rowHeightFor(state);
    ui.stack("pool.list.root").position(x, y).size(w, h).content([&] {
        ui.rect("pool.list.bg")
            .position(0.0f, 0.0f)
            .size(w, h)
            .color(t.colors.background)
            .build();
        // L0 头（h28）：左计数、右排序；删重复「读取中…」（在途指示已按时机归 B 行/列表区）
        ui.rect("pool.list.head.bg")
            .position(0.0f, 0.0f)
            .size(w, kListHeaderH)
            .color(t.colors.surface)
            .build();
        ui.rect("pool.list.head.border")
            .position(0.0f, kListHeaderH - 1.0f)
            .size(w, 1.0f)
            .color(t.colors.borderMuted)
            .build();
        const std::string countText = state.loadedCountText;
        if (!countText.empty()) {
            ui.text("pool.list.loadedCount")
                .position(12.0f, 0.0f)
                .size(w * 0.55f, kListHeaderH)
                .text(countText)
                .fontSize(core::theme::scaled(12.0f))
                .fontWeight(500)
                .verticalAlign(eui::VerticalAlign::Center)
                .wrap(false)
                .color(t.colors.textSecondary)
                .build();
        }
        ui.text("pool.list.sortLabel")
            .position(w * 0.45f, 0.0f)
            .size(w * 0.55f - 12.0f, kListHeaderH)
            .text(state.sortLabel)
            .fontSize(core::theme::scaled(12.0f))
            .horizontalAlign(eui::HorizontalAlign::Right)
            .verticalAlign(eui::VerticalAlign::Center)
            .wrap(false)
            .color(t.colors.textTertiary)
            .build();

        const float bodyY = kListHeaderH;
        const float bodyH = h - kListHeaderH;

        if (state.loading) {
            // 首屏/重载（无行）：居中原位一块（环形 + 正在读取…），B 行不再重复指示
            const float blockTop = (bodyH - 34.0f) * 0.5f;
            ringIndicator(ui, t, "pool.list.loading.spinner", w * 0.5f - 52.0f,
                          bodyY + blockTop + 10.0f, state.spin, reduceMotion);
            ui.text("pool.list.loading")
                .position(0.0f, bodyY + blockTop)
                .size(w, 34.0f)
                .text("正在读取…")
                .fontSize(core::theme::scaled(13.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .wrap(false)
                .color(t.colors.textSecondary)
                .build();
            return;
        }
        if (!state.errorText.empty() && state.rows.empty()) {
            const bool hasReason = !state.errorReason.empty();
            const float blockH = hasReason ? 98.0f : 60.0f;
            const float top = (bodyH - blockH) * 0.5f;
            ui.stack("pool.list.errorEmpty").position(0.0f, bodyY).size(w, bodyH)
                .content([&] {
                    ui.text("pool.list.errorEmpty.text")
                        .position(12.0f, top)
                        .size(w - 24.0f, 20.0f)
                        .text(state.errorText)
                        .fontSize(core::theme::scaled(13.0f))
                        .fontWeight(600)
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .wrap(false)
                        .maxLines(1)
                        .overflow(core::TextOverflow::Ellipsis)
                        .color(t.colors.errorText)
                        .build();
                    if (hasReason) {
                        ui.text("pool.list.errorEmpty.reason")
                            .position(12.0f, top + 26.0f)
                            .size(w - 24.0f, 32.0f)
                            .text(state.errorReason)
                            .fontSize(core::theme::scaled(12.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .wrap(true)
                            .maxLines(2)
                            .overflow(core::TextOverflow::Ellipsis)
                            .color(t.colors.textSecondary)
                            .build();
                    }
                    textButton(ui, t, "pool.list.errorEmpty.retry", "重试", w * 0.5f - 32.0f,
                               top + (hasReason ? 70.0f : 32.0f), 64.0f, 28.0f, [cb] {
                                   if (cb.onRetrySearch) cb.onRetrySearch();
                               }, reduceMotion);
                }).build();
            return;
        }
        if (state.rows.empty()) {
            if (state.queryActive) {
                const float top = (bodyH - 84.0f) * 0.5f;
                ui.stack("pool.search.empty").position(0.0f, bodyY).size(w, bodyH)
                    .content([&] {
                        ui.text("pool.search.empty.title")
                            .position(12.0f, top).size(w - 24.0f, 20.0f)
                            .text("没有匹配的结果")
                            .fontSize(core::theme::scaled(13.0f))
                            .fontWeight(600)
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .wrap(false)
                            .color(t.colors.textPrimary)
                            .build();
                        ui.text("pool.search.emptyEcho")
                            .position(12.0f, top + 26.0f)
                            .size(w - 24.0f, 18.0f)
                            .text(state.echoText)
                            .fontSize(core::theme::scaled(12.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .wrap(false)
                            .maxLines(1)
                            .overflow(core::TextOverflow::Ellipsis)
                            .color(t.colors.textTertiary)
                            .interactive(true)
                            .hoverDelay(0.6f)
                            .onHover([cb](bool on) {
                                if (cb.onHoverTip) cb.onHoverTip("pool.search.emptyEcho", on);
                            })
                            .build();
                        if (cb.hoverTipSource == "pool.search.emptyEcho" && cb.onTipAnchor)
                            // 锚点在列表容器坐标系（x/y 为页面坐标），与页面 tooltip 同系
                            cb.onTipAnchor("pool.search.emptyEcho", state.echoText,
                                           x + w * 0.5f, y + bodyY + top + 44.0f, 2);
                        textButton(ui, t, "pool.search.clearBtn", "清空筛选与检索",
                                   w * 0.5f - 60.0f, top + 56.0f, 120.0f, 28.0f, [cb] {
                                       if (cb.onClear) cb.onClear();
                                   }, reduceMotion);
                    }).build();
            } else {
                const bool withAdd = state.kind == PoolViewKind::Entries;
                const float blockH = withAdd ? 60.0f : 20.0f;
                const float top = (bodyH - blockH) * 0.5f;
                ui.stack("pool.list.empty").position(0.0f, bodyY).size(w, bodyH)
                    .content([&] {
                        ui.text("pool.list.empty.text")
                            .position(12.0f, top)
                            .size(w - 24.0f, 20.0f)
                            .text(state.emptyTitle)
                            .fontSize(core::theme::scaled(13.0f))
                            .fontWeight(600)
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .wrap(false)
                            .color(t.colors.textPrimary)
                            .build();
                        if (withAdd)
                            textButton(ui, t, "pool.list.empty.addBtn", "新增条目",
                                       w * 0.5f - 44.0f, top + 32.0f, 88.0f, 28.0f, [cb] {
                                           if (cb.onAddEntry) cb.onAddEntry();
                                       }, reduceMotion);
                    }).build();
            }
            return;
        }

        const float footerH = paginated ? kListFooterH : 0.0f;
        const bool clickable = !state.searchPending;
        components::virtualList(ui, "pool.list.virtual")
            .position(0.0f, bodyY)
            .size(w, bodyH - footerH)
            .itemCount(static_cast<int64_t>(state.rows.size()))
            .rowHeight(core::theme::scaled(rowH))
            .step(core::theme::scaled(rowH))
            .overscanViewports(1.0f)
            .scrollbarWidth(8.0f)
            .scrollbarGap(2.0f)
            .theme(core::theme::componentTokens(t))
            .offset(state.scrollOffset)
            .onChange([cb](float v) {
                if (cb.onScroll) cb.onScroll(v);
            })
            .row([&state, t, cb, clickable, rowH](eui::Ui& inner, const std::string& rowId,
                                                  int64_t index, float contentWidth, float vh) {
                const auto idx = static_cast<size_t>(index);
                if (idx >= state.rows.size()) return;
                const ListRowModel& row = state.rows[idx];
                const std::string prefix =
                    state.kind == PoolViewKind::Docs
                        ? "pool.doc.row."
                        : (state.kind == PoolViewKind::Clues ? "pool.clue.row." : "pool.list.row.");
                const std::string id = prefix + std::to_string(row.id);
                inner.stack(id)
                    .position(0.0f, 0.0f)
                    .size(contentWidth, vh)
                    .disabled(!clickable)
                    .content([&] {
                        const bool selected = state.selectedId == row.id;
                        inner.rect(id + ".bg")
                            .position(0.0f, 0.0f)
                            .size(contentWidth, vh)
                            .color(selected ? t.colors.active : t.colors.background)
                            .opacity(clickable ? 1.0f : 0.55f)
                            .build();
                        std::string titleText = row.title;
                        std::string metaText;
                        if (state.kind == PoolViewKind::Entries) {
                            titleText = "#" + std::to_string(row.id) + " " + row.title;
                            metaText = row.pool + " · " + row.status + " · " + row.priority +
                                       (row.owner.empty() ? "" : (" · " + row.owner));
                            if (!row.iteration.empty()) metaText += " · " + row.iteration;
                            if (!row.updated.empty()) metaText += " · " + formatListTime(row.updated);
                        } else if (state.kind == PoolViewKind::Docs) {
                            titleText = (row.needId == 0 ? "通用文档 · " : "") + row.title;
                            metaText = row.docType + " · v" + std::to_string(row.version) +
                                       (row.needId > 0 ? (" · #" + std::to_string(row.needId)) : "") +
                                       " · " + row.slug;
                            if (!row.updated.empty())
                                metaText += " · " + formatListTime(row.updated);
                        } else {
                            titleText = row.fact;
                            const std::string clueStatus = row.supersededBy > 0
                                                               ? "已被取代"
                                                               : (row.isCurrent ? "有效" : "已失效");
                            metaText = clueStatus + " · " + row.domain + " · " +
                                       (row.needId > 0 ? ("#" + std::to_string(row.needId))
                                                       : std::string("无关联"));
                            if (!row.updated.empty())
                                metaText += " · " + formatListTime(row.updated);
                        }
                        const float titleH = rowH <= 64.0f ? 20.0f : 38.0f;
                        inner.text(id + ".title")
                            .position(12.0f, 10.0f)
                            .size(contentWidth - 24.0f, titleH)
                            .text(titleText)
                            .fontSize(core::theme::scaled(13.0f))
                            .fontWeight(600)
                            .wrap(false)
                            .maxLines(rowH <= 64.0f ? 1 : 2)
                            .overflow(core::TextOverflow::Ellipsis)
                            .color(clickable ? t.colors.textPrimary : t.colors.textSecondary)
                            .build();
                        inner.text(id + ".meta")
                            .position(12.0f, rowH <= 64.0f ? 36.0f : 52.0f)
                            .size(contentWidth - 24.0f, 18.0f)
                            .text(metaText)
                            .fontSize(core::theme::scaled(12.0f))
                            .verticalAlign(eui::VerticalAlign::Center)
                            .wrap(false)
                            .color(t.colors.textTertiary)
                            .build();
                        inner.rect(id + ".border")
                            .position(0.0f, vh - 1.0f)
                            .size(contentWidth, 1.0f)
                            .color(selected ? t.colors.primary : t.colors.borderMuted)
                            .build();
                        if (clickable) {
                            inner.stack(id + ".hit")
                                .position(0.0f, 0.0f)
                                .size(contentWidth, vh)
                                .onClick([cb, rowId = row.id] {
                                    if (cb.onSelect) cb.onSelect(rowId);
                                })
                                .build();
                        }
                    })
                    .build();
                (void)rowId;
            })
            .build();

        if (!state.errorText.empty() && !state.rows.empty()) {
            ui.stack("pool.list.errorBanner")
                .position(0.0f, bodyY)
                .size(w, 28.0f)
                .onClick([cb] {
                    if (cb.onRetrySearch) cb.onRetrySearch();
                })
                .content([&] {
                    ui.rect("pool.list.errorBanner.bg").position(0.0f, 0.0f).size(w, 28.0f)
                        .color(t.colors.error).opacity(0.12f).build();
                    ui.text("pool.list.errorBanner.text").position(10.0f, 0.0f)
                        .size(w - 16.0f, 28.0f).text(state.errorText + "（点此重试）")
                        .fontSize(core::theme::scaled(11.0f))
                        .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                        .color(t.colors.errorText).build();
                })
                .build();
        }
        if (!paginated) return;

        // L2 底栏（条目视图）
        const float fy = h - kListFooterH;
        ui.rect("pool.list.footer.bg")
            .position(0.0f, fy)
            .size(w, kListFooterH)
            .color(t.colors.surface)
            .build();
        if (!state.loadMoreError.empty()) {
            ui.text("pool.list.errorText")
                .position(12.0f, fy)
                .size(w - 120.0f, kListFooterH)
                .text(state.loadMoreError)
                .fontSize(core::theme::scaled(12.0f))
                .verticalAlign(eui::VerticalAlign::Center)
                .wrap(false)
                .color(t.colors.errorText)
                .build();
textButton(ui, t, "pool.list.errorRetry", "重试", w - 76.0f, fy + 4.0f, 64.0f, 28.0f,
                       [cb] {
                           if (cb.onRetryMore) cb.onRetryMore();
                       }, reduceMotion);
        } else if (state.hasMore) {
            const bool busy = state.loadingMore;
            ui.stack("pool.list.loadMoreBtn")
                .position(w * 0.5f - 60.0f, fy + 4.0f)
                .size(120.0f, 28.0f)
                .onClick([cb] {
                    if (cb.onLoadMore) cb.onLoadMore();
                })
                .content([&] {
                    if (busy)
                        ringIndicator(ui, t, "pool.list.loadMoreSpin", 16.0f, 7.0f, state.spin,
                                      reduceMotion);
                    ui.text("pool.list.loadMoreState.text")
                        .position(busy ? 34.0f : 0.0f, 0.0f)
                        .size(busy ? 80.0f : 120.0f, 28.0f)
                        .text(busy ? "读取中…" : "加载更多")
                        .fontSize(core::theme::scaled(12.0f))
                        .fontWeight(busy ? 400 : 500)
                        .horizontalAlign(busy ? eui::HorizontalAlign::Left
                                              : eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(busy ? t.colors.textSecondary : t.colors.primaryText)
                        .build();
                })
                .build();
        } else if (state.total > 0) {
            ui.text("pool.list.allLoadedText")
                .position(0.0f, fy)
                .size(w, kListFooterH)
                .text(state.allLoadedText)
                .fontSize(core::theme::scaled(12.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.textTertiary)
                .build();
        }
    }).build();
}

} // namespace module::pool