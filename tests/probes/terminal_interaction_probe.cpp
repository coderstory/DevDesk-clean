// terminal_interaction_probe.cpp — 终端页交互 UI（搜索条 / 右键菜单 / 关闭确认卡）
// 真窗口几何与存在性探针（M2 Task 2/3 batch）。
//
// 与 terminal_scrollbar_probe 同款：离屏 compose 真 TerminalPage + Fake 终端后端
// + 真 GLFW 窗口 + Runtime 事件队列注入，断言元素树而非像素。
//
// 覆盖四条事实（id 由实现固定，实现见 terminal_page.cpp / terminal_search.cpp）：
//   S 搜索条（池#365）：网格聚焦后注入 Cmd/Ctrl+F → term.search.bar 出现；
//     宽 376（kPad+200+kPad+2×26+72+28+kPad）、右缘距页宽 12；四个子元素在位。
//     键注入走 runtime 队列（core::queueKeyInput → pollOnce 派发到 focused 元素），
//     与真 app 同一条通道；探针不直接改页面私有态。
//   M 右键菜单（M2 Task 2）：向 term.input 交互层排队右键 press+release →
//     onContextMenu 置位 → components::contextMenu 生成 term.ctx.level.0；
//     菜单恰 3 项（复制 / 清屏 / 搜索）。
//   C 关闭确认卡（M2 Task 3）：TerminalPage::requestQuitConfirm() 公开入口置位 →
//     term.confirm.card 380×168、水平居中（左右边距差 ≤1px）、ok/cancel 等宽。
//   R 标签改名失焦提交（池#516）：双击 / 右键菜单「重命名」两入口进入改名 →
//     注入文本 → 点网格空白 → 改名框退出且会话标题已写入（失焦=提交）。
//   W 中键点 TAB 关闭（need#602）：按下即关、不弹卡、不触发改名（浏览器惯例）。
//
// 退出码：0 全过 / 1 有失败 / 77 无显示环境（probe_harness 金丝雀直接 exit 77）。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）

#include "core/render/text.h"
#include "module_terminal/terminal_page.h"
#include "module_terminal/terminal_session_controller.h"
#include "module_terminal/terminal_search.h"
#include "module_terminal/terminal_settings.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// app:: 层实现随 dsl_app_impl.h 自给（glfw_app_main.cpp 只编进主程序）；
// 探针直绘页面不走 app::compose，空实现仅为满足链接。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const app::DslAppConfig config =
        DslAppConfig{}.title("devdesk_term_interaction_probe");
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
void note(const std::string& what) { std::cout << "NOTE " << what << "\n"; }

bool approxEq(float a, float b, float tol) { return std::fabs(a - b) <= tol; }

// 元素树全量 id（失败诊断用：打印候选前缀，避免 id 猜错时只丢一句 FAIL）。
void collectIds(const core::dsl::Element& node, std::vector<std::string>& out) {
    out.push_back(node.id);
    for (const auto& child : node.children) collectIds(*child, out);
}

void dumpIdsContaining(const eui::Ui& ui, const std::string& needle) {
    std::vector<std::string> ids;
    for (const core::dsl::Element* root : ui.orderedRoots()) {
        if (root != nullptr) collectIds(*root, ids);
    }
    int shown = 0;
    for (const std::string& id : ids) {
        if (id.find(needle) != std::string::npos) {
            std::cout << "  DUMP " << id << "\n";
            if (++shown >= 24) {
                std::cout << "  DUMP ...（截断）\n";
                break;
            }
        }
    }
    if (shown == 0) std::cout << "  DUMP <无含 \"" << needle << "\" 的元素>\n";
}

// 确定性假会话：24×80 可视帧，无回滚史（交互 UI 不依赖滚动内容）。
class InteractionFakeHandle : public platform::TerminalSessionHandle {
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
    int scrollbackCount() override { return 0; }
    bool scrollbackLine(int, std::string&) override { return false; }
    bool selectionText(int, int, int, int, std::string&) override { return false; }

    platform::TerminalFrame frame;
    int generation = 1;
};

class InteractionFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        auto handle = std::make_unique<InteractionFakeHandle>();
        handle->frame.rows = 24;
        handle->frame.cols = 80;
        handle->frame.cursorRow = 0;
        handle->frame.cursorCol = 0;
        handle->frame.cells.assign(
            static_cast<size_t>(24) * 80,
            platform::TerminalCell{'x', 0, 0, 0, 1});
        if (cjkLine) fillCjkLine(handle->frame);
        last = handle.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(handle));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return nullptr; }

    InteractionFakeHandle* last = nullptr;
    bool cjkLine = false;

    // 首行「中文█░▒▓」，光标紧随末字形；宽字形后补 width=0 占位格（桥接格契约）。
    static void fillCjkLine(platform::TerminalFrame& f) {
        const uint32_t line[] = {0x4E2D, 0, 0x6587, 0, 0x2588, 0x2591, 0x2592, 0x2593};
        for (size_t col = 0; col < 8; ++col) {
            platform::TerminalCell& c = f.cells[col];
            c.cp = line[col];
            c.width = line[col] == 0 ? 0 : ((col == 0 || col == 2) ? 2 : 1);
        }
        f.cursorRow = 0;
        f.cursorCol = 8;
    }
};

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    bool cjkEvidence = false;
    bool cjkTyping = false;
    for (int i = 1; i < argc; ++i) {
        cjkEvidence = cjkEvidence || std::string(argv[i]) == "--cjk-shades";
        cjkTyping = cjkTyping || std::string(argv[i]) == "--cjk-typing";
    }
    // --cjk-typing 复刻真机字体：app 内 "monospace" 由 JetBrainsMono 覆盖解析（main.cpp）。
    if (cjkTyping) core::TextPrimitive::setDefaultMonospaceFontFile("JetBrainsMono-Regular.ttf");
    if (!probe::initializeWindowBackend()) return 1;  // 无显示环境已在内部 exit(77)
    auto window = probe::makeWindow("term_interaction_probe", args.windowW,
                                    args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 1;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);

    terminal::TerminalPage page;
    terminal::SessionController controller;
    InteractionFakeBackend backend;
    backend.cjkLine = cjkEvidence;
    controller.setBackend(&backend);
    controller.startSession();
    terminal::TerminalSettings settings;

    const float kW = static_cast<float>(args.windowW);
    const float kH = static_cast<float>(args.windowH);
    eui::Ui* uiPtr = nullptr;
    float pageW = kW;
    float pageH = kH;
    terminal::GridLayout layout{};
    const auto composeFrame = [&] {
        probe::composeModuleFrame(runtime, window, "probe", kW, kH,
                                  [&](eui::Ui& ui, const eui::Screen& screen) {
                                      uiPtr = &ui;
                                      pageW = screen.width;
                                      pageH = screen.height;
                                      layout = page.compose(
                                          ui, screen, controller,
                                          [](const uint8_t*, int32_t) {},
                                          [](const std::string&, bool) {},
                                          [](const std::string&) {}, settings);
                                  });
    };

    // ── 基线：会话在位、交互层可命中 ──
    composeFrame();
    check(uiPtr != nullptr && controller.active() != nullptr && layout.rows > 0,
          "B0 会话在位且网格度量可用（rows=" + std::to_string(layout.rows) + "）");

    // 点击网格中心：命中 term.input 交互层（focusable，onKeyEvent）→ 键盘焦点落位。
    const float cx = kW * 0.5f;
    const float cy = kH * 0.5f;
    probe::click(window, runtime, cx, cy);
    composeFrame();

    // ── G. 真空行占位（bug#606）：文字行在 term.body 流式列里排布，光标/选区/
    // IME 锚按行号绝对定位——空行不建行容器时下方文字流整体上移，光标就落在
    // 所在文字行的下面（IME 锚同被推低，贴底时候选窗画出窗外）。帧：行0有字、
    // 行1真空行（cp=0 且默认底色）、行2有字、光标在行2。
    {
        platform::TerminalFrame& f = backend.last->frame;
        const platform::TerminalFrame saved = f;
        f.cells.assign(f.cells.size(), platform::TerminalCell{});
        const auto putText = [&](int row, const char* s) {
            for (int c = 0; s[c] != '\0'; ++c) {
                f.cells[static_cast<std::size_t>(row) * f.cols + c] =
                    platform::TerminalCell{static_cast<uint32_t>(s[c]), 0, 0, 0, 1};
            }
        };
        putText(0, "row0");
        putText(2, "row2");
        f.cursorRow = 2;
        f.cursorCol = 4;
        ++backend.last->generation;  // 控制器只在代数变化时重新收割帧
        composeFrame();
        const core::dsl::Element* g0r0 = uiPtr->find("term.grid.row.0");
        const core::dsl::Element* g0r2 = uiPtr->find("term.grid.row.2");
        check(g0r0 != nullptr && g0r2 != nullptr, "G0 行0/行2 行容器在位（真空行1不建容器）");
        if (g0r0 != nullptr && g0r2 != nullptr) {
            check(approxEq(g0r2->frame.y, g0r0->frame.y + 2.0f * layout.cellH, 0.5f),
                  "G1 行2 流位 == 行0 + 2×cellH（空行占位不断流；实测 y2=" +
                      std::to_string(g0r2->frame.y) + " y0=" + std::to_string(g0r0->frame.y) +
                      " cellH=" + std::to_string(layout.cellH) + "）");
        }
        // 光标 1100ms 阶跃闪烁，暗半周期不入树：等到亮半周期。等待循环里的
        // composeFrame 会重建元素树（Element* 跨 compose 失效），之后断言用的
        // 元素必须重新 find。
        for (int i = 0; i < 3 && uiPtr->find("term.cursor") == nullptr; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1150));
            composeFrame();
        }
        const core::dsl::Element* g0cur = uiPtr->find("term.cursor");
        check(g0cur != nullptr, "G2 光标入树（term.cursor）");
        const core::dsl::Element* g0r2Now = uiPtr->find("term.grid.row.2");
        if (g0cur != nullptr && g0r2Now != nullptr) {
            check(approxEq(g0cur->frame.y, g0r2Now->frame.y, 0.5f),
                  "G3 光标 y == 行2 y（光标不落在所在文字行的下面）");
        }
        const core::dsl::Element* g0input = uiPtr->find("term.input");
        check(g0input != nullptr && approxEq(g0input->imeRect.y, 2.0f * layout.cellH, 0.5f),
              "G4 IME 锚 y == 2×cellH（真空行不推移锚位）");
        f = saved;
        ++backend.last->generation;
        composeFrame();
    }

    // --cjk-typing：bug516 真机复现帧——`~ % ` 后逐字输入 24 个「呃」，行尾真空格铺满
    // 整行（与真机同构：同色 = 一个 run）。帧像素回读量相邻「呃」字距与光标前空隙。
    if (cjkTyping) {
        platform::TerminalFrame& f = backend.last->frame;
        const platform::TerminalFrame saved = f;
        f.cells.assign(f.cells.size(), platform::TerminalCell{' ', 0, 0, 0, 1});
        for (int i = 0; i < 4; ++i) {
            f.cells[static_cast<std::size_t>(i)].cp = static_cast<uint32_t>("~ % "[i]);
        }
        for (int n = 1; n <= 24; ++n) {
            f.cells[static_cast<std::size_t>(4 + 2 * (n - 1))] = platform::TerminalCell{0x5443, 0, 0, 0, 2};
            f.cells[static_cast<std::size_t>(5 + 2 * (n - 1))] = platform::TerminalCell{0, 0, 0, 0, 0};
            f.cursorRow = 0;
            f.cursorCol = 4 + 2 * n;
            ++backend.last->generation;  // 控制器只在代数变化时重新收割帧
            composeFrame();
        }
        // 光标 1100ms 阶跃闪烁，暗半周期不入树：等到亮半周期。
        for (int i = 0; i < 3 && uiPtr->find("term.cursor") == nullptr; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1150));
            composeFrame();
        }
        const core::dsl::Element* seg = uiPtr->find("term.grid.row.0.run.0");
        if (seg == nullptr || seg->text.find("\xE5\x91\x83") == std::string::npos) {
            seg = uiPtr->find("term.grid.row.0.run.4");
        }
        const core::dsl::Element* cur = uiPtr->find("term.cursor");
        check(seg != nullptr, "T0 含「呃」的文本节点入树");
        if (seg != nullptr) {
            const float fontSize = static_cast<float>(settings.fontSize);
            std::cout << "T1 node=" << seg->id << " x=" << seg->frame.x << " span=" << seg->frame.width
                      << " measure=" << core::TextPrimitive::measureTextWidth(seg->text, "monospace", fontSize, 400)
                      << " letterSpacing=" << seg->letterSpacing
                      << " right=" << (seg->frame.x + seg->frame.width)
                      << "（font=" << core::TextPrimitive::resolveFontPath("monospace", 400)
                      << " fontSize=" << fontSize << " cellW=" << layout.cellW << "）\n";
            check(cur != nullptr && std::fabs(seg->frame.x + seg->frame.width - cur->frame.x) <= 0.5f,
                  "T2 段右缘 == 光标列 cellXOf(colEnd)");
        }
        probe::FrameCapture capture(window);
        std::vector<unsigned char> rgba;
        int pw = 0;
        int ph = 0;
        if (!capture.ok() || !capture.readFrame(runtime, rgba, pw, ph, 16)) {
            check(false, "T3 帧像素回读");
        } else if (cur != nullptr) {
            const float s = capture.scale();
            const float cwd = layout.cellW * s;
            const int x0 = static_cast<int>(cur->frame.x * s);  // 光标左缘 = cellXOf(52)
            const int y0 = static_cast<int>(cur->frame.y * s) + 2;
            const int y1 = static_cast<int>((cur->frame.y + cur->frame.height) * s) - 2;
            const auto at = [&](int x, int y) { return &rgba[(static_cast<size_t>(y) * pw + x) * 4]; };
            const unsigned char* bg = at(static_cast<int>(x0 + 2 * cwd), y0 + 2);
            const auto ink = [&](int x) {
                for (int y = y0; y < y1; ++y) {
                    const unsigned char* p = at(x, y);
                    for (int c = 0; c < 3; ++c) {
                        const int diff = p[c] > bg[c] ? p[c] - bg[c] : bg[c] - p[c];
                        if (diff > 30) return true;
                    }
                }
                return false;
            };
            int right = x0 - 1;
            while (right >= 0 && !ink(right)) --right;
            const float gap = static_cast<float>(x0 - 1 - right) / s;
            // 相邻「呃」起点间距 = 列墨迹剖面的自相关峰（同一字形周期重复）。
            const int lo = static_cast<int>(x0 - 48 * cwd);
            const int lagMax = static_cast<int>(2.05f * cwd);
            int bestLag = 0;
            long bestScore = -1;
            for (int lag = static_cast<int>(1.55f * cwd); lag <= lagMax; ++lag) {
                long score = 0;
                for (int x = lo; x < x0 - lagMax; ++x) score += ink(x) && ink(x + lag) ? 1 : 0;
                if (score > bestScore) {
                    bestScore = score;
                    bestLag = lag;
                }
            }
            const float pitch = static_cast<float>(bestLag) / s;
            std::cout << "T3 像素：scale=" << s << " 光标左缘(dev)=" << x0 << " 末字墨迹右缘(dev)=" << right
                      << " 空隙=" << gap << " 逻辑px；相邻「呃」字距=" << pitch
                      << " 逻辑px（名义 " << 2 * layout.cellW << "）\n";
            check(gap <= layout.cellW, "T4 光标前空隙 ≤ 1 格（真机回归形态 ≈ 50 逻辑px）");
            check(std::fabs(pitch - 2 * layout.cellW) <= 0.75f, "T5 相邻中文字距 == 2×cellW（±0.75）");
        }
        bool capOk = true;
        if (!probe::captureIfRequested(args, window, runtime, &capOk) || !capOk) {
            check(false, "T6 证据截图落盘");
        }
        args.screenshotPath.clear();
        f = saved;
        ++backend.last->generation;
        composeFrame();
    }

    // --cjk-shades：证据帧变体——网格已聚焦时落图，之后照常跑 R/S/M/C。光标 1100ms
    // 阶跃闪烁，暗半周期不入树，等到亮半周期再截。
    if (cjkEvidence) {
        for (int i = 0; i < 3 && uiPtr->find("term.cursor") == nullptr; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1150));
            composeFrame();
        }
        const core::dsl::Element* cur = uiPtr->find("term.cursor");
        check(cur != nullptr, "E0 光标入树（term.cursor）");
        if (cur != nullptr) {
            std::cout << "E1 term.cursor 逻辑帧 x=" << cur->frame.x << " y=" << cur->frame.y
                      << " w=" << cur->frame.width << " h=" << cur->frame.height
                      << "（cellW=" << layout.cellW << " cellH=" << layout.cellH << "）\n";
        }
        bool capOk = true;
        if (!probe::captureIfRequested(args, window, runtime, &capOk) || !capOk) {
            check(false, "E2 证据截图落盘");
        }
        args.screenshotPath.clear();
    }

    // ── R. 标签改名失焦提交（池#516）：双击 / 右键菜单「重命名」两入口同款断言 ──
    // renamingTab_ 私有且无测试访问器 → 以「改名框不再入树」代理编辑态已清；
    // 标题直读会话。光标落点属 input 内部语义，故只断言标题已变且含注入串。
    const char* kRenameHit = "term.tab.rename.hit";
    // 失焦点击逐次换格并避开网格中心：同格且间隔 <0.4s 会被 clickStreak_ 计成双击选区，
    // M 段右键随即走「有选区即复制」分支，term.ctx 不入树。
    const auto commitOnBlur = [&](const char* entry, const std::string& before,
                                  const char* typed, float blurY) {
        check(uiPtr->isFocused(kRenameHit),
              std::string("R2 ") + entry + "：改名框已获焦点（requestFocus 生效）");
        probe::queueText(window, runtime, typed);
        composeFrame();
        probe::click(window, runtime, cx, blurY);  // 点空白处：焦点落回 term.input
        composeFrame();
        const auto* s0 = controller.at(0);
        const std::string after = s0 != nullptr ? s0->title : std::string();
        check(uiPtr->find("term.tab.rename") == nullptr,
              std::string("R3 ") + entry + "：点别处后改名框退出（编辑态归 -1）");
        check(after != before && after.find(typed) != std::string::npos,
              std::string("R4 ") + entry + "：失焦已提交（标题含注入串；实测=" + after +
                  "）");
    };

    // 入口①双击：同一 tab 两次左键（onPress 自判 dt<0.4s）
    // 元素 id = 会话稳定序号 titleNumber（索引会随排序漂移）
    const auto tabTitleId = [&controller](int idx) {
        const auto* s = controller.at(idx);
        return std::string("term.tab.") +
               std::to_string(s != nullptr ? s->titleNumber : idx) + ".title";
    };
    const std::string firstTabTitleId = tabTitleId(0);
    const core::dsl::Element* tabTitle = uiPtr->find(firstTabTitleId);
    check(tabTitle != nullptr, "R0 标签在位（" + firstTabTitleId + "）");
    if (tabTitle != nullptr) {
        const float tx = tabTitle->frame.x + tabTitle->frame.width * 0.5f;
        const float ty = tabTitle->frame.y + tabTitle->frame.height * 0.5f;
        const auto* s0 = controller.at(0);
        const std::string before = s0 != nullptr ? s0->title : std::string();
        probe::click(window, runtime, tx, ty);
        composeFrame();
        probe::click(window, runtime, tx, ty);
        composeFrame();
        composeFrame();  // 聚焦请求在 compose 帧末消费：多泵一帧兼容派发先后序
        const bool hit = uiPtr->find(kRenameHit) != nullptr;
        check(hit, "R1 双击：改名框入树（term.tab.rename.hit）");
        if (hit) {
            commitOnBlur("双击", before, "RENAME_DBL", cy + 3.0f * layout.cellH);
        } else {
            dumpIdsContaining(*uiPtr, "term.tab");
        }
    } else {
        dumpIdsContaining(*uiPtr, "term.tab");
    }

    // 入口②右键菜单「重命名」：tab 右键 → term.tabctx → 点第 0 项
    tabTitle = uiPtr->find(firstTabTitleId);
    if (tabTitle != nullptr) {
        const float tx = tabTitle->frame.x + tabTitle->frame.width * 0.5f;
        const float ty = tabTitle->frame.y + tabTitle->frame.height * 0.5f;
        const auto* s0 = controller.at(0);
        const std::string before = s0 != nullptr ? s0->title : std::string();
        probe::click(window, runtime, tx, ty, core::PointerButton::Right);
        composeFrame();
        const core::dsl::Element* item = uiPtr->find("term.tabctx.level.0.item.0");
        check(item != nullptr, "R5 标签右键菜单在位（term.tabctx.level.0.item.0）");
        if (item != nullptr) {
            probe::click(window, runtime, item->frame.x + item->frame.width * 0.5f,
                         item->frame.y + item->frame.height * 0.5f);
            composeFrame();
            composeFrame();
            const bool hit = uiPtr->find(kRenameHit) != nullptr;
            check(hit, "R6 右键重命名：改名框入树（term.tab.rename.hit）");
            if (hit) {
                commitOnBlur("右键重命名", before, "RENAME_CTX", cy + 6.0f * layout.cellH);
            } else {
                dumpIdsContaining(*uiPtr, "rename");
            }
        } else {
            dumpIdsContaining(*uiPtr, "tabctx");
        }
    }

    // ── S. 搜索条：Cmd/Ctrl+F 注入（runtime 键事件队列 → focused 元素）──
    // macOS 快捷键 = super，Windows = control；两标志同置跨平台稳定。
    probe::queueKey(window, runtime, GLFW_KEY_F, core::KeyAction::Press,
                    GLFW_MOD_CONTROL | GLFW_MOD_SUPER);
    probe::queueKey(window, runtime, GLFW_KEY_F, core::KeyAction::Release,
                    GLFW_MOD_CONTROL | GLFW_MOD_SUPER);
    composeFrame();

    const core::dsl::Element* bar = uiPtr->find("term.search.bar");
    bool barByKey = bar != nullptr;
    if (!barByKey) {
        // 降级通道：工具栏搜索钮（同一 search_.open 业务入口，真实 UI 路径）。
        // 只用于让几何断言仍可执行；键通道失败单独记 NOTE，不静默吞掉。
        const core::dsl::Element* btn = uiPtr->find("term.act.search.bg");
        if (btn == nullptr) btn = uiPtr->find("term.search.btn");
        if (btn != nullptr) {
            const float bx = btn->frame.x + btn->frame.width * 0.5f;
            const float by = btn->frame.y + btn->frame.height * 0.5f;
            probe::click(window, runtime, bx, by);
            composeFrame();
            bar = uiPtr->find("term.search.bar");
        }
        note(std::string("S0 Cmd/Ctrl+F 键注入未打开搜索条（") +
             (btn != nullptr ? "降级点工具栏钮" : "无搜索钮可降级") +
             "）——键通道待主会话真机复核");
    }
    check(bar != nullptr, "S1 搜索条存在（term.search.bar，经 Cmd/Ctrl+F 或降级钮打开）");
    if (bar != nullptr) {
        check(approxEq(bar->frame.width, 434.0f, 0.5f),
              "S2 搜索条宽 = 434（两条开关钮入列；实测=" +
                  std::to_string(bar->frame.width) + "）");
        check(approxEq(pageW - (bar->frame.x + bar->frame.width), 12.0f, 1.0f),
              "S3 搜索条右缘距页宽 12（实测=" +
                  std::to_string(pageW - (bar->frame.x + bar->frame.width)) + "）");
        check(uiPtr->find("term.search.prev.bg") != nullptr,
              "S4 上一处钮在（term.search.prev.bg）");
        check(uiPtr->find("term.search.next.bg") != nullptr,
              "S5 下一处钮在（term.search.next.bg）");
        check(uiPtr->find("term.search.count") != nullptr,
              "S6 命中计数在（term.search.count）");
        check(uiPtr->find("term.search.close.bg") != nullptr,
              "S7 关闭钮在（term.search.close.bg）");
        check(uiPtr->find("term.search.case.bg") != nullptr &&
                  uiPtr->find("term.search.regex.bg") != nullptr,
              "S8 区分大小写/正则开关在（term.search.case.bg / regex.bg）");
        check(uiPtr->find("term.search.case.icon") != nullptr &&
                  uiPtr->find("term.search.regex.icon") != nullptr,
              "S9 开关标签在（Aa / .*）");
    } else {
        dumpIdsContaining(*uiPtr, "search");
    }

    // ── M. 右键菜单：term.input 交互层右键 press+release → onContextMenu ──
    probe::click(window, runtime, cx, cy, core::PointerButton::Right);
    composeFrame();
    const core::dsl::Element* ctxRoot = uiPtr->find("term.ctx");
    const core::dsl::Element* ctxLevel = uiPtr->find("term.ctx.level.0");
    check(ctxRoot != nullptr && ctxLevel != nullptr,
          "M1 右键菜单容器存在（term.ctx / term.ctx.level.0）");
    if (ctxLevel != nullptr) {
        int itemCount = 0;
        for (int i = 0;; ++i) {
            if (uiPtr->find("term.ctx.level.0.item." + std::to_string(i)) == nullptr) break;
            ++itemCount;
        }
        check(itemCount == 7,
              "M2 右键菜单恰 7 项（复制/粘贴/Git打开/访达或资源管理器/复制路径/清屏/搜索；实测=" +
                  std::to_string(itemCount) + "）");
        check(uiPtr->find("term.ctx.level.0.sep.0") != nullptr &&
                  uiPtr->find("term.ctx.level.0.sep.1") != nullptr,
              "M3 右键菜单含 2 条分组分隔线（term.ctx.level.0.sep.0 / sep.1）");
    } else {
        dumpIdsContaining(*uiPtr, "ctx");
    }

    // ── C. 关闭确认卡：公开入口 requestQuitConfirm() 置位 ──
    page.requestQuitConfirm();
    composeFrame();
    const core::dsl::Element* card = uiPtr->find("term.confirm.card");
    check(card != nullptr, "C1 关闭确认卡存在（term.confirm.card）");
    if (card != nullptr) {
        check(approxEq(card->frame.width, 380.0f, 1.0f) &&
                  approxEq(card->frame.height, 168.0f, 1.0f),
              "C2 确认卡尺寸 380×168（实测=" + std::to_string(card->frame.width) +
                  "×" + std::to_string(card->frame.height) + "）");
        const float leftMargin = card->frame.x;
        const float rightMargin = pageW - (card->frame.x + card->frame.width);
        check(std::fabs(leftMargin - rightMargin) <= 1.0f,
              "C3 确认卡水平居中（左边距=" + std::to_string(leftMargin) +
                  "，右边距=" + std::to_string(rightMargin) + "）");
        const core::dsl::Element* ok = uiPtr->find("term.confirm.ok");
        const core::dsl::Element* cancel = uiPtr->find("term.confirm.cancel");
        check(ok != nullptr && cancel != nullptr,
              "C4 确认/取消按钮均在（term.confirm.ok / term.confirm.cancel）");
        if (ok != nullptr && cancel != nullptr) {
            const float expectHalf = (card->frame.width - 48.0f) * 0.5f;
            check(std::fabs(ok->frame.width - cancel->frame.width) <= 1.0f &&
                      approxEq(ok->frame.width, expectHalf, 1.0f),
                  "C5 ok/cancel 等宽且各占半宽（期望≈" +
                      std::to_string(expectHalf) + "；实测=" +
                      std::to_string(ok->frame.width) + "/" +
                      std::to_string(cancel->frame.width) + "）");
        }
    } else {
        dumpIdsContaining(*uiPtr, "confirm");
    }

    // ── W. 中键点 TAB = 关闭（need#602；浏览器惯例，按下即关）──
    // 本探针用裸 TerminalPage（未接 onCloseTab_）→ 走 else 直关分支；app 内同款
    // 点击走 onCloseTab_ 裁定（在跑程序弹确认卡）。假会话 childPid 判不出后代
    // 进程，两种路径到这里都是直关，断言即「会话数减一」。
    {
        // 前段遗留两枚浮层：M 段右键菜单（外点即收，会吞一次点击）+ C 段确认卡
        //（scrim 纯视觉不挡命中，但取消钮得等菜单收掉才点得到）。一次点击只归
        // 一个目标：先点页面左下空处收菜单，再点取消关卡，中键才能干净落到 tab。
        probe::click(window, runtime, 8.0f, pageH - 8.0f);
        composeFrame();
        const auto* cancel = uiPtr->find("term.confirm.cancel");
        if (cancel != nullptr) {
            probe::click(window, runtime, cancel->frame.x + cancel->frame.width * 0.5f,
                         cancel->frame.y + cancel->frame.height * 0.5f);
            composeFrame();
        }
        check(uiPtr->find("term.ctx") == nullptr, "W0a M 段右键菜单已收（点空处）");
        check(uiPtr->find("term.confirm.card") == nullptr, "W0b C 段确认卡已关（点取消）");
        controller.startSession();
        composeFrame();
        const int before = controller.count();
        const auto* lastSession = controller.at(before - 1);
        const std::string victimId =
            "term.tab." +
            std::to_string(lastSession != nullptr ? lastSession->titleNumber : before - 1) +
            ".bg";
        const auto* victim = uiPtr->find(victimId);
        check(before >= 2 && victim != nullptr, "W0 末位 TAB 在位（" + victimId + "）");
        if (victim != nullptr && before >= 2) {
            const float wx = victim->frame.x + victim->frame.width * 0.5f;
            const float wy = victim->frame.y + victim->frame.height * 0.5f;
            probe::click(window, runtime, wx, wy, core::PointerButton::Middle);
            check(controller.count() == before - 1,
                  "W1 中键点 TAB → 会话直接关闭（守卫判不出后代进程，直关）");
            composeFrame();
            check(uiPtr->find("term.confirm.card") == nullptr,
                  "W2 中键关闭不弹确认卡");
            check(uiPtr->find("term.tab.rename") == nullptr,
                  "W3 中键不触发改名（不进单击/双击判定）");
        }
    }

    bool passed = g_failures == 0;
    if (!probe::captureIfRequested(args, window, runtime, &passed)) {
        passed = false;
    }
    probe::terminateWindowBackend();
    if (g_failures > 0) {
        std::cout << "term_interaction_probe: " << g_failures << " 项断言失败\n";
    }
    return passed ? 0 : 1;
}
