// 池台账 L 区列表：L0 头 / L1 virtualList 行（条目 64、文档 64/80、线索 96）/
// L2 底栏（仅条目分页）/ 空态 / 检索空态 / 错误态。
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <eui/dsl.h>

#include "core/theme.h"
#include "pool_view_state.h"

namespace module::pool {

struct ListRenderState {
    PoolViewKind kind = PoolViewKind::Entries;
    bool ready = false;
    bool loading = false;
    bool loadingMore = false;
    std::string errorText;
    std::string errorReason;  // 错误原因副行（12/400 textSecondary，最多 2 行）
    std::string emptyTitle;
    bool queryActive = false;
    std::string echoText;
    std::vector<ListRowModel> rows;
    int total = 0;
    bool hasMore = false;
    bool searchPending = false;
    SearchStatus searchStatus = SearchStatus::Default;
    std::string loadMoreError;
    float scrollOffset = 0.0f;
    std::string sortLabel;
    std::string loadedCountText;  // loadedCountText(state) 生产派生
    std::string allLoadedText;    // allLoadedText(state) 生产派生
    int64_t selectedId = 0;
    bool searching = false;
    float spin = 0.0f;  // 环形指示器相位（由页面时钟推导，零新增定时器）
};

struct ListCallbacks {
    std::function<void(int64_t)> onSelect;
    std::function<void(float)> onScroll;
    std::function<void()> onLoadMore;
    std::function<void()> onRetryMore;
    std::function<void()> onRetrySearch;
    std::function<void()> onClear;
    std::function<void()> onAddEntry;
    std::function<void(const std::string&, bool)> onHoverTip;
    std::function<void(const std::string&, const std::string&, float, float, int)> onTipAnchor;
    std::string hoverTipSource;
};

void composeListView(eui::Ui& ui, const core::theme::Tokens& t, float x, float y, float w, float h,
                     const ListRenderState& state, const ListCallbacks& cb, bool reduceMotion);

} // namespace module::pool