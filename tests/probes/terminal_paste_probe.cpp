// terminal_paste_probe.cpp — 终端页 Ctrl+V 粘贴全链探针（bug#569）
//
// 复现与验收用户报障「终端内按 Ctrl+V 实际没输入进去」。与
// terminal_interaction_probe 同款基建：真 GLFW 窗口 + 真 TerminalModule（注入
// 记录型 fake 后端）+ runtime 事件队列注入（queueKey 走 core::queueKeyInput，
// 与真 app 同一条通道——含 queueKeyInput 内的剪贴板读取）。
//
// 覆盖四条事实（修复契约，terminal_page.cpp 页闸 + module_terminal.cpp 模块兜底）：
//   U 进页未点网格 Ctrl+V（报障主场景）。bug#596 起首帧焦点即回网格（由
//     terminal_focus_probe 钉），本段走 EUI pasteText 通道；无焦点时的模块级兜底
//     （TerminalModule::onKeyEvent 读剪贴板直写 PTY）由单测
//     moduleCtrlVPasteFallbackConsumes（test_terminal_controller.cpp）钉。
//   F 网格聚焦后 Ctrl+V → EUI pasteText 通道送达 onTextInput；页闸吞键防
//     encodeKey 把 Ctrl+V 编成 \x16 泄进 PTY（bash quoted-insert = 吞粘贴流首
//     字节，等价「无输入」）。全链断言零 \x16。
//   C Ctrl+L 仍走 C0 编码 \x0c——页闸不过度吞键的回归锚。
//   M 右键菜单「粘贴」项（独立链，clipboardText 直写）好使；菜单项点击清焦后
//     下一帧焦点回网格（bug#596），菜单用后 Ctrl+V 仍可达。
//
// 剪贴板为真实系统剪贴板：probe 写入哨兵串，跑完即被后续剪贴板操作覆盖，
// 与其他 probe 的截图/点击同属开发机操作。
//
// 退出码：0 全过 / 1 有失败 / 77 无显示环境（probe_harness 金丝雀直接 exit 77）。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）

#include "module_terminal/module_terminal.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// app:: 层实现随 dsl_app_impl.h 自给（glfw_app_main.cpp 只编进主程序）；
// 探针直驱模块 compose 不走 app::compose，空实现仅为满足链接。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const app::DslAppConfig config =
        DslAppConfig{}.title("devdesk_term_paste_probe");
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

// 记录型假会话：write(bytes, n, paste) 全量入账（字节 + paste 标志）。
class PasteFakeHandle : public platform::TerminalSessionHandle {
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

class PasteFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize& size, const std::string&) override {
        auto handle = std::make_unique<PasteFakeHandle>();
        handle->frame.rows = size.rows;
        handle->frame.cols = size.cols;
        handle->frame.cursorRow = 0;
        handle->frame.cursorCol = 0;
        last = handle.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(handle));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return nullptr; }

    PasteFakeHandle* last = nullptr;
};

bool hasWrite(const PasteFakeHandle& h, const std::string& bytes, bool paste) {
    for (const auto& w : h.writes) {
        if (w.first == bytes && w.second == paste) return true;
    }
    return false;
}

bool anyLeak16(const PasteFakeHandle& h) {
    for (const auto& w : h.writes) {
        if (w.first.find('\x16') != std::string::npos) return true;
    }
    return false;
}

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;  // 无显示环境已在内部 exit(77)
    auto window = probe::makeWindow("term_paste_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 1;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);

    PasteFakeBackend backend;
    terminal::TerminalModule mod(&backend);
    mod.controllerForTest().startSession();
    if (backend.last == nullptr) {
        std::cout << "FAIL 假会话未建立\n";
        probe::terminateWindowBackend();
        return 1;
    }
    // 与 main.cpp 全局键兜底同构的接线（无焦点键 → Router → 模块；探针内终端即
    // 当前页，Router 按页择模块这一步由探针直连等价）。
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

    // ── 基线：模块 compose 可跑、会话在位 ──
    composeFrame();
    check(uiPtr != nullptr && mod.sessionCount() == 1, "B0 模块 compose 可跑且会话在位");

    constexpr const char* kSentinel = "PASTE_SENTINEL_569\n";
    const float cx = kW * 0.5f;
    const float cy = kH * 0.5f;

    // ── U. 进页未点网格 Ctrl+V（报障主场景；bug#596 起首帧即回焦网格，走聚焦通道）──
    core::window::setClipboardText(kSentinel);  // GLFW 实现内部取当前上下文
    probe::queueKey(window, runtime, GLFW_KEY_V, core::KeyAction::Press,
                    GLFW_MOD_CONTROL | GLFW_MOD_SUPER);
    probe::queueKey(window, runtime, GLFW_KEY_V, core::KeyAction::Release,
                    GLFW_MOD_CONTROL | GLFW_MOD_SUPER);
    composeFrame();
    check(hasWrite(*backend.last, kSentinel, true),
          "U0 进页未点网格 Ctrl+V → 粘贴送达 PTY（哨兵+paste=true）");
    check(!anyLeak16(*backend.last), "U1 全链零 \\x16（keyencoder C0 泄漏已由页闸拦截）");

    // ── F. 网格聚焦后 Ctrl+V：EUI pasteText 通道送达 + 页闸吞键 ──
    probe::click(window, runtime, cx, cy);
    composeFrame();
    const bool focused = uiPtr != nullptr && uiPtr->isFocused("term.input");
    check(focused, "F0 点击网格 → term.input 获焦");
    const std::size_t beforeF = backend.last->writes.size();
    probe::queueKey(window, runtime, GLFW_KEY_V, core::KeyAction::Press,
                    GLFW_MOD_CONTROL | GLFW_MOD_SUPER);
    probe::queueKey(window, runtime, GLFW_KEY_V, core::KeyAction::Release,
                    GLFW_MOD_CONTROL | GLFW_MOD_SUPER);
    composeFrame();
    check(backend.last->writes.size() == beforeF + 1 &&
              hasWrite(*backend.last, kSentinel, true),
          "F1 聚焦后 Ctrl+V → EUI pasteText 通道粘贴一次（哨兵+paste=true）");
    check(!anyLeak16(*backend.last),
          "F2 聚焦后 Ctrl+V 零 \\x16（页闸吞键，无 keyencoder C0 泄漏）");

    // ── C. 其他 Ctrl 组合不受页闸影响：Ctrl+L 仍编 \x0c ──
    // 注入用纯 CONTROL：Ctrl+L 是终端语义键，真实平台无 Ctrl+Super 同按组合——
    // 双修饰嵌合会撞 keyencoder 的 super 门禁（mac Cmd 不进终端键流）按设计被拒。
    const std::size_t beforeC = backend.last->writes.size();
    probe::queueKey(window, runtime, GLFW_KEY_L, core::KeyAction::Press,
                    GLFW_MOD_CONTROL);
    probe::queueKey(window, runtime, GLFW_KEY_L, core::KeyAction::Release,
                    GLFW_MOD_CONTROL);
    composeFrame();
    check(backend.last->writes.size() == beforeC + 1 &&
              hasWrite(*backend.last, "\x0c", false),
          "C0 Ctrl+L 仍走 C0 编码 \\x0c（页闸不过度吞键）");

    // ── M. 右键菜单「粘贴」项（独立链）+ 菜单项点击后焦点回网格（bug#596）──
    probe::click(window, runtime, cx, cy, core::PointerButton::Right);
    composeFrame();
    const core::dsl::Element* pasteItem = uiPtr ? uiPtr->find("term.ctx.level.0.item.1")
                                                : nullptr;
    check(pasteItem != nullptr, "M0 右键菜单打开且「粘贴」项在位（term.ctx.level.0.item.1）");
    if (pasteItem != nullptr) {
        const float mx = pasteItem->frame.x + pasteItem->frame.width * 0.5f;
        const float my = pasteItem->frame.y + pasteItem->frame.height * 0.5f;
        probe::click(window, runtime, mx, my);
        composeFrame();
        check(hasWrite(*backend.last, kSentinel, true),
              "M1 菜单「粘贴」项 → 剪贴板直写（右键独立链好使——报障分叉实证）");
        check(uiPtr != nullptr && uiPtr->find("term.ctx") == nullptr,
              "M2 点「粘贴」后菜单关闭");
        check(uiPtr != nullptr && uiPtr->isFocused("term.input"),
              "M3 菜单项点击清焦后焦点回网格（bug#596：无文本入口在用时恒回网格）");
        // 菜单用后 Ctrl+V 仍要可达且只粘贴一次（聚焦通道）
        const std::size_t beforeM = backend.last->writes.size();
        probe::queueKey(window, runtime, GLFW_KEY_V, core::KeyAction::Press,
                        GLFW_MOD_CONTROL | GLFW_MOD_SUPER);
        probe::queueKey(window, runtime, GLFW_KEY_V, core::KeyAction::Release,
                        GLFW_MOD_CONTROL | GLFW_MOD_SUPER);
        composeFrame();
        check(backend.last->writes.size() == beforeM + 1 &&
                  hasWrite(*backend.last, kSentinel, true),
              "M4 回焦后 Ctrl+V → 粘贴一次（菜单用后输入链闭合）");
    }

    bool passed = g_failures == 0;
    if (!probe::captureIfRequested(args, window, runtime, &passed)) {
        passed = false;
    }
    probe::terminateWindowBackend();
    if (g_failures > 0) {
        std::cout << "term_paste_probe: " << g_failures << " 项断言失败\n";
    }
    return passed ? 0 : 1;
}
