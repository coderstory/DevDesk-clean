// terminal_grid_geometry_probe.cpp — 终端网格元素级几何断言（不截图、不比像素）
//
// 离屏 compose TerminalPage + 合成 TerminalFrame，逐元素读 frame/color 钉住渲染
// 开发组补的能力：块元素/框线矢量化、宽字贴格、显式底色。每条断言都写明防什么
// 回归——改动把几何算歪（漏乘 cellW、半块高度错、框线臂不接、宽字 spacer 算宽、
// 默认底误画）时必红。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）

#include "module_terminal/terminal_page.h"
#include "module_terminal/terminal_session_controller.h"
#include "module_terminal/terminal_settings.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

// app:: 层实现随 dsl_app_impl.h 自给（glfw_app_main.cpp 只编进主程序）；
// 探针直绘页面不走 app::compose，空实现仅为满足链接。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const app::DslAppConfig config =
        DslAppConfig{}.title("devdesk_term_grid_geometry_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what) {
    std::cout << (ok ? "PASS " : "FAIL ") << what << "\n";
    if (!ok) g_failures++;
}

bool nearEq(float a, float b, float tol = 0.6f) { return std::fabs(a - b) <= tol; }

// 显式 RGB（kind 2），避开主题色表：几何探针同时钉颜色才有确定性。
constexpr uint32_t rgb(uint32_t v) { return (2u << 24) | (v & 0xFFFFFFu); }
constexpr uint32_t kFgA = rgb(0x112233);
constexpr uint32_t kFgB = rgb(0x445566);
constexpr uint32_t kBg = rgb(0x334422);

// 6 行合成网格：
//   r0 全块 █ @2
//   r1 半块 ▀ @1 / ▄ @2（同一行内两半互补）
//   r2 框线 ┌ ─ ┐ @3,4,5
//   r3 宽字 杭(lead+spacer) / 州(lead+spacer) / A
//   r4 全默认底（不应生成 .bg.*）
//   r5 显式底色 3 格 @3..5（.bg.3）
class GridFakeHandle : public platform::TerminalSessionHandle {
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
    int pendingGeneration() override { return 1; }
    int scrollbackCount() override { return 0; }
    bool scrollbackLine(int, std::string&) override { return false; }
    bool scrollbackCells(int, std::vector<platform::TerminalCell>&) override { return false; }
    bool selectionText(int, int, int, int, std::string&) override { return false; }

    platform::TerminalFrame frame;
};

class GridFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        auto handle = std::make_unique<GridFakeHandle>();
        constexpr int kRows = 6;
        constexpr int kCols = 40;
        handle->frame.rows = kRows;
        handle->frame.cols = kCols;
        handle->frame.cursorRow = 0;
        handle->frame.cursorCol = 0;
        handle->frame.cells.assign(static_cast<size_t>(kRows) * kCols,
                                   platform::TerminalCell{' ', kFgA, 0, 0, 1});
        const auto set = [&](int r, int c, uint32_t cp, uint8_t width, uint32_t fg = kFgA,
                             uint32_t bg = 0) {
            handle->frame.cells[static_cast<size_t>(r) * kCols + c] =
                platform::TerminalCell{cp, fg, bg, 0, width};
        };
        set(0, 2, 0x2588, 1);              // █
        set(1, 1, 0x2580, 1);              // ▀
        set(1, 2, 0x2584, 1);              // ▄
        set(2, 3, 0x250C, 1);              // ┌
        set(2, 4, 0x2500, 1);              // ─
        set(2, 5, 0x2510, 1);              // ┐
        set(3, 0, 0x676D, 2);              // 杭 lead
        set(3, 1, 0, 0);                   // 杭 spacer（零宽）
        set(3, 2, 0x5DDE, 2, kFgB);        // 州 lead（异色断 run）
        set(3, 3, 0, 0, kFgB);             // 州 spacer
        set(3, 4, 'A', 1, kFgA);
        set(5, 3, ' ', 1, kFgA, kBg);      // 显式底 3 格
        set(5, 4, ' ', 1, kFgA, kBg);
        set(5, 5, ' ', 1, kFgA, kBg);
        last = handle.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(handle));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return nullptr; }

    GridFakeHandle* last = nullptr;
};

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("term_grid_geometry_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);

    terminal::TerminalPage page;
    terminal::SessionController controller;
    GridFakeBackend backend;
    controller.setBackend(&backend);
    controller.startSession();
    terminal::TerminalSettings settings;

    const float kW = static_cast<float>(args.windowW);
    const float kH = static_cast<float>(args.windowH);
    eui::Ui* uiPtr = nullptr;
    terminal::GridLayout layout{};
    probe::composeModuleFrame(runtime, window, "probe", kW, kH,
                              [&](eui::Ui& ui, const eui::Screen& screen) {
                                  uiPtr = &ui;
                                  layout = page.compose(
                                      ui, screen, controller, [](const uint8_t*, int32_t) {},
                                      [](const std::string&, bool) {},
                                      [](const std::string&) {}, settings);
                              });

    const float cellW = layout.cellW;
    const float cellH = layout.cellH;
    const bool setupOk = controller.active() != nullptr && uiPtr != nullptr &&
                         cellW > 0.0f && cellH > 0.0f && layout.rows > 6;
    check(setupOk, "S0 会话在位且网格度量可用（cellW=" + std::to_string(cellW) +
                       " cellH=" + std::to_string(cellH) +
                       " viewRows=" + std::to_string(layout.rows) + "）");
    if (!setupOk) {
        runtime.shutdown();
        probe::terminateWindowBackend();
        return 1;
    }

    const auto elem = [&](const std::string& id) { return uiPtr->find(id); };
    const auto rowAt = [&](int v) { return elem("term.grid.row." + std::to_string(v)); };

    // ── 1. 全块 █：单 fill 矩形精确覆盖 cellW×cellH，x = col×cellW ──
    // 防回归：块元素退化成字体字形（宽度吃 advance）或漏乘 cellW，整块错位/留缝。
    {
        const auto* row = rowAt(0);
        const auto* blk = elem("term.grid.row.0.bx.2.f.0");
        check(row != nullptr && blk != nullptr,
              "G1.1 全块 █ 生成矢量填充元素 *.bx.2.f.0");
        if (row != nullptr && blk != nullptr) {
            const float rowX = row->frame.x;
            const float rowY = row->frame.y;
            check(nearEq(blk->frame.x, rowX + 2.0f * cellW),
                  "G1.2 █ 左缘 x = 2×cellW（实测=" + std::to_string(blk->frame.x) +
                      " 期望=" + std::to_string(rowX + 2.0f * cellW) + "）");
            check(nearEq(blk->frame.width, cellW) && nearEq(blk->frame.height, cellH),
                  "G1.3 █ 尺寸 = cellW×cellH（实测=" + std::to_string(blk->frame.width) +
                      "×" + std::to_string(blk->frame.height) + "）");
            check(nearEq(blk->frame.y, rowY), "G1.4 █ 贴行顶");
            check(elem("term.grid.row.0.bx.2.f.1") == nullptr,
                  "G1.5 █ 只有一块填充（无多余 fill 元素）");
            check(nearEq(blk->color.r, 0x11 / 255.0f, 0.002f) &&
                      nearEq(blk->color.g, 0x22 / 255.0f, 0.002f) &&
                      nearEq(blk->color.b, 0x33 / 255.0f, 0.002f),
                  "G1.6 █ 填充色 = 显式前景 RGB");
        }
    }

    // ── 2. 半块 ▀/▄：各 cellH/2，上下拼合无重叠/无缝 ──
    // 防回归：半块高度写成整格 / 上半与下半互补关系丢掉（▄ 的 y 偏移算错），
    // TUI 进度条与背景块出现半行错位或重影。
    {
        const auto* row = rowAt(1);
        const auto* upper = elem("term.grid.row.1.bx.1.f.0");   // ▀
        const auto* lower = elem("term.grid.row.1.bx.2.f.0");   // ▄
        check(row != nullptr && upper != nullptr && lower != nullptr,
              "G2.1 半块 ▀/▄ 生成矢量填充元素");
        if (row != nullptr && upper != nullptr && lower != nullptr) {
            const float rowX = row->frame.x;
            const float rowY = row->frame.y;
            check(nearEq(upper->frame.x, rowX + 1.0f * cellW) &&
                      nearEq(upper->frame.width, cellW),
                  "G2.2 ▀ 覆盖第 1 列整宽");
            check(nearEq(upper->frame.y, rowY) && nearEq(upper->frame.height, cellH * 0.5f),
                  "G2.3 ▀ 高 = cellH/2 且贴行顶（实测=" +
                      std::to_string(upper->frame.height) + "）");
            check(nearEq(lower->frame.x, rowX + 2.0f * cellW) &&
                      nearEq(lower->frame.width, cellW),
                  "G2.4 ▄ 覆盖第 2 列整宽");
            check(nearEq(lower->frame.y, rowY + cellH * 0.5f) &&
                      nearEq(lower->frame.height, cellH * 0.5f),
                  "G2.5 ▄ 高 = cellH/2 且贴半格线（实测 y=" +
                      std::to_string(lower->frame.y - rowY) + "）");
            check(nearEq(upper->frame.y + upper->frame.height, lower->frame.y) &&
                      nearEq(upper->frame.height + lower->frame.height, cellH),
                  "G2.6 两半拼合无缝无重叠（上底 == 下半顶，高和 == cellH）");
        }
    }

    // ── 3. 框线 ┌ ─ ┐：相邻 cell 的臂端点相接 ──
    // 防回归：臂条带按字形 advance 而出（不贴 cell 边界）→ 边框每格留 hairline
    // 断点；横臂右端与下一格左缘不重合时肉眼可见虚线。
    {
        const auto* row = rowAt(2);
        const auto* cornerL = elem("term.grid.row.2.bx.3.s.1");  // ┌ 横臂
        const auto* horizontal = elem("term.grid.row.2.bx.4.s.0");  // ─ 横线
        const auto* cornerR = elem("term.grid.row.2.bx.5.s.1");  // ┐ 横臂
        check(row != nullptr && cornerL != nullptr && horizontal != nullptr &&
                  cornerR != nullptr,
              "G3.1 框线 ┌ ─ ┐ 横臂元素齐全（*.s.*）");
        if (row != nullptr && cornerL != nullptr && horizontal != nullptr &&
            cornerR != nullptr) {
            const float rowX = row->frame.x;
            const float rowY = row->frame.y;
            check(nearEq(horizontal->frame.x, rowX + 4.0f * cellW) &&
                      nearEq(horizontal->frame.width, cellW),
                  "G3.2 ─ 横线精确占满第 4 列（x/宽 = 1×cellW）");
            check(nearEq(cornerL->frame.x + cornerL->frame.width, horizontal->frame.x),
                  "G3.3 ┌ 横臂右端 == ─ 左缘（接缝无洞）实测=" +
                      std::to_string(cornerL->frame.x + cornerL->frame.width) + " vs " +
                      std::to_string(horizontal->frame.x));
            check(nearEq(horizontal->frame.x + horizontal->frame.width, cornerR->frame.x),
                  "G3.4 ─ 右端 == ┐ 横臂左缘（接缝无洞）实测=" +
                      std::to_string(horizontal->frame.x + horizontal->frame.width) +
                      " vs " + std::to_string(cornerR->frame.x));
            check(nearEq(horizontal->frame.height, 1.0f, 0.2f) &&
                      nearEq(horizontal->frame.y + horizontal->frame.height * 0.5f,
                           rowY + cellH * 0.5f),
                  "G3.5 单线横臂厚 1px 且垂直居中");
        }
    }

    // ── 4. 宽字 lead+spacer：run 宽 = 2×cellW，下一 run x = 前缀宽，无溢出 ──
    // 防回归：spacer（width=0）被当一列算宽 → 中文后整行右漂一列；或 run 宽只取
    // 字形 advance → 与网格列宽错位。
    {
        const auto* row = rowAt(3);
        const auto* runLead = elem("term.grid.row.3.run.0");   // 杭（含 spacer）
        const auto* runNext = elem("term.grid.row.3.run.2");   // 州（含 spacer）
        const auto* runHalf = elem("term.grid.row.3.run.4");   // A
        check(row != nullptr && runLead != nullptr && runNext != nullptr &&
                  runHalf != nullptr,
              "G4.1 宽字行 run 元素齐全（run.0/2/4）");
        if (row != nullptr && runLead != nullptr && runNext != nullptr &&
            runHalf != nullptr) {
            const float rowX = row->frame.x;
            check(nearEq(runLead->frame.x, rowX) && nearEq(runLead->frame.width, 2.0f * cellW),
                  "G4.2 宽字 run 宽 = 2×cellW（lead+spacer 合并，实测=" +
                      std::to_string(runLead->frame.width) + "）");
            check(nearEq(runNext->frame.x, runLead->frame.x + 2.0f * cellW),
                  "G4.3 下一宽字 x = 上一 run 右缘（= x + 2×cellW）实测=" +
                      std::to_string(runNext->frame.x) + " vs " +
                      std::to_string(runLead->frame.x + 2.0f * cellW));
            check(nearEq(runNext->frame.width, 2.0f * cellW) &&
                      nearEq(runNext->frame.x + runNext->frame.width, runHalf->frame.x),
                  "G4.4 宽字 run 无溢出到下一列（右缘 == 半角 run 左缘）");
            check(nearEq(runLead->textColor.r, 0x11 / 255.0f, 0.002f) &&
                      nearEq(runLead->textColor.g, 0x22 / 255.0f, 0.002f) &&
                      nearEq(runNext->textColor.r, 0x44 / 255.0f, 0.002f),
                  "G4.5 两个宽字 run 颜色按 cell 切分（异色不并段）");
        }
    }

    // ── 5. 默认底不建 bg 元素；显式底与 cellSpanOf 一致 ──
    // 防回归：默认底（透明）误画整行矩形 → 主题底色被遮死；显式底宽度漏算宽字
    // spacer 或右缘越界。
    {
        const auto* rowDefault = rowAt(4);
        const auto* rowStyled = rowAt(5);
        check(rowDefault != nullptr && rowStyled != nullptr, "G5.1 底行容器在位");
        if (rowDefault != nullptr && rowStyled != nullptr) {
            check(elem("term.grid.row.4.bg.0") == nullptr &&
                      elem("term.grid.row.4.bg.1") == nullptr,
                  "G5.2 默认底不生成任何 .bg.* 元素");
            const auto* bg = elem("term.grid.row.5.bg.3");
            check(bg != nullptr, "G5.3 显式底色生成 .bg.3");
            if (bg != nullptr) {
                check(nearEq(bg->frame.x, rowStyled->frame.x + 3.0f * cellW) &&
                          nearEq(bg->frame.width, 3.0f * cellW) &&
                          nearEq(bg->frame.height, cellH),
                      "G5.4 底色 x/宽/高与 cellSpanOf 一致（3 格 = 3×cellW）实测 x=" +
                          std::to_string(bg->frame.x) + " w=" +
                          std::to_string(bg->frame.width));
                check(nearEq(bg->color.r, 0x33 / 255.0f, 0.002f) &&
                          nearEq(bg->color.g, 0x44 / 255.0f, 0.002f) &&
                          nearEq(bg->color.b, 0x22 / 255.0f, 0.002f),
                      "G5.5 底色 = 显式背景 RGB");
                check(elem("term.grid.row.5.bg.6") == nullptr &&
                          elem("term.grid.row.5.bg.0") == nullptr,
                      "G5.6 底色 run 边界正确（只从 col3 起，不到 col6）");
            }
        }
    }

    runtime.shutdown();
    probe::terminateWindowBackend();
    if (g_failures > 0) {
        std::cout << "FAILURES=" << g_failures << "\n";
        return 1;
    }
    std::cout << "ALL PASS\n";
    return 0;
}
