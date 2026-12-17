// bug#667 Windows 半边：libvterm 后端的 OSC 10/11 动态默认色能力。
// mac 侧同款契约见 test_terminal_swift_seed.cpp（Corta state.dynamicColors）；本文件
// 钉 Windows 侧三件事，缺任一 omp/claude 等 TUI 就会按「假定深色背景」挑配色，
// 亮色画布上出现浅灰不可读字 / 深色块发黑（用户 2026-12-17 实测）：
//   ① 查询必答，且答的就是宿主播种的实际色（xterm 口径 rgb:RRRR/GGGG/BBBB）
//   ② 播种要同步 translateColor 的规范化基线（缓存不刷新 → 显式色误判/漏判）
//   ③ 子进程 OSC 10/11 改写后 frame.dyn* 读回，且 answer 与渲染同源
#include "doctest.h"

#include <cstdint>
#include <string>

#include "platform/terminal/terminal_vterm_core.h"

namespace {

constexpr uint32_t kRgb(uint8_t r, uint8_t g, uint8_t b) {
    return 0x02000000u | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
}

std::string ask(platform::VtermCore& core, const std::string& seq) {
    std::string reply;
    core.feed(reinterpret_cast<const uint8_t*>(seq.data()), int32_t(seq.size()), &reply);
    return reply;
}

void feed(platform::VtermCore& core, const std::string& seq) {
    core.feed(reinterpret_cast<const uint8_t*>(seq.data()), int32_t(seq.size()), nullptr);
}

const platform::TerminalCell& cellAt(const platform::TerminalFrame& f, int row, int col) {
    return f.cells[size_t(row) * f.cols + col];
}

} // namespace

REGISTER_TEST(vtermOscDynamicColorQueryAnswersSeed,
              "vterm core: OSC 10/11 查询答宿主播种实际色（ST/BEL 双终结，bug#667）", {
    platform::VtermCore core(4, 40);
    // 亮色画布：fg=0x1F2937 bg=0xFAFCFB（terminal 页亮色色板实值）
    core.setDefaultColors(0x1F2937, 0xFAFCFB, false);

    // xterm 口径：每 8 位通道翻倍成 16 位
    DOCTEST_CHECK_EQ(ask(core, "\x1b]11;?\x1b\\"),
                     std::string("\x1b]11;rgb:fafa/fcfc/fbfb\x1b\\"));
    DOCTEST_CHECK_EQ(ask(core, "\x1b]10;?\x07"),
                     std::string("\x1b]10;rgb:1f1f/2929/3737\x1b\\"));
    // BEL 终结的 11 与 ST 终结的 10 同样必答（omp 两种都发）
    DOCTEST_CHECK_EQ(ask(core, "\x1b]11;?\x07"),
                     std::string("\x1b]11;rgb:fafa/fcfc/fbfb\x1b\\"));
    DOCTEST_CHECK_EQ(ask(core, "\x1b]10;?\x1b\\"),
                     std::string("\x1b]10;rgb:1f1f/2929/3737\x1b\\"));

    // 未播种也要答（libvterm 内建默认 fg=240,240,240 / bg=黑），不能沉默
    platform::VtermCore fresh(4, 40);
    DOCTEST_CHECK_EQ(ask(fresh, "\x1b]11;?\x1b\\"),
                     std::string("\x1b]11;rgb:0000/0000/0000\x1b\\"));
    DOCTEST_CHECK_EQ(ask(fresh, "\x1b]10;?\x1b\\"),
                     std::string("\x1b]10;rgb:f0f0/f0f0/f0f0\x1b\\"));

    // 换主题重播：答案跟着换（页面每帧送，值变才重播）
    core.setDefaultColors(0xFAF9F5, 0x1A1816, true);
    DOCTEST_CHECK_EQ(ask(core, "\x1b]11;?\x1b\\"),
                     std::string("\x1b]11;rgb:1a1a/1818/1616\x1b\\"));
    return true;
})

REGISTER_TEST(vtermOscDynamicColorSeedNormalizesCells,
              "vterm core: 播种刷新规范化基线（等于新默认→kind 0，旧默认不再误判）", {
    platform::VtermCore core(3, 24);
    // 播种前先写一行：用的是 libvterm 内建默认（fg 240,240,240 / bg 黑）
    feed(core, "OLD");
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 0, 0).fg, uint32_t(0));
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 0, 0).bg, uint32_t(0));

    core.setDefaultColors(0x1F2937, 0xFAFCFB, false);
    // 播种后全量重转译：既有行仍是默认色（kind 0），不得残留旧基线的判定
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 0, 0).fg, uint32_t(0));
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 0, 0).bg, uint32_t(0));

    // 显式写出「等于新默认」的颜色 → 规范化成 kind 0（widget 才会走主题默认字色）
    feed(core, "\r\n\x1b[38;2;31;41;55m\x1b[48;2;250;252;251mNEW");
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 1, 0).fg, uint32_t(0));
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 1, 0).bg, uint32_t(0));

    // 显式写出「等于旧内建默认」的颜色 → 必须保留为真彩，不能被误当默认吞掉
    feed(core, "\r\n\x1b[0m\x1b[38;2;240;240;240m\x1b[48;2;0;0;0mOLDVAL");
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 2, 0).fg, kRgb(240, 240, 240));
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 2, 0).bg, kRgb(0, 0, 0));
    return true;
})

REGISTER_TEST(vtermOscDynamicColorChildRewrite,
              "vterm core: 子进程 OSC 10/11 改写读回 frame.dyn*，answer 与渲染同源", {
    platform::VtermCore core(4, 40);
    core.setDefaultColors(0x123456, 0xF0E1D2, false);
    {
        const auto f = core.snapshot();
        DOCTEST_CHECK_EQ(f.dynFg, 0x123456u);
        DOCTEST_CHECK_EQ(f.dynBg, 0xF0E1D2u);
        DOCTEST_CHECK_EQ(f.dynFgOverridden, uint8_t(0));
        DOCTEST_CHECK_EQ(f.dynBgOverridden, uint8_t(0));
    }

    // 子进程改背景（rgb: 形式 + ST）：flag 置位、fg 未动保持播种值
    feed(core, "\x1b]11;rgb:40/50/60\x1b\\");
    {
        const auto f = core.snapshot();
        DOCTEST_CHECK_EQ(f.dynBg, 0x405060u);
        DOCTEST_CHECK_EQ(f.dynBgOverridden, uint8_t(1));
        DOCTEST_CHECK_EQ(f.dynFg, 0x123456u);
        DOCTEST_CHECK_EQ(f.dynFgOverridden, uint8_t(0));
    }
    // 「答出的就是画出的」：查询答子进程改写值，不是播种值
    DOCTEST_CHECK_EQ(ask(core, "\x1b]11;?\x1b\\"),
                     std::string("\x1b]11;rgb:4040/5050/6060\x1b\\"));

    // 子进程改前景（#RRGGBB 形式 + BEL）
    feed(core, "\x1b]10;#abcdef\x07");
    {
        const auto f = core.snapshot();
        DOCTEST_CHECK_EQ(f.dynFg, 0xABCDEFu);
        DOCTEST_CHECK_EQ(f.dynFgOverridden, uint8_t(1));
    }
    DOCTEST_CHECK_EQ(ask(core, "\x1b]10;?\x1b\\"),
                     std::string("\x1b]10;rgb:abab/cdcd/efef\x1b\\"));

    // 非法 spec 不改色（拒答错色胜过画出不可读的黑底黑字）
    feed(core, "\x1b]11;rgbi:1.0/0.0/0.0\x1b\\");
    DOCTEST_CHECK_EQ(core.snapshot().dynBg, 0x405060u);
    feed(core, "\x1b]11;not-a-color\x07");
    DOCTEST_CHECK_EQ(core.snapshot().dynBg, 0x405060u);

    // OSC 110/111 复位回宿主播种值（不是 libvterm 内建默认）
    feed(core, "\x1b]111\x1b\\");
    {
        const auto f = core.snapshot();
        DOCTEST_CHECK_EQ(f.dynBg, 0xF0E1D2u);
        DOCTEST_CHECK_EQ(f.dynBgOverridden, uint8_t(0));
    }
    feed(core, "\x1b]110\x1b\\");
    {
        const auto f = core.snapshot();
        DOCTEST_CHECK_EQ(f.dynFg, 0x123456u);
        DOCTEST_CHECK_EQ(f.dynFgOverridden, uint8_t(0));
    }
    return true;
})

REGISTER_TEST(vtermOscDynamicColorAffectsDefaultCells,
              "vterm core: 子进程改默认色后新写的默认格按新基线规范化", {
    platform::VtermCore core(3, 24);
    core.setDefaultColors(0x1F2937, 0xFAFCFB, false);
    feed(core, "\x1b]11;rgb:20/20/20\x1b\\");
    // 改写后写默认色文本：显式等于新背景的值要归 kind 0（渲染取动态画布底）
    feed(core, "\x1b[48;2;32;32;32mX");
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 0, 0).bg, uint32_t(0));
    // 不等于新背景的显式色保留
    feed(core, "\x1b[0m\x1b[48;2;124;58;237mY");
    DOCTEST_CHECK_EQ(cellAt(core.snapshot(), 0, 1).bg, kRgb(124, 58, 237));
    return true;
})
