// terminal_focus_probe.cpp — 终端页键盘焦点回焦探针（bug#596/#597）
//
// 复现与验收用户报障「切换 tab 的时候终端需要自动获取焦点，不然无法输入」及同根的
// 「输入法候选词框有时不显示」：EUI 左键按下重定焦且元素消失不清焦，焦点一离开
// term.input，文本输入与输入法提交全被丢弃（updateTextInput 焦点为空直接 return）、
// IME 锚点停更。修复 = terminal_page.cpp compose「无文本入口在用时焦点恒回网格」。
//
// 与 terminal_paste_probe 同款基建：真 GLFW 窗口 + 真 TerminalModule + 记录型 fake
// 后端 + runtime 事件队列注入。可打印字符与输入法提交同走 TextInputEvent，故以
// queueText 送达激活会话为「可输入」判据。
//
// 覆盖：
//   K 切 tab：点 tab 底（仅 interactive → 清焦）→ 下一帧焦点回网格，文本送达新激活会话；
//     K6/K7 裸 Tab→\t、Shift+Tab→CSI Z 送达 PTY（bug#601：框架 Tab 循环不再吞键）
//   T 工具栏钮：点搜索钮（onClick → 夺焦）→ 下一帧焦点回网格
//   S 搜索框持焦不抢；关搜索条（输入框消失 = 陈旧焦点）→ 下一帧回网格
//   R 改名框持焦不抢；Enter 提交（输入框消失）→ 下一帧回网格
//   G 设置面板开着时不强抢（Esc 关闭走模块级兜底的既有通道不变）
//   N 新建/关闭会话：激活会话更替后焦点仍在网格
//
// 边界：输入法提交与可打印字符同走 TextInputEvent，本探针只能证「焦点在网格时提交
// 通道畅通」，证不了候选框显隐与锚点——bug#597 的候选框结论必须 Windows + macOS
// 各做一次真输入法手工实证。
//
// 退出码：0 全过 / 1 有失败 / 77 无显示环境（probe_harness 金丝雀直接 exit 77）。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）

#include "module_terminal/module_terminal.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// app:: 层实现随 dsl_app_impl.h 自给（glfw_app_main.cpp 只编进主程序）；
// 探针直驱模块 compose 不走 app::compose，空实现仅为满足链接。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const app::DslAppConfig config =
        DslAppConfig{}.title("devdesk_term_focus_probe");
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

constexpr const char* kGrid = "term.input";
constexpr const char* kSearchInput = "term.search.input.hit";
constexpr const char* kRenameHit = "term.tab.rename.hit";

// 记录型假会话：write(bytes, n, paste) 全量入账，按句柄区分「文本送到了哪个会话」。
class FocusFakeHandle : public platform::TerminalSessionHandle {
public:
    core::Result<void> write(const uint8_t* bytes, int32_t n, bool paste) override {
        writes.emplace_back(
            std::string(reinterpret_cast<const char*>(bytes),
                        static_cast<std::size_t>(std::max(int32_t{0}, n))),
            paste);
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const platform::TerminalSize& size) override {
        frame.rows = size.rows;
        frame.cols = size.cols;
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
    std::vector<std::pair<std::string, bool>> writes;
};

class FocusFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize& size, const std::string&) override {
        auto handle = std::make_unique<FocusFakeHandle>();
        handle->frame.rows = size.rows;
        handle->frame.cols = size.cols;
        handle->frame.cursorRow = 0;
        handle->frame.cursorCol = 0;
        handles.push_back(handle.get());
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(handle));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return nullptr; }

    std::vector<FocusFakeHandle*> handles;  // 下标 = 会话下标（探针内只增不删序）
};

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;  // 无显示环境已在内部 exit(77)
    auto window = probe::makeWindow("term_focus_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 1;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);

    FocusFakeBackend backend;
    terminal::TerminalModule mod(&backend);
    auto& controller = mod.controllerForTest();
    controller.startSession();
    controller.startSession();
    if (backend.handles.size() < 2) {
        std::cout << "FAIL 假会话未建立\n";
        probe::terminateWindowBackend();
        return 1;
    }
    // 与 main.cpp 全局键兜底同构的接线（无焦点键 → Router → 模块；探针内终端即当前页）。
    runtime.setKeyEventHandler([&mod](const eui::KeyEvent& key) {
        mod.onKeyEvent(key);
    });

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
    const auto focused = [&] { return uiPtr != nullptr && uiPtr->isFocused(kGrid); };
    const auto isFocused = [&](const char* id) {
        return uiPtr != nullptr && uiPtr->isFocused(id);
    };
    const auto inTree = [&](const char* id) {
        return uiPtr != nullptr && uiPtr->find(id) != nullptr;
    };
    // 元素中心点（布局帧为页面坐标，直接可点）；元素不在树返回 false。
    const auto centerOf = [&](const char* id, float& x, float& y) {
        const core::dsl::Element* e = uiPtr ? uiPtr->find(id) : nullptr;
        if (e == nullptr) return false;
        x = e->frame.x + e->frame.width * 0.5f;
        y = e->frame.y + e->frame.height * 0.5f;
        return true;
    };

    // ── K. 进页首帧 + 切 tab ──
    composeFrame();
    check(focused(), "K0 进页首帧即获焦（未点网格）");
    const int other = controller.activeIndex() == 0 ? 1 : 0;
    const auto* otherSession = controller.at(other);
    const std::string tabBg =
        "term.tab." +
        std::to_string(otherSession != nullptr ? otherSession->titleNumber : other) + ".bg";
    float x = 0.0f;
    float y = 0.0f;
    bool ok = centerOf(tabBg.c_str(), x, y);
    check(ok, "K1 另一 tab 在位（" + tabBg + "）");
    if (ok) {
        FocusFakeHandle* hOther = backend.handles[static_cast<std::size_t>(other)];
        FocusFakeHandle* hPrev =
            backend.handles[static_cast<std::size_t>(1 - other)];
        const auto beforeOther = hOther->writes.size();
        const auto beforePrev = hPrev->writes.size();
        probe::click(window, runtime, x, y);  // tab 底仅 interactive → 左键按下清焦
        composeFrame();
        check(controller.activeIndex() == other, "K2 点 tab 底即切换激活会话");
        check(focused(), "K3 切 tab 后焦点回网格（报障主场景）");
        probe::queueText(window, runtime, "a");
        composeFrame();
        check(hOther->writes.size() == beforeOther + 1 &&
                  hOther->writes.back().first == "a" &&
                  hPrev->writes.size() == beforePrev,
              "K4 切 tab 后不点网格即可输入，且送达新激活会话");
        probe::queueText(window, runtime, "中");  // 输入法提交与可打印字符同一文本通道
        composeFrame();
        check(hOther->writes.size() == beforeOther + 2 &&
                  hOther->writes.back().first == "中",
              "K5 输入法提交所走的文本通道在网格聚焦时畅通（候选框本身需真 IME 实证）");

        // bug#601：裸 Tab / Shift+Tab 曾被框架 Tab 焦点循环吞掉（moveFocus 后不派发），
        // 到不了 keyencoder。tabStop(false) 后应恒编码送达 PTY 且焦点不漂移。
        const auto beforeTab = hOther->writes.size();
        probe::queueKey(window, runtime, GLFW_KEY_TAB, core::KeyAction::Press);
        probe::queueKey(window, runtime, GLFW_KEY_TAB, core::KeyAction::Release);
        composeFrame();
        check(focused() && hOther->writes.size() == beforeTab + 1 &&
                  hOther->writes.back().first == "\t",
              "K6 裸 Tab 编码 \\t 送达 PTY，焦点不漂移（bug#601）");
        probe::queueKey(window, runtime, GLFW_KEY_TAB, core::KeyAction::Press,
                        GLFW_MOD_SHIFT);
        probe::queueKey(window, runtime, GLFW_KEY_TAB, core::KeyAction::Release,
                        GLFW_MOD_SHIFT);
        composeFrame();
        check(focused() && hOther->writes.size() == beforeTab + 2 &&
                  hOther->writes.back().first == "\x1b[Z",
              "K7 Shift+Tab 编码 CSI Z 送达 PTY（bug#601）");
    }

    // ── T. 工具栏钮夺焦 → 回网格；S. 搜索框持焦不抢、消失后回网格 ──
    ok = centerOf("term.act.search.bg", x, y);
    check(ok, "T0 搜索钮在位（term.act.search.bg）");
    if (ok) {
        probe::click(window, runtime, x, y);  // onClick → 焦点落按钮
        composeFrame();
        check(inTree("term.search.bar"), "T1 点搜索钮 → 搜索条打开");
        check(isFocused(kSearchInput), "T1b 开条即聚焦搜索框（bug#644④：否则键入/Esc 仍落网格，条形同虚设）");
        // bug#644④：搜索条开着时 Esc 收起（焦点可在搜索框或网格任一处，两路都必须能关）
        probe::queueKey(window, runtime, GLFW_KEY_ESCAPE, core::KeyAction::Press);
        probe::queueKey(window, runtime, GLFW_KEY_ESCAPE, core::KeyAction::Release);
        composeFrame();
        check(!inTree("term.search.bar"), "T2 搜索条开着时 Esc 收起（旧断言「焦点回网格」已随开条即聚焦语义作废）");
        composeFrame();
        check(focused(), "T2b 收条后焦点回网格（无文本入口在用）");

        // S 段从「搜索条已开」起（旧序靠 T1 帧顺手开条）：显式重开，不依赖收条后的瞬态
        probe::click(window, runtime, x, y);
        composeFrame();
        ok = centerOf(kSearchInput, x, y);
        check(ok, "S0 搜索输入框在位（term.search.input.hit）");
        if (ok) {
            probe::click(window, runtime, x, y);
            composeFrame();
            composeFrame();
            check(isFocused(kSearchInput), "S1 点进搜索框 → 焦点留在输入框（不被网格抢走）");
            FocusFakeHandle* hAct = backend.handles[static_cast<std::size_t>(
                controller.activeIndex())];
            const auto before = hAct->writes.size();
            probe::queueText(window, runtime, "q");
            composeFrame();
            check(hAct->writes.size() == before, "S2 搜索框持焦时文本不进 PTY");
            ok = centerOf("term.search.close.bg", x, y);
            check(ok, "S3 搜索条关闭钮在位（term.search.close.bg）");
            if (ok) {
                probe::click(window, runtime, x, y);  // 关条：输入框/关闭钮消失 → 陈旧焦点
                composeFrame();
                check(!inTree("term.search.bar"), "S4 搜索条已关");
                check(focused(), "S5 搜索框消失后焦点回网格（陈旧焦点不再吞键）");
            }
        }
    }

    // ── R. 改名框持焦不抢；Enter 提交后回网格 ──
    // tab 底双击判定 dt<0.4s（lastTabClickAt_）：先隔开 K/T/S 的点击，保证首击是单击。
    std::this_thread::sleep_for(std::chrono::milliseconds(450));
    {
        const auto* activeSession = controller.at(controller.activeIndex());
        const std::string titleId =
            "term.tab." +
            std::to_string(activeSession != nullptr ? activeSession->titleNumber
                                                    : controller.activeIndex()) +
            ".title";
        ok = centerOf(titleId.c_str(), x, y);
        check(ok, "R0 激活 tab 标题在位（" + titleId + "）");
        if (ok) {
            probe::click(window, runtime, x, y);
            composeFrame();
            probe::click(window, runtime, x, y);
            composeFrame();
            composeFrame();  // 聚焦请求在 compose 帧末消费：多泵一帧兼容派发先后序
            check(isFocused(kRenameHit), "R1 进入改名 → 焦点在改名框（不被网格抢走）");
            if (isFocused(kRenameHit)) {
                probe::queueText(window, runtime, "REN");
                composeFrame();  // 文字先落进输入框（与真事件流同序：先上屏、后回车）
                probe::queueKey(window, runtime, GLFW_KEY_ENTER, core::KeyAction::Press);
                probe::queueKey(window, runtime, GLFW_KEY_ENTER, core::KeyAction::Release);
                composeFrame();
                composeFrame();
                const terminal::Session* s =
                    controller.at(controller.activeIndex());
                check(!inTree("term.tab.rename") && s != nullptr &&
                          s->title.find("REN") != std::string::npos,
                      "R2 Enter 提交：改名框退出且标题已写入");
                check(focused(), "R3 改名结束后焦点回网格");
            }
        }
    }

    // ── G. 设置面板开着时不强抢；Esc 经模块级兜底关闭后回网格 ──
    ok = centerOf("term.act.gear.bg", x, y);
    check(ok, "G0 设置钮在位（term.act.gear.bg）");
    if (ok) {
        probe::click(window, runtime, x, y);
        composeFrame();
        composeFrame();
        check(inTree("term.set.scrim"), "G1 点设置钮 → 面板打开");
        check(isFocused("term.act.gear.bg"),
              "G2 面板开着时焦点留在设置钮（不强抢，Esc 关闭走模块级兜底的通道不变）");
        probe::queueKey(window, runtime, GLFW_KEY_ESCAPE, core::KeyAction::Press);
        probe::queueKey(window, runtime, GLFW_KEY_ESCAPE, core::KeyAction::Release);
        composeFrame();
        check(!inTree("term.set.scrim"), "G3 Esc 关闭设置面板");
        composeFrame();
        check(focused(), "G4 面板关闭后焦点回网格");
    }

    // ── N. 新建 / 关闭会话：激活会话更替后焦点仍在网格 ──
    const int countBefore = controller.count();
    controller.startSession();
    composeFrame();
    check(controller.count() == countBefore + 1 && focused(), "N1 新建会话后焦点在网格");
    controller.closeSession(controller.count() - 1);
    composeFrame();
    check(focused(), "N2 关闭会话后焦点在网格");

    bool passed = g_failures == 0;
    if (!probe::captureIfRequested(args, window, runtime, &passed)) {
        passed = false;
    }
    probe::terminateWindowBackend();
    if (g_failures > 0) {
        std::cout << "term_focus_probe: " << g_failures << " 项断言失败\n";
    }
    return passed ? 0 : 1;
}
