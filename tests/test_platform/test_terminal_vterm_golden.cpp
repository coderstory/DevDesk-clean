// platform::VtermCore「整屏 golden」用例（手写期望 + VT 字节流输入）。
// 与 test_terminal_vterm_core.cpp 的分工：那个文件按机制逐点断言，本文件按终端
// 用户可见的整屏/回滚文本锁值；期望全部按规格手写，不取任何参考实现的 dump。
#include "doctest.h"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include "platform/terminal/terminal_vterm_core.h"

namespace {

constexpr uint32_t kIndexed(uint8_t idx) { return 0x01000000u | idx; }
constexpr uint32_t kRgb(uint8_t r, uint8_t g, uint8_t b) {
    return 0x02000000u | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
}
constexpr uint16_t kAttrUnderline = 1 << 3;
constexpr uint16_t kAttrReverse = 1 << 5;
constexpr uint16_t kAttrStrikethrough = 1 << 7;
constexpr uint16_t kAttrDoubleUnderline = 1 << 10;

void feed(platform::VtermCore& core, const std::string& s) {
    core.feed(reinterpret_cast<const uint8_t*>(s.data()), int32_t(s.size()), nullptr);
}

const platform::TerminalCell& cellAt(const platform::TerminalFrame& f, int row, int col) {
    return f.cells[size_t(row) * f.cols + col];
}

// 只对 ASCII 行使用：遇到首个空白 cell 即止。
std::string rowText(const platform::TerminalFrame& f, int row) {
    std::string out;
    for (int c = 0; c < f.cols && cellAt(f, row, c).cp != 0; ++c)
        out.push_back(char(cellAt(f, row, c).cp));
    return out;
}

// 整屏 ASCII 断言：逐行比对文本，并要求行数正好等于 rows（不多不少）。
bool expectScreen(const platform::TerminalFrame& f, std::initializer_list<const char*> rows) {
    int r = 0;
    for (const char* want : rows) {
        DOCTEST_REQUIRE(r < f.rows);
        DOCTEST_CHECK_EQ(rowText(f, r), std::string(want));
        ++r;
    }
    DOCTEST_CHECK_EQ(r, f.rows);
    return true;
}

} // namespace

// 防回归：alt-screen 进入/退出把主屏内容改坏，或 alt 屏滚动污染历史回滚。
REGISTER_TEST(vtermGoldenAltScreenIsolation,
              "terminal vterm golden: alt-screen 进出保留主屏、alt 滚动不推回滚", {
    platform::VtermCore core(5, 20);
    feed(core, "MAIN\r\nM2");
    DOCTEST_CHECK(expectScreen(core.snapshot(), {"MAIN", "M2", "", "", ""}));
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 0, 0).width, uint8_t(1));

    feed(core, "\x1b[?1049h");
    DOCTEST_CHECK(core.altscreen());
    // alt 屏滚出 10 行：若误把 alt 行推进回滚，退出后主屏历史会被污染。
    for (int i = 0; i < 10; ++i) feed(core, "alt" + std::to_string(i) + "\r\n");
    DOCTEST_CHECK_EQ(core.scrollbackCount(), 0);
    DOCTEST_CHECK(expectScreen(core.snapshot(), {"alt6", "alt7", "alt8", "alt9", ""}));

    feed(core, "\x1b[?1049l");
    DOCTEST_CHECK_FALSE(core.altscreen());
    DOCTEST_CHECK(expectScreen(core.snapshot(), {"MAIN", "M2", "", "", ""}));
    DOCTEST_CHECK_EQ(core.scrollbackCount(), 0);
    return true;
})

// 防回归：DECSTBM 区域滚动波及区域外行，或把区域滚动行误推回滚。
REGISTER_TEST(vtermGoldenScrollRegion,
              "terminal vterm golden: DECSTBM 区域内滚动、区域外行不动且不推回滚", {
    platform::VtermCore core(5, 20);
    feed(core, "T\r\nA\r\nB\r\nC\r\nD");
    DOCTEST_CHECK(expectScreen(core.snapshot(), {"T", "A", "B", "C", "D"}));

    feed(core, "\x1b[2;4r"); // 1 基第 2..4 行 = 0 基索引 1..3
    feed(core, "\x1b[4H");   // 区域底行
    feed(core, "\n");        // 只滚动区域内

    DOCTEST_CHECK(expectScreen(core.snapshot(), {"T", "B", "C", "", "D"}));
    DOCTEST_CHECK_EQ(core.scrollbackCount(), 0);
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 0, 0).cp, uint32_t('T'));
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 4, 0).cp, uint32_t('D'));
    return true;
})

// 防回归：回滚上限裁旧后最旧行没丢 / totalPushed 回退导致历史选区锚点漂移。
REGISTER_TEST(vtermGoldenScrollbackTrim,
              "terminal vterm golden: 回滚上限封顶丢最旧行、totalPushed 不回退", {
    platform::VtermCore core(3, 20);
    feed(core, "A\r\nB\r\nC\r\nD\r\nE\r\n"); // 3 行视口，推入 A/B/C（差一语义）
    DOCTEST_CHECK_EQ(core.scrollbackCount(), 3);
    DOCTEST_CHECK_EQ(core.scrollbackTotalPushed(), uint64_t(3));
    std::string line;
    DOCTEST_REQUIRE(core.scrollbackLine(0, line));
    DOCTEST_CHECK_EQ(line, "A");
    DOCTEST_REQUIRE(core.scrollbackLine(2, line));
    DOCTEST_CHECK_EQ(line, "C");

    core.setScrollbackLimit(2);
    DOCTEST_CHECK_EQ(core.scrollbackCount(), 2);
    DOCTEST_CHECK_EQ(core.scrollbackTotalPushed(), uint64_t(3)); // 裁旧不回退
    DOCTEST_REQUIRE(core.scrollbackLine(0, line));
    DOCTEST_CHECK_EQ(line, "B"); // 最旧 A 已丢
    DOCTEST_REQUIRE(core.scrollbackLine(1, line));
    DOCTEST_CHECK_EQ(line, "C");

    feed(core, "F\r\n"); // 再推 D，count 超限 → 丢 B
    DOCTEST_CHECK_EQ(core.scrollbackCount(), 2);
    DOCTEST_CHECK_EQ(core.scrollbackTotalPushed(), uint64_t(4));
    DOCTEST_REQUIRE(core.scrollbackLine(0, line));
    DOCTEST_CHECK_EQ(line, "C");
    DOCTEST_REQUIRE(core.scrollbackLine(1, line));
    DOCTEST_CHECK_EQ(line, "D");
    DOCTEST_CHECK(expectScreen(core.snapshot(), {"E", "F", ""}));
    return true;
})

// 防回归：ICH/DCH 插入删除字符后残留旧字符，或 IL/DL 整行搬移错位。
REGISTER_TEST(vtermGoldenInsertDeleteChars,
              "terminal vterm golden: ICH/DCH 插入删除字符整行结果", {
    platform::VtermCore core(3, 20);
    feed(core, "abcdef");
    feed(core, "\x1b[1;3H"); // 光标到第 3 列（0 基 2）
    feed(core, "\x1b[2@");   // 插入 2 个空白：ab  cdef
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(rowText(f, 0), "ab");
    DOCTEST_CHECK_EQ(cellAt(f, 0, 2).cp, uint32_t(0));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 3).cp, uint32_t(0));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 4).cp, uint32_t('c'));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 7).cp, uint32_t('f'));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 8).cp, uint32_t(0));

    feed(core, "\x1b[1;3H");
    feed(core, "\x1b[2P"); // 删除 2 字符，回到 abcdef
    DOCTEST_CHECK(expectScreen(core.snapshot(), {"abcdef", "", ""}));
    return true;
})

REGISTER_TEST(vtermGoldenInsertDeleteLines,
              "terminal vterm golden: IL/DL 插删整行（底行丢弃/补空）", {
    platform::VtermCore core(4, 20);
    feed(core, "A\r\nB\r\nC\r\nD");
    feed(core, "\x1b[2;1H");
    feed(core, "\x1b[L"); // 第 2 行插入空行，D 被挤掉
    DOCTEST_CHECK(expectScreen(core.snapshot(), {"A", "", "B", "C"}));

    feed(core, "\x1b[2;1H");
    feed(core, "\x1b[M"); // 删除第 2 行空行，底部补空
    DOCTEST_CHECK(expectScreen(core.snapshot(), {"A", "B", "C", ""}));
    return true;
})

// 防回归：宽字贴右缘被腰斩，lead/spacer 溢出到下一格把后续文本挤偏。
REGISTER_TEST(vtermGoldenCjkWrapRightEdge,
              "terminal vterm golden: CJK 宽字贴右缘整字换行、spacer 不占下一格", {
    platform::VtermCore core(4, 4);
    feed(core, "abc");            // 光标在 col3，只剩 1 格
    feed(core, "\xe4\xbd\xa0");   // 你：2 宽放不下 → 整字换到下一行
    feed(core, "x");

    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).cp, uint32_t('a'));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 2).cp, uint32_t('c'));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 3).cp, uint32_t(0)); // 右缘留空，未被宽字切开
    DOCTEST_CHECK_EQ(cellAt(f, 1, 0).cp, uint32_t(0x4F60));
    DOCTEST_CHECK_EQ(cellAt(f, 1, 0).width, uint8_t(2));
    DOCTEST_CHECK_EQ(cellAt(f, 1, 1).cp, uint32_t(0)); // 宽字 spacer
    DOCTEST_CHECK_EQ(cellAt(f, 1, 1).width, uint8_t(0));
    DOCTEST_CHECK_EQ(cellAt(f, 1, 2).cp, uint32_t('x')); // 紧跟下一个窄字，不被挤偏
    DOCTEST_CHECK_EQ(f.cursorCol, 3);
    return true;
})

// 防回归：组合字符/ZWJ 被当成独立字符多占一格，导致后续文本整体右移。
REGISTER_TEST(vtermGoldenCombiningAndZwj,
              "terminal vterm golden: 组合字符/ZWJ 不额外占 cell", {
    {
        platform::VtermCore core(3, 6);
        feed(core, "e\xcc\x81x"); // e + U+0301（组合重音）+ x
        auto f = core.snapshot();
        DOCTEST_CHECK_EQ(cellAt(f, 0, 0).cp, uint32_t('e'));
        DOCTEST_CHECK_EQ(cellAt(f, 0, 0).width, uint8_t(1));
        DOCTEST_CHECK_EQ(cellAt(f, 0, 1).cp, uint32_t('x')); // 组合符并入前 cell
        DOCTEST_CHECK_EQ(f.cursorCol, 2);
    }
    {
        platform::VtermCore core(3, 8);
        feed(core, "\xf0\x9f\x91\xa8"); // 👨 U+1F468（宽 2）
        feed(core, "\xe2\x80\x8d");     // ZWJ U+200D（零宽）
        feed(core, "\xf0\x9f\x91\xa9"); // 👩 U+1F469（宽 2）
        feed(core, "x");
        auto f = core.snapshot();
        DOCTEST_CHECK_EQ(cellAt(f, 0, 0).cp, uint32_t(0x1F468));
        DOCTEST_CHECK_EQ(cellAt(f, 0, 0).width, uint8_t(2));
        DOCTEST_CHECK_EQ(cellAt(f, 0, 1).width, uint8_t(0)); // spacer
        DOCTEST_CHECK_EQ(cellAt(f, 0, 2).cp, uint32_t(0x1F469));
        DOCTEST_CHECK_EQ(cellAt(f, 0, 3).width, uint8_t(0)); // spacer
        DOCTEST_CHECK_EQ(cellAt(f, 0, 4).cp, uint32_t('x')); // ZWJ 未占格
        DOCTEST_CHECK_EQ(f.cursorCol, 5);
        for (int c = 0; c < f.cols; ++c) // ZWJ 不得作为独立 cell 出现
            DOCTEST_CHECK_NE(cellAt(f, 0, c).cp, uint32_t(0x200D));
    }
    return true;
})

// 防回归：真彩/256 色 kind 或 payload 位面映射错、反向/删除线/双下划线位错。
REGISTER_TEST(vtermGoldenSgrColorAndAttrBits,
              "terminal vterm golden: SGR 真彩/256 色与 reverse/strike/double-underline 位面", {
    platform::VtermCore core(2, 20);
    feed(core, "\x1b[38;2;10;20;30;48;2;40;50;60mT");
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).fg, kRgb(10, 20, 30));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).bg, kRgb(40, 50, 60));

    feed(core, "\x1b[0m\x1b[38;5;200;48;5;100mX");
    f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 1).fg, kIndexed(200));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 1).bg, kIndexed(100));

    feed(core, "\x1b[0m\x1b[7;9;21mA"); // reverse + strike + double underline
    f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 2).attrs,
                     uint16_t(kAttrReverse | kAttrStrikethrough | kAttrUnderline |
                              kAttrDoubleUnderline));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 2).fg, uint32_t(0));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 2).bg, uint32_t(0));

    feed(core, "\x1b[0mN");
    f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 3).attrs, uint16_t(0)); // reset 清位
    return true;
})

// 防回归：DECSCUSR（CSI Ps SP q）1..6 解析丢值或错位，光标形状不跟随应用设置。
REGISTER_TEST(vtermGoldenDecscusr,
              "terminal vterm golden: DECSCUSR CSI Ps SP q 解析 1-6", {
    platform::VtermCore core(5, 20);
    DOCTEST_CHECK_EQ(core.cursorShape(), -1); // 未指定
    for (int shape = 1; shape <= 6; ++shape) {
        feed(core, "\x1b[" + std::to_string(shape) + " q");
        DOCTEST_CHECK_EQ(core.cursorShape(), shape);
    }
    feed(core, "\x1b[0 q");
    DOCTEST_CHECK_EQ(core.cursorShape(), 0);
    feed(core, "\x1b[6 q");
    feed(core, "\x1b[99 q"); // 越界值忽略，保持上一次有效值
    DOCTEST_CHECK_EQ(core.cursorShape(), 6);
    return true;
})
