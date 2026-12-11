// M2 Task 1：输入路由抽缝等价性——拖选锚点/头、滚动清选区、滚轮档位换算与钳制。
// 断言口径对齐抽缝前 terminal_page.cpp 的 press/move/release/onScroll 逐行语义。
#include "doctest.h"
#include "module_terminal/terminal_context_menu.h"
#include "module_terminal/terminal_input_router.h"
#include "platform/file_open.h"

REGISTER_TEST(inputRouterDragSelect,
              "terminal input router: 拖选锚点/头与选区有效性", {
    terminal::TerminalInputRouter r;
    DOCTEST_CHECK_FALSE(r.hasSelection());
    r.press({2, 5});
    DOCTEST_CHECK_TRUE(r.pressing());
    DOCTEST_CHECK_FALSE(r.hasSelection()); // press 当帧不构成选区

    r.dragTo({4, 9});
    DOCTEST_CHECK_TRUE(r.hasSelection());
    DOCTEST_CHECK_EQ(r.anchor().row, 2);
    DOCTEST_CHECK_EQ(r.anchor().col, 5);
    DOCTEST_CHECK_EQ(r.head().row, 4);
    DOCTEST_CHECK_EQ(r.head().col, 9);

    r.release({4, 9});
    DOCTEST_CHECK_FALSE(r.pressing());
    DOCTEST_CHECK_TRUE(r.hasSelection());
    return true;
})

REGISTER_TEST(inputRouterClickWithoutDragClearsSelection,
              "terminal input router: 原地按下松开不构成选区", {
    terminal::TerminalInputRouter r;
    r.press({3, 7});
    r.dragTo({3, 9}); // 有过拖动 → 形成选区
    DOCTEST_CHECK_TRUE(r.hasSelection());
    r.release({3, 7}); // 落点回到锚点
    DOCTEST_CHECK_FALSE(r.hasSelection());
    return true;
})

REGISTER_TEST(inputRouterDragRequiresPress,
              "terminal input router: 未按下时拖动/松开不产生选区", {
    terminal::TerminalInputRouter r;
    r.dragTo({1, 1});
    DOCTEST_CHECK_FALSE(r.hasSelection());
    r.release({2, 2});
    DOCTEST_CHECK_FALSE(r.hasSelection());
    DOCTEST_CHECK_EQ(r.head().row, 0);
    return true;
})

REGISTER_TEST(inputRouterWheelScroll,
              "terminal input router: 滚轮 3 行/档、小数余数保留、越界钳制", {
    terminal::TerminalInputRouter r;
    DOCTEST_CHECK_EQ(r.scrollBy(1.0f, 0, 100), 3);
    DOCTEST_CHECK_EQ(r.scrollBy(-1.0f, 0, 100), 0);    // 下限钳制
    DOCTEST_CHECK_EQ(r.scrollBy(100.0f, 0, 10), 10);   // 上限钳制
    // 小数余数（触控板）：0.1 档 = 0.3 行，四连击后累计 1.2 行才滚 1 行
    terminal::TerminalInputRouter frac;
    DOCTEST_CHECK_EQ(frac.scrollBy(0.1f, 0, 100), 0);
    DOCTEST_CHECK_EQ(frac.scrollBy(0.1f, 0, 100), 0);
    DOCTEST_CHECK_EQ(frac.scrollBy(0.1f, 0, 100), 0);
    DOCTEST_CHECK_EQ(frac.scrollBy(0.1f, 0, 100), 1);
    return true;
})

REGISTER_TEST(inputRouterScrollClearsSelection,
              "terminal input router: 滚动即清选区（0 行时不清）", {
    terminal::TerminalInputRouter r;
    r.press({0, 0});
    r.dragTo({1, 3});
    DOCTEST_CHECK_TRUE(r.hasSelection());
    DOCTEST_CHECK_EQ(r.scrollBy(0.1f, 5, 100), 5); // 不足一行 → 不清选区
    DOCTEST_CHECK_TRUE(r.hasSelection());
    DOCTEST_CHECK_EQ(r.scrollBy(1.0f, 5, 100), 8);
    DOCTEST_CHECK_FALSE(r.hasSelection());
    DOCTEST_CHECK_FALSE(r.pressing());
    return true;
})

REGISTER_TEST(inputRouterShiftRowsAnchorsSelection,
              "terminal input router: shiftRows 往返抵消、无选区 no-op", {
    terminal::TerminalInputRouter r;
    r.shiftRows(-3); // 无选区：安全 no-op
    DOCTEST_CHECK_FALSE(r.hasSelection());
    DOCTEST_CHECK_EQ(r.anchor().row, 0);

    r.selectRange({2, 5}, {6, 1});
    r.shiftRows(-2); // 视口顶行前进 2 → 选区行号反向平移，选中内容不动
    DOCTEST_CHECK_EQ(r.anchor().row, 0);
    DOCTEST_CHECK_EQ(r.head().row, 4);
    DOCTEST_CHECK_EQ(r.anchor().col, 5);
    r.shiftRows(2); // 往返回到原位
    DOCTEST_CHECK_EQ(r.anchor().row, 2);
    DOCTEST_CHECK_EQ(r.head().row, 6);
    DOCTEST_CHECK_TRUE(r.hasSelection());
    return true;
})

REGISTER_TEST(inputRouterSelectAllCoversHistoryAndScreen,
              "terminal input router: selectAll 覆盖负行（历史）到正行（屏幕）", {
    terminal::TerminalInputRouter r;
    // 视口顶行 = 历史第 5 行 → 锚点行 -5（屏幕上方），尾行 3-1-5 = -3
    r.selectAll(5, 3, 80);
    DOCTEST_CHECK_TRUE(r.hasSelection());
    DOCTEST_CHECK_EQ(r.anchor().row, -5);
    DOCTEST_CHECK_EQ(r.anchor().col, 0);
    DOCTEST_CHECK_EQ(r.head().row, -3);
    DOCTEST_CHECK_EQ(r.head().col, 79);

    // 视口顶行 = 0 → 行号非负
    r.selectAll(0, 40, 10);
    DOCTEST_CHECK_EQ(r.anchor().row, 0);
    DOCTEST_CHECK_EQ(r.head().row, 39);
    DOCTEST_CHECK_EQ(r.head().col, 9);

    // cols<=0 仍有效，列取 0（行全选）
    r.selectAll(0, 2, 0);
    DOCTEST_CHECK_TRUE(r.hasSelection());
    DOCTEST_CHECK_EQ(r.head().col, 0);

    // 空缓冲：不构成选区
    r.selectAll(0, 0, 80);
    DOCTEST_CHECK_FALSE(r.hasSelection());
    return true;
})

REGISTER_TEST(inputRouterClipRowsToScrollback,
              "terminal input router: clipRows 全外清空 / 部分夹紧 / 无选区安全", {
    terminal::TerminalInputRouter r;
    r.clipRows(0, 10); // 无选区：安全 no-op
    DOCTEST_CHECK_FALSE(r.hasSelection());

    // 完全在裁掉的老历史里 → 清空
    r.selectRange({-8, 0}, {-3, 0});
    r.clipRows(0, 100);
    DOCTEST_CHECK_FALSE(r.hasSelection());

    // 部分在外：行夹到边界，列不动
    r.selectRange({0, 2}, {10, 7});
    r.clipRows(5, 100);
    DOCTEST_CHECK_TRUE(r.hasSelection());
    DOCTEST_CHECK_EQ(r.anchor().row, 5);
    DOCTEST_CHECK_EQ(r.anchor().col, 2);
    DOCTEST_CHECK_EQ(r.head().row, 10);

    // 反向选区（head 在上）也按区间夹紧
    r.selectRange({-2, 1}, {3, 4});
    r.clipRows(0, 2);
    DOCTEST_CHECK_EQ(r.anchor().row, 0);
    DOCTEST_CHECK_EQ(r.head().row, 2);
    DOCTEST_CHECK_TRUE(r.hasSelection());
    return true;
})

REGISTER_TEST(gridLeftPaddingColAndCellX,
              "terminal grid padding: 12px 左内边距下 colOf 换算正确且首格 x == 12", {
    constexpr float cellW = 8.0f;
    DOCTEST_CHECK_EQ(terminal::kTerminalGridPadLeft, 12.0f);
    // 左内边距区间（pageX < 12）与首格起点（pageX == 12）都落第 0 列
    DOCTEST_CHECK_EQ(terminal::gridColOf(0.0, cellW), 0);
    DOCTEST_CHECK_EQ(terminal::gridColOf(11.9, cellW), 0);
    DOCTEST_CHECK_EQ(terminal::gridColOf(12.0, cellW), 0);
    DOCTEST_CHECK_EQ(terminal::gridColOf(19.9, cellW), 0);
    // 越过首格进入第 1 列与第 3 列
    DOCTEST_CHECK_EQ(terminal::gridColOf(20.0, cellW), 1);
    DOCTEST_CHECK_EQ(terminal::gridColOf(12.0 + cellW * 3.5, cellW), 3);
    // 首格页面 x 坐标恰为 12px，后续列同源叠加
    DOCTEST_CHECK_EQ(terminal::gridCellX(0.0f), 12.0f);
    DOCTEST_CHECK_EQ(terminal::gridCellX(cellW * 3.0f), 36.0f);
    return true;
})

REGISTER_TEST(terminalContextMenuSpecAndOrder,
              "terminal context menu: 7 项 + 2 分隔线顺序、图标、复制启用态与平台文案", {
    using terminal::TerminalCtxAction;
    const std::string fmLabel = platform::file_open::openInFileManagerLabel();
    DOCTEST_CHECK_FALSE(fmLabel.empty());

    const auto noSel = terminal::buildTerminalContextMenuEntries(false, fmLabel);
    DOCTEST_REQUIRE(noSel.size() == 9u);
    DOCTEST_CHECK_FALSE(noSel[0].isSeparator);
    DOCTEST_CHECK(noSel[0].action == TerminalCtxAction::Copy);
    DOCTEST_CHECK_EQ(noSel[0].label, "复制");
    DOCTEST_CHECK_TRUE(noSel[0].disabled);

    DOCTEST_CHECK_FALSE(noSel[1].isSeparator);
    DOCTEST_CHECK(noSel[1].action == TerminalCtxAction::Paste);
    DOCTEST_CHECK_EQ(noSel[1].label, "粘贴");
    DOCTEST_CHECK_FALSE(noSel[1].disabled);

    DOCTEST_CHECK_TRUE(noSel[2].isSeparator);

    DOCTEST_CHECK(noSel[3].action == TerminalCtxAction::OpenInGit);
    DOCTEST_CHECK_EQ(noSel[3].label, "在 Git 模块打开");
    DOCTEST_CHECK(noSel[4].action == TerminalCtxAction::OpenInFileManager);
    DOCTEST_CHECK_EQ(noSel[4].label, fmLabel);
    DOCTEST_CHECK(noSel[5].action == TerminalCtxAction::CopyPath);
    DOCTEST_CHECK_EQ(noSel[5].label, "复制当前路径");

    DOCTEST_CHECK_TRUE(noSel[6].isSeparator);

    DOCTEST_CHECK(noSel[7].action == TerminalCtxAction::Clear);
    DOCTEST_CHECK_EQ(noSel[7].label, "清屏");
    DOCTEST_CHECK(noSel[8].action == TerminalCtxAction::Search);
    DOCTEST_CHECK_EQ(noSel[8].label, "搜索");

    int actionCount = 0;
    for (const auto& entry : noSel) {
        if (!entry.isSeparator) {
            DOCTEST_CHECK(entry.icon != 0u);
            ++actionCount;
        }
    }
    DOCTEST_CHECK_EQ(actionCount, 7);

    // 有选区时「复制」启用
    const auto withSel = terminal::buildTerminalContextMenuEntries(true, fmLabel);
    DOCTEST_REQUIRE(!withSel.empty());
    DOCTEST_CHECK_FALSE(withSel[0].disabled);
    return true;
})

REGISTER_TEST(terminalContextMenuAnchorConversion,
              "terminal context menu anchor: X/Y 同步扣页面原点且 physical 坐标先除 scale", {
    // Logical 空间：不再重复除 scale，X 扣 pageOriginX、Y 扣 pageOriginY
    const core::MenuAnchor logical =
        terminal::terminalMenuAnchorForPointer(300.0, 180.0, false, 2.0, 220.0f, 40.0f);
    DOCTEST_CHECK_EQ(logical.x, 80.0f);
    DOCTEST_CHECK_EQ(logical.y, 140.0f);

    // Physical 空间（Retina 2x）：先 /2 再扣页面原点
    const core::MenuAnchor physical =
        terminal::terminalMenuAnchorForPointer(600.0, 360.0, true, 2.0, 220.0f, 40.0f);
    DOCTEST_CHECK_EQ(physical.x, 80.0f);
    DOCTEST_CHECK_EQ(physical.y, 140.0f);

    // 非正 scale 退化按 1.0 处理
    const core::MenuAnchor degenerate =
        terminal::terminalMenuAnchorForPointer(300.0, 180.0, true, 0.0, 220.0f, 40.0f);
    DOCTEST_CHECK_EQ(degenerate.x, 80.0f);
    DOCTEST_CHECK_EQ(degenerate.y, 140.0f);
    return true;
})

REGISTER_TEST(terminalInputRouterMoveHead,
              "terminal input router: 边缘自动滚屏时头部钉在边缘行（锚点不动）", {
    terminal::TerminalInputRouter r;
    r.press({3, 2});
    DOCTEST_CHECK_FALSE(r.hasSelection());
    r.dragTo({5, 6});
    DOCTEST_CHECK(r.hasSelection());
    r.moveHead(0, 6);
    DOCTEST_CHECK_EQ(r.anchor().row, 3);
    DOCTEST_CHECK_EQ(r.head().row, 0);
    DOCTEST_CHECK_EQ(r.head().col, 6);
    DOCTEST_CHECK(r.pressing());
    // 未按住时 no-op（不凭空改选区）
    r.release({5, 6});
    r.moveHead(9, 9);
    DOCTEST_CHECK_EQ(r.head().row, 5);
    return true;
})
