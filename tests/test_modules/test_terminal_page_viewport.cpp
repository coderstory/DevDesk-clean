// 终端页纯函数单测（P0/P1 治理）：视口顶行公式、可视行→历史/屏幕两段映射、
// 搜索命中行增长重基准、按显示列裁文本。均为无 UI 依赖的纯逻辑。
#include "doctest.h"
#include <cstdint>
#include <cstdio>
#include <chrono>
#include <memory>
#include <ratio>
#include <string>
#include <vector>
#include "core/render/image_stream.h"
#include "core/render/text.h"
#include "module_terminal/terminal_context_menu.h"
#include "ui_kit/text_metrics.h"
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

// ---- 2026-12 终端体验批：光标/鼠标/粘贴/边缘滚动纯函数 ----

REGISTER_TEST(terminalPageCursorBlinkPause,
              "terminal page: 输出活跃窗口内光标恒亮（暂停闪烁），窗口外按相位", {
    using namespace terminal;
    // 最近 100ms 有输出 → 相位关也恒亮
    DOCTEST_CHECK(cursorBlinkVisible(false, 1000, 900));
    // 同帧输出（时间戳相等）也算活跃——否则闪烁相位决定当帧光标显隐 = 抖动
    DOCTEST_CHECK(cursorBlinkVisible(false, 1000, 1000));
    DOCTEST_CHECK(cursorBlinkVisible(true, 1000, 900));
    // 输出静默超过暂停窗口 → 跟随相位
    DOCTEST_CHECK_FALSE(cursorBlinkVisible(false, 1000, 100));
    DOCTEST_CHECK(cursorBlinkVisible(true, 1000, 100));
    // 无输出基线（0）→ 跟随相位
    DOCTEST_CHECK_FALSE(cursorBlinkVisible(false, 1000, 0));
    DOCTEST_CHECK(cursorBlinkVisible(true, 1000, 0));
    return true;
})

REGISTER_TEST(terminalPageMouseReportColumn,
              "terminal page: 鼠标上报列归一（宽字尾随格回退 lead/越界钳制/无行数据透传）", {
    using namespace terminal;
    // 杭(2) spacer(0) 州(2) spacer(0) A(1)
    platform::TerminalCell row[5]{};
    row[0].cp = 0x676D; row[0].width = 2;
    row[1].width = 0;
    row[2].cp = 0x5DDE; row[2].width = 2;
    row[3].width = 0;
    row[4].cp = 'A'; row[4].width = 1;
    DOCTEST_CHECK_EQ(mouseReportColumn(row, 5, 0), 0);
    DOCTEST_CHECK_EQ(mouseReportColumn(row, 5, 1), 0);  // 宽字右半
    DOCTEST_CHECK_EQ(mouseReportColumn(row, 5, 2), 2);
    DOCTEST_CHECK_EQ(mouseReportColumn(row, 5, 3), 2);  // 宽字右半
    DOCTEST_CHECK_EQ(mouseReportColumn(row, 5, 4), 4);
    DOCTEST_CHECK_EQ(mouseReportColumn(row, 5, 99), 4); // 越界钳最后一格
    DOCTEST_CHECK_EQ(mouseReportColumn(row, 5, -3), 0);
    DOCTEST_CHECK_EQ(mouseReportColumn(nullptr, 80, 17), 17); // 无行数据透传
    return true;
})

REGISTER_TEST(terminalPageLogicalLine,
              "terminal page: 三击整行用终端列宽（窄窗只选半行 → 回归钉）", {
    using namespace terminal;
    DOCTEST_CHECK_EQ(logicalLineLastColumn(80, 120), 79);
    DOCTEST_CHECK_EQ(logicalLineLastColumn(120, 80), 119);
    DOCTEST_CHECK_EQ(logicalLineLastColumn(0, 80), 79);
    DOCTEST_CHECK_EQ(logicalLineLastColumn(0, 0), 0);
    return true;
})

REGISTER_TEST(terminalPageDragEdgeScroll,
              "terminal page: 拖选越界方向与边缘自动滚动一步（上下钳制）", {
    using namespace terminal;
    DOCTEST_CHECK_EQ(dragEdgeDirection(-1, 24), -1);
    DOCTEST_CHECK_EQ(dragEdgeDirection(0, 24), 0);
    DOCTEST_CHECK_EQ(dragEdgeDirection(23, 24), 0);
    DOCTEST_CHECK_EQ(dragEdgeDirection(24, 24), 1);
    DOCTEST_CHECK_EQ(edgeScrollOffset(5, 10, -1), 6);
    DOCTEST_CHECK_EQ(edgeScrollOffset(10, 10, -1), 10);
    DOCTEST_CHECK_EQ(edgeScrollOffset(5, 10, 1), 4);
    DOCTEST_CHECK_EQ(edgeScrollOffset(0, 10, 1), 0);
    DOCTEST_CHECK_EQ(edgeScrollOffset(5, 10, 0), 5);
    return true;
})

REGISTER_TEST(terminalPagePasteThreshold,
              "terminal page: 多行粘贴确认阈值 ≥3 行（1/2 行直通）", {
    using namespace terminal;
    DOCTEST_CHECK_FALSE(pasteNeedsConfirm(""));
    DOCTEST_CHECK_FALSE(pasteNeedsConfirm("ls -la"));
    DOCTEST_CHECK_FALSE(pasteNeedsConfirm("echo a\necho b"));
    DOCTEST_CHECK(pasteNeedsConfirm("echo a\necho b\necho c"));
    DOCTEST_CHECK(pasteNeedsConfirm("a\r\nb\r\nc\r\n"));
    return true;
})

REGISTER_TEST(terminalPageMaxScrollOffset,
              "terminal page: 回滚上界 = sb+frame.rows-viewRows（不可为负；高窗不越最后一行）", {
    using namespace terminal;
    // 帧 24 行、视口 50 行（内容不足一屏）→ 不可滚（旧 sb 公式会误放行）
    DOCTEST_CHECK_EQ(maxScrollOffsetFor(10, 24, 50), 0);
    DOCTEST_CHECK_EQ(maxScrollOffsetFor(0, 24, 50), 0);
    // 帧 24、视口 10、sb 30 → 正好滚到最后一行
    DOCTEST_CHECK_EQ(maxScrollOffsetFor(30, 24, 10), 44);
    // 帧 80、视口 59、sb 10 → 31（内容溢出的精确上界）
    DOCTEST_CHECK_EQ(maxScrollOffsetFor(10, 80, 59), 31);
    // 视口 0 按 1 处理；负 sb 钳 0
    DOCTEST_CHECK_EQ(maxScrollOffsetFor(-5, 24, 0), 23);
    return true;
})

// ---- P1：TUI 每帧原地重绘时选区内容已被改写 → 清选区 ----
namespace {

class RewriteFakeHandle : public platform::TerminalSessionHandle {
public:
    core::Result<void> write(const uint8_t*, int32_t, bool) override {
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const platform::TerminalSize&) override {
        return core::Result<void>::ok();
    }
    void terminate() override {}
    bool exited(int32_t* code) override {
        *code = 0;
        return false;
    }
    platform::TerminalFrame poll() override { return frame; }
    int pendingGeneration() override { return generation; }
    int scrollbackCount() override { return 0; }
    bool scrollbackLine(int, std::string&) override { return false; }
    bool selectionText(int rowStart, int colStart, int rowEnd, int colEnd,
                       std::string& out) override {
        if (frame.cols <= 0 || frame.rows <= 0 || frame.cells.empty()) return false;
        if (rowStart < 0 || rowEnd < rowStart || rowEnd >= frame.rows) return false;
        std::string text;
        for (int r = rowStart; r <= rowEnd; ++r) {
            const int c0 = (r == rowStart) ? std::max(0, colStart) : 0;
            const int c1 = (r == rowEnd) ? std::min(frame.cols - 1, colEnd)
                                         : frame.cols - 1;
            if (c1 < c0) return false;
            for (int c = c0; c <= c1; ++c)
                text.push_back(static_cast<char>(
                    frame.cells[static_cast<size_t>(r) * frame.cols + c].cp));
            if (r != rowEnd) text.push_back('\n');
        }
        out = std::move(text);
        return true;
    }

    platform::TerminalFrame frame;
    int generation = 1;
};

class RewriteFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        auto h = std::make_unique<RewriteFakeHandle>();
        h->frame.rows = 10;
        h->frame.cols = 40;
        h->frame.cells.resize(static_cast<size_t>(10) * 40);
        for (auto& cell : h->frame.cells) {
            cell.cp = 'a';
            cell.width = 1;
        }
        last = h.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(h));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return ""; }

    RewriteFakeHandle* last = nullptr;
};

} // namespace

REGISTER_TEST(terminalPageSelectionRewriteClears,
              "terminal page: TUI 原地重绘（同文档顶、同尺寸）改写选中行 → 选区清空", {
    RewriteFakeBackend backend;
    terminal::SessionController ctrl;
    ctrl.setBackend(&backend);
    DOCTEST_REQUIRE(ctrl.startSession() == 0);
    terminal::TerminalSettings settings;
    terminal::TerminalPage page;
    eui::Screen screen;
    screen.width = 960.0f;
    screen.height = 640.0f;

    terminal::GridLayout layout{};
    auto compose = [&](eui::Ui& ui, const char* tag) {
        ui.begin(tag);
        layout = page.compose(
            ui, screen, ctrl, [](const uint8_t*, int32_t) {},
            [](const std::string&, bool) {}, [](const std::string&) {}, settings);
        ui.end();
        ui.layout(screen.width, screen.height);
    };

    eui::Ui ui1;
    compose(ui1, "sel_rewrite_0");
    const core::dsl::Element* input = ui1.find("term.input");
    DOCTEST_REQUIRE(input != nullptr);
    DOCTEST_REQUIRE(input->onPress != nullptr);
    DOCTEST_REQUIRE(input->onMove != nullptr);
    DOCTEST_REQUIRE(layout.cellW > 0.0f && layout.cellH > 0.0f && layout.rows > 3);

    const eui::Rect rect{input->frame.x, input->frame.y, input->frame.width,
                         input->frame.height};
    const float padL = static_cast<float>(terminal::kTerminalGridPadLeft);
    eui::PointerEvent ev{};
    ev.space = eui::PointerSpace::Logical;
    ev.scale = 1.0f;
    ev.button = eui::PointerButton::Left;
    ev.x = padL + 0.5f * layout.cellW;
    ev.y = input->frame.y + 2.5f * layout.cellH;
    input->onPress(ev, rect);
    ev.x = padL + 5.5f * layout.cellW;
    ev.buttons = eui::PointerButtons(eui::PointerButton::Left);
    input->onMove(ev, rect);
    DOCTEST_CHECK(page.hasSelection());

    // 第一帧记录选区可见行签名（选区已建立、文档顶与尺寸稳定）
    eui::Ui ui2;
    compose(ui2, "sel_rewrite_1");
    DOCTEST_CHECK(page.hasSelection());

    // TUI 原地重绘：同文档顶/同尺寸，但选中行首字符变了 → 旧行列失效
    backend.last->frame.cells[2 * 40 + 0].cp = 'z';
    backend.last->generation++;
    eui::Ui ui3;
    compose(ui3, "sel_rewrite_2");
    DOCTEST_CHECK_FALSE(page.hasSelection());
    return true;
})

REGISTER_TEST(terminalPageImagePlacementRect,
              "terminal page: 内联图片 placement→屏上矩形（文档行/回滚/四向裁剪/垃圾输入不崩）", {
    using terminal::ImagePlacementRect;
    using terminal::imagePlacementRect;
    using platform::TerminalImagePlacement;

    constexpr float kCellW = 10.0f;
    constexpr float kCellH = 20.0f;

    // 基础：base 0/row 0，列 3 起，columns/rows 定尺寸 → 网格局部 rect
    {
        TerminalImagePlacement p;
        p.column = 3;
        p.columns = 2;
        p.rows = 1;
        const ImagePlacementRect r =
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH);
        DOCTEST_CHECK(r.visible);
        DOCTEST_CHECK_EQ(r.x, 30.0f);
        DOCTEST_CHECK_EQ(r.y, 0.0f);
        DOCTEST_CHECK_EQ(r.w, 20.0f);
        DOCTEST_CHECK_EQ(r.h, 20.0f);
        DOCTEST_CHECK_EQ(r.clipX, 30.0f);
        DOCTEST_CHECK_EQ(r.clipW, 20.0f);
        DOCTEST_CHECK_EQ(r.clipH, 20.0f);
    }

    // 回滚增长：文档行 = base + row；屏上行 = 文档行 − documentTop
    {
        TerminalImagePlacement p;
        p.baseScrollbackTotal = 103;
        p.row = 0;
        p.columns = 1;
        p.rows = 1;
        const ImagePlacementRect r =
            imagePlacementRect(p, 100, 5, 10, kCellW, kCellH);
        DOCTEST_CHECK(r.visible);
        DOCTEST_CHECK_EQ(r.y, 60.0f);  // (103-100)*20
        // 整图已在视口上方（历史行）：不可见，不崩
        const ImagePlacementRect above =
            imagePlacementRect(p, 110, 5, 10, kCellW, kCellH);
        DOCTEST_CHECK_FALSE(above.visible);
    }

    // 上缘裁剪：跨视口顶边只画可见段（整图 y 保留负值，clip 收进网格）
    {
        TerminalImagePlacement p;
        p.row = -1;
        p.rows = 3;
        p.columns = 2;
        const ImagePlacementRect r =
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH);
        DOCTEST_CHECK(r.visible);
        DOCTEST_CHECK_EQ(r.y, -20.0f);
        DOCTEST_CHECK_EQ(r.h, 60.0f);
        DOCTEST_CHECK_EQ(r.clipY, 0.0f);
        DOCTEST_CHECK_EQ(r.clipH, 40.0f);
    }

    // 下缘 + 右缘裁剪：超出网格的部分只留交集
    {
        TerminalImagePlacement p;
        p.row = 4;
        p.rows = 3;
        p.column = 9;
        p.columns = 2;
        const ImagePlacementRect r =
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH);
        DOCTEST_CHECK(r.visible);
        DOCTEST_CHECK_EQ(r.x, 90.0f);
        DOCTEST_CHECK_EQ(r.clipX, 90.0f);
        DOCTEST_CHECK_EQ(r.clipW, 10.0f);  // 网格宽 100，只留 1 列
        DOCTEST_CHECK_EQ(r.clipY, 80.0f);
        DOCTEST_CHECK_EQ(r.clipH, 20.0f);  // 网格高 100，只留 1 行
    }

    // 缺省 columns/rows → 像素宽高兜底；两者皆无/越界 → 不可见
    {
        TerminalImagePlacement p;
        p.pixelWidth = 25;
        p.pixelHeight = 15;
        const ImagePlacementRect r =
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH);
        DOCTEST_CHECK(r.visible);
        DOCTEST_CHECK_EQ(r.w, 25.0f);
        DOCTEST_CHECK_EQ(r.h, 15.0f);
        // Retina/高 DPI：协议像素是物理像素 → 逻辑尺寸除以 backingScale
        const ImagePlacementRect hi =
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH, 2.0f);
        DOCTEST_CHECK_EQ(hi.w, 12.5f);
        DOCTEST_CHECK_EQ(hi.h, 7.5f);
        // columns/rows 定尺寸图不受尺度影响（cell 度量已是逻辑像素）
        p.columns = 2;
        p.rows = 1;
        const ImagePlacementRect cellSized =
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH, 2.0f);
        DOCTEST_CHECK_EQ(cellSized.w, 20.0f);
        DOCTEST_CHECK_EQ(cellSized.h, 20.0f);
        p.columns = 0;
        p.rows = 0;
        // 非法 scale（<=0）按 1 兜底，不除零/不放大
        const ImagePlacementRect bad =
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH, 0.0f);
        DOCTEST_CHECK_EQ(bad.w, 25.0f);
        DOCTEST_CHECK_EQ(bad.h, 15.0f);

        p.pixelWidth = 0;
        p.pixelHeight = 0;
        DOCTEST_CHECK_FALSE(imagePlacementRect(p, 0, 5, 10, kCellW, kCellH).visible);
    }

    // 垃圾/越界：极大列、负尺寸、零度量、越界行 —— 只返回不可见，不产生 NaN/崩溃
    {
        TerminalImagePlacement p;
        p.column = 1 << 30;
        p.columns = 2;
        p.rows = 1;
        DOCTEST_CHECK_FALSE(
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH).visible);
        p.column = 0;
        p.columns = -3;
        p.rows = -1;
        DOCTEST_CHECK_FALSE(
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH).visible);
        p.columns = 1;
        p.rows = 1;
        DOCTEST_CHECK_FALSE(imagePlacementRect(p, 0, 0, 10, kCellW, kCellH).visible);
        DOCTEST_CHECK_FALSE(imagePlacementRect(p, 0, 5, 0, kCellW, kCellH).visible);
        DOCTEST_CHECK_FALSE(imagePlacementRect(p, 0, 5, 10, 0.0f, kCellH).visible);
        p.row = 1 << 30;
        DOCTEST_CHECK_FALSE(
            imagePlacementRect(p, 0, 5, 10, kCellW, kCellH).visible);
    }
    return true;
})

REGISTER_TEST(terminalPageCommandOutputRange,
              "terminal page: 命令输出行区间（endRow 排他、无 outputStartRow 回落 promptRow+1）", {
    using platform::kTerminalCommandNoValue;
    using platform::TerminalCommandRecord;
    using terminal::CommandRowRange;
    using terminal::commandOutputRowRange;

    // 已完成：endRow 是输出结束后的下一行（排他）→ 含端区间 [12, 17]
    TerminalCommandRecord r;
    r.promptRow = 10;
    r.outputStartRow = 12;
    r.endRow = 18;
    r.exitStatus = 0;
    const CommandRowRange done = commandOutputRowRange(r, 98);
    DOCTEST_CHECK(done.valid);
    DOCTEST_CHECK_EQ(done.begin, 12);
    DOCTEST_CHECK_EQ(done.end, 17);

    // 运行中（endRow 哨兵）：fallback 也是排他端 → 末行 = 97
    r.endRow = kTerminalCommandNoValue;
    const CommandRowRange running = commandOutputRowRange(r, 98);
    DOCTEST_CHECK(running.valid);
    DOCTEST_CHECK_EQ(running.end, 97);

    // shell 只发 A/D（无 outputStartRow）：promptRow+1 起（上游同口径）
    TerminalCommandRecord noOutput;
    noOutput.promptRow = 5;
    const CommandRowRange fallback = commandOutputRowRange(noOutput, 98);
    DOCTEST_CHECK(fallback.valid);
    DOCTEST_CHECK_EQ(fallback.begin, 6);
    DOCTEST_CHECK_EQ(fallback.end, 97);

    // 排他端落在起点之前/相等（命令刚开始、屏上无输出行）：空区间无效
    r.outputStartRow = 99;
    r.endRow = kTerminalCommandNoValue;
    DOCTEST_CHECK_FALSE(commandOutputRowRange(r, 98).valid);
    r.outputStartRow = 99;
    r.endRow = 99;
    DOCTEST_CHECK_FALSE(commandOutputRowRange(r, 98).valid);
    return true;
})

REGISTER_TEST(terminalPageJumpCommand,
              "terminal page: 命令跳转（上下方向/边界/无记录/运行中记录可作目标）", {
    using platform::kTerminalCommandNoValue;
    using platform::TerminalCommandRecord;
    using terminal::documentBaseLine;
    using terminal::jumpCommandOffset;

    // 文档基线唯一来源：pushed >= sb 取差，否则 0（与 documentTopLine 同口径）
    DOCTEST_CHECK_EQ(documentBaseLine(120, 20), 100);
    DOCTEST_CHECK_EQ(documentBaseLine(0, 20), 0);

    std::vector<TerminalCommandRecord> records(3);
    records[0].promptRow = 10;
    records[1].promptRow = 30;
    records[2].promptRow = 50;  // 运行中（endRow 哨兵）
    records[2].endRow = kTerminalCommandNoValue;

    // 100 行文档 / 视口 10 行：居中偏移 = total - viewRows/2 - promptRow
    // 中心 40 向上 → 30：100 - 5 - 30 = 65
    DOCTEST_CHECK_EQ(jumpCommandOffset(records, 40, -1, 100, 10, 100), 65);
    // 中心 40 向下 → 50（运行中的命令同样是有效目标）：100 - 5 - 50 = 45
    DOCTEST_CHECK_EQ(jumpCommandOffset(records, 40, +1, 100, 10, 100), 45);
    // 正好落在 30 上：向上取 10，向下取 50（严格大于/小于，不粘原地）
    DOCTEST_CHECK_EQ(jumpCommandOffset(records, 30, -1, 100, 10, 100), 85);
    DOCTEST_CHECK_EQ(jumpCommandOffset(records, 30, +1, 100, 10, 100), 45);
    // 边界：最上一条之上无目标 / 最下一条之下无目标
    DOCTEST_CHECK_EQ(jumpCommandOffset(records, 10, -1, 100, 10, 100), -1);
    DOCTEST_CHECK_EQ(jumpCommandOffset(records, 50, +1, 100, 10, 100), -1);
    // 偏移钳到 [0, maxOffset]
    DOCTEST_CHECK_EQ(jumpCommandOffset(records, 40, +1, 100, 10, 20), 20);
    DOCTEST_CHECK_EQ(jumpCommandOffset(records, 40, -1, 10, 10, 100), 0);
    // 无记录 / 非法视口 → 无目标
    DOCTEST_CHECK_EQ(jumpCommandOffset({}, 40, +1, 100, 10, 100), -1);
    DOCTEST_CHECK_EQ(jumpCommandOffset(records, 40, -1, 100, 0, 100), -1);
    return true;
})

REGISTER_TEST(terminalPageCommandFailMarkY,
              "terminal page: 失败命令滚动条标记几何（文档行→y、越界不画）", {
    using terminal::commandFailMarkY;
    float y = -1.0f;
    // 100 行文档、200px 轨道：行 50 正中间
    DOCTEST_CHECK(commandFailMarkY(50, 100, 200.0f, y));
    DOCTEST_CHECK_EQ(y, 100.0f);
    // 首行贴顶；末行钳到「轨道 − 2px」（2px 线不越出轨道）
    DOCTEST_CHECK(commandFailMarkY(0, 100, 200.0f, y));
    DOCTEST_CHECK_EQ(y, 0.0f);
    DOCTEST_CHECK(commandFailMarkY(99, 100, 200.0f, y));
    DOCTEST_CHECK_EQ(y, 198.0f);
    // 行在文档外 / 空文档 / 零轨道 → 不画
    DOCTEST_CHECK_FALSE(commandFailMarkY(100, 100, 200.0f, y));
    DOCTEST_CHECK_FALSE(commandFailMarkY(-1, 100, 200.0f, y));
    DOCTEST_CHECK_FALSE(commandFailMarkY(0, 0, 200.0f, y));
    DOCTEST_CHECK_FALSE(commandFailMarkY(0, 100, 0.0f, y));
    return true;
})

REGISTER_TEST(terminalPageCommandMenuEntries,
              "terminal page: 右键菜单命令组（有记录才出现 3 项，无记录保持原 9 行）", {
    using terminal::buildTerminalContextMenuEntries;
    using terminal::TerminalCtxAction;
    using terminal::TerminalCtxEntry;

    const auto has = [](const std::vector<TerminalCtxEntry>& entries,
                        TerminalCtxAction action, const std::string& label) {
        for (const auto& e : entries) {
            if (!e.isSeparator && e.action == action && e.label == label) return true;
        }
        return false;
    };

    const auto withCmds = buildTerminalContextMenuEntries(true, "在访达中打开", true);
    DOCTEST_CHECK(has(withCmds, TerminalCtxAction::JumpPrevCommand, "跳上一条命令"));
    DOCTEST_CHECK(has(withCmds, TerminalCtxAction::JumpNextCommand, "跳下一条命令"));
    DOCTEST_CHECK(
        has(withCmds, TerminalCtxAction::CopyLastCommandOutput, "复制上一条命令输出"));
    DOCTEST_CHECK_EQ(static_cast<int>(withCmds.size()), 13);  // 9 + 分隔线 + 3 项

    const auto noCmds = buildTerminalContextMenuEntries(true, "在访达中打开", false);
    DOCTEST_CHECK_EQ(static_cast<int>(noCmds.size()), 9);
    DOCTEST_CHECK_FALSE(
        has(noCmds, TerminalCtxAction::JumpPrevCommand, "跳上一条命令"));
    return true;
})

REGISTER_TEST(terminalPageScrollOnOutput,
              "terminal page: 输出追加回底策略（未上滚强制贴底 / 上滚保位 / 负数钳 0）", {
    using terminal::scrollOffsetOnOutput;
    // bug#642：任何非用户来源把偏移顶离 0（洪峰/滚动条回写/搜索残留）都被拉回底部
    DOCTEST_CHECK_EQ(scrollOffsetOnOutput(19, false), 0);
    DOCTEST_CHECK_EQ(scrollOffsetOnOutput(0, false), 0);
    // 用户主动上滚（回看中）→ 不抢位置，新输出只亮角标
    DOCTEST_CHECK_EQ(scrollOffsetOnOutput(19, true), 19);
    DOCTEST_CHECK_EQ(scrollOffsetOnOutput(0, true), 0);
    // 越界偏移同样收敛（距底行数不存在负数）
    DOCTEST_CHECK_EQ(scrollOffsetOnOutput(-3, true), 0);
    DOCTEST_CHECK_EQ(scrollOffsetOnOutput(-3, false), 0);
    return true;
})

// ---- bug#642：长输出洪峰后视口回底（贴底承诺端到端，不是只测纯函数）----
namespace {

class FollowFakeHandle : public platform::TerminalSessionHandle {
public:
    core::Result<void> write(const uint8_t*, int32_t, bool) override {
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const platform::TerminalSize&) override {
        return core::Result<void>::ok();
    }
    void terminate() override {}
    bool exited(int32_t*) override { return false; }
    platform::TerminalFrame poll() override { return frame; }
    int pendingGeneration() override { return generation; }
    int scrollbackCount() override { return scrollbackN; }
    std::uint64_t scrollbackTotalPushed() const override { return totalPushed; }
    bool scrollbackLine(int index, std::string& out) override {
        if (index < 0 || index >= scrollbackN) return false;
        out.assign(lines[static_cast<size_t>(index)]);
        return true;
    }
    bool scrollbackCells(int index, std::vector<platform::TerminalCell>& out) override {
        return false;  // 本用例只断言行文本，走 .sb 纯文本路径
    }
    bool selectionText(int, int, int, int, std::string&) override { return false; }

    platform::TerminalFrame frame;
    int generation = 1;
    int scrollbackN = 0;
    std::uint64_t totalPushed = 0;
    std::vector<std::string> lines;  // 洪峰内容（line-1..line-N）
};

class FollowFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        auto h = std::make_unique<FollowFakeHandle>();
        h->frame.rows = 24;
        h->frame.cols = 80;
        h->frame.cells.assign(static_cast<size_t>(24) * 80,
                              platform::TerminalCell{'x', 0, 0, 0, 1});
        last = h.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(h));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return ""; }

    FollowFakeHandle* last = nullptr;
};

void emitFlood(terminal::SessionController& ctrl, FollowFakeHandle* h, int n) {
    h->lines.clear();
    for (int i = 1; i <= n; ++i) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "line-%d", i);
        h->lines.emplace_back(buf);
    }
    h->scrollbackN = n;
    h->totalPushed = static_cast<std::uint64_t>(n);
    ++h->generation;
    (void)ctrl;
}

} // namespace

REGISTER_TEST(terminal_output_follow_bottom,
              "terminal output: 长输出洪峰后视口回底（未上滚贴底 / 上滚保位不抢）", {
    FollowFakeBackend backend;
    terminal::SessionController ctrl;
    ctrl.setBackend(&backend);
    DOCTEST_REQUIRE(ctrl.startSession() == 0);
    FollowFakeHandle* h = backend.last;
    terminal::TerminalSettings settings;
    terminal::TerminalPage page;
    eui::Screen screen;
    screen.width = 960.0f;
    screen.height = 640.0f;

    terminal::GridLayout layout{};
    auto compose = [&](eui::Ui& ui, const char* tag) {
        ui.begin(tag);
        layout = page.compose(
            ui, screen, ctrl, [](const uint8_t*, int32_t) {},
            [](const std::string&, bool) {}, [](const std::string&) {}, settings);
        ui.end();
        ui.layout(screen.width, screen.height);
    };

    // 首帧基线（空回滚）
    eui::Ui ui0;
    compose(ui0, "follow_0");
    DOCTEST_REQUIRE(ctrl.active() != nullptr);
    DOCTEST_REQUIRE(layout.rows > 0);
    const int viewRows = layout.rows;

    // 120 行洪峰（屏 24 行）：视口必须停在贴底，最新行在视口内
    emitFlood(ctrl, h, 120);
    eui::Ui ui1;
    compose(ui1, "follow_flood");
    terminal::Session* s = ctrl.active();
    DOCTEST_CHECK_EQ(s->scrollOffset, 0);
    const core::dsl::Element* row0 = ui1.find("term.grid.row.0.sb");
    DOCTEST_REQUIRE(row0 != nullptr);
    // 视口底 = 最后一行（贴底判据）。fake 屏恒 24 行（内容 'x'）：视口高于 24 行时
    // 只有底部 histRows 行是 .sb 回滚行，屏内行没有 .sb 后缀。
    const int histRows = viewRows - 24;
    DOCTEST_REQUIRE(histRows > 0);
    const core::dsl::Element* lastRow =
        ui1.find("term.grid.row." + std::to_string(histRows - 1) + ".sb");
    DOCTEST_REQUIRE(lastRow != nullptr);
    DOCTEST_CHECK_EQ(lastRow->text, std::string("line-120"));
    DOCTEST_CHECK_EQ(row0->text, h->lines[static_cast<size_t>(120 - histRows)]);

    // 洪峰途中被非用户来源顶离底（旧缺陷形态：滚动条回写/搜索残留）→ 新输出拉回
    s->scrollOffset = 19;
    emitFlood(ctrl, h, 121);
    eui::Ui ui2;
    compose(ui2, "follow_pull");
    DOCTEST_CHECK_EQ(s->scrollOffset, 0);

    // 用户主动上滚：新输出不抢位置（只亮角标），视口留在原处
    eui::Ui ui3;
    compose(ui3, "follow_base2");
    // 意图必须走真实滚轮路由（直接写 scrollOffset 属「非用户来源」，会被贴底承诺拉回）
    const core::dsl::Element* gridInput = ui3.find("term.input");
    DOCTEST_REQUIRE(gridInput != nullptr);
    DOCTEST_REQUIRE(gridInput->onScroll != nullptr);
    core::ScrollEvent wheel{};
    wheel.y = 2.0;  // 上滚 2 档 = 6 行（kWheelLinesPerNotch=3）
    gridInput->onScroll(wheel);
    DOCTEST_REQUIRE(s->scrollOffset > 0);
    const int upOffset = s->scrollOffset;
    emitFlood(ctrl, h, 122);
    eui::Ui ui4;
    compose(ui4, "follow_user");
    DOCTEST_CHECK(s->scrollOffset > 0);          // 没被拉回底（用户上滚意图保位）
    DOCTEST_CHECK_EQ(s->scrollOffset, upOffset + 1);  // 回看锚定：洪峰恰 +1 行，视口随内容上移
    DOCTEST_CHECK(ui4.find("term.newoutput.bg") != nullptr);
    return true;
})

// ---- bug#644②：空查询时残留选区带淡化（与搜索命中带明显区分）----
REGISTER_TEST(terminal_search_empty_query_dim,
              "terminal search: 开搜索条且空查询时选区带淡化（非空查询恢复全强）", {
    FollowFakeBackend backend;
    terminal::SessionController ctrl;
    ctrl.setBackend(&backend);
    DOCTEST_REQUIRE(ctrl.startSession() == 0);
    FollowFakeHandle* h = backend.last;
    h->lines.assign(4, "plain history");
    h->scrollbackN = 4;
    h->totalPushed = 4;
    ++h->generation;
    terminal::TerminalSettings settings;
    terminal::TerminalPage page;
    eui::Screen screen;
    screen.width = 960.0f;
    screen.height = 640.0f;

    terminal::GridLayout layout{};
    auto compose = [&](eui::Ui& ui, const char* tag) {
        ui.begin(tag);
        layout = page.compose(
            ui, screen, ctrl, [](const uint8_t*, int32_t) {},
            [](const std::string&, bool) {}, [](const std::string&) {}, settings);
        ui.end();
        ui.layout(screen.width, screen.height);
    };
    const auto inputOf = [](eui::Ui& ui) { return ui.find("term.input"); };
    const auto rectOf = [](const core::dsl::Element* e) {
        return eui::Rect{e->frame.x, e->frame.y, e->frame.width, e->frame.height};
    };

    eui::Ui ui0;
    compose(ui0, "dim_base");
    const core::dsl::Element* input = inputOf(ui0);
    DOCTEST_REQUIRE(input != nullptr);
    DOCTEST_REQUIRE(input->onPress != nullptr);
    DOCTEST_REQUIRE(input->onMove != nullptr);
    DOCTEST_REQUIRE(layout.cellW > 0.0f && layout.cellH > 0.0f && layout.rows > 2);
    const float padL = static_cast<float>(terminal::kTerminalGridPadLeft);
    const eui::Rect rect = rectOf(input);
    eui::PointerEvent ev{};
    ev.space = eui::PointerSpace::Logical;
    ev.scale = 1.0f;
    ev.button = eui::PointerButton::Left;
    ev.x = padL + 0.5f * layout.cellW;
    ev.y = rect.y + 0.5f * layout.cellH;
    input->onPress(ev, rect);
    ev.x = padL + 5.5f * layout.cellW;
    ev.buttons = eui::PointerButtons(eui::PointerButton::Left);
    input->onMove(ev, rect);
    DOCTEST_CHECK(page.hasSelection());

    eui::Ui ui1;
    compose(ui1, "dim_sel");
    const core::dsl::Element* plain = ui1.find("term.sel.0");
    DOCTEST_REQUIRE(plain != nullptr);
    const float plainAlpha = plain->color.a;

    // 开搜索条、查询为空 → 选区带淡化
    page.openSearchBar();
    eui::Ui ui2;
    compose(ui2, "dim_open_empty");
    const core::dsl::Element* dimmed = ui2.find("term.sel.0");
    DOCTEST_REQUIRE(dimmed != nullptr);
    DOCTEST_CHECK(dimmed->color.a < plainAlpha - 0.05f);
    // 空查询不产生任何搜索命中带
    DOCTEST_CHECK(ui2.find("term.search.hit") == nullptr);
    return true;
})

// ---- bug#19 加载慢诊断仪器：终端页 compose 帧耗时（首帧/稳态）按场景打印 ----
namespace {

class PerfFakeHandle : public platform::TerminalSessionHandle {
public:
    platform::TerminalFrame frame;
    int generation = 1;
    int sb = 0;
    std::uint64_t pushed = 0;
    core::Result<void> write(const std::uint8_t*, int32_t, bool) override {
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const platform::TerminalSize&) override {
        return core::Result<void>::ok();
    }
    void terminate() override {}
    bool exited(int32_t*) override { return false; }
    platform::TerminalFrame poll() override { return frame; }
    bool readSnapshot(platform::TerminalReadSnapshot& out) override {
        out.frame = frame;
        out.scrollbackCount = sb;
        out.totalPushed = pushed;
        return true;
    }
    int pendingGeneration() override { return generation; }
    int scrollbackCount() override { return sb; }
    bool scrollbackLine(int index, std::string& out) override {
        if (index < 0 || index >= sb) return false;
        out.assign(static_cast<size_t>(frame.cols), 'h');
        return true;
    }
    bool scrollbackCells(int index, std::vector<platform::TerminalCell>& out) override {
        if (index < 0 || index >= sb) return false;
        out.assign(static_cast<size_t>(frame.cols), platform::TerminalCell{});
        for (auto& c : out) {
            c.cp = 'h';
            c.width = 1;
        }
        return true;
    }
    bool selectionText(int, int, int, int, std::string&) override { return false; }
};

class PerfFakeBackend : public platform::TerminalBackend {
public:
    int rows = 24;
    int cols = 80;
    PerfFakeHandle* last = nullptr;
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        auto h = std::make_unique<PerfFakeHandle>();
        h->frame.rows = rows;
        h->frame.cols = cols;
        h->frame.cells.assign(static_cast<size_t>(rows * cols), platform::TerminalCell{});
        last = h.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(h));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return ""; }
};

void perfFillAscii(PerfFakeHandle& h) {
    for (int r = 0; r < h.frame.rows; ++r) {
        for (int c = 0; c < h.frame.cols; ++c) {
            auto& cell = h.frame.cells[static_cast<size_t>(r) * h.frame.cols + c];
            cell.cp = 'x';
            cell.width = 1;
        }
    }
}

void perfFillCjk(PerfFakeHandle& h) {
    for (int r = 0; r < h.frame.rows; ++r) {
        for (int c = 0; c < h.frame.cols; ++c) {
            auto& cell = h.frame.cells[static_cast<size_t>(r) * h.frame.cols + c];
            if (c % 2 == 0 && c + 1 < h.frame.cols) {
                cell.cp = 0x6C49;  // 汉
                cell.width = 2;
            } else if (c % 2 == 1) {
                cell.cp = 0;
                cell.width = 0;
            } else {
                cell.cp = 'x';
                cell.width = 1;
            }
        }
    }
}

void perfFillColors(PerfFakeHandle& h) {
    perfFillAscii(h);
    for (int r = 0; r < h.frame.rows; ++r) {
        for (int c = 0; c < h.frame.cols; ++c) {
            auto& cell = h.frame.cells[static_cast<size_t>(r) * h.frame.cols + c];
            const uint32_t seg = static_cast<uint32_t>(c / 10) % 8;
            if (seg > 0) cell.fg = (2u << 24) | (0x102030u + seg * 0x010101u);
            if (seg % 2 == 0) cell.bg = (1u << 24) | (1u + seg);
        }
    }
}

struct PerfResult {
    double firstMs = 0.0;
    double avgMs = 0.0;
    std::size_t elements = 0;
};

PerfResult perfRun(terminal::TerminalPage& page, terminal::SessionController& ctrl,
                   terminal::TerminalSettings& settings, eui::Ui& ui,
                   const eui::Screen& screen, const char* tag, int frames) {
    terminal::GridLayout layout{};
    const auto frame = [&]() {
        ui.begin(tag);
        layout = page.compose(
            ui, screen, ctrl, [](const uint8_t*, int32_t) {}, [](const std::string&, bool) {},
            [](const std::string&) {}, settings);
        ui.end();
        ui.layout(screen.width, screen.height);
    };
    const auto t0 = std::chrono::steady_clock::now();
    frame();
    const double first = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i) frame();
    const double avg = std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - t1)
                           .count() /
                       static_cast<double>(frames);
    (void)layout;
    return PerfResult{first, avg, ui.elementCount()};
}

}  // namespace

REGISTER_TEST(terminalPerfProbeLoading,
              "bug19: 终端页 compose 加载耗时诊断（空态/网格/多会话/回滚/目录弹层/设置面板）", {
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    constexpr int kFrames = 20;

    auto report = [](const char* name, const PerfResult& r) {
        std::printf("[bug19-perf] %-14s first=%.2fms avg=%.2fms elements=%zu\n", name, r.firstMs,
                    r.avgMs, r.elements);
    };
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto ms = [](auto a, auto b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    // 微基准：字体度量冷/热、单串测宽冷/热、ui_kit 缓存容量
    {
        const auto t0 = now();
        const terminal::TerminalCellMetrics cold = terminal::terminalCellMetrics(13.0f, "monospace");
        const double coldMs = ms(t0, now());
        const auto t1 = now();
        for (int i = 0; i < 100; ++i)
            (void)terminal::terminalCellMetrics(13.0f, "monospace");
        const double hotMs = ms(t1, now()) / 100.0;
        std::printf("[bug19-micro] cellMetrics cold=%.2fms hot=%.3fms valid=%d\n", coldMs,
                    hotMs, cold.valid ? 1 : 0);

        const std::string longPath =
            "C:\\Users\\someone-very-long-name\\projects\\nested-dir-11\\deep";
        const auto t2 = now();
        (void)ui_kit::cachedTextWidth(longPath, 13.0f, 400);
        const double cwCold = ms(t2, now());
        const auto t3 = now();
        for (int i = 0; i < 100; ++i)
            (void)ui_kit::cachedTextWidth(longPath, 13.0f, 400);
        const double cwHot = ms(t3, now()) / 100.0;
        const auto t4 = now();
        (void)core::TextPrimitive::measureTextWidth("汉汉汉汉汉汉汉汉汉汉汉汉汉汉汉汉汉汉汉汉", "", 13.0f, 400);
        const double shapeCjk = ms(t4, now());
        std::printf("[bug19-micro] cachedTextWidth cold=%.3fms hot=%.4fms shapeCjk=%.3fms\n",
                    cwCold, cwHot, shapeCjk);
        // 容量：填 130 unique 触发 ui_kit kTextWidthCacheCapacity=128 整体清空
        const auto t5 = now();
        for (int i = 0; i < 130; ++i)
            (void)ui_kit::cachedTextWidth("cap-" + std::to_string(i), 13.0f, 400);
        const double fill130 = ms(t5, now());
        const auto t6 = now();
        (void)ui_kit::cachedTextWidth("cap-0", 13.0f, 400);
        const double afterEvict = ms(t6, now());
        std::printf("[bug19-micro] fill130=%.2fms recalcAfterClear=%.3fms\n", fill130,
                    afterEvict);
    }

    // 1. 空态页（无会话）
    {
        PerfFakeBackend backend;
        terminal::SessionController ctrl;
        ctrl.setBackend(&backend);
        terminal::TerminalPage page;
        terminal::TerminalSettings settings;
        eui::Ui ui;
        report("empty", perfRun(page, ctrl, settings, ui, screen, "perf_empty", kFrames));
    }
    // 2. 单会话 ASCII 24x80
    {
        PerfFakeBackend backend;
        terminal::SessionController ctrl;
        ctrl.setBackend(&backend);
        terminal::TerminalPage page;
        terminal::TerminalSettings settings;
        eui::Ui ui;
        DOCTEST_REQUIRE(ctrl.startSession() == 0);
        perfFillAscii(*backend.last);
        report("ascii1", perfRun(page, ctrl, settings, ui, screen, "perf_ascii", kFrames));
    }
    // 3. 单会话 8 色段/行
    {
        PerfFakeBackend backend;
        terminal::SessionController ctrl;
        ctrl.setBackend(&backend);
        terminal::TerminalPage page;
        terminal::TerminalSettings settings;
        eui::Ui ui;
        DOCTEST_REQUIRE(ctrl.startSession() == 0);
        perfFillColors(*backend.last);
        report("colors1", perfRun(page, ctrl, settings, ui, screen, "perf_colors", kFrames));
    }
    // 4. 单会话 CJK 宽字（全屏 shaping）
    {
        PerfFakeBackend backend;
        terminal::SessionController ctrl;
        ctrl.setBackend(&backend);
        terminal::TerminalPage page;
        terminal::TerminalSettings settings;
        eui::Ui ui;
        DOCTEST_REQUIRE(ctrl.startSession() == 0);
        perfFillCjk(*backend.last);
        report("cjk1", perfRun(page, ctrl, settings, ui, screen, "perf_cjk", kFrames));
    }
    // 5. 8 个会话（tab 栏 + 网格）
    {
        PerfFakeBackend backend;
        terminal::SessionController ctrl;
        ctrl.setBackend(&backend);
        terminal::TerminalPage page;
        terminal::TerminalSettings settings;
        eui::Ui ui;
        for (int i = 0; i < 8; ++i) {
            DOCTEST_REQUIRE(ctrl.startSession() == i);
            perfFillAscii(*backend.last);
        }
        report("tabs8", perfRun(page, ctrl, settings, ui, screen, "perf_tabs", kFrames));
    }
    // 6. 回滚 1000 行切 40 行回看（历史行 scrollbackCells 绘制）
    {
        PerfFakeBackend backend;
        terminal::SessionController ctrl;
        ctrl.setBackend(&backend);
        terminal::TerminalPage page;
        terminal::TerminalSettings settings;
        eui::Ui ui;
        DOCTEST_REQUIRE(ctrl.startSession() == 0);
        perfFillAscii(*backend.last);
        backend.last->sb = 1000;
        backend.last->pushed = 1000;
        // 回看 40 行：贴底 compose 后写 offset
        ctrl.pollAll();
        ctrl.at(0)->scrollOffset = 40;
        report("scroll1", perfRun(page, ctrl, settings, ui, screen, "perf_scroll", kFrames));
    }
    // 7. 目录弹层打开（12 条常用目录）
    {
        PerfFakeBackend backend;
        terminal::SessionController ctrl;
        ctrl.setBackend(&backend);
        terminal::TerminalPage page;
        terminal::TerminalSettings settings;
        for (int i = 0; i < 12; ++i)
            settings.startupDirs.push_back(
                "C:\\Users\\someone-very-long-name\\projects\\nested-dir-" +
                std::to_string(i) + "\\deep");
        eui::Ui ui;
        DOCTEST_REQUIRE(ctrl.startSession() == 0);
        perfFillAscii(*backend.last);
        // 先渲染一帧以拿到分体下拉按钮并点开弹层
        ui.begin("perf_dirs_open");
        page.compose(ui, screen, ctrl, [](const uint8_t*, int32_t) {},
                     [](const std::string&, bool) {}, [](const std::string&) {}, settings);
        ui.end();
        ui.layout(screen.width, screen.height);
        const core::dsl::Element* drop = ui.find("term.act.new.right");
        DOCTEST_REQUIRE(drop != nullptr);
        DOCTEST_REQUIRE(drop->onClick != nullptr);
        drop->onClick();
        DOCTEST_CHECK(page.dirMenuOpen());
        report("dirMenu", perfRun(page, ctrl, settings, ui, screen, "perf_dirs", kFrames));
    }
    // 8. 设置面板打开
    {
        PerfFakeBackend backend;
        terminal::SessionController ctrl;
        ctrl.setBackend(&backend);
        terminal::TerminalPage page;
        terminal::TerminalSettings settings;
        eui::Ui ui;
        DOCTEST_REQUIRE(ctrl.startSession() == 0);
        perfFillAscii(*backend.last);
        page.openSettings();
        report("settings", perfRun(page, ctrl, settings, ui, screen, "perf_settings", kFrames));
    }
    // 9. 网格单独 compose 微基准（隔离页面其余部分）：彩色多 run vs ASCII，含 layout
    {
        auto gridBench = [&](const char* name, bool colors) {
            PerfFakeHandle h;
            h.frame.rows = 24;
            h.frame.cols = 80;
            h.frame.cells.assign(24 * 80, platform::TerminalCell{});
            if (colors)
                perfFillColors(h);
            else
                perfFillAscii(h);
            const terminal::TerminalCellMetrics metrics =
                terminal::terminalCellMetrics(13.0f, "monospace");
            terminal::TerminalGridWidget grid;
            eui::Ui ui;
            terminal::GridLayout layout{};
            auto one = [&]() {
                ui.begin("perf_grid");
                grid.compose(
                    ui, h.frame, 0, 0, 1200.0f, 800.0f, true, core::Color{},
                    core::Color{}, core::Color{}, metrics,
                    [](int, std::string&) { return false; },
                    [](int, std::vector<platform::TerminalCell>&) { return false; }, layout);
                ui.end();
                ui.layout(1200.0f, 800.0f);
            };
            one();
            const auto t0 = now();
            for (int i = 0; i < kFrames; ++i) one();
            const double avg = ms(t0, now()) / kFrames;
            std::printf("[bug19-grid] %-10s avg=%.2fms elements=%zu\n", name, avg,
                        ui.elementCount());
        };
        gridBench("ascii", false);
        gridBench("colors", true);
    }
    return true;
})

REGISTER_TEST(terminalPageImageFormats,
              "terminal page: 内联图片格式魔数（PNG/JPEG/GIF）与 raw RGB/RGBA→RGBA8 帧", {
    using terminal::imageExtensionForMagic;
    using terminal::rawImageToFrame;

    // 文件格式魔数：GIF 走 EUI 既有动图解码（isGifPath/loadGifFrames）
    DOCTEST_CHECK_EQ(imageExtensionForMagic({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}),
                     std::string(".png"));
    DOCTEST_CHECK_EQ(imageExtensionForMagic({0xFF, 0xD8, 0xFF, 0xE0}), std::string(".jpg"));
    DOCTEST_CHECK_EQ(imageExtensionForMagic({'G', 'I', 'F', '8', '9', 'a', 1}),
                     std::string(".gif"));
    DOCTEST_CHECK_EQ(imageExtensionForMagic({'G', 'I', 'F', '8', '7', 'a'}),
                     std::string(".gif"));
    DOCTEST_CHECK(imageExtensionForMagic({1, 2, 3, 4}) == nullptr);  // raw 无魔数

    // raw RGB 2x1：(1,2,3)(4,5,6) → RGBA8 展开，alpha 补 255
    core::render::ImageFrame frame;
    DOCTEST_REQUIRE(rawImageToFrame({1, 2, 3, 4, 5, 6}, 2, 1, frame));
    DOCTEST_CHECK_EQ(frame.width, 2u);
    DOCTEST_CHECK_EQ(frame.height, 1u);
    DOCTEST_CHECK_EQ(frame.stride, 8u);
    DOCTEST_CHECK(frame.format == core::render::ImagePixelFormat::RGBA8);
    DOCTEST_REQUIRE(frame.pixels != nullptr);
    DOCTEST_CHECK_EQ(frame.pixels->size(), 8u);
    DOCTEST_CHECK_EQ((*frame.pixels)[0], 1);
    DOCTEST_CHECK_EQ((*frame.pixels)[1], 2);
    DOCTEST_CHECK_EQ((*frame.pixels)[2], 3);
    DOCTEST_CHECK_EQ((*frame.pixels)[3], 255);
    DOCTEST_CHECK_EQ((*frame.pixels)[4], 4);
    DOCTEST_CHECK_EQ((*frame.pixels)[5], 5);
    DOCTEST_CHECK_EQ((*frame.pixels)[6], 6);
    DOCTEST_CHECK_EQ((*frame.pixels)[7], 255);

    // raw RGBA 1x2 直通（含 alpha）
    DOCTEST_REQUIRE(rawImageToFrame({10, 20, 30, 40, 50, 60, 70, 80}, 1, 2, frame));
    DOCTEST_CHECK_EQ(frame.width, 1u);
    DOCTEST_CHECK_EQ(frame.height, 2u);
    DOCTEST_CHECK_EQ(frame.stride, 4u);
    DOCTEST_REQUIRE(frame.pixels != nullptr);
    DOCTEST_CHECK_EQ(frame.pixels->size(), 8u);
    DOCTEST_CHECK_EQ((*frame.pixels)[3], 40);
    DOCTEST_CHECK_EQ((*frame.pixels)[4], 50);
    DOCTEST_CHECK_EQ((*frame.pixels)[7], 80);

    // 长度对不上（既非 w*h*3 也非 w*h*4）/ 尺寸非法 → false
    DOCTEST_CHECK_FALSE(rawImageToFrame({1, 2, 3, 4}, 2, 2, frame));
    DOCTEST_CHECK_FALSE(rawImageToFrame({1, 2, 3}, 0, 1, frame));
    DOCTEST_CHECK_FALSE(rawImageToFrame({1, 2, 3}, -1, 1, frame));
    DOCTEST_CHECK_FALSE(rawImageToFrame({}, 1, 1, frame));
    return true;
})
