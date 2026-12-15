// bug#667：子进程 OSC 10/11 改写动态默认色的消费解算（resolveGridDynColors 纯函数）。
// 防的回归：TUI（Claude Code 等）OSC 11 改写底色后画布/默认前景不换色（答≠画），
// 或未改写/Windows 帧误把宿主色板顶掉。
#include "doctest.h"

#include <cmath>

#include "module_terminal/terminal_page.h"

namespace {

// 与实现 colorOfRgb 同式（同表达式 → 位级相等，可直接 == 断言）
float chan(uint32_t v, int shift) {
    return static_cast<float>((v >> shift) & 0xff) / 255.0f;
}

bool colorEq(const core::Color& a, const core::Color& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

} // namespace

REGISTER_TEST(terminal_dyn_colors_default_frame,
              "terminal dyn colors: 未改写帧 → 宿主口径原样（bug#667）", {
    platform::TerminalFrame frame;  // dyn 字段全缺省（Windows libvterm 路径形态）
    const core::Color fg{0.2f, 0.3f, 0.4f, 1.0f};
    const core::Color bg{0.9f, 0.8f, 0.7f, 1.0f};
    const terminal::DynGridColors out = terminal::resolveGridDynColors(frame, fg, bg);
    DOCTEST_CHECK(colorEq(out.fg, fg));
    DOCTEST_CHECK(colorEq(out.bg, bg));
    DOCTEST_CHECK_FALSE(out.bgOverridden);
    return true;
})

REGISTER_TEST(terminal_dyn_colors_child_overrides,
              "terminal dyn colors: OSC 10/11 改写 → 换子进程值、未改写侧保持（bug#667）", {
    const core::Color fg{0.2f, 0.3f, 0.4f, 1.0f};
    const core::Color bg{0.9f, 0.8f, 0.7f, 1.0f};
    // 只改写底色（Claude Code 形态：OSC 11 深底 + 前景不动）
    {
        platform::TerminalFrame frame;
        frame.dynBg = 0x405060;
        frame.dynBgOverridden = 1;
        const terminal::DynGridColors out = terminal::resolveGridDynColors(frame, fg, bg);
        DOCTEST_CHECK_TRUE(out.bgOverridden);
        DOCTEST_CHECK_EQ(out.bg.r, chan(0x405060, 16));
        DOCTEST_CHECK_EQ(out.bg.g, chan(0x405060, 8));
        DOCTEST_CHECK_EQ(out.bg.b, chan(0x405060, 0));
        DOCTEST_CHECK_EQ(out.bg.a, 1.0f);
        DOCTEST_CHECK(colorEq(out.fg, fg));  // 未改写侧保持宿主口径
    }
    // 双侧改写
    {
        platform::TerminalFrame frame;
        frame.dynFg = 0xAABBCC;
        frame.dynFgOverridden = 1;
        frame.dynBg = 0x112233;
        frame.dynBgOverridden = 1;
        const terminal::DynGridColors out = terminal::resolveGridDynColors(frame, fg, bg);
        DOCTEST_CHECK_EQ(out.fg.r, chan(0xAABBCC, 16));
        DOCTEST_CHECK_EQ(out.fg.b, chan(0xAABBCC, 0));
        DOCTEST_CHECK_EQ(out.bg.g, chan(0x112233, 8));
        DOCTEST_CHECK_TRUE(out.bgOverridden);
    }
    return true;
})
