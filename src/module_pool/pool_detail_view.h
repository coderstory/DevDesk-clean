// 池台账 R 区详情：R0 属性头（标题/徽章/属性）+ R1 内滚（正文 + 五分区折叠）+
// 文档/线索子详情（doc_get 当前版 / 线索全文+取代关系）。
#pragma once

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include <eui/dsl.h>

#include "core/theme.h"
#include "pool_view_state.h"

namespace module::pool {

enum class DetailSubKind { None, Doc, Clue };

// 子详情返回导航栈帧：线索→supersede目标→doc 嵌套时逐级回退
struct DetailSubFrame {
    DetailSubKind kind = DetailSubKind::None;
    DocDetail doc;
    ProjectedClue clue;
    bool clueHasSupersedeTarget = false;
    bool clueSupersedeDegraded = false;
    float docScrollOffset = 0.0f;
};

struct DetailViewState {
    bool hasSelection = false;
    bool loading = false;
    std::string errorText;
    bool notFound = false;
    DetailProjection proj;
    uint32_t expandedMask = (1u << 4);  // 默认仅事件时间线展开
    bool showStaleClues = false;
    DetailSubKind subKind = DetailSubKind::None;
    DocDetail doc;
    float docScrollOffset = 0.0f;
    float r1ScrollOffset = 0.0f;
    float sectionScrollOffset[5] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    ProjectedClue clue;
    bool clueHasSupersedeTarget = false;
    bool clueSupersedeDegraded = false;
    std::set<int64_t> supersedeUnavailable;
    int64_t originEntryId = 0;
    std::vector<DetailSubFrame> subStack;
};

struct DetailCallbacks {
    std::function<void()> onBack;
    std::function<void(int)> onToggleSection;
    std::function<void()> onToggleStaleClues;
    std::function<void(int64_t)> onDocClick;
    std::function<void(int64_t)> onClueClick;
    std::function<void(int64_t, int64_t)> onSupersedeClick;
    std::function<void(int64_t)> onOpenEntry;
    std::function<void(float)> onDocScroll;
    std::function<void(float)> onR1Scroll;
    std::function<void()> onRetryDetail;
    std::function<void(int, float)> onSectionScroll;
    std::string hoverTipSource;  // 当前悬停源 id（页面预过滤，未命中行不构造锚点回调）
    std::function<void(const std::string&, bool)> onHoverTip;
    std::function<void(const std::string&, const std::string&, float, float, int)> onTipAnchor;
};

void composeDetailView(eui::Ui& ui, const core::theme::Tokens& t, float x, float y, float w,
                       float h, const DetailViewState& state, const DetailCallbacks& cb);

} // namespace module::pool