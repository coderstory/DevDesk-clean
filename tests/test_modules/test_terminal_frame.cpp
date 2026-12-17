// TerminalFrame→run 合并纯逻辑 + ANSI→eui::Color 映射表断言（技术卡 §9，设计 §3.3 两套表）。
#include "doctest.h"
#include "module_terminal/terminal_grid_widget.h"
#include "module_terminal/terminal_text_util.h"

#include "core/runtime/runtime_geometry.h"

#include <algorithm>
#include <cmath>


namespace {
platform::TerminalCell cell(uint32_t cp, uint32_t fg) {
    platform::TerminalCell c;
    c.cp = cp;
    c.fg = fg;
    return c;
}
bool colorNear(const core::Color& a, float r, float g, float b) {
    auto nearEq = [](float x, float y) { return (x - y) < 0.001f && (y - x) < 0.001f; };
    return nearEq(a.r, r) && nearEq(a.g, g) && nearEq(a.b, b);
}
} // namespace

REGISTER_TEST(frameSingleDefaultRun,
              "terminal frame: 纯默认色行 → 单 default run", {
    std::vector<platform::TerminalCell> row(8);
    for (int i = 0; i < 4; i++) row[i] = cell('a', 0);
    auto runs = terminal::rowRuns(row.data(), 8, true);
    DOCTEST_CHECK(runs.size() == 1);
    DOCTEST_CHECK(runs[0].colBegin == 0);
    DOCTEST_CHECK(runs[0].colEnd == 4);
    DOCTEST_CHECK(runs[0].defaultColor);
    return true;
})

REGISTER_TEST(frameRunBoundaries,
              "terminal frame: 前景色变化与空 cell 切 run 边界", {
    uint32_t red = (1u << 24) | 1u;    // indexed 红=1
    uint32_t blue = (1u << 24) | 4u;   // indexed 蓝=4
    std::vector<platform::TerminalCell> row = {
        cell('a', red), cell('b', red), platform::TerminalCell{}, cell('c', blue),
        cell('d', blue)};
    auto runs = terminal::rowRuns(row.data(), 5, false);
    DOCTEST_CHECK(runs.size() == 2);
    DOCTEST_CHECK(runs[0].colBegin == 0);
    DOCTEST_CHECK(runs[0].colEnd == 2);
    DOCTEST_CHECK(!runs[0].defaultColor);
    DOCTEST_CHECK(runs[1].colBegin == 3);
    DOCTEST_CHECK(runs[1].colEnd == 5);
    return true;
})

REGISTER_TEST(frameAnsiPalette,
              "terminal frame: ANSI indexed 0-15 → 设计 §3.3 两套取值", {
    // 暗：red #F87171；bright green #36D399；亮：red #B91C1C；blue #1D4ED8
    auto darkRed = terminal::ansiIndexedColor(1, true);
    DOCTEST_CHECK(colorNear(darkRed, 0xF8 / 255.0f, 0x71 / 255.0f, 0x71 / 255.0f));
    auto darkGreenBright = terminal::ansiIndexedColor(10, true);
    DOCTEST_CHECK(colorNear(darkGreenBright, 0x36 / 255.0f, 0xD3 / 255.0f, 0x99 / 255.0f));
    auto lightRed = terminal::ansiIndexedColor(1, false);
    DOCTEST_CHECK(colorNear(lightRed, 0xB9 / 255.0f, 0x1C / 255.0f, 0x1C / 255.0f));
    auto lightBlue = terminal::ansiIndexedColor(4, false);
    DOCTEST_CHECK(colorNear(lightBlue, 0x1D / 255.0f, 0x4E / 255.0f, 0xD8 / 255.0f));
    // 越界回落 index7（暗套 #FAF9F5）
    auto fallback = terminal::ansiIndexedColor(256, true);
    DOCTEST_CHECK(colorNear(fallback, 0xFA / 255.0f, 0xF9 / 255.0f, 0xF5 / 255.0f));
    return true;
})

REGISTER_TEST(frameRgbPassthrough,
              "terminal frame: rgb 直通色按 r<<16|g<<8|b 解码", {
    uint32_t purple = (2u << 24) | (0x12u << 16) | (0x34u << 8) | 0x56u;
    std::vector<platform::TerminalCell> row = {cell('x', purple)};
    auto runs = terminal::rowRuns(row.data(), 1, true);
    DOCTEST_CHECK(runs.size() == 1);
    DOCTEST_CHECK(colorNear(runs[0].color, 0x12 / 255.0f, 0x34 / 255.0f, 0x56 / 255.0f));
    return true;
})

REGISTER_TEST(frameEmptyRow,
              "terminal frame: 全空行 → 无 run", {
    std::vector<platform::TerminalCell> row(8);
    auto runs = terminal::rowRuns(row.data(), 8, true);
    DOCTEST_CHECK(runs.empty());
    return true;
})

REGISTER_TEST(frameIndexed256,
              "terminal frame: 256 色索引表（色立方 + 24 级灰）", {
    // 色立方：16→黑、196→纯红、231→纯白；灰阶：232→8、255→238
    DOCTEST_CHECK(colorNear(terminal::ansiIndexedColor(16, true), 0.0f, 0.0f, 0.0f));
    DOCTEST_CHECK(colorNear(terminal::ansiIndexedColor(196, true), 1.0f, 0.0f, 0.0f));
    DOCTEST_CHECK(colorNear(terminal::ansiIndexedColor(231, true), 1.0f, 1.0f, 1.0f));
    DOCTEST_CHECK(colorNear(terminal::ansiIndexedColor(232, true),
                            8 / 255.0f, 8 / 255.0f, 8 / 255.0f));
    DOCTEST_CHECK(colorNear(terminal::ansiIndexedColor(255, true),
                            238 / 255.0f, 238 / 255.0f, 238 / 255.0f));
    // 16–255 不随主题漂移（两套表只覆盖 0–15）
    auto a = terminal::ansiIndexedColor(196, true);
    auto b = terminal::ansiIndexedColor(196, false);
    DOCTEST_CHECK(colorNear(a, b.r, b.g, b.b));
    return true;
})

REGISTER_TEST(rowBlankBceBgIsContent,
              "terminal row blank: BCE 擦除格(cp=0+非默认底色)不算空白行——bug#603 回归钉", {
    // 真空白（未写过的默认格 + 宽字 spacer）→ 跳过（#598 性能收益保住）
    std::vector<platform::TerminalCell> blank(6);
    blank[3].width = 0; // spacer 格同样无字符无底色
    DOCTEST_CHECK(terminal::rowAllBlank(blank.data(), 6));
    DOCTEST_CHECK(terminal::rowAllBlank(blank.data(), 0));
    // BCE：libvterm erase_internal 对擦除格 chars[0]=0 但保留 SGR bg——
    // TUI 背景块/边框间距行整行如此，误判空白即整行消失+后续行上移
    std::vector<platform::TerminalCell> bce(6);
    bce[2].bg = (1u << 24) | 23u; // indexed kind + 23 号底色
    DOCTEST_CHECK(!terminal::rowAllBlank(bce.data(), 6));
    std::vector<platform::TerminalCell> bceRgb(6);
    bceRgb[5].bg = (2u << 24) | 0x303030u; // rgb kind 底色
    DOCTEST_CHECK(!terminal::rowAllBlank(bceRgb.data(), 6));
    // 有字符的行显然不是空白
    std::vector<platform::TerminalCell> text(6);
    text[0] = cell('a', 0);
    DOCTEST_CHECK(!terminal::rowAllBlank(text.data(), 6));
    return true;
})

REGISTER_TEST(bgRunsBasics,
              "terminal bgRuns: 全默认底色 → 空；同色合并、异色分段；空格(tUI BCE)参与", {
    // 全默认（含空白格）→ 不画任何底
    std::vector<platform::TerminalCell> allDefault(6);
    DOCTEST_CHECK(terminal::bgRuns(allDefault.data(), 6, true).empty());
    DOCTEST_CHECK(terminal::bgRuns(nullptr, 6, true).empty());

    // BCE：整行 cp=0 + indexed 23 底色 → 一段覆盖整行（TUI 背景块靠它）
    std::vector<platform::TerminalCell> bce(10);
    for (auto& c : bce) c.bg = (1u << 24) | 23u;
    auto runs = terminal::bgRuns(bce.data(), 10, true);
    DOCTEST_CHECK(runs.size() == 1);
    DOCTEST_CHECK(runs[0].colBegin == 0);
    DOCTEST_CHECK(runs[0].colEnd == 10);

    // 同色跨「有字/无字」cell 连续合并；异色在边界切段
    std::vector<platform::TerminalCell> mixed(6);
    mixed[0].bg = (1u << 24) | 1u;
    mixed[1].cp = 'x'; mixed[1].bg = (1u << 24) | 1u;   // 默认底里的空格不切 run
    mixed[2].bg = (1u << 24) | 1u;
    mixed[3].bg = (1u << 24) | 4u;                       // 换色：切段
    mixed[4].bg = (1u << 24) | 4u;
    runs = terminal::bgRuns(mixed.data(), 5, true);
    DOCTEST_CHECK(runs.size() == 2);
    DOCTEST_CHECK(runs[0].colBegin == 0 && runs[0].colEnd == 3);
    DOCTEST_CHECK(runs[1].colBegin == 3 && runs[1].colEnd == 5);

    // 默认底色的空白格不并入色块（透明 gap 必须留白）
    std::vector<platform::TerminalCell> gap(3);
    gap[0].bg = (1u << 24) | 1u;
    gap[1].bg = 0; // 默认透明
    gap[2].bg = (1u << 24) | 1u;
    runs = terminal::bgRuns(gap.data(), 3, true);
    DOCTEST_CHECK(runs.size() == 2);
    DOCTEST_CHECK(runs[0].colBegin == 0 && runs[0].colEnd == 1);
    DOCTEST_CHECK(runs[1].colBegin == 2 && runs[1].colEnd == 3);
    return true;
})

REGISTER_TEST(bgRunsWideSpacerAndRgb,
              "terminal bgRuns: 宽字占位格不切断 run；RGB 底色 rgba 正确", {
    // 宽字布局：lead(bg red) / spacer(width=0, 默认底) / lead(bg red) → 一段覆盖 [0,3)
    std::vector<platform::TerminalCell> wide(3);
    wide[0].cp = 0x4E2D;   // 中
    wide[0].width = 2;
    wide[0].bg = (1u << 24) | 1u;
    wide[1].width = 0;     // 占位格：零宽，跳过且不切断
    wide[2].cp = 0x6587;   // 文
    wide[2].width = 2;
    wide[2].bg = (1u << 24) | 1u;
    auto runs = terminal::bgRuns(wide.data(), 3, true);
    DOCTEST_CHECK(runs.size() == 1);
    DOCTEST_CHECK(runs[0].colBegin == 0);
    DOCTEST_CHECK(runs[0].colEnd == 3);

    // RGB kind → 0xRRGGBBAA 直通
    std::vector<platform::TerminalCell> rgb(1);
    rgb[0].bg = (2u << 24) | (0x12u << 16) | (0x34u << 8) | 0x56u;
    runs = terminal::bgRuns(rgb.data(), 1, false);
    DOCTEST_CHECK(runs.size() == 1);
    DOCTEST_CHECK(runs[0].rgba == 0x123456FFu);
    return true;
})

REGISTER_TEST(paletteDefaultColors,
              "terminal palette: 独立色板默认底/字两套取值（与网页对齐）", {
    auto darkBg = terminal::paletteDefaultBg(true);
    DOCTEST_CHECK(colorNear(darkBg, 0x1A / 255.0f, 0x18 / 255.0f, 0x16 / 255.0f));
    auto lightBg = terminal::paletteDefaultBg(false);
    DOCTEST_CHECK(colorNear(lightBg, 0xFA / 255.0f, 0xFC / 255.0f, 0xFB / 255.0f));
    auto darkFg = terminal::paletteDefaultFg(true);
    DOCTEST_CHECK(colorNear(darkFg, 0xFA / 255.0f, 0xF9 / 255.0f, 0xF5 / 255.0f));
    auto lightFg = terminal::paletteDefaultFg(false);
    DOCTEST_CHECK(colorNear(lightFg, 0x1F / 255.0f, 0x29 / 255.0f, 0x37 / 255.0f));
    return true;
})

REGISTER_TEST(paletteDimAndCursor,
              "terminal palette: 回滚行 dim / 光标两套取值（render.js PALETTES 同值）", {
    auto darkDim = terminal::paletteDim(true);
    DOCTEST_CHECK(colorNear(darkDim, 0x9A / 255.0f, 0x94 / 255.0f, 0x8A / 255.0f));
    auto lightDim = terminal::paletteDim(false);
    DOCTEST_CHECK(colorNear(lightDim, 0x6B / 255.0f, 0x6D / 255.0f, 0x80 / 255.0f));
    auto darkCursor = terminal::paletteCursor(true);
    DOCTEST_CHECK(colorNear(darkCursor, 0x36 / 255.0f, 0xD3 / 255.0f, 0x99 / 255.0f));
    auto lightCursor = terminal::paletteCursor(false);
    DOCTEST_CHECK(colorNear(lightCursor, 0x15 / 255.0f, 0x7E / 255.0f, 0x4E / 255.0f));
    DOCTEST_CHECK(darkCursor.a == 1.0f && lightCursor.a == 1.0f); // 实色，不透明
    return true;
})

REGISTER_TEST(rowRunsAttrsSplit,
              "terminal frame: 粗体/下划线/反显/不可见不同 → 不并成一段（attrs 进切分键）", {
    uint32_t red = (1u << 24) | 1u;
    std::vector<platform::TerminalCell> row = {
        cell('a', red), cell('b', red), cell('c', red), cell('d', red), cell('e', red)};
    row[2].attrs = terminal::kAttrBold;
    row[3].attrs = terminal::kAttrUnderline;
    row[4].attrs = terminal::kAttrReverse;
    auto runs = terminal::rowRuns(row.data(), 5, true);
    DOCTEST_CHECK(runs.size() == 4);
    DOCTEST_CHECK(runs[0].colBegin == 0 && runs[0].colEnd == 2 && runs[0].attrs == 0);
    DOCTEST_CHECK(runs[1].colBegin == 2 && runs[1].attrs == terminal::kAttrBold);
    DOCTEST_CHECK(runs[2].colBegin == 3 && runs[2].attrs == terminal::kAttrUnderline);
    DOCTEST_CHECK(runs[3].colBegin == 4 && runs[3].attrs == terminal::kAttrReverse);
    return true;
})

REGISTER_TEST(runPaintReverseAndInvisible,
              "terminal runPaint: 反显对调前景/背景、默认底反显也画底、不可见隐藏字形", {
    const core::Color defaultFg{0.9f, 0.9f, 0.9f, 1.0f};
    const core::Color canvas{0.1f, 0.1f, 0.1f, 1.0f};

    // 默认前景 + 默认背景 + 反显：字形=画布底，底色=defaultFg（必须画底）
    platform::TerminalCell rev;
    rev.cp = 'x';
    rev.attrs = terminal::kAttrReverse;
    auto p = terminal::runPaint(rev, true, defaultFg, canvas);
    DOCTEST_CHECK(p.drawBg);
    DOCTEST_CHECK(colorNear(p.bg, defaultFg.r, defaultFg.g, defaultFg.b));
    DOCTEST_CHECK(colorNear(p.fg, canvas.r, canvas.g, canvas.b));
    DOCTEST_CHECK(p.drawGlyph);

    // 显式前景/背景 + 反显：互换（red fg / blue bg → 底色 red、字 blue）
    platform::TerminalCell rev2;
    rev2.cp = 'y';
    rev2.fg = (1u << 24) | 1u;  // indexed 红
    rev2.bg = (1u << 24) | 4u;  // indexed 蓝
    rev2.attrs = terminal::kAttrReverse;
    p = terminal::runPaint(rev2, true, defaultFg, canvas);
    const auto red = terminal::ansiIndexedColor(1, true);
    const auto blue = terminal::ansiIndexedColor(4, true);
    DOCTEST_CHECK(p.drawBg);
    DOCTEST_CHECK(colorNear(p.bg, red.r, red.g, red.b));
    DOCTEST_CHECK(colorNear(p.fg, blue.r, blue.g, blue.b));

    // 不可见：不画字形，但保留底（反显底仍画）
    rev2.attrs |= terminal::kAttrInvisible;
    p = terminal::runPaint(rev2, true, defaultFg, canvas);
    DOCTEST_CHECK(!p.drawGlyph && p.drawBg);

    // 普通格不画底（由 bgRuns 承担），粗体/下划线位透出
    platform::TerminalCell plain;
    plain.cp = 'z';
    plain.fg = (1u << 24) | 1u;
    plain.attrs = terminal::kAttrBold | terminal::kAttrUnderline;
    p = terminal::runPaint(plain, true, defaultFg, canvas);
    DOCTEST_CHECK(!p.drawBg && p.drawGlyph && p.bold && p.underline);
    return true;
})

REGISTER_TEST(rowRunsReverseSplitsOnBg,
              "terminal frame: 反显 run 的 bg=字形色 → bg 不同必须切段（否则整段错色）", {
    uint32_t red = (1u << 24) | 1u;
    uint32_t blue = (1u << 24) | 4u;
    uint32_t green = (1u << 24) | 2u;
    std::vector<platform::TerminalCell> row(3);
    for (auto& c : row) {
        c.cp = 'a';
        c.fg = red;
        c.attrs = terminal::kAttrReverse;
    }
    row[0].bg = blue;
    row[1].bg = blue;
    row[2].bg = green;
    auto runs = terminal::rowRuns(row.data(), 3, true);
    DOCTEST_CHECK(runs.size() == 2);
    DOCTEST_CHECK(runs[0].colBegin == 0 && runs[0].colEnd == 2);
    DOCTEST_CHECK(runs[1].colBegin == 2 && runs[1].colEnd == 3);
    // 反显：字形色 = 原 bg；两段各按自己首格 bg 解算，不能整段用首色。
    const core::Color canvas{0.1f, 0.1f, 0.1f, 1.0f};
    const core::Color defaultFg{0.9f, 0.9f, 0.9f, 1.0f};
    const auto p0 = terminal::runPaint(row[runs[0].colBegin], true, defaultFg, canvas);
    const auto p1 = terminal::runPaint(row[runs[1].colBegin], true, defaultFg, canvas);
    const auto wantBlue = terminal::ansiIndexedColor(4, true);
    const auto wantGreen = terminal::ansiIndexedColor(2, true);
    DOCTEST_CHECK(colorNear(p0.fg, wantBlue.r, wantBlue.g, wantBlue.b));
    DOCTEST_CHECK(colorNear(p1.fg, wantGreen.r, wantGreen.g, wantGreen.b));
    return true;
})

REGISTER_TEST(historyRunPaintDimAndReverse,
              "terminal history run: 默认前景历史行走 dim，反显默认配对仍用正常 defaultFg", {
    const core::Color defaultFg{0.9f, 0.9f, 0.9f, 1.0f};
    const core::Color dim{0.5f, 0.5f, 0.5f, 1.0f};
    const core::Color canvas{0.1f, 0.1f, 0.1f, 1.0f};

    // 默认前景 + 默认背景：历史行字色 = dim（不是主题默认前景），不画底
    platform::TerminalCell plain;
    plain.cp = 'a';
    auto p = terminal::historyRunPaint(plain, true, defaultFg, dim, canvas);
    DOCTEST_CHECK(colorNear(p.fg, dim.r, dim.g, dim.b));
    DOCTEST_CHECK(!p.drawBg && p.drawGlyph);

    // 默认前景 + 默认背景 + 反显：底色 = 正常 defaultFg（不能被 dim 染灰），字形 = 画布底
    platform::TerminalCell rev;
    rev.cp = 'b';
    rev.attrs = terminal::kAttrReverse;
    p = terminal::historyRunPaint(rev, true, defaultFg, dim, canvas);
    DOCTEST_CHECK(p.drawBg);
    DOCTEST_CHECK(colorNear(p.bg, defaultFg.r, defaultFg.g, defaultFg.b));
    DOCTEST_CHECK(colorNear(p.fg, canvas.r, canvas.g, canvas.b));

    // 显式背景：底色 run 独立于字色解算（历史行同样画底色）
    platform::TerminalCell withBg;
    withBg.cp = 'c';
    withBg.bg = (1u << 24) | 4u; // indexed 蓝
    p = terminal::historyRunPaint(withBg, true, defaultFg, dim, canvas);
    DOCTEST_CHECK(colorNear(p.fg, dim.r, dim.g, dim.b));
    DOCTEST_CHECK(!p.drawBg);
    std::vector<platform::TerminalCell> row(4, withBg);
    auto bgs = terminal::bgRuns(row.data(), 4, true);
    DOCTEST_CHECK(bgs.size() == 1);
    DOCTEST_CHECK(bgs[0].colBegin == 0 && bgs[0].colEnd == 4);
    return true;
})

REGISTER_TEST(runPaintExtraAttrs,
              "terminal runPaint: 斜体/删除线/双线/波浪下划线位透出（bit2/7/10/11）", {
    const core::Color defaultFg{0.9f, 0.9f, 0.9f, 1.0f};
    const core::Color canvas{0.1f, 0.1f, 0.1f, 1.0f};
    platform::TerminalCell c;
    c.cp = 'x';

    c.attrs = terminal::kAttrItalic | terminal::kAttrStrikethrough | terminal::kAttrUnderline;
    auto p = terminal::runPaint(c, true, defaultFg, canvas);
    DOCTEST_CHECK(p.italic);
    DOCTEST_CHECK(p.strikethrough);
    DOCTEST_CHECK(p.underline);
    DOCTEST_CHECK(p.underlineStyle == terminal::kUnderlineSingle);

    c.attrs = terminal::kAttrDoubleUnderline;
    p = terminal::runPaint(c, true, defaultFg, canvas);
    DOCTEST_CHECK(p.underlineStyle == terminal::kUnderlineDouble);

    c.attrs = terminal::kAttrCurlyUnderline;
    p = terminal::runPaint(c, true, defaultFg, canvas);
    DOCTEST_CHECK(p.underlineStyle == terminal::kUnderlineCurly);

    c.attrs = 0;
    p = terminal::runPaint(c, true, defaultFg, canvas);
    DOCTEST_CHECK(!p.italic && !p.strikethrough);
    DOCTEST_CHECK(p.underlineStyle == terminal::kUnderlineNone);
    return true;
})

REGISTER_TEST(rowRunsExtraAttrsSplit,
              "terminal frame: 删除线/双线/波浪下划线各自切段（attrs 进切分键）", {
    uint32_t red = (1u << 24) | 1u;
    std::vector<platform::TerminalCell> row = {
        cell('a', red), cell('b', red), cell('c', red), cell('d', red)};
    row[1].attrs = terminal::kAttrStrikethrough;
    row[2].attrs = terminal::kAttrDoubleUnderline;
    row[3].attrs = terminal::kAttrCurlyUnderline;
    auto runs = terminal::rowRuns(row.data(), 4, true);
    DOCTEST_CHECK(runs.size() == 4);
    DOCTEST_CHECK(runs[1].attrs == terminal::kAttrStrikethrough);
    DOCTEST_CHECK(runs[2].attrs == terminal::kAttrDoubleUnderline);
    DOCTEST_CHECK(runs[3].attrs == terminal::kAttrCurlyUnderline);
    return true;
})

REGISTER_TEST(columnPrefixMatchesCellX,
              "terminal metrics: 行内前缀宽 O(1) 表与 cellXOf 同口径（宽字×2/spacer 0）", {
    namespace pt = platform;
    constexpr float kCellW = 8.0f;
    // [A][中][spacer][B][braille][x]：宽度 1,2,0,1,1,1
    pt::TerminalCell row[6];
    row[0].cp = 'A';      row[0].width = 1;
    row[1].cp = 0x4E2D;   row[1].width = 2;
    row[2].width = 0;
    row[3].cp = 'B';      row[3].width = 1;
    row[4].cp = 0x28BF;   row[4].width = 1;
    row[5].cp = 'x';      row[5].width = 1;
    std::vector<float> prefix;
    terminal::columnPrefix(row, 6, kCellW, prefix);
    DOCTEST_CHECK(prefix.size() == 7);
    DOCTEST_CHECK(prefix[0] == 0.0f);
    for (int c = 0; c <= 6; ++c)
        DOCTEST_CHECK(prefix[static_cast<size_t>(c)] ==
                      terminal::cellXOf(row, 6, c, kCellW));
    DOCTEST_CHECK(prefix[2] == 3.0f * kCellW);   // A + 宽字(×2)
    DOCTEST_CHECK(prefix[4] == 4.0f * kCellW);   // spacer 零宽不计列
    DOCTEST_CHECK(prefix[6] == 6.0f * kCellW);

    // 末列是宽字 lead（spacer 被视口截断）：字形仍要 2 格，绘制按可视图宽裁到 1 格。
    pt::TerminalCell edge[3];
    edge[0].cp = 'a'; edge[0].width = 1;
    edge[1].cp = 'b'; edge[1].width = 1;
    edge[2].cp = 0x4E2D; edge[2].width = 2;
    terminal::columnPrefix(edge, 3, kCellW, prefix);
    const float availW = 3.0f * kCellW;
    const float glyphSpan = prefix[3] - prefix[2];
    DOCTEST_CHECK(glyphSpan == 2.0f * kCellW);
    DOCTEST_CHECK(std::min(glyphSpan, availW - prefix[2]) == kCellW);
    return true;
})

REGISTER_TEST(tuiSceneProgressLogoTableSpinner,
              "terminal TUI scene: 进度条背景块/真彩 logo/表格框线/braille spinner 无错列", {
    namespace pt = platform;
    constexpr float kCellW = 8.0f;

    // 1) 进度条：左段文字 + 右段 BCE 背景块（cp=0 带色），底色 run 精确覆盖 [20,40)
    constexpr int kCols = 40;
    std::vector<pt::TerminalCell> progress(kCols);
    for (int c = 0; c < kCols; ++c) {
        progress[c].width = 1;
        if (c >= 20) progress[c].bg = (1u << 24) | 4u;
        else progress[c].cp = static_cast<uint32_t>('a' + c % 26);
    }
    auto bgs = terminal::bgRuns(progress.data(), kCols, true);
    DOCTEST_CHECK(bgs.size() == 1);
    DOCTEST_CHECK(bgs[0].colBegin == 20 && bgs[0].colEnd == 40);

    // 2) braille spinner（单列）紧跟 CJK：宽字仍占 2 格，后续列不右漂
    std::vector<pt::TerminalCell> spinner(5);
    spinner[0].cp = 0x28BF; spinner[0].width = 1; // ⢿
    spinner[1].cp = ' ';     spinner[1].width = 1; // 占位式间隔
    spinner[2].cp = 0x4E2D;  spinner[2].width = 2; // 中
    spinner[3].width = 0;                          // 宽字 spacer
    spinner[4].cp = 'x';     spinner[4].width = 1;
    std::vector<float> prefix;
    terminal::columnPrefix(spinner.data(), 5, kCellW, prefix);
    DOCTEST_CHECK(prefix[1] == 1.0f * kCellW);  // braille 单列
    DOCTEST_CHECK(prefix[3] == 4.0f * kCellW);  // braille+空格+宽字
    DOCTEST_CHECK(prefix[5] == 5.0f * kCellW);
    DOCTEST_CHECK(terminal::textDisplayColumns("⢿ 中x") == 5);

    // 3) 真彩 logo：RGB kind 直通、同色并段、异色断开；█ 走矢量自绘不进文本段
    std::vector<pt::TerminalCell> logo(3);
    logo[0].cp = 0x2588; logo[0].width = 1; logo[0].fg = (2u << 24) | 0xFF8800u;
    logo[1].cp = 0x2588; logo[1].width = 1; logo[1].fg = (2u << 24) | 0xFF8800u;
    logo[2].cp = 'X';    logo[2].width = 1; logo[2].fg = (2u << 24) | 0x00FF00u;
    auto runs = terminal::rowRuns(logo.data(), 3, true);
    DOCTEST_CHECK(runs.size() == 2);
    DOCTEST_CHECK(runs[0].colBegin == 0 && runs[0].colEnd == 2);
    DOCTEST_CHECK(colorNear(runs[0].color, 0xFF / 255.0f, 0x88 / 255.0f, 0x00 / 255.0f));
    DOCTEST_CHECK(colorNear(runs[1].color, 0.0f, 1.0f, 0.0f));
    auto segs = terminal::textSegments(logo.data(), 0, 3);
    DOCTEST_CHECK(segs.size() == 1 && segs[0].colBegin == 2 && segs[0].colEnd == 3);

    // 4) 表格行：┌─┬─┐ 全为矢量框线（不进文本段），单元格文字落在正确列前缀
    std::vector<pt::TerminalCell> table(7);
    const uint32_t frameCp[7] = {0x250C, 0x2500, 0x252C, 0x2500, 0x2500, 0x2500, 0x2510};
    for (int c = 0; c < 7; ++c) {
        table[c].cp = frameCp[c];
        table[c].width = 1;
    }
    table[2].cp = 'A'; // 把第 2 列换成单元格文字，验证文本段与框线段互不串列
    auto tableSegs = terminal::textSegments(table.data(), 0, 7);
    DOCTEST_CHECK(tableSegs.size() == 1);
    DOCTEST_CHECK(tableSegs[0].colBegin == 2 && tableSegs[0].colEnd == 3);
    for (int c : {0, 1, 3, 4, 5, 6})
        DOCTEST_CHECK(terminal::isVectorGlyphCp(frameCp[c]));
    terminal::columnPrefix(table.data(), 7, kCellW, prefix);
    DOCTEST_CHECK(prefix[7] == 7.0f * kCellW); // 表格行右缘贴格，无差一像素列漂移
    return true;
})

REGISTER_TEST(terminalItalicSkewMatrix,
              "terminal italic: skewX 合成斜切——顶部右倾、基线不动、不改 y", {
    core::Rect frame{0.0f, 0.0f, 100.0f, 20.0f};
    core::Transform t;
    t.skewX = -0.175f;       // 合成斜体角
    t.origin = {0.5f, 0.9f}; // 贴基线
    const auto m = core::dsl::matrixForTransform(frame, t);
    const auto top = core::transformPoint(m, 10.0f, 2.0f);
    const auto mid = core::transformPoint(m, 10.0f, 10.0f);
    const auto base = core::transformPoint(m, 10.0f, 18.0f);
    DOCTEST_CHECK(top.x > mid.x);            // 顶部右倾
    DOCTEST_CHECK(mid.x > base.x);
    DOCTEST_CHECK(std::fabs(base.x - 10.0f) < 0.5f); // 基线近乎不动
    DOCTEST_CHECK(std::fabs(top.y - 2.0f) < 0.001f); // 斜切不改 y
    // 无 skew 时矩阵恒等（既有布局/动画路径不受影响）
    core::Transform none;
    const auto id = core::dsl::matrixForTransform(frame, none);
    DOCTEST_CHECK(core::dsl::isIdentityMatrix(id));
    return true;
})
