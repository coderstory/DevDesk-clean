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
