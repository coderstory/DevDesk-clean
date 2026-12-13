// terminal_tui_probe.cpp — 2026-12 终端体验批：TUI 鼠标坐标 / 光标形态 / 新输出角标。
//
// 离屏 compose 真 TerminalPage + Fake 后端（鼠标上报开、alt-screen）。三段断言：
//   A TUI 鼠标：点击/拖拽走应用上报、不产生本地选区；坐标经页面原点（侧栏 200/标题 40）
//     折算后正确，且落在宽字尾随格时回退 lead 列（CJK 前置列偏移）。
//   B 光标形态：块（宽=cellW，块下字符反色重绘）/ 竖线（窄条）/ 下划线（底边横条）；
//     输出活跃窗口内恒亮（暂停闪烁）。
//   C 新输出角标：回看中帧内容变化 → term.newoutput 出现，点击回底且角标消失。
//   D Cmd+K 清屏：向 PTY 发 Ctrl+L（0x0c）并回底。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）

#include "core/router.h"
#include "module_terminal/terminal_page.h"
#include "module_terminal/terminal_session_controller.h"
#include "module_terminal/terminal_settings.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const app::DslAppConfig config =
        DslAppConfig{}.title("devdesk_term_tui_probe");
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

bool approx(float a, float b, float tol) { return std::fabs(a - b) <= tol; }

struct MouseEvent {
    int row = 0;
    int col = 0;
    int button = 0;
    bool pressed = false;
};

// 24x80 假 TUI：第 0 行前置「杭州」宽字（4 列），光标在 'A'（第 4 列）。
class TuiFakeHandle : public platform::TerminalSessionHandle {
public:
    core::Result<void> write(const uint8_t* bytes, int32_t n, bool) override {
        written.insert(written.end(), bytes, bytes + n);
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const platform::TerminalSize&) override {
        return core::Result<void>::ok();
    }
    void terminate() override {}
    bool exited(int32_t*) override { return false; }
    platform::TerminalFrame poll() override { return frame; }
    int pendingGeneration() override { return generation; }
    int scrollbackCount() override { return static_cast<int>(scrollback.size()); }
    bool scrollbackLine(int index, std::string& out) override {
        if (index < 0 || index >= static_cast<int>(scrollback.size())) return false;
        out = scrollback[static_cast<size_t>(index)];
        return true;
    }
    std::uint64_t scrollbackTotalPushed() const override { return totalPushed; }
    bool selectionText(int rowStart, int colStart, int rowEnd, int colEnd,
                       std::string& out) override {
        if (frame.cols <= 0 || frame.rows <= 0 || frame.cells.empty()) return false;
        if (rowStart < 0 || rowEnd < rowStart || rowEnd >= frame.rows) return false;
        std::string text;
        for (int r = rowStart; r <= rowEnd; ++r) {
            const int c0 = (r == rowStart) ? std::max(0, colStart) : 0;
            const int c1 = (r == rowEnd) ? std::min(frame.cols - 1, colEnd) : frame.cols - 1;
            for (int c = c0; c <= c1; ++c) {
                const uint32_t cp = frame.cells[static_cast<size_t>(r) * frame.cols + c].cp;
                if (cp > 0 && cp < 0x80) text.push_back(static_cast<char>(cp));
            }
            if (r != rowEnd) text.push_back('\n');
        }
        out = std::move(text);
        return !out.empty();
    }
    bool mouseReporting() const override { return reporting; }
    bool altscreen() const override { return true; }
    void mouseMove(int row, int col, bool buttonDown) override {
        lastMove = MouseEvent{row, col, -1, buttonDown};
        moveCount++;
    }
    void mouseButton(int row, int col, int button, bool pressed) override {
        events.push_back(MouseEvent{row, col, button, pressed});
    }

    platform::TerminalFrame frame;
    std::vector<std::string> scrollback;
    std::uint64_t totalPushed = 0;
    int generation = 1;
    bool reporting = true;
    std::vector<uint8_t> written;
    std::vector<MouseEvent> events;
    MouseEvent lastMove{};
    int moveCount = 0;
};

class TuiFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        auto handle = std::make_unique<TuiFakeHandle>();
        handle->frame.rows = 24;
        handle->frame.cols = 80;
        handle->frame.cursorRow = 0;
        handle->frame.cursorCol = 4;
        handle->frame.cells.assign(static_cast<size_t>(24 * 80), platform::TerminalCell{});
        // 前置 CJK：杭(2)+spacer(0)+州(2)+spacer(0)+A(1)
        handle->frame.cells[0] = platform::TerminalCell{0x676D, 0, 0, 0, 2};
        handle->frame.cells[1] = platform::TerminalCell{0, 0, 0, 0, 0};
        handle->frame.cells[2] = platform::TerminalCell{0x5DDE, 0, 0, 0, 2};
        handle->frame.cells[3] = platform::TerminalCell{0, 0, 0, 0, 0};
        handle->frame.cells[4] = platform::TerminalCell{'A', 0, 0, 0, 1};
        for (int r = 0; r < 24; ++r) {
            for (int c = 0; c < 80; ++c) {
                auto& cell = handle->frame.cells[static_cast<size_t>(r) * 80 + c];
                if (cell.width == 0 && cell.cp == 0 && c != 1 && c != 3) cell.width = 1;
            }
        }
        handle->scrollback.assign(10, std::string(80, ' '));
        handle->totalPushed = 10;
        ptr = handle.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(handle));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return nullptr; }
    TuiFakeHandle* ptr = nullptr;
};

const core::dsl::Element* find(const eui::Ui* ui, const std::string& id) {
    return ui != nullptr ? ui->find(id) : nullptr;
}

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("term_tui_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 1;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);

    // 页面原点（侧栏 200 / 标题 40）：指针换算必须扣掉，坐标才落在正确 cell。
    core::Router router;
    router.setPageOriginX(200.0f);
    router.setPageOriginY(40.0f);
    ::core::registerAppRouter(&router);

    terminal::TerminalPage page;
    terminal::SessionController controller;
    TuiFakeBackend backend;
    controller.setBackend(&backend);
    controller.startSession();
    TuiFakeHandle* fake = backend.ptr;
    terminal::TerminalSettings settings;

    const float kW = static_cast<float>(args.windowW);
    const float kH = static_cast<float>(args.windowH);
    eui::Ui* uiPtr = nullptr;
    terminal::GridLayout layout{};
    int copyCount = 0;
    const auto composeFrame = [&] {
        probe::composeModuleFrame(runtime, window, "probe", kW, kH,
                                  [&](eui::Ui& ui, const eui::Screen& screen) {
                                      uiPtr = &ui;
                                      layout = page.compose(
                                          ui, screen, controller,
                                          [](const uint8_t*, int32_t) {},
                                          [](const std::string&, bool) {},
                                          [&](const std::string&) { ++copyCount; },
                                          settings);
                                  });
    };
    // 改帧行数（模拟 resize/reflow；cells 重铺，内容不关心）
    const auto resizeFrame = [&](int rows) {
        fake->frame.rows = rows;
        fake->frame.cells.assign(static_cast<size_t>(rows) * fake->frame.cols,
                                 platform::TerminalCell{});
        ++fake->generation;
    };
    // 制造一帧新输出：改一个 cell + generation++（页面签名检测据此知道有新输出）
    const auto touchOutput = [&] {
        auto& cell = fake->frame.cells.back();
        cell.cp = cell.cp == 'z' ? 'y' : 'z';
        ++fake->generation;
    };

    composeFrame();
    check(fake != nullptr && layout.rows > 0 && layout.cols > 0,
          "S0 假 TUI 就位（rows=" + std::to_string(layout.rows) + " cols=" +
              std::to_string(layout.cols) + "）");
    const core::dsl::Element* inputLayer = find(uiPtr, "term.input");
    const float gridTop = inputLayer != nullptr ? inputLayer->frame.y : 44.0f;
    check(inputLayer != nullptr && layout.cellW > 0.0f && layout.cellH > 0.0f,
          "S1 网格交互层/度量可用");

    // ── A. TUI 鼠标：坐标（含 CJK 列偏移 + 页面原点），不产生本地选区 ──
    if (fake != nullptr && layout.cellW > 0.0f && layout.cellH > 0.0f) {
        const double padL = terminal::kTerminalGridPadLeft;
        const auto clickCell = [&](int row, int col) {
            const double x = 200.0 + padL + layout.cellW * (col + 0.5);
            const double y = 40.0 + gridTop + layout.cellH * (row + 0.5);
            probe::click(window, runtime, x, y);
        };
        fake->events.clear();
        clickCell(0, 4);  // CJK 前置 4 列后的 'A' 列
        composeFrame();
        bool pressOk = false, releaseOk = false;
        for (const MouseEvent& ev : fake->events) {
            if (ev.button == 0 && ev.pressed && ev.row == 0 && ev.col == 4) pressOk = true;
            if (ev.button == 0 && !ev.pressed && ev.row == 0 && ev.col == 4) releaseOk = true;
        }
        check(pressOk && releaseOk,
              "A1 SGR 点击坐标 = 第 0 行第 4 列（页面原点 200/40 已扣、CJK 4 列偏移正确）");
        check(find(uiPtr, "term.sel.0") == nullptr && copyCount == 0,
              "A2 鼠标上报命中不产生本地选区/复制");

        fake->events.clear();
        clickCell(0, 1);  // 「杭」的右半（spacer 格）→ 正常化回 lead 0
        composeFrame();
        pressOk = false;
        for (const MouseEvent& ev : fake->events) {
            if (ev.button == 0 && ev.pressed && ev.row == 0 && ev.col == 0) pressOk = true;
        }
        check(pressOk, "A3 宽字右半点击回退 lead 列（期望 col=0）");

        // 拖拽（鼠标上报开）：不产生选区，移动事件走应用
        fake->events.clear();
        const int movesBefore = fake->moveCount;
        probe::drag(window, runtime, 200.0 + padL + layout.cellW * 0.5,
                    40.0 + gridTop + layout.cellH * 0.5,
                    200.0 + padL + layout.cellW * 6.5,
                    40.0 + gridTop + layout.cellH * 0.5, 6);
        composeFrame();
        check(find(uiPtr, "term.sel.0") == nullptr && copyCount == 0,
              "A4 鼠标上报下拖拽不选词");
        check(fake->moveCount > movesBefore,
              "A5 拖拽移动事件已上报应用（moveCount " + std::to_string(movesBefore) +
                  "→" + std::to_string(fake->moveCount) + "）");
    }

    // ── B. 光标形态 + 块下字符反色 ──
    if (fake != nullptr) {
        settings.cursorStyle = terminal::TerminalCursorStyle::Block;
        touchOutput();
        composeFrame();
        const core::dsl::Element* cur = find(uiPtr, "term.cursor");
        const core::dsl::Element* glyph = find(uiPtr, "term.cursor.glyph");
        check(cur != nullptr && layout.cellW > 0.0f &&
                  approx(cur->frame.width, layout.cellW, 1.0f),
              "B1 块光标宽 = cellW（实际=" +
                  std::to_string(cur != nullptr ? cur->frame.width : -1.0f) + "）");
        check(glyph != nullptr && glyph->text == "A",
              "B2 块光标下字符反色重绘（term.cursor.glyph = 'A'）");

        settings.cursorStyle = terminal::TerminalCursorStyle::Bar;
        touchOutput();
        composeFrame();
        cur = find(uiPtr, "term.cursor");
        check(cur != nullptr && cur->frame.width < layout.cellW * 0.5f &&
                  approx(cur->frame.height, layout.cellH, 1.0f),
              "B3 竖线光标窄条全高（w=" +
                  std::to_string(cur != nullptr ? cur->frame.width : -1.0f) + "）");

        settings.cursorStyle = terminal::TerminalCursorStyle::Underline;
        touchOutput();
        composeFrame();
        cur = find(uiPtr, "term.cursor");
        check(cur != nullptr && cur->frame.height < layout.cellH * 0.5f &&
                  approx(cur->frame.width, layout.cellW, 1.0f),
              "B4 下划线光标底边横条（h=" +
                  std::to_string(cur != nullptr ? cur->frame.height : -1.0f) + "）");
    }

    // ── B5. 回滚上界精确公式：帧 24 行、视口 59 行 → 不可滚（旧 sb 公式会误放行）──
    if (terminal::Session* s = controller.active()) {
        s->scrollOffset = 5;
        composeFrame();
        check(s->scrollOffset == 0,
              "B5 高窗/内容不足一屏时 offset 被精确上界钳 0（sb=10 不得放行 5；实际=" +
                  std::to_string(s->scrollOffset) + "）");
        check(controller.activeScrollbackCountCached() == 10,
              "B5b 缓存回滚计数与 bundle 同源（cached=" +
                  std::to_string(controller.activeScrollbackCountCached()) + "）");
    }

    // ── C. 回看中新输出角标 → 点击回底（放大帧到 80 行造出可回滚区）──
    if (terminal::Session* s = controller.active()) {
        settings.cursorStyle = terminal::TerminalCursorStyle::Block;
        resizeFrame(80);
        composeFrame();
        // bug#642：回看意图位（userScrolledUp_）的唯一直接来源是滚轮，直写
        // scrollOffset 不置位 → 新输出被贴底承诺拉回底、角标永不出现。本段必须
        // 经真滚轮通道注入才代表「用户回看」。TUI 鼠标上报开着时滚轮走应用上报，
        // 故先关上报；hitTestScrollable 需要指针在网格上。
        fake->reporting = false;
        core::queuePointerMotion(window, kW * 0.5f, kH * 0.5f, core::PointerButtons{},
                                 core::KeyModifiers{});
        probe::queueScroll(window, runtime, 0.0, 5.0);  // 5 档 × 3 行 = 15 行回看
        composeFrame();  // 基线签名（maxOffset=10+80-59=31，15 合法）
        check(s->scrollOffset == 15,
              "C0 滚轮上滚后 offset=15 合法（内容 90 行 > 视口；实际=" +
                  std::to_string(s->scrollOffset) + "）");
        touchOutput();
        composeFrame();  // 回看中新输出
        const core::dsl::Element* badge = find(uiPtr, "term.newoutput.bg");
        check(badge != nullptr && s->scrollOffset > 0,
              "C1 回看中新输出 → 「↓ 新输出」角标出现");
        if (badge != nullptr) {
            probe::click(window, runtime, badge->frame.x + badge->frame.width * 0.5,
                         badge->frame.y + badge->frame.height * 0.5);
            composeFrame();
            check(controller.active() != nullptr &&
                      controller.active()->scrollOffset == 0 &&
                      find(uiPtr, "term.newoutput.bg") == nullptr,
                  "C2 点击角标回底且角标消失");
        }

        // C3. reflow：帧行数变化不挪 offset / 不平移选区。回看意图位经 C0 段已置真，
        // 这里直写偏移只造「选区已建在目标偏移」的前置态。
        s->scrollOffset = 5;  // 先在目标偏移建选区：避免「设偏移」本身触发文档锚定平移
        composeFrame();
        probe::drag(window, runtime, 200.0 + terminal::kTerminalGridPadLeft + 0.5,
                    40.0 + gridTop + layout.cellH * 1.5,
                    200.0 + terminal::kTerminalGridPadLeft + layout.cellW * 5.5,
                    40.0 + gridTop + layout.cellH * 1.5, 5);
        composeFrame();
        const core::dsl::Element* selBefore = find(uiPtr, "term.sel.1");
        // 元素指针跨 compose 失效：先快照 y 再 resize
        const float selBeforeY = selBefore != nullptr ? selBefore->frame.y : -1.0f;
        resizeFrame(90);
        composeFrame();
        const core::dsl::Element* selAfter = find(uiPtr, "term.sel.1");
        check(selBefore != nullptr && selAfter != nullptr,
              "C3 reflow 前后选区仍在第 1 行（不清空）");
        check(s->scrollOffset == 5, "C4 reflow 不按 pushed 挪 offset（期望 5；实际=" +
                                        std::to_string(s->scrollOffset) + "）");
        if (selBeforeY >= 0.0f && selAfter != nullptr) {
            check(approx(selBeforeY, selAfter->frame.y, 0.5f),
                  "C5 reflow 不平移选区行（y " + std::to_string(selBeforeY) + " → " +
                      std::to_string(selAfter->frame.y) + "）");
        }
        composeFrame();  // 尺寸稳定帧：基线已重建，不得补跳
        check(s->scrollOffset == 5 && find(uiPtr, "term.sel.1") != nullptr,
              "C6 尺寸稳定后不补跳（offset/选区保持）");
    }

    // ── D. Cmd+K 清屏（发 Ctrl+L）──
    if (fake != nullptr && controller.active() != nullptr) {
        fake->written.clear();
        controller.active()->scrollOffset = 3;
#if defined(__APPLE__)
        const int mods = GLFW_MOD_SUPER;
#else
        const int mods = GLFW_MOD_CONTROL | GLFW_MOD_SHIFT;
#endif
        probe::queueKey(window, runtime, GLFW_KEY_K, core::KeyAction::Press, mods);
        composeFrame();
        probe::queueKey(window, runtime, GLFW_KEY_K, core::KeyAction::Release, mods);
        composeFrame();
        const bool sentCtrlL =
            std::find(fake->written.begin(), fake->written.end(), 0x0c) !=
            fake->written.end();
        check(sentCtrlL && controller.active()->scrollOffset == 0,
              "D1 Cmd+K 向 PTY 发 Ctrl+L 并回底");
    }

    ::core::registerAppRouter(nullptr);
    probe::terminateWindowBackend();
    if (g_failures > 0) {
        std::cout << "FAILURES: " << g_failures << "\n";
        return 1;
    }
    std::cout << "ALL PASS\n";
    return 0;
}
