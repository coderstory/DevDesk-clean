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

void smallButton(eui::Ui& ui, const core::theme::Tokens& t, const std::string& id,
                 const std::string& label, float x, float y, float w, float h,
                 std::function<void()> onClick, bool primary = false) {
    ui.stack(id)
        .position(x, y)
        .size(w, h)
        .onClick(std::move(onClick))
        .content([&] {
            ui.rect(id + ".bg")
                .position(0.0f, 0.0f)
                .size(w, h)
                .radius(8.0f)
                .color(t.colors.surface)
                .border(1.0f, t.colors.borderDefault)
                .build();
            const auto color = primary ? t.colors.primaryText : t.colors.textPrimary;
            ui.text(id + ".text")
                .position(0.0f, 0.0f)
                .size(w, h)
                .text(label)
                .fontSize(core::theme::scaled(12.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(color)
                .build();
        })
        .build();
}

} // namespace

void composeListView(eui::Ui& ui, const core::theme::Tokens& t, float x, float y, float w, float h,
                     const ListRenderState& state, const ListCallbacks& cb) {
    const bool paginated = state.kind == PoolViewKind::Entries;
    const float rowH = rowHeightFor(state);
    ui.stack("pool.list.root").position(x, y).size(w, h).content([&] {
        ui.rect("pool.list.bg")
            .position(0.0f, 0.0f)
            .size(w, h)
            .color(t.colors.background)
            .build();
        // L0 头（h28）
        ui.rect("pool.list.head.bg")
            .position(0.0f, 0.0f)
            .size(w, kListHeaderH)
            .color(t.colors.surface)
            .build();
        ui.text("pool.list.sortLabel")
            .position(12.0f, 0.0f)
            .size(w * 0.55f, kListHeaderH)
            .text(state.sortLabel)
            .fontSize(core::theme::scaled(12.0f))
            .verticalAlign(eui::VerticalAlign::Center)
            .wrap(false)
            .color(t.colors.textTertiary)
            .build();
        const std::string countText = state.loadedCountText;
        if (!countText.empty()) {
            ui.text("pool.list.loadedCount")
                .position(w * 0.45f, 0.0f)
                .size(w * 0.55f - 12.0f, kListHeaderH)
                .text(countText)
                .fontSize(core::theme::scaled(12.0f))
                .horizontalAlign(eui::HorizontalAlign::Right)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.textTertiary)
                .build();
        } else if (paginated && state.rows.empty()) {
            // PR-11：total=0 空结果不渲染计数行
        }
        if (state.searchPending) {
            ui.text("pool.list.loadingText")
                .position(w - 76.0f, 0.0f)
                .size(64.0f, kListHeaderH)
                .text("读取中…")
                .fontSize(core::theme::scaled(11.0f))
                .horizontalAlign(eui::HorizontalAlign::Right)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.primaryText)
                .build();
        }

        const float bodyY = kListHeaderH;
        const float bodyH = h - kListHeaderH;

        if (!state.ready && state.loading) {
            ui.text("pool.list.loading")
                .position(0.0f, bodyY)
                .size(w, bodyH)
                .text("正在读取…")
                .fontSize(core::theme::scaled(13.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.textTertiary)
                .build();
            return;
        }
        if (!state.errorText.empty() && state.rows.empty()) {
            ui.stack("pool.list.errorEmpty")
                .position(0.0f, bodyY)
                .size(w, bodyH)
                .content([&] {
                    ui.text("pool.list.errorEmpty.text")
                        .position(12.0f, bodyH * 0.4f)
                        .size(w - 24.0f, 24.0f)
                        .text(state.errorText)
                        .fontSize(core::theme::scaled(13.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .color(t.colors.errorText)
                        .build();
                })
                .build();
            return;
        }
        if (state.rows.empty()) {
            if (state.queryActive) {
                ui.stack("pool.search.empty")
                    .position(0.0f, bodyY)
                    .size(w, bodyH)
                    .content([&] {
                        ui.text("pool.search.empty.title")
                            .position(12.0f, bodyH * 0.34f)
                            .size(w - 24.0f, 24.0f)
                            .text("没有匹配的结果")
                            .fontSize(core::theme::scaled(13.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .color(t.colors.textSecondary)
                            .build();
                        ui.text("pool.search.emptyEcho")
                            .position(12.0f, bodyH * 0.34f + 26.0f)
                            .size(w - 24.0f, 20.0f)
                            .text(state.echoText)
                            .fontSize(core::theme::scaled(12.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .wrap(false)
                            .color(t.colors.textTertiary)
                            .build();
                        smallButton(ui, t, "pool.search.clearBtn", "清空筛选与检索",
                                    w * 0.5f - 60.0f, bodyH * 0.34f + 56.0f, 120.0f, 28.0f,
                                    [cb] {
                                        if (cb.onClear) cb.onClear();
                                    },
                                    true);
                    })
                    .build();
            } else {
                ui.stack("pool.list.empty")
                    .position(0.0f, bodyY)
                    .size(w, bodyH)
                    .content([&] {
                        ui.text("pool.list.empty.text")
                            .position(12.0f, bodyH * 0.4f)
                            .size(w - 24.0f, 24.0f)
                            .text(state.emptyTitle)
                            .fontSize(core::theme::scaled(13.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .color(t.colors.textTertiary)
                            .build();
                    })
                    .build();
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
            .row([&state, t, cb, clickable, rowH, x, y, bodyY](eui::Ui& inner, const std::string& rowId,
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
            smallButton(ui, t, "pool.list.errorRetry", "重试", w - 88.0f, fy + 4.0f, 72.0f, 28.0f,
                        [cb] {
                            if (cb.onRetryMore) cb.onRetryMore();
                        });
        } else if (state.hasMore) {
            const std::string label = state.loadingMore ? "读取中…" : "加载更多";
            ui.stack("pool.list.loadMoreBtn")
                .position(w * 0.5f - 60.0f, fy + 4.0f)
                .size(120.0f, 28.0f)
                .onClick([cb] {
                    if (cb.onLoadMore) cb.onLoadMore();
                })
                .content([&] {
                    ui.rect("pool.list.loadMoreBtn.bg")
                        .position(0.0f, 0.0f)
                        .size(120.0f, 28.0f)
                        .radius(8.0f)
                        .color(t.colors.surface)
                        .border(1.0f, t.colors.borderDefault)
                        .build();
                    ui.text("pool.list.loadMoreState.text")
                        .position(0.0f, 0.0f)
                        .size(120.0f, 28.0f)
                        .text(label)
                        .fontSize(core::theme::scaled(12.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(t.colors.textPrimary)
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