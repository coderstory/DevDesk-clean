// terminal_perf_probe.cpp — 终端页每帧成本探针（bug#598）
//
// 量 TerminalPage::compose（DSL 树全量重建）与整帧 render 在典型屏下的单帧耗时，为
// 「先量后改」提供基线与复测口径。隐藏窗 + 真 GL 上下文 → 文本测量与真 app 同口径
// （headless 单测没有 GL，measureTextWidth 会走估算回落，量不出真实成本）。
//
// 只打印 PERF 行、不断言绝对耗时（跨机 / 负载 / Debug|Release 不可比）；功能回归由其余
// terminal_*_probe 钉。退出码：0 跑完 / 1 环境失败 / 77 无显示环境。
//
// usage: DEVDESK_PERF_PROBE=1 terminal_perf_probe.exe [--size WxH] [--frames N]
//       （不设该环境变量 = 默认直接退出 0，见 main 开头）
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）

#include "module_terminal/module_terminal.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <ratio>
#include <string>
#include <utility>
#include <vector>

// app:: 层实现随 dsl_app_impl.h 自给（glfw_app_main.cpp 只编进主程序）；
// 探针直驱模块 compose 不走 app::compose，空实现仅为满足链接。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const app::DslAppConfig config =
        DslAppConfig{}.title("devdesk_term_perf_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

using platform::TerminalCell;
using platform::TerminalFrame;
using platform::TerminalSize;

// 假会话：poll() 交出预填的可视帧快照（与真后端同语义：按值返回整帧）。
class PerfFakeHandle : public platform::TerminalSessionHandle {
public:
    core::Result<void> write(const uint8_t*, int32_t, bool) override {
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const TerminalSize& size) override {
        frame.rows = size.rows;
        frame.cols = size.cols;
        frame.cells.assign(static_cast<std::size_t>(size.rows) *
                               static_cast<std::size_t>(size.cols),
                           TerminalCell{});
        return core::Result<void>::ok();
    }
    void terminate() override {}
    bool exited(int32_t*) override { return false; }
    TerminalFrame poll() override { return frame; }
    int pendingGeneration() override { return generation; }
    int scrollbackCount() override { return 0; }
    bool scrollbackLine(int, std::string&) override { return false; }
    bool selectionText(int, int, int, int, std::string&) override { return false; }

    TerminalFrame frame;
    int generation = 1;
};

class PerfFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const TerminalSize& size, const std::string&) override {
        auto handle = std::make_unique<PerfFakeHandle>();
        (void)handle->resize(size);
        last = handle.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(handle));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return nullptr; }

    PerfFakeHandle* last = nullptr;
};

// fg 编码同 vterm 核心：kind = fg >> 24（0 默认 / 1 索引 / 2 RGB）
constexpr uint32_t kDefaultFg = 0;
constexpr uint32_t rgb(uint32_t r, uint32_t g, uint32_t b) {
    return (2u << 24) | (r << 16) | (g << 8) | b;
}

void putNarrow(TerminalCell& cell, uint32_t cp, uint32_t fg) {
    cell.cp = cp;
    cell.fg = fg;
    cell.width = 1;
}
void putWide(TerminalCell* cell, uint32_t cp, uint32_t fg) {
    cell[0] = TerminalCell{cp, fg, 0, 0, 2};
    cell[1] = TerminalCell{0, fg, 0, 0, 0};  // 宽字占位格
}
void putBlank(TerminalCell& cell) { cell = TerminalCell{}; }

// ── 场景：每个返回「该屏类型」的填充函数（r/c 为可视行列）──
using Fill = std::function<void(int r, int c, TerminalCell* cells, int cols)>;

// 全空屏（刚清屏 / 提示符下大片空白）
void fillBlank(int, int c, TerminalCell* cells, int) { putBlank(cells[c]); }

// 纯 ASCII、单默认色 run：最常见的命令输出
void fillAscii1Run(int r, int c, TerminalCell* cells, int cols) {
    (void)cols;
    if (c < 100) putNarrow(cells[c], static_cast<uint32_t>('a' + (r * 7 + c) % 26), kDefaultFg);
    else putBlank(cells[c]);
}

// ASCII、每行 6 段换色（ANSI 彩色输出 / TUI 正文）
void fillAscii6Runs(int r, int c, TerminalCell* cells, int cols) {
    (void)cols;
    if (c < 120) {
        static const uint32_t kColors[6] = {rgb(230, 120, 90), rgb(120, 200, 140),
                                            rgb(130, 160, 240), rgb(240, 210, 120),
                                            rgb(220, 140, 220), rgb(120, 220, 220)};
        putNarrow(cells[c], static_cast<uint32_t>('A' + (r * 5 + c) % 26),
                  kColors[(c / 20) % 6]);
    } else {
        putBlank(cells[c]);
    }
}

// 中文为主、每行 3 段（非 ASCII 段每段一次 measureTextWidth 算字距）
void fillCjk(int r, int c, TerminalCell* cells, int cols) {
    (void)cols;
    if (c < 120) {
        static const uint32_t kColors[3] = {kDefaultFg, rgb(150, 200, 250), rgb(240, 200, 130)};
        const uint32_t fg = kColors[(c / 40) % 3];
        const uint32_t cp = 0x4E00u + static_cast<uint32_t>((r * 13 + c * 3) % 800);
        if (c % 2 == 0) putWide(cells + c, cp, fg);  // 奇数列是占位格，由 putWide 写
    } else {
        putBlank(cells[c]);
    }
}

// TUI 整屏：框线边框（逐格矢量自绘）+ 标题 + 正文多色 + 若干中文行（Claude Code 类界面）
void fillTui(int r, int c, TerminalCell* cells, int cols, int rows) {
    const uint32_t border = rgb(120, 130, 150);
    if (r == 0 || r == rows - 1) {
        const uint32_t cp = (c == 0) ? 0x250C : (c == cols - 1) ? (r == 0 ? 0x2510 : 0x2518)
                                                                : 0x2500;
        putNarrow(cells[c], cp, border);
        return;
    }
    if (c == 0 || c == cols - 1) {
        putNarrow(cells[c], 0x2502, border);
        return;
    }
    const int cc = c - 2;  // 正文列（框内缩进 2）
    if (r == 2 && cc < 24) {  // 标题行：状态符 + 文字
        if (cc == 0) putNarrow(cells[c], 0x2733, rgb(240, 200, 120));
        else putNarrow(cells[c], static_cast<uint32_t>('a' + (cc * 3) % 26), kDefaultFg);
        return;
    }
    if (cc < 0 || cc >= 110) {
        putBlank(cells[c]);
        return;
    }
    if (r % 9 == 4) {  // 中文行（偶数列放宽字，奇数列是其占位格，不动）
        const uint32_t cp = 0x4E00u + static_cast<uint32_t>((r * 11 + cc * 5) % 900);
        if (cc % 2 == 0 && cc + 1 < 110) putWide(cells + c, cp, rgb(170, 200, 250));
        return;
    }
    static const uint32_t kColors[4] = {kDefaultFg, rgb(130, 200, 140), rgb(240, 200, 120),
                                        rgb(200, 140, 230)};
    putNarrow(cells[c], static_cast<uint32_t>('!' + (r * 3 + cc) % 90), kColors[(cc / 28) % 4]);
}

// 聊天输出流（Claude Code 类）：中英混排、逐段换色、每 7 行隔一空行；宽字/半角每换类
// 切一段 → 行内段数最多，最贴近「AI 边出字边打字」的报障场景。
void fillChat(int r, int c, TerminalCell* cells, int cols) {
    (void)cols;
    if (r % 7 == 6 || c >= 150) {
        putBlank(cells[c]);
        return;
    }
    static const uint32_t kColors[4] = {kDefaultFg, rgb(150, 200, 250), rgb(240, 200, 130),
                                        rgb(130, 200, 140)};
    // 16 列一簇：前 12 列 6 个汉字、后 4 列 4 个 ASCII；簇号决定颜色
    const int cluster = c / 16;
    const int cc = c % 16;
    const uint32_t fg = kColors[cluster % 4];
    if (cc < 12) {
        const uint32_t cp = 0x4E00u + static_cast<uint32_t>((r * 17 + c * 7) % 1200);
        if (cc % 2 == 0) putWide(cells + c, cp, fg);  // 奇数列是占位格，由 putWide 写
    } else {
        putNarrow(cells[c], static_cast<uint32_t>('a' + (r * 3 + c) % 26), fg);
    }
}

struct Scenario {
    const char* name;
    Fill fill;
};

size_t countNodes(const eui::Ui& ui) {
    size_t n = 0;
    std::function<void(const core::dsl::Element&)> walk = [&](const core::dsl::Element& e) {
        ++n;
        for (const auto& child : e.children) walk(*child);
    };
    for (const core::dsl::Element* root : ui.orderedRoots()) {
        if (root != nullptr) walk(*root);
    }
    return n;
}

}  // namespace

int main(int argc, char* argv[]) {
    // 量具不占全量墙钟：零断言、只打印耗时，被 GLOB 登记进 ctest 后默认直接放行，
    // 显式设 DEVDESK_PERF_PROBE=1 才真跑（先量后改 / 复测对比时手工调用）。
    if (std::getenv("DEVDESK_PERF_PROBE") == nullptr) {
        std::cout << "NOTE terminal_perf_probe: 默认不跑（量具）；设 DEVDESK_PERF_PROBE=1 启用\n";
        return 0;
    }
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;  // 无显示环境已在内部 exit(77)
    auto window = probe::makeWindow("term_perf_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 1;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);
    probe::FrameCapture capture(window);
    if (!capture.ok()) {
        std::cout << "FAIL " << capture.error() << "\n";
        probe::terminateWindowBackend();
        return 1;
    }

    PerfFakeBackend backend;
    terminal::TerminalModule mod(&backend);
    mod.controllerForTest().startSession();
    if (backend.last == nullptr) {
        std::cout << "FAIL 假会话未建立\n";
        probe::terminateWindowBackend();
        return 1;
    }
    PerfFakeHandle* handle = backend.last;

    const float kW = static_cast<float>(args.windowW);
    const float kH = static_cast<float>(args.windowH);
    eui::Ui* uiPtr = nullptr;
    const auto composeFrame = [&] {
        probe::composeModuleFrame(runtime, window, "probe", kW, kH,
                                  [&](eui::Ui& ui, const eui::Screen& screen) {
                                      uiPtr = &ui;
                                      mod.compose(ui, screen);
                                  });
    };
    // 先跑一帧让页面按窗口量化出网格并 resize 假会话（rows/cols 由页面决定）
    for (int i = 0; i < 4; ++i) composeFrame();
    const int rows = handle->frame.rows;
    const int cols = handle->frame.cols;
    std::vector<unsigned char> rgba;
    int fbW = 0;
    int fbH = 0;

    const int measured = std::max(args.frames, 20);
    std::cout << "PERF window=" << args.windowW << "x" << args.windowH << " grid=" << cols << "x"
              << rows << " frames=" << measured << "\n";

    const Scenario scenarios[] = {
        {"blank", fillBlank},
        {"ascii1run", fillAscii1Run},
        {"ascii6runs", fillAscii6Runs},
        {"cjk", fillCjk},
        {"chat", fillChat},
        {"tui", [rows, cols](int r, int c, TerminalCell* cells, int) {
             fillTui(r, c, cells, cols, rows);
         }},
    };
    for (const Scenario& sc : scenarios) {
        TerminalCell* cells = handle->frame.cells.data();
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) sc.fill(r, c, cells + static_cast<std::size_t>(r) * cols, cols);
        }
        ++handle->generation;
        composeFrame();
        ++handle->generation;  // 预热（retained 层稳定门槛 16 帧）：每帧都算「有新输出」
        for (int i = 0; i < 20; ++i) {
            ++handle->generation;
            composeFrame();
            capture.readFrame(runtime, rgba, fbW, fbH, 1);
        }
        double composeSum = 0.0;
        double composeMax = 0.0;
        double renderSum = 0.0;
        double renderMax = 0.0;
        size_t nodes = 0;
        for (int i = 0; i < measured; ++i) {
            ++handle->generation;  // 模拟持续出字：每帧都是新输出帧
            const auto t0 = std::chrono::steady_clock::now();
            composeFrame();
            const auto t1 = std::chrono::steady_clock::now();
            capture.readFrame(runtime, rgba, fbW, fbH, 1);
            const auto t2 = std::chrono::steady_clock::now();
            const double cMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
            const double rMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
            composeSum += cMs;
            composeMax = std::max(composeMax, cMs);
            renderSum += rMs;
            renderMax = std::max(renderMax, rMs);
            nodes = countNodes(*uiPtr);
        }
        char line[256];
        std::snprintf(line, sizeof(line),
                      "PERF scenario=%-10s nodes=%5zu compose avg=%6.2fms max=%6.2fms | "
                      "render+readback avg=%6.2fms max=%6.2fms",
                      sc.name, nodes, composeSum / measured, composeMax, renderSum / measured,
                      renderMax);
        std::cout << line << "\n";
    }

    probe::terminateWindowBackend();
    return 0;
}
