// Todo UI 可单测纯函数（键盘移动 / 拖拽几何 / 截止日期 / 优先级配色）。无状态、不碰 DB
#pragma once

#include "todo_service.h"

#include <eui/types.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/theme.h"
#include "core/time.h"
#include "core/ui_geometry.h"
#include "ui_kit/density.h"
#include "ui_kit/metrics.h"

namespace module::todo::ui {

// 卡片尺寸常量（drawCard 与拖拽命中换算共用）
constexpr float kCardHeight = 84.0f;
constexpr float kCardGap = 8.0f;
constexpr float kColumnHeaderHeight = 56.0f;

// 自适应双列：可用宽 < 2 张最小卡 + 卡间距 → 双列卡宽 < 120 → 保持单列
constexpr float kTwoColumnMinCardW = 120.0f;
constexpr float kTwoColumnMinContentW = 2.0f * kTwoColumnMinCardW + kCardGap;
// 卡片标题最多显示两行，超出整行丢弃（硬截断、无省略号）
constexpr int kCardTitleMaxLines = 2;

// 序号徽章（每列独立 1..n，纯渲染期计算）。正圆 24px，卡左缘 12px 内缩、8px gap 接标题
constexpr float kCardOrdinalBadgeSize = 24.0f;
constexpr float kCardOrdinalBadgeGap = 8.0f;

// 列内容区水平内边距（16px 网格）。卡左缘 = 列内容左缘 + 本常量，卡宽/占位条宽同源
constexpr float kColumnContentInset = 16.0f;

// 卡片 / 占位条共用的可用宽（内容宽 - 双侧 inset），窄列钳到 0
inline float contentCardWidth(float contentWidth) {
    return std::max(0.0f, contentWidth - kColumnContentInset * 2.0f);
}

// ---- 固定四列 + 归档折叠动画的纯几何 ----
// W = (contentW − 3×gap) / 4；归档宽 = lerp(折叠宽, 展开宽, archiveT)；
// 其余三列 = (contentW − 3×gap − 归档宽) / 3。无归档列时四列均分。
constexpr float kArchiveCollapsedRatio = 0.25f;  // 折叠宽 = 展开列宽 × 25%，但不低于下限
// 折叠态下限 96 = 列头 12(pad) + 6(圆点) + 6(gap) + 「已归档」3 字 ×15px + 12(pad)
//（折叠态隐去计数 chip）。无下限时窄窗会把列名逐字压成竖排。
constexpr float kArchiveMinCollapsedW = 96.0f;
// 展开态 220：归档是次要信息，不必占满等分宽；span 过窄时留 45% 上限防挤死普通列
constexpr float kArchiveExpandedW = 220.0f;
constexpr float kArchiveExpandedMaxRatio = 0.45f;
constexpr size_t kVirtualCardBuffer = 3;         // 虚拟化：可视区上下各 3 行缓冲（双列 3 行=6 卡）

struct BoardColumnWidths {
    float normal = 0.0f;   // 普通列宽（归档展开时 = W）
    float archive = 0.0f;  // 归档列宽（折叠时 = W×25%）
};

inline float uiLerp(float from, float to, float t) {
    return from + (to - from) * std::clamp(t, 0.0f, 1.0f);
}

// 平滑阶跃（内容淡入/淡出）：x ≤ edge0 → 0，x ≥ edge1 → 1，中间 3u²−2u³
inline float smoothStep(float edge0, float edge1, float x) {
    if (edge1 <= edge0) return x >= edge1 ? 1.0f : 0.0f;
    const float u = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

// archiveIndex < 0（无归档列）时 normal == archive == 等分宽，调用方按 normal 布局所有列。
// columnCount 仅用于零列早退，布局恒按四列（列模型固定，不再有 n 列推广）。
inline BoardColumnWidths boardColumnWidths(float contentW, float gap,
                                           size_t columnCount, int archiveIndex,
                                           float archiveT) {
    constexpr float kColumns = 4.0f;
    BoardColumnWidths out{};
    if (columnCount == 0) return out;
    const float span = contentW - gap * (kColumns - 1.0f);
    out.normal = span / kColumns;
    out.archive = out.normal;
    if (archiveIndex >= 0) {
        const float collapsedW =
            std::max(kArchiveMinCollapsedW, out.normal * kArchiveCollapsedRatio);
        const float expandedW = std::min(kArchiveExpandedW, span * kArchiveExpandedMaxRatio);
        out.archive = uiLerp(collapsedW, expandedW, archiveT);
        out.normal = (span - out.archive) / (kColumns - 1.0f);
    }
    return out;
}

// 全列折叠泛化（池 need#169）：ts 与列序对齐（0=折叠 1=展开）。归档列公式与
// boardColumnWidths 完全同源；普通列折叠宽 = max(96, baseline×25%)（与归档列同参数），
// 展开宽 E = (span − 归档当帧宽 − Σ折叠列占宽) / Σt，即剩余空间仍由展开态普通列均分——
// 仅归档折叠（ts 全 1）时 E = (span − archiveW)/3，与 boardColumnWidths 逐字节同值。
// 每列宽 = lerp(折叠宽, E, t_i)，Σ列宽恒等于 span（回流无空洞/重叠由构造保证）。
inline std::vector<float> boardColumnWidthsFlex(float contentW, float gap,
                                                size_t columnCount, int archiveIndex,
                                                float archiveT,
                                                const std::vector<float>& ts) {
    if (columnCount == 0 || ts.size() < columnCount) return {};
    const bool hasArchive = archiveIndex >= 0 &&
                            static_cast<size_t>(archiveIndex) < columnCount;
    const float span = contentW - gap * 3.0f;
    const float baseline = span / 4.0f;
    const float collapsedW =
        std::max(kArchiveMinCollapsedW, baseline * kArchiveCollapsedRatio);
    float archiveW = baseline;
    if (hasArchive) {
        const float expandedW = std::min(kArchiveExpandedW, span * kArchiveExpandedMaxRatio);
        archiveW = uiLerp(collapsedW, expandedW, archiveT);
    }
    const float normalPool = span - (hasArchive ? archiveW : 0.0f);
    float sumT = 0.0f;
    float collapsedTake = 0.0f;
    for (size_t i = 0; i < columnCount; ++i) {
        if (hasArchive && static_cast<int>(i) == archiveIndex) continue;
        const float ti = std::clamp(ts[i], 0.0f, 1.0f);
        sumT += ti;
        collapsedTake += collapsedW * (1.0f - ti);
    }
    // Σt≈0（普通列全折叠）时 E 无意义，取 baseline 兜底；E 不得为负（窄窗多列折叠钳 0）
    const float expandedW = sumT > 0.0005f
        ? std::max(0.0f, (normalPool - collapsedTake) / sumT)
        : baseline;
    std::vector<float> out(columnCount, 0.0f);
    for (size_t i = 0; i < columnCount; ++i) {
        if (hasArchive && static_cast<int>(i) == archiveIndex) {
            out[i] = archiveW;
        } else {
            out[i] = uiLerp(collapsedW, expandedW, std::clamp(ts[i], 0.0f, 1.0f));
        }
    }
    return out;
}

// 虚拟化窗口 [first, last)：按列滚动偏移与可视高算首/末张，上下各 kVirtualCardBuffer 行缓冲。
// 卡片定高 pitch = kCardHeight + kCardGap；双列按行排布（一行两卡），行号 = index / 2
inline std::pair<size_t, size_t> virtualCardRange(size_t taskCount, float scrollOffset,
                                                  float viewportH, float pitch,
                                                  bool twoColumn = false) {
    if (taskCount == 0 || !(pitch > 0.0f)) return {0, 0};
    const float offset = std::max(0.0f, scrollOffset);
    const size_t cols = twoColumn ? 2 : 1;
    const size_t rowCount = (taskCount + cols - 1) / cols;
    const size_t visibleFirst = static_cast<size_t>(offset / pitch);
    const size_t firstRow = visibleFirst > kVirtualCardBuffer
                                ? visibleFirst - kVirtualCardBuffer
                                : 0;
    // 可视区末行（含）→ +1；再补下缓冲
    size_t lastRow = static_cast<size_t>((offset + std::max(0.0f, viewportH)) / pitch) +
                     1 + kVirtualCardBuffer;
    lastRow = std::min(lastRow, rowCount);
    const size_t first = std::min(firstRow * cols, taskCount);
    const size_t last = std::min(lastRow * cols, taskCount);
    return {std::min(first, last), last};
}

// 列内容总高：单列 n 张卡 + (n−1) 间距；双列按行（ceil(n/2) 行，行间距同 kCardGap）。
// 虚拟化时用等高清单一占位元素撑出同一高度。
inline float columnContentHeight(size_t taskCount, bool twoColumn = false) {
    if (taskCount == 0) return 0.0f;
    const size_t rows = twoColumn ? (taskCount + 1) / 2 : taskCount;
    return static_cast<float>(rows) * (kCardHeight + kCardGap) - kCardGap;
}

// 双列触发判据（纯函数）：按 100% 单列估算内容高 > 列可视高 → 该列双列；逐列独立沿用
// columnContentHeight/实际卡高常量。只吃入参不看当前单/双列态——禁 scrollHeight>clientHeight
// 实时反馈（双列内容高减半→不溢→回单列→再溢→振荡）。可用宽 < 2×120 + 间距（248）保持单列。
inline bool columnWantsTwoColumn(size_t taskCount, float viewportH, float contentWidth) {
    if (taskCount == 0 || !(viewportH > 0.0f)) return false;
    if (contentCardWidth(contentWidth) < kTwoColumnMinContentW) return false;
    return columnContentHeight(taskCount) > viewportH;
}

// 卡宽：单列 = 内容可用宽；双列 = (内容可用宽 − 列间距)/2（卡与卡之间 kCardGap）
inline float cardWidthFor(float contentWidth, bool twoColumn) {
    const float single = contentCardWidth(contentWidth);
    return twoColumn ? std::max(0.0f, (single - kCardGap) * 0.5f) : single;
}

// 卡槽 x（相对列左缘）：单列 = inset；双列偶数 index 左卡、奇数 index 右卡
inline float cardSlotX(size_t index, bool twoColumn, float contentWidth) {
    if (!twoColumn || index % 2 == 0) return kColumnContentInset;
    return kColumnContentInset + cardWidthFor(contentWidth, true) + kCardGap;
}

// 第 index 张卡的行号（双列一行两卡）
inline size_t cardRowIndex(size_t index, bool twoColumn) {
    return twoColumn ? index / 2 : index;
}

// 第 index 张卡的槽位 y（相对列内容原点；行距与单列同 pitch）
inline float cardSlotY(size_t index, bool twoColumn = false) {
    return static_cast<float>(cardRowIndex(index, twoColumn)) * (kCardHeight + kCardGap);
}

// 双列拖拽落点：行号 + 目标列横向半区 → 任务插入位置（0..taskCount）
inline int twoColumnInsertIndex(int row, bool rightHalf, int taskCount) {
    const int idx = row * 2 + (rightHalf ? 1 : 0);
    return std::clamp(idx, 0, std::max(0, taskCount));
}

// 键盘移动的目标（columnId + moveTask 的 newPosition 语义）
struct MoveTarget {
    int64_t columnId;
    int position;
};

// Ctrl/Cmd+↑↓ 的移动目标。moveTask 语义 = "插到 position == newPosition 的任务之前"：
// 上移取紧邻上方 position，下移取紧邻下方 position+1；到顶/底 → nullopt。用 DB 真实 position（rank 有空洞不可靠）
inline std::optional<MoveTarget> computeKeyboardMove(
    const std::vector<Task>& tasks, int64_t taskId, bool up) {
    const Task* self = nullptr;
    for (const auto& t : tasks) {
        if (t.id == taskId) {
            self = &t;
            break;
        }
    }
    if (self == nullptr) return std::nullopt;

    std::vector<const Task*> colTasks;
    for (const auto& t : tasks) {
        if (t.columnId == self->columnId) colTasks.push_back(&t);
    }
    std::sort(colTasks.begin(), colTasks.end(),
              [](const Task* a, const Task* b) { return a->position < b->position; });

    size_t idx = 0;
    bool found = false;
    for (size_t i = 0; i < colTasks.size(); ++i) {
        if (colTasks[i]->id == taskId) {
            idx = i;
            found = true;
            break;
        }
    }
    if (!found) return std::nullopt;

    if (up) {
        if (idx == 0) return std::nullopt;
        return MoveTarget{self->columnId, colTasks[idx - 1]->position};
    }
    if (idx + 1 >= colTasks.size()) return std::nullopt;
    return MoveTarget{self->columnId, colTasks[idx + 1]->position + 1};
}

// 目标列末尾追加位置（max position + 1；空列 = 0）。用 DB 真实 position（同 computeKeyboardMove）
inline int computeAppendPosition(const std::vector<Task>& tasks, int64_t columnId) {
    int maxPos = -1;
    for (const auto& t : tasks) {
        if (t.columnId == columnId && t.position > maxPos) maxPos = t.position;
    }
    return maxPos + 1;
}

// 拖拽命中输入：拖拽锚点 = 按下时被拖卡片的 bounds（指针空间），板面几何 = compose 空间。
// 指针 → compose 统一走 core::windowToCompose，尺度由调用点显式声明。
// ⚠ 同帧契约：pressY 与 scrollOffset 必须是按下那一帧的成对值——bounds.y 含按下时刻的列滚动，
// 还原板面顶边只能减同一个值（调用方在 DragState 里快照）
struct DragHitInput {
    int fromColIndex = 0;
    int colCount = 0;
    // 按下时卡片 bounds（指针空间）。卡片左缘 = 列左缘 + kColumnContentInset，回推原点时先减掉
    float pressX = 0.0f;
    float pressY = 0.0f;
    float pressWidth = 0.0f;    // 按下时卡片 bounds 宽（dpi 探针的分子）
    float cardWidth = 0.0f;     // compose 空间卡宽（dpi 探针的分母）
    float pressCardW = 0.0f;    // 按下时刻源卡 compose 宽（双列槽位还原；0 = 退回 cardWidth）
    bool pressTwoColumn = false;  // 按下时刻源列是否双列（press 卡槽位 x/行号换算）
    // 每列当帧是否双列；查不到/空 = 单列（旧调用方零改动）
    std::vector<bool> targetTwoColumn;
    // 逐列实际几何（compose 空间，列左缘 + 当帧宽）：拖拽命中唯一几何来源
    std::vector<float> columnX;
    std::vector<float> columnWidth;
    float boardHeight = 0.0f;   // compose 空间板高
    float scrollOffset = 0.0f;  // 源列滚动偏移（compose 空间，按下时刻快照）
    float pageOriginX = 0.0f;   // 页面区原点 x（compose 空间；无头/未接入 = 0）
    float dpiScale = 1.0f;      // 指针空间 → compose 空间缩放（框架值；1.0 = 同尺度）
    int cardIndex = 0;
};

// dpi 探针（断言用）：pressWidth / cardWidth = 实测尺度。换算本体不吃本值，退化返回 0
inline float dragAnchorScale(const DragHitInput& in) {
    return in.cardWidth > 0.0f ? in.pressWidth / in.cardWidth : 0.0f;
}

// 探针与框架显式尺度不一致 → true（调用点打一次性 WARN）。判据 = 探针 > 0 且 ≠ 1 且 ≠ 显式值
inline bool dragScaleMismatch(float explicitScale, float probeScale) {
    return probeScale > 0.0f &&
           std::fabs(probeScale - 1.0f) > 0.001f &&
           std::fabs(probeScale - explicitScale) > 0.001f;
}

// 逐列几何可用：两向量等长、覆盖全部列且含源列
inline bool hasColumnGeometry(const DragHitInput& in) {
    return !in.columnX.empty() && in.columnX.size() == in.columnWidth.size() &&
           in.columnX.size() >= static_cast<size_t>(in.colCount) &&
           static_cast<size_t>(in.fromColIndex) < in.columnX.size();
}

inline bool dragColumnTwo(const DragHitInput& in, int col) {
    return col >= 0 && static_cast<size_t>(col) < in.targetTwoColumn.size() &&
           in.targetTwoColumn[static_cast<size_t>(col)];
}

// 按下卡在列内容内的槽位起点 x：单列 = inset；双列右半卡再让一卡宽 + 间距
inline float dragPressSlotX(const DragHitInput& in) {
    const float cardW = in.pressCardW > 0.0f ? in.pressCardW : in.cardWidth;
    return kColumnContentInset +
           (in.pressTwoColumn && (in.cardIndex % 2 == 1) ? cardW + kCardGap : 0.0f);
}

// 按下卡所在行号：单列 = cardIndex；双列 = cardIndex / 2
inline int dragPressRow(const DragHitInput& in) {
    return in.pressTwoColumn ? in.cardIndex / 2 : in.cardIndex;
}

// 指针 → 目标列索引；列间隙 / 板外 / 输入退化 → -1。bounds.y 含列滚动，先还原成未滚动位置再推板面顶边
inline int dragDropTarget(const DragHitInput& in, double pointerX, double pointerY) {
    if (in.colCount <= 0 || in.cardWidth <= 0.0f || in.pressWidth <= 0.0f ||
        in.fromColIndex < 0 ||
        in.fromColIndex >= in.colCount || in.cardIndex < 0) {
        return -1;
    }
    // 逐列几何是命中前置条件：缺向量 / 尺寸不齐 / 未覆盖全部列 → -1（同其他退化入参）
    if (!hasColumnGeometry(in)) return -1;
    const float dpi = in.dpiScale;
    // 板面原点：按下锚点（卡片左缘 → compose）减按下卡槽位起点还原列左缘，
    // 再按源列实际左缘左移回板面原点（双列右半卡槽位多让一卡宽 + 间距）
    const float anchorX = ::core::windowToCompose(in.pressX, in.pageOriginX, dpi) -
                          dragPressSlotX(in);
    const float originX = anchorX - in.columnX[static_cast<size_t>(in.fromColIndex)];
    // 板面顶边：卡片未滚动 y = 列头高 + 行号*(卡高+间距) - 滚动偏移（双列行号 = index/2）
    const float cardTopInCol =
        kColumnHeaderHeight +
        static_cast<float>(dragPressRow(in)) * (kCardHeight + kCardGap) - in.scrollOffset;
    const float boardTop = ::core::windowToCompose(in.pressY, 0.0f, dpi) - cardTopInCol;
    const float boardBottom = boardTop + in.boardHeight;

    const float y = ::core::windowToCompose(static_cast<float>(pointerY), 0.0f, dpi);
    if (y < boardTop || y > boardBottom) return -1;

    const float x = ::core::windowToCompose(static_cast<float>(pointerX),
                                            in.pageOriginX, dpi);
    for (int j = 0; j < in.colCount; ++j) {
        const float left = originX + in.columnX[static_cast<size_t>(j)];
        const float right = left + in.columnWidth[static_cast<size_t>(j)];
        // 半开区间 [left, right)，避免相邻列右缘与下一列左缘重叠命中
        if (x >= left && x < right) return j;
    }
    return -1;
}

// 拖拽插入行号（0 = 首卡前；>= taskCount = 列尾追加），几何口径与 dragDropTarget 同源；不在目标列/板外 → -1
inline int dragDropRowIndex(const DragHitInput& in, int targetCol, double pointerX,
                            double pointerY, float targetScroll, int taskCount) {
    if (in.colCount <= 0 || in.cardWidth <= 0.0f || in.pressWidth <= 0.0f ||
        in.fromColIndex < 0 ||
        in.fromColIndex >= in.colCount || in.cardIndex < 0 ||
        targetCol < 0 || targetCol >= in.colCount || taskCount < 0) {
        return -1;
    }
    // 逐列几何是命中前置条件（同 dragDropTarget）
    if (!hasColumnGeometry(in)) return -1;
    const float dpi = in.dpiScale;
    // 同 dragDropTarget：由按下锚点回推板面原点
    const float anchorX = ::core::windowToCompose(in.pressX, in.pageOriginX, dpi) -
                          dragPressSlotX(in);
    const float originX = anchorX - in.columnX[static_cast<size_t>(in.fromColIndex)];
    const float x = ::core::windowToCompose(static_cast<float>(pointerX),
                                            in.pageOriginX, dpi);
    const float left = originX + in.columnX[static_cast<size_t>(targetCol)];
    const float right = left + in.columnWidth[static_cast<size_t>(targetCol)];
    // 不在目标列（半开区间）
    if (x < left || x >= right) return -1;
    const float cardTopInCol =
        kColumnHeaderHeight +
        static_cast<float>(dragPressRow(in)) * (kCardHeight + kCardGap) - in.scrollOffset;
    const float boardTop = ::core::windowToCompose(in.pressY, 0.0f, dpi) - cardTopInCol;
    const float y = ::core::windowToCompose(static_cast<float>(pointerY), 0.0f, dpi);
    if (y < boardTop || y > boardTop + in.boardHeight) return -1;  // 板外
    // 行 = floor((relY-卡高)/92)+1（指针压着某张卡 = 插其前；双列按行同 pitch）
    const float relY = y - boardTop - kColumnHeaderHeight + targetScroll;
    int row = static_cast<int>(std::floor(
        (relY - kCardHeight) / (kCardHeight + kCardGap))) + 1;
    if (row < 0) row = 0;
    // 双列目标列：行号 + 列中点分左右半 → 任务插入位置（列尾截到 taskCount）
    if (dragColumnTwo(in, targetCol)) {
        const int rowCount = (taskCount + 1) / 2;
        if (row > rowCount) row = rowCount;
        const bool rightHalf =
            x > left + in.columnWidth[static_cast<size_t>(targetCol)] * 0.5f;
        return twoColumnInsertIndex(row, rightHalf, taskCount);
    }
    if (row > taskCount) row = taskCount;  // 尾部空白区 → 追加
    return row;
}

// 拖拽跟手副本锚点（页面 compose 空间左上角）。输入 = 按下卡片 bounds + 按下起累计位移（DragEvent::totalX/Y）。
// 尺度因子与 dragDropTarget 同源（锚点走 windowToCompose、位移除同一个 dpiScale）——
// 两者不可各用一套因子，否则非 100% 缩放下跟手距离走偏。退化 dpiScale 按同尺度处理
struct GhostAnchor {
    float x = 0.0f;
    float y = 0.0f;
};

inline GhostAnchor dragGhostAnchor(float pressX, float pressY, double totalX,
                                   double totalY, float pageOriginX,
                                   float dpiScale) {
    if (!(dpiScale > 0.0f)) dpiScale = 1.0f;
    return {::core::windowToCompose(pressX, pageOriginX, dpiScale) +
                static_cast<float>(totalX) / dpiScale,
            ::core::windowToCompose(pressY, 0.0f, dpiScale) +
                static_cast<float>(totalY) / dpiScale};
}

// 年月日（本地时区零点）→ Unix 秒
inline int64_t ymdToEpoch(int year, int month, int day) {
    std::tm tmv{};
    tmv.tm_year = year - 1900;
    tmv.tm_mon = month - 1;
    tmv.tm_mday = day;
    tmv.tm_hour = 12;  // 正午，避开 DST 切换日的边界
    tmv.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&tmv)) - 12 * 3600;
}

// Unix 秒 → 年月日（本地时区）。epoch <= 0 → false（无截止日期）
inline bool epochToYmd(int64_t epoch, int& year, int& month, int& day) {
    if (epoch <= 0) return false;
    std::tm tmv{};
    core::time::localTime(static_cast<std::time_t>(epoch), &tmv);
    year = tmv.tm_year + 1900;
    month = tmv.tm_mon + 1;
    day = tmv.tm_mday;
    return true;
}

// 列颜色 token → 色点 hex（与 kColorPresets 对应）；空/未知 → nullopt
inline std::optional<eui::Color> columnDotColor(const std::optional<std::string>& token) {
    if (!token.has_value()) return std::nullopt;
    if (*token == "claude-clay") return core::theme::current().colors.primaryText;
    if (*token == "warm-amber")  return eui::Color("#C29243");
    if (*token == "muted-sage")  return eui::Color("#788C5D");
    if (*token == "warm-gray")   return eui::Color("#9A948A");
    if (*token == "dusty-blue")  return eui::Color("#6A9BCC");
    if (*token == "rose-red")    return eui::Color("#CF2D56");
    return std::nullopt;
}

// 逾期天数（本地日历日差）：昨天到期今天看 = 1 天；未过期/当天到期 → 0。走 localDayNumber 免 tm_yday 跨年/闰年坑
inline int overdueDays(int64_t dueAt, int64_t now) {
    if (now <= dueAt) return 0;
    const int64_t diff =
        core::time::localDayNumber(static_cast<std::time_t>(now)) -
        core::time::localDayNumber(static_cast<std::time_t>(dueAt));
    return diff <= 0 ? 0 : static_cast<int>(diff);
}

// 搜索过滤：搜索激活时只保留命中集合内的任务（列内排序不变）；每帧 compose，unordered_set 查找 O(1)
inline std::vector<const Task*> filterBySearch(const std::vector<const Task*>& tasks,
                                               const std::unordered_set<int64_t>& matchedIds,
                                               bool searching) {
    if (!searching) return tasks;
    std::vector<const Task*> out;
    for (const Task* t : tasks) {
        if (matchedIds.count(t->id) != 0) {
            out.push_back(t);
        }
    }
    return out;
}

// 优先级 → 中文标签。下标 = Priority 值域，static_assert 保证新增枚举时编译期失败；越界走 [0]
inline const char* priorityLabel(Priority p) {
    static constexpr const char* kLabels[] = {"无", "●低", "●中", "●高"};
    static_assert(std::size(kLabels) == static_cast<size_t>(Priority::High) + 1);
    const size_t idx = static_cast<size_t>(p);
    return kLabels[idx <= static_cast<size_t>(Priority::High) ? idx : 0];
}

inline eui::Color priorityColor(Priority p, const core::theme::Tokens& t) {
    // 存 WeChatColors 成员指针而非色值：色值随主题运行期解析，不缓存首帧主题色。下标 = Priority 值域，越界走 [0]
    // UAT2 D批重做（用户：微信不是绿的吗，四个类型没一个绿，颜色淡灰蒙蒙）：
    // None=中性灰 / Low=微信绿 / Medium=链接蓝 / High=警示红，覆盖 2026-10-13 的 info/warning/error 鲜艳轮。
    // None 档仅显色场景用；卡底 tint 路径 None 不经本表（priorityCardBg 走列色淡染/原底早退）
    static constexpr eui::Color core::theme::ColorTokens::*kColorFields[] = {
        &core::theme::ColorTokens::textTertiary,  // None 中性灰 #999999
        &core::theme::ColorTokens::primary,       // Low 薄荷绿 #36D399
        &core::theme::ColorTokens::warning,       // Medium 警示橙 #FFC300
        &core::theme::ColorTokens::error,         // High 警示红 #FA5151
    };
    static_assert(std::size(kColorFields) == static_cast<size_t>(Priority::High) + 1);
    const size_t idx = static_cast<size_t>(p);
    return t.colors.*kColorFields[idx <= static_cast<size_t>(Priority::High) ? idx : 0];
}

// 优先级色底：卡底与详情弹窗优先级按钮底的唯一色源（priorityColor 色表 + 强度表 + priorityTintBg 算式）。
// 强度表三轮上调：第一轮 {0.12,0.16,0.22,0.30}→{0.12,0.22,0.27,0.30}（提单中档可区分性）；
// 第二轮 {0.18,0.30,0.38,0.42}（用户 2026-10-13 要求更鲜艳，None 档由列色淡染接管后按需调）；
// 第三轮（UAT2 D批）{0.20,0.40,0.50,0.55}——色源换 WeChat 板（绿/蓝/红）后用户评「颜色淡灰蒙蒙」，
// 按档整体提强度破灰蒙感，UAT2 覆盖 2026-10-13 的鲜艳轮调。
// 档间单调递增：None<Low<Medium<High。None 档仅按钮底使用（卡底 None 走列色淡染/原底，不经本表）。
inline constexpr float kPriorityTintStrength[] = {0.20f, 0.40f, 0.50f, 0.55f};
static_assert(std::size(kPriorityTintStrength) ==
              static_cast<size_t>(Priority::High) + 1);

// 越界走 [0] 档，同 priorityLabel / priorityColor
inline float priorityTintStrength(Priority p) {
    const size_t idx = static_cast<size_t>(p);
    return kPriorityTintStrength[idx <= static_cast<size_t>(Priority::High) ? idx
                                                                           : 0];
}

// 底色算式：基色向优先级色混 strength；strength=0 原样返回（None 档 = 无 tint）
inline eui::Color priorityTintBg(Priority p, const core::theme::Tokens& t,
                                 const eui::Color& base, float strength) {
    if (strength <= 0.0f) return base;
    return eui::mixColor(base, priorityColor(p, t), strength);
}


// ③ 大面板底强度（任务详情弹窗面板，UAT6 用户拍板「背景对齐优先级色」）：
// 卡强度 ×0.5（大面积底视觉衰减）→ Low 0.20 / Medium 0.25 / High 0.275；
// None 无 tint（原底早退，同 priorityCardBg 的 None 分支语义——无优先级不改底）。
// 强度公式 = 「卡片的 ~50%」档（冻结清单给的两选项之一）。AA 实测（正文
// textPrimary #1A1A1A 在 cardBg #FFFFFF 向各档色混后的底上，WCAG 对比度）：
// Low 14.5:1 / Medium 12.4:1 / High 12.5:1，全部 ≥4.5:1（余量 ≥2.7×）。
// 另一选项「实测 AA 达标的最大强度」上限约 0.84（Medium 档 4.45:1 处破线），
// 大面板取该强度视觉过重，不采用。色源与混色公式复用 ① 的 priorityTintBg。
inline float priorityPanelTintStrength(Priority p) {
    if (p == Priority::None) return 0.0f;
    return priorityTintStrength(p) * 0.5f;
}

// epoch 秒 → "MM-DD"；<=0 表示无截止日期
inline std::string formatDue(int64_t epoch) {
    if (epoch <= 0) return {};
    std::time_t tt = static_cast<std::time_t>(epoch);
    std::tm tmv{};
    core::time::localTime(tt, &tmv);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d-%02d", tmv.tm_mon + 1, tmv.tm_mday);
    return std::string(buf);
}
// 周几名（tm_wday 约定 0=周日）；与 formatDue 同吃 localTime 的 tm_wday，时区口径一致
inline const char* weekdayName(int wday) {
    static constexpr const char* kNames[] = {"周日", "周一", "周二", "周三",
                                             "周四", "周五", "周六"};
    return kNames[wday];
}
// epoch 秒 → "MM-DD 周X"（截止日期带周几，need557）；<=0 → 空串
inline std::string formatDueWd(int64_t epoch) {
    if (epoch <= 0) return {};
    std::time_t tt = static_cast<std::time_t>(epoch);
    std::tm tmv{};
    core::time::localTime(tt, &tmv);
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%02d-%02d %s", tmv.tm_mon + 1, tmv.tm_mday,
                  weekdayName(tmv.tm_wday));
    return std::string(buf);
}

// 截止日着色口径（老板 2026-11-16）：按【自然日】比较，不按秒——
// 「截止 16 号，今天 16 号」不算逾期，到 17 号才算。核心单源 core/overdue.h 同口径。
inline bool isOverdue(const Task& task) {
    if (!task.dueAt.has_value() || task.completedAt.has_value()) return false;
    if (task.dueAt.value() <= 0) return false;
    return core::time::localDayNumber(static_cast<std::time_t>(task.dueAt.value())) <
           core::time::localDayNumber(std::time(nullptr));
}

// 今天到期（未完成）：截止日 == 今天 → 卡片整卡橙黄警示，但不算逾期。
inline bool isDueToday(const Task& task) {
    if (!task.dueAt.has_value() || task.completedAt.has_value()) return false;
    if (task.dueAt.value() <= 0) return false;
    return core::time::localDayNumber(static_cast<std::time_t>(task.dueAt.value())) ==
           core::time::localDayNumber(std::time(nullptr));
}

inline const Task* findTask(const std::vector<Task>& tasks, int64_t id) {
    for (const auto& t : tasks) {
        if (t.id == id) return &t;
    }
    return nullptr;
}

inline const Column* findColumn(const std::vector<Column>& columns, int64_t id) {
    for (const auto& c : columns) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

// epoch 秒 → "YYYY-MM-DD HH:MM:SS"（24h 制，本地时区）；<=0 返回空串
inline std::string formatArchivedAt(int64_t epoch) {
    if (epoch <= 0) return {};
    std::time_t tt = static_cast<std::time_t>(epoch);
    std::tm tmv{};
    core::time::localTime(tt, &tmv);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                  tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                  tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    return std::string(buf);
}

// 列内任务（按 position 升序）；看板列内容与删除确认弹窗共用
inline std::vector<const Task*> tasksInColumn(const std::vector<Task>& tasks,
                                              int64_t columnId) {
    std::vector<const Task*> out;
    for (const auto& t : tasks) {
        if (t.columnId == columnId) out.push_back(&t);
    }
    std::sort(out.begin(), out.end(), [](const Task* a, const Task* b) {
        return a->position < b->position;
    });
    return out;
}

// 归档列任务（按 archived_at 倒序，最近归档的在最上面；同刻并列时 position 兜底）
// 非归档列用 tasksInColumn（按 position 升序）。手动 position 写入对归档列仍可发生但显示忽略。
inline std::vector<const Task*> tasksInArchiveColumn(const std::vector<Task>& tasks,
                                                      int64_t columnId) {
    std::vector<const Task*> out;
    for (const auto& t : tasks) {
        if (t.columnId == columnId) out.push_back(&t);
    }
    std::sort(out.begin(), out.end(), [](const Task* a, const Task* b) {
        const auto aVal = a->archivedAt.value_or(0);
        const auto bVal = b->archivedAt.value_or(0);
        if (aVal != bVal) return aVal > bVal;  // 最近的在最上面 → DESC
        return a->position < b->position;      // 同刻并列靠 position 兜底
    });
    return out;
}

// 拖拽按行落库位置：插到「行 == rowIndex 的任务」之前（用 DB 真实 position）；rowIndex 越界 / 空列 → 列尾追加
inline int computeInsertPosition(const std::vector<Task>& tasks,
                                 int64_t columnId, int rowIndex) {
    const auto colTasks = tasksInColumn(tasks, columnId);
    if (rowIndex < 0 || static_cast<size_t>(rowIndex) >= colTasks.size()) {
        return computeAppendPosition(tasks, columnId);
    }
    return colTasks[static_cast<size_t>(rowIndex)]->position;
}

// ① 同列重排行号换算：行号含被拖卡自身（预览条即所见），落库要摘出自身——row > ownIndex 时减 1；插回原位 → nullopt
inline std::optional<int> computeReorderRow(int ownIndex, int rowIndex) {
    if (ownIndex < 0 || rowIndex < 0) return std::nullopt;
    const int adjusted = rowIndex > ownIndex ? rowIndex - 1 : rowIndex;
    if (adjusted == ownIndex) return std::nullopt;
    return adjusted;
}

// ② 落库位置：语义同 computeInsertPosition，但行序排除被拖卡自身（否则插入位错一格）；rowIndex 越界 → 排除自身后 max+1
inline int computeReorderInsertPosition(const std::vector<Task>& tasks,
                                        int64_t columnId, int64_t draggedTaskId,
                                        int rowIndex) {
    std::vector<const Task*> others;
    for (const auto& t : tasks) {
        if (t.columnId == columnId && t.id != draggedTaskId) others.push_back(&t);
    }
    std::sort(others.begin(), others.end(), [](const Task* a, const Task* b) {
        return a->position < b->position;
    });
    if (rowIndex < 0 || static_cast<size_t>(rowIndex) >= others.size()) {
        int maxPos = -1;
        for (const Task* t : others) {
            if (t->position > maxPos) maxPos = t->position;
        }
        return maxPos + 1;
    }
    return others[static_cast<size_t>(rowIndex)]->position;
}

// 按 kind 找列 id（'done'/'todo'；找不到 0）。不按标题找——重命名后不可靠，kind 权威
inline int64_t findColumnByKind(const std::vector<Column>& columns,
                                const std::string& kind) {
    for (const auto& c : columns) {
        if (c.kind == kind) return c.id;
    }
    return 0;
}

// 列标题是否已占用（exceptId = 改名列自身 id，0 = 不排除）。撞名经弹窗红字呈现
inline bool columnTitleTaken(const std::vector<Column>& columns,
                             const std::string& title, int64_t exceptId) {
    for (const auto& c : columns) {
        if (c.id != exceptId && c.title == title) return true;
    }
    return false;
}

// 列内滚动位置（按列 id 记忆，列重排/删列不串列）
inline float columnScrollOffset(const std::vector<Column>& columns,
                                const std::map<int64_t, float>& scrolls,
                                size_t colIndex) {
    if (colIndex >= columns.size()) return 0.0f;
    auto it = scrolls.find(columns[colIndex].id);
    return it == scrolls.end() ? 0.0f : it->second;
}

// 看板几何：右键菜单 y 定位用（菜单走模块布局空间，非指针窗口坐标；x 经 ctx.anchorX）
struct BoardGeom {
    float boardTop = 0.0f;  // 看板区（列背景）顶边的模块空间 y
};

// 本头不碰 Ui，只收 Tokens；头部高走平台密度档（Windows 36 / mac 40，与模块
// compose 的 density::headerH 同源——写死 kHeaderH 会在紧凑档把弹层锚点错开 4px）
inline BoardGeom boardGeom(const core::theme::Tokens& t) {
    // 页面顶距 0（2026-10-25 拍板：标题顶格），板顶 = 页头 + 间距
    BoardGeom g;
    g.boardTop = ui_kit::density::headerH() + t.sizes.spacingLarge;
    return g;
}

inline float cardTop(const BoardGeom& g, int cardIndex) {
    return g.boardTop + kColumnHeaderHeight +
           static_cast<float>(cardIndex) * (kCardHeight + kCardGap);
}

// chip 几何与字号（标签 / 截止 pill）：drawChip 与 chipWidth 估宽共用同一份常量——调字号必须同步调估宽
constexpr float kChipHeight = 22.0f;
constexpr float kChipFontInset = 1.0f;  // 字号 = fontSizeSmall - inset（13-1=12）

// chip 宽度估算（估计值略偏大，只多留白、不裁字；不发 FontRegistry 实测）
inline float chipWidth(const std::string& text) {
    float w = 20.0f;
    for (unsigned char c : text) {
        w += (c >= 0x80) ? 4.8f : 6.6f;
    }
    return w;
}

// 卡片内容组几何：内容组在 kCardHeight 内垂直居中；水平只居中主文本。常量供 drawCard / drawDragGhost / 无头断言同源
constexpr float kCardTitleLineH = 18.0f;      // 标题行高（= lineHeight）
constexpr float kCardTitleToChipGap = 12.0f;  // 标题行底 → chip 行顶
// 标题框左右对称内缩 40（总留白 80），右缘 W-40 让开完成角标区间 [W-36, W-12]
constexpr float kCardTitleBoxInset = 40.0f;

// 内容组高度：标题 titleLines 行（1..2）+ 可选 chip 行；默认单行 = 旧口径
inline float cardContentGroupH(bool hasChipRow, int titleLines = 1) {
    const int lines = std::clamp(titleLines, 1, kCardTitleMaxLines);
    return kCardTitleLineH * static_cast<float>(lines) +
           (hasChipRow ? kCardTitleToChipGap + kChipHeight : 0.0f);
}

inline float cardContentGroupTop(bool hasChipRow, int titleLines = 1) {
    return (kCardHeight - cardContentGroupH(hasChipRow, titleLines)) / 2.0f;
}

// 改色预设（与 columnDotColor 映射一一对应）；标签给 UI，token 给 service
struct ColorPreset {
    const char* token;
    const char* label;
};
inline constexpr ColorPreset kColorPresets[] = {
    {"claude-clay", "Claude 绿"},
    {"warm-amber",  "暖琥珀"},
    {"muted-sage",  "鼠尾草绿"},
    {"warm-gray",   "暖灰"},
    {"dusty-blue",  "雾蓝"},
    {"rose-red",    "玫瑰红"},
};

} // namespace module::todo::ui
