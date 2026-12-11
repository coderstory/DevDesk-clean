// 终端列宽唯一权威单测：框线/块元素确定单宽（终端一格），CJK/emoji 仍旧 2 列。
// 防回退：箱线字符错记 2 列会让双击选词/搜索高亮右漂一格。
#include "doctest.h"
#include "module_terminal/terminal_text_util.h"

using terminal::cellWidthOfCodepoint;
using terminal::textDisplayColumns;
using terminal::wordBoundsAt;

REGISTER_TEST(terminalTextWidthBoxDrawing,
              "terminal text util: 框线/块元素单宽，CJK/emoji 与相邻仍为 2 列", {
    // U+2500 ─ / U+2502 │ / U+250C ┌ / U+2588 █ 都是 3 字节但终端一格宽
    DOCTEST_CHECK(cellWidthOfCodepoint(0x2500) == 1);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x2502) == 1);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x250C) == 1);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x259F) == 1);
    // 保守集合边界：几何形状（U+25A0 ■）与 CJK/emoji 不动
    DOCTEST_CHECK(cellWidthOfCodepoint(0x25A0) == 2);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x4E00) == 2);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x1F600) == 2);
    DOCTEST_CHECK(cellWidthOfCodepoint('a') == 1);

    DOCTEST_CHECK_EQ(textDisplayColumns("─│┌┐└┘"), 6);
    DOCTEST_CHECK_EQ(textDisplayColumns("杭─"), 3); // CJK 2 + 框线 1
    DOCTEST_CHECK_EQ(textDisplayColumns("┌──┐"), 4);
    return true;
})

REGISTER_TEST(terminalTextWidthWordBoundsBoxDrawing,
              "terminal text util: 框线前缀不再推移双击选词列区间", {
    // "─ aaa"：─ 占 1 列 + 空格 1 列，词 aaa 应为 [2,5)（旧 2 列口径会错成 [3,6)）
    const auto b = wordBoundsAt("─ aaa", 3);
    DOCTEST_CHECK_EQ(b.first, 2);
    DOCTEST_CHECK_EQ(b.second, 5);
    // 点击落在框线上（第 0 列）命中框线字符自身 [0,1)
    const auto box = wordBoundsAt("─ aaa", 0);
    DOCTEST_CHECK_EQ(box.first, 0);
    DOCTEST_CHECK_EQ(box.second, 1);
    return true;
})

REGISTER_TEST(terminalTextWidthTuiSingles,
              "terminal text util: 盲文/箭头/私用区单宽，变体选择符与零宽格式符 0 列", {
    // 盲文 U+2800–28FF：Claude/opencode spinner 与 logo，终端恒一格
    DOCTEST_CHECK(cellWidthOfCodepoint(0x2800) == 1);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x28BF) == 1);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x28FF) == 1);
    // 箭头 / Powerline(Nerd Font) 私用区：TUI 提示符常见，单宽
    DOCTEST_CHECK(cellWidthOfCodepoint(0x2192) == 1);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x21FF) == 1);
    DOCTEST_CHECK(cellWidthOfCodepoint(0xE0B0) == 1);
    DOCTEST_CHECK(cellWidthOfCodepoint(0xF8FF) == 1);
    // 零宽：变体选择符 / 零宽连接与方向格式符
    DOCTEST_CHECK(cellWidthOfCodepoint(0xFE0F) == 0);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x200B) == 0);
    DOCTEST_CHECK(cellWidthOfCodepoint(0x200F) == 0);

    // spinner + CJK 的组合显示列：盲文 1 + 空格 1 + 中 2 + x 1 = 5（旧盲文=2 会计成 6）
    DOCTEST_CHECK_EQ(textDisplayColumns("⢿ 中x"), 5);
    DOCTEST_CHECK_EQ(textDisplayColumns("→中"), 3);
    DOCTEST_CHECK_EQ(textDisplayColumns("a\u200Bb"), 2); // ZWSP 不占列
    return true;
})
