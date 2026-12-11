// 终端「鼠标/选区/滚动」输入路由（M2 Task 1 抽缝）。
// 纯状态机、无 UI/无后端依赖：页面只做「指针坐标 → CellPos」换算后委托本组件。
// 语义与抽缝前逐字等价（拖选锚点/头、滚动清选区、滚轮 3 行/档 + 小数余数）。
#pragma once

#include <algorithm>

namespace terminal {

// 网格左内边距（px）：term.body、colOf、IME 锚、选区、光标与搜索命中共用同一来源，
// 防止点击/选区/光标与文字网格错列。
constexpr float kTerminalGridPadLeft = 12.0f;

// 页面坐标 pageX → 网格列号（扣除左内边距，负值钳到 0）。
inline int gridColOf(double pageX, float cellW, float padLeft = kTerminalGridPadLeft) {
    if (!(cellW > 0.0f)) return 0;
    return std::max(0, static_cast<int>((pageX - static_cast<double>(padLeft)) / cellW));
}

// 网格局部列像素偏移（cellXOf 返回值）→ 页面 x 坐标（叠加左内边距）。
inline float gridCellX(float cellOffsetX, float padLeft = kTerminalGridPadLeft) {
    return padLeft + cellOffsetX;
}

struct CellPos {
    int row = 0;
    int col = 0;
};

class TerminalInputRouter {
public:
    // 滚轮每档行数（池#364：y 是档位不是像素）
    static constexpr float kWheelLinesPerNotch = 3.0f;

    void press(CellPos p);
    // 仅在 press 之后生效（拖动中）
    void dragTo(CellPos p);
    // 结束拖动：头更新为落点，选区有效性 = 锚点≠落点
    void release(CellPos p);
    void clear();
    // 直接给锚点/头（双击选词、三击选行）；a==b 时不算选区
    void selectRange(CellPos a, CellPos b);
    // 切会话/重启：清选区并复位滚轮余数（抽缝前 page 的两处显式复位）
    void reset();

    // 拖拽中移动头部（按住态不变；边缘自动滚屏后把头部钉回边缘行）
    void moveHead(int row, int col);
    // 文档锚定：视口顶行变化时反向平移选区行，选中内容不随滚动移动。无选区 no-op。
    void shiftRows(int delta);
    // 全选保留历史 + 屏幕。行号以「视口顶行」为 0，故可为负（位于屏幕上方）；下游映射截到 [0,total)。
    // totalLines<=0 时不构成选区。cols<=0 时列取 0（行全选）。
    void selectAll(int startLine, int totalLines, int cols);
    // 回滚裁旧后调用：选区完全在 [minRow,maxRow] 外则清空，部分在外则行夹到边界。
    void clipRows(int minRow, int maxRow);

    bool pressing() const { return pressing_; }
    bool hasSelection() const { return hasSelection_; }
    CellPos anchor() const { return anchor_; }
    CellPos head() const { return head_; }

    // 滚轮：档位累积换行（余数保留给触控板小数增量），返回新 offset（已钳制）。
    // 滚动即清选区（终端惯例）。
    int scrollBy(float notches, int currentOffset, int maxOffset);

private:
    bool pressing_ = false;
    bool hasSelection_ = false;
    CellPos anchor_{};
    CellPos head_{};
    float scrollRemainder_ = 0.0f;
};

} // namespace terminal
