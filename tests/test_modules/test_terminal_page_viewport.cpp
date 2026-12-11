// 终端页纯函数单测（P0/P1 治理）：视口顶行公式、可视行→历史/屏幕两段映射、
// 搜索命中行增长重基准、按显示列裁文本。均为无 UI 依赖的纯逻辑。
#include "doctest.h"

#include "module_terminal/terminal_page.h"

REGISTER_TEST(terminalPageViewportStart,
              "terminal page: viewportStartLine 贴底/回看/溢出钳 0（视口公式唯一来源）", {
    using terminal::viewportStartLine;
    // 全 100 行、视口 10 行：贴底顶行 = 90
    DOCTEST_CHECK_EQ(viewportStartLine(100, 10, 0), 90);
    // 回看 20 行 → 顶行 70
    DOCTEST_CHECK_EQ(viewportStartLine(100, 10, 20), 70);
    // 回看到头 → 0；超界仍钳 0
    DOCTEST_CHECK_EQ(viewportStartLine(100, 10, 90), 0);
    DOCTEST_CHECK_EQ(viewportStartLine(100, 10, 200), 0);
    // 内容不足一屏 → 0
    DOCTEST_CHECK_EQ(viewportStartLine(5, 10, 0), 0);
    return true;
})

REGISTER_TEST(terminalPageSelectionMap,
              "terminal page: 选区可视行→历史/屏幕两段（屏内/跨边界/全历史/越界失败）", {
    using terminal::mapSelectionLines;
    using terminal::SelectionLineMap;

    // 屏内：sb=20 rows=10，贴底顶行=20；可视行 0..2 → 屏幕帧行 0..2，无历史段
    const SelectionLineMap inside = mapSelectionLines(0, 2, 20, 20, 10);
    DOCTEST_CHECK(inside.valid);
    DOCTEST_CHECK_EQ(inside.historyBegin, 20);
    DOCTEST_CHECK_EQ(inside.historyEnd, 20);
    DOCTEST_CHECK_EQ(inside.screenBegin, 0);
    DOCTEST_CHECK_EQ(inside.screenEnd, 3);

    // 跨边界：顶行 18，可视行 0..4 → 全局 18..22：历史 18..19 + 屏幕 0..2
    const SelectionLineMap cross = mapSelectionLines(0, 4, 18, 20, 10);
    DOCTEST_CHECK(cross.valid);
    DOCTEST_CHECK_EQ(cross.historyBegin, 18);
    DOCTEST_CHECK_EQ(cross.historyEnd, 20);
    DOCTEST_CHECK_EQ(cross.screenBegin, 0);
    DOCTEST_CHECK_EQ(cross.screenEnd, 3);

    // 全历史：顶行 10，可视行 0..2 → 历史 10..12，无屏幕段
    const SelectionLineMap history = mapSelectionLines(0, 2, 10, 20, 10);
    DOCTEST_CHECK(history.valid);
    DOCTEST_CHECK_EQ(history.historyBegin, 10);
    DOCTEST_CHECK_EQ(history.historyEnd, 13);
    DOCTEST_CHECK(history.screenBegin == history.screenEnd);

    // 失败：整段落在视口上方（bottom 全局 < 0）/ 下方（top 全局 ≥ 总量）/ 反向
    DOCTEST_CHECK(!mapSelectionLines(-5, -1, 0, 20, 10).valid);
    DOCTEST_CHECK(!mapSelectionLines(10, 12, 20, 20, 10).valid);
    DOCTEST_CHECK(!mapSelectionLines(3, 1, 18, 20, 10).valid);

    // 部分越界：裁到有效区间（拖出视口上缘不再整段失败）
    const SelectionLineMap clipped = mapSelectionLines(-3, 1, 18, 20, 10);
    DOCTEST_CHECK(clipped.valid);
    DOCTEST_CHECK_EQ(clipped.historyBegin, 15);
    DOCTEST_CHECK_EQ(clipped.historyEnd, 20);
    DOCTEST_CHECK(clipped.screenBegin == clipped.screenEnd);
    return true;
})

REGISTER_TEST(terminalPageRebaseSearch,
              "terminal page: 搜索命中行随输出增长重基准（贴底下移/回看不移）", {
    using terminal::rebaseSearchMatchLine;
    // 贴底（offset=0）：命中行同量下移，保持视口相对位置
    DOCTEST_CHECK_EQ(rebaseSearchMatchLine(50, 5, 0), 55);
    // 回看中（offset>0）：pollAll 已补 offset、视口顶不动，命中行不动
    DOCTEST_CHECK_EQ(rebaseSearchMatchLine(50, 5, 3), 50);
    // 无增长 / 无命中 → 原值
    DOCTEST_CHECK_EQ(rebaseSearchMatchLine(50, 0, 0), 50);
    DOCTEST_CHECK_EQ(rebaseSearchMatchLine(-1, 5, 0), -1);
    return true;
})

REGISTER_TEST(terminalPageSliceTextColumns,
              "terminal page: 历史行按显示列裁剪（ASCII/CJK 宽字/越界）", {
    using terminal::sliceTextColumns;
    // ASCII：colEnd 含
    DOCTEST_CHECK_EQ(sliceTextColumns("abcdef", 0, 2), "abc");
    DOCTEST_CHECK_EQ(sliceTextColumns("abcdef", 2, 4), "cde");
    // CJK：杭(0-1) 州(2-3) o(4) k(5)；落在宽字内部取整字
    DOCTEST_CHECK_EQ(sliceTextColumns("杭州ok", 1, 3), "杭州");
    DOCTEST_CHECK_EQ(sliceTextColumns("杭州ok", 4, 5), "ok");
    // 越界 → 空
    DOCTEST_CHECK_EQ(sliceTextColumns("abc", 10, 12), "");
    DOCTEST_CHECK_EQ(sliceTextColumns("abc", 2, 1), "");
    return true;
})

REGISTER_TEST(terminalPageDocTopAnchorsSelection,
              "terminal page: docTop 输出增长/回滚/裁旧三类 + 选区反向平移并裁到现存区间", {
    using terminal::TerminalInputRouter;
    using terminal::documentTopLine;

    // 输出增长（贴底 offset=0）：pushed/sb 同步 +5，视口顶文档行 +5 → 选区行 -5（内容不动）
    const int64_t grownBefore = documentTopLine(10, 10, 34, 24, 0);
    const int64_t grownAfter = documentTopLine(15, 15, 39, 24, 0);
    DOCTEST_CHECK_EQ(grownBefore, 10);
    DOCTEST_CHECK_EQ(grownAfter, 15);
    TerminalInputRouter r;
    r.selectRange({2, 0}, {4, 80});
    r.shiftRows(static_cast<int>(grownBefore - grownAfter));
    DOCTEST_CHECK_EQ(r.anchor().row, -3);
    DOCTEST_CHECK_EQ(r.head().row, -1);
    DOCTEST_CHECK_EQ(r.anchor().col, 0);
    DOCTEST_CHECK_EQ(r.head().col, 80);

    // 回滚（offset=5）：视口上移 → 文档行 -5 → 选区行 +5，选中内容仍锚在原位置
    const int64_t scrolled = documentTopLine(15, 15, 39, 24, 5);
    DOCTEST_CHECK_EQ(scrolled, 10);
    r.shiftRows(static_cast<int>(grownAfter - scrolled));
    DOCTEST_CHECK_EQ(r.anchor().row, 2);
    DOCTEST_CHECK_EQ(r.head().row, 4);

    // 裁旧：回滚封顶 1000 行、pushed 1005（base=5），贴底视口顶文档行 +5 → 选区行 -5
    DOCTEST_CHECK_EQ(documentTopLine(1000, 1000, 1024, 24, 0), 1000);
    DOCTEST_CHECK_EQ(documentTopLine(1005, 1000, 1024, 24, 0), 1005);
    // 后端未接 totalPushed（恒 0）→ base 取 0，不得产出 -sb 的伪文档行
    DOCTEST_CHECK_EQ(documentTopLine(0, 1000, 1024, 24, 0), 1000);

    // 裁旧后有效行区间 = [-startLine, total-1-startLine]：整段被裁掉 → 清空；尚存 → 保留
    const int startLine = terminal::viewportStartLine(1024, 24, 0);  // 1000
    TerminalInputRouter gone;
    gone.selectRange({-startLine - 5, 0}, {-startLine - 1, 0});
    gone.clipRows(-startLine, 1024 - 1 - startLine);
    DOCTEST_CHECK_FALSE(gone.hasSelection());
    TerminalInputRouter kept;
    kept.selectRange({-startLine, 0}, {-startLine + 4, 0});
    kept.clipRows(-startLine, 1024 - 1 - startLine);
    DOCTEST_CHECK(kept.hasSelection());
    return true;
})
