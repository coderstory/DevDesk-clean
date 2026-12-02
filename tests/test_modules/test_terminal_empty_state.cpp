// tests/test_modules/test_terminal_empty_state.cpp
// need#511：终端「零会话」空态。三件事：
//   ① 进页不再自动建会话（空态成为默认第一印象）；
//   ② 空态三变体（0 目录 / 1 目录 / 4 目录折「查看全部 n 个目录…」）按设计文档
//      §4 的坐标落地——断言关键节点存在与几何，防坐标自由发挥；
//   ③ ⌘T / Ctrl+T 新建会话。
// 几何基准 = 设计文档 fontScale 1.00：卡宽 440、变体①H=264、变体②H(r)=281+36r。
#include "doctest.h"
#include "test_support.h"

#include "module_terminal/module_terminal.h"
#include "module_terminal/terminal_page.h"
#include "module_terminal/terminal_session_controller.h"
#include "module_terminal/terminal_settings.h"

#include "core/theme.h"

#include <eui/dsl_base.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace {

class EmptyFakeHandle : public platform::TerminalSessionHandle {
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
    platform::TerminalFrame poll() override { return {}; }
    int pendingGeneration() override { return 0; }
    int scrollbackCount() override { return 0; }
    bool scrollbackLine(int, std::string&) override { return false; }
    bool selectionText(int, int, int, int, std::string&) override { return false; }
};

class EmptyFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&,
        const std::string&) override {
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::make_unique<EmptyFakeHandle>());
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return ""; }
};

bool near(float a, float b) { return std::fabs(a - b) <= 0.51f; }

// 无头 compose 一帧（空态纯静态，一帧即终态）
void composeEmpty(eui::Ui& ui, terminal::TerminalPage& page,
                  terminal::SessionController& ctrl, terminal::TerminalSettings& settings,
                  float w, float h) {
    eui::Screen screen;
    screen.width = w;
    screen.height = h;
    ui.begin("term_empty");
    page.compose(ui, screen, ctrl,
                 [](const uint8_t*, int32_t) {}, [](const std::string&, bool) {},
                 [](const std::string&) {}, settings);
    ui.end();
    ui.layout(screen.width, screen.height);
}

} // namespace

// ① 零会话进页不建会话：onStart / onPageEnter 之后 controller 仍为 0（need#511 A 段）
REGISTER_TEST(terminalEmptyStateNoAutoSession,
              "terminal empty: 进页零会话不建会话（need#511）", {
    EmptyFakeBackend backend;
    terminal::TerminalModule m(&backend);
    DOCTEST_CHECK(m.sessionCount() == 0);
    m.onStart();
    m.onPageEnter();
    DOCTEST_CHECK(m.sessionCount() == 0);
    m.onStop();
    return true;
})

// ② 空态三变体：节点存在性 + 卡/行几何（设计文档 §4.2/§4.3）
REGISTER_TEST(terminalEmptyStateVariants,
              "terminal empty: 三变体节点与几何（0/1/4 目录，need#511）", {
    core::theme::setFontScale(1.0f);  // 设计文档 §4.1 基准档
    const float W = 800.0f;   // 最小窗内容区宽（页宽）
    const float H = 600.0f;   // 页高（标题条之外）
    const float gridTop = 44.0f;
    const float bodyH = H - gridTop;

    EmptyFakeBackend backend;
    terminal::SessionController ctrl;
    ctrl.setBackend(&backend);

    // —— 变体①：0 目录（卡 440×264）——
    {
        terminal::TerminalSettings s;
        terminal::TerminalPage page;
        eui::Ui ui;
        composeEmpty(ui, page, ctrl, s, W, H);
        const auto* card = ui.find("term.empty.card");
        DOCTEST_REQUIRE(card != nullptr);
        DOCTEST_CHECK(near(card->frame.width, 440.0f));
        DOCTEST_CHECK(near(card->frame.height, 264.0f));
        DOCTEST_CHECK(near(card->frame.x, (W - 440.0f) * 0.5f));
        DOCTEST_CHECK(near(card->frame.y, gridTop + (bodyH - 264.0f) * 0.5f));
        DOCTEST_CHECK(ui.find("term.empty.icon.bg") != nullptr);
        DOCTEST_CHECK(ui.find("term.empty.title") != nullptr);
        DOCTEST_CHECK(ui.find("term.empty.guide") != nullptr);
        DOCTEST_CHECK(ui.find("term.empty.new") != nullptr);      // UI driver 契约
        DOCTEST_CHECK(ui.find("term.empty.new.bg") != nullptr);
        DOCTEST_CHECK(ui.find("term.empty.caption") != nullptr);
        DOCTEST_CHECK(ui.find("term.empty.addDir") != nullptr);
        // 变体①不显示目录段/页脚（§7.1）
        DOCTEST_CHECK(ui.find("term.empty.divider") == nullptr);
        DOCTEST_CHECK(ui.find("term.empty.home") == nullptr);
    }

    // —— 变体② n=1：卡 440×317，单行带默认徽标，页脚 y=281 ——
    {
        terminal::TerminalSettings s;
        s.startupDirs = {"/tmp/proj-a"};
        s.startupDir = "/tmp/proj-a";
        terminal::TerminalPage page;
        eui::Ui ui;
        composeEmpty(ui, page, ctrl, s, W, H);
        const auto* card = ui.find("term.empty.card");
        DOCTEST_REQUIRE(card != nullptr);
        DOCTEST_CHECK(near(card->frame.height, 317.0f));
        const auto* row0 = ui.find("term.empty.dirs.row.0");
        DOCTEST_REQUIRE(row0 != nullptr);
        DOCTEST_CHECK(near(row0->frame.width, 392.0f));
        DOCTEST_CHECK(near(row0->frame.height, 36.0f));
        DOCTEST_CHECK(near(row0->frame.y, card->frame.y + 233.0f));
        DOCTEST_CHECK(ui.find("term.empty.dirs.row.0.badge") != nullptr);
        DOCTEST_CHECK(ui.find("term.empty.dirs.row.1") == nullptr);
        const auto* home = ui.find("term.empty.home");
        DOCTEST_REQUIRE(home != nullptr);
        DOCTEST_CHECK(near(home->frame.y, card->frame.y + 281.0f));
        DOCTEST_CHECK(ui.find("term.empty.shortcut") != nullptr);  // R2 保留
    }

    // —— 变体② n=4：卡恒 389，前 2 行 + 「查看全部 4 个目录…」 ——
    {
        terminal::TerminalSettings s;
        s.startupDirs = {"/tmp/a", "/tmp/b", "/tmp/c", "/tmp/d"};
        s.startupDir = "/tmp/a";
        terminal::TerminalPage page;
        eui::Ui ui;
        composeEmpty(ui, page, ctrl, s, W, H);
        const auto* card = ui.find("term.empty.card");
        DOCTEST_REQUIRE(card != nullptr);
        DOCTEST_CHECK(near(card->frame.height, 389.0f));  // 卡高不随 n 增长
        DOCTEST_CHECK(ui.find("term.empty.dirs.row.0") != nullptr);
        DOCTEST_CHECK(ui.find("term.empty.dirs.row.1") != nullptr);
        DOCTEST_CHECK(ui.find("term.empty.dirs.row.2") == nullptr);
        const auto* more = ui.find("term.empty.dirs.more");
        DOCTEST_REQUIRE(more != nullptr);
        DOCTEST_CHECK(near(more->frame.y, card->frame.y + 233.0f + 72.0f));
        const auto* moreLabel = ui.find("term.empty.dirs.more.label");
        DOCTEST_REQUIRE(moreLabel != nullptr);
        DOCTEST_CHECK(moreLabel->text == "查看全部 4 个目录…");
    }

    core::theme::setFontScale(1.0f);
    return true;
})

// ③ ⌘T / Ctrl+T 新建会话（模块级通道；空态无网格焦点时走这里）
REGISTER_TEST(terminalEmptyStateShortcutNew,
              "terminal empty: ⌘T/Ctrl+T 新建会话（need#511 R3）", {
    EmptyFakeBackend backend;
    terminal::TerminalModule m(&backend);
    m.onStart();
    m.onPageEnter();
    DOCTEST_REQUIRE(m.sessionCount() == 0);

    eui::KeyEvent ev;
    ev.key = eui::InputKey::T;
    ev.action = eui::KeyAction::Press;
    test_support::setShortcutModifier(ev.modifiers);
    DOCTEST_CHECK(m.onKeyEvent(ev));
    DOCTEST_CHECK(m.sessionCount() == 1);

    m.onStop();
    return true;
})

REGISTER_TEST(terminalContextMenuEscAndDismiss,
              "terminal ctx: P1-2 右键菜单 Esc 关闭且不写终端 + 点外 onPress 关闭", {
    EmptyFakeBackend backend;
    terminal::SessionController ctrl;
    ctrl.setBackend(&backend);
    DOCTEST_REQUIRE(ctrl.startSession() == 0);

    terminal::TerminalPage page;
    terminal::TerminalSettings settings;
    eui::Screen screen;
    screen.width = 960.0f;
    screen.height = 640.0f;

    std::string writtenBytes;
    auto composePage = [&](eui::Ui& ui, const char* tag) {
        ui.begin(tag);
        page.compose(
            ui, screen, ctrl,
            [&](const uint8_t* bytes, int32_t n) {
                writtenBytes.append(reinterpret_cast<const char*>(bytes),
                                    static_cast<size_t>(n));
            },
            [](const std::string&, bool) {}, [](const std::string&) {}, settings);
        ui.end();
        ui.layout(screen.width, screen.height);
    };

    auto rectOf = [](const core::dsl::Element* el) -> eui::Rect {
        return eui::Rect{el->frame.x, el->frame.y, el->frame.width, el->frame.height};
    };

    // 1) 右键打开菜单
    eui::Ui ui1;
    composePage(ui1, "term_ctx_open");
    const auto* input = ui1.find("term.input");
    DOCTEST_REQUIRE(input != nullptr);
    DOCTEST_REQUIRE(input->onContextMenu != nullptr);
    eui::PointerEvent ctxEv{};
    ctxEv.x = 200.0f;
    ctxEv.y = 200.0f;
    ctxEv.button = eui::PointerButton::Right;
    input->onContextMenu(ctxEv, rectOf(input));
    DOCTEST_CHECK(page.ctxMenuOpen());

    // 2) 菜单打开时 Esc 在画布获焦路径被消费关闭，且不向终端写入 \x1b
    eui::Ui ui2;
    composePage(ui2, "term_ctx_shown");
    DOCTEST_REQUIRE(ui2.find("term.ctx") != nullptr);
    const auto* input2 = ui2.find("term.input");
    DOCTEST_REQUIRE(input2 != nullptr);
    DOCTEST_REQUIRE(input2->onKeyEvent != nullptr);
    eui::KeyEvent esc{};
    esc.key = eui::InputKey::Escape;
    esc.action = eui::KeyAction::Press;
    DOCTEST_CHECK(input2->onKeyEvent(esc));
    DOCTEST_CHECK_FALSE(page.ctxMenuOpen());
    DOCTEST_CHECK(writtenBytes.empty());

    // 3) 再次打开菜单 → 点外 dismiss 层 onPress（含右键）立即关闭
    input2->onContextMenu(ctxEv, rectOf(input2));
    DOCTEST_REQUIRE(page.ctxMenuOpen());
    eui::Ui ui3;
    composePage(ui3, "term_ctx_dismiss");
    const auto* dismiss = ui3.find("term.ctx.dismiss");
    DOCTEST_REQUIRE(dismiss != nullptr);
    DOCTEST_REQUIRE(dismiss->onPress != nullptr);
    DOCTEST_CHECK(dismiss->acceptedButtons.contains(eui::PointerButton::Right));
    dismiss->onPress(ctxEv, rectOf(dismiss));
    DOCTEST_CHECK_FALSE(page.ctxMenuOpen());
    return true;
})
