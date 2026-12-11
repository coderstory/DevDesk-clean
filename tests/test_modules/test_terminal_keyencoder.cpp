// 键表驱动断言（技术卡 §9）：方向键修饰变体、Enter=\r、C0 控制码、F 键、SS3、
// 可打印键/修饰键单按/Cmd 系统键不出字节（走 TextInputEvent 通道）。纯函数零 IO。
#include "doctest.h"
#include "module_terminal/terminal_keyencoder.h"

namespace {
eui::KeyModifiers mods(bool ctrl = false, bool alt = false, bool shift = false,
                       bool super = false) {
    eui::KeyModifiers m;
    m.control = ctrl;
    m.alt = alt;
    m.shift = shift;
    m.super = super;
    return m;
}
}

// 基础/方向/编辑/F/Ctrl 键的表驱动（原 5 条同形用例合并；每行的「键+修饰 → 期望字节」
// 判据原样保留）。纯函数零 IO。
REGISTER_TEST(keyencoderTable,
              "terminal keyencoder: 基础键/方向键/编辑键/F 键/Ctrl 组合的表驱动", {
    struct Row {
        eui::InputKey key;
        eui::KeyModifiers mods;
        const char* expect;
    };
    const Row rows[] = {
        {eui::InputKey::Enter, mods(), "\r"},
        {eui::InputKey::Backspace, mods(), "\x7f"},
        {eui::InputKey::Escape, mods(), "\x1b"},
        {eui::InputKey::Tab, mods(), "\t"},
        {eui::InputKey::Tab, mods(false, false, true), "\x1b[Z"},
        {eui::InputKey::Up, mods(), "\x1b[A"},
        {eui::InputKey::Down, mods(), "\x1b[B"},
        {eui::InputKey::Right, mods(), "\x1b[C"},
        {eui::InputKey::Left, mods(), "\x1b[D"},
        {eui::InputKey::Up, mods(true, false, false), "\x1b[1;5A"},
        {eui::InputKey::Left, mods(false, false, true), "\x1b[1;2D"},
        {eui::InputKey::Right, mods(true, true, false), "\x1b[1;7C"},
        {eui::InputKey::Home, mods(), "\x1b[H"},
        {eui::InputKey::End, mods(), "\x1b[F"},
        {eui::InputKey::PageUp, mods(), "\x1b[5~"},
        {eui::InputKey::PageDown, mods(), "\x1b[6~"},
        {eui::InputKey::Delete, mods(true), "\x1b[3;5~"},
        {eui::InputKey::F1, mods(), "\x1bOP"},
        {eui::InputKey::F4, mods(), "\x1bOS"},
        {eui::InputKey::F5, mods(), "\x1b[15~"},
        {eui::InputKey::F12, mods(), "\x1b[24~"},
        {eui::InputKey::C, mods(true), "\x03"},
        {eui::InputKey::D, mods(true), "\x04"},
        {eui::InputKey::L, mods(true), "\x0c"},
        {eui::InputKey::LeftBracket, mods(true), "\x1b"},
    };
    for (const Row& row : rows) {
        std::string out;
        DOCTEST_CHECK(terminal::encodeKey(row.key, row.mods, out));
        DOCTEST_CHECK_EQ(out, std::string(row.expect));
    }
    return true;
})

REGISTER_TEST(keyencoderCtrlVContract,
              "terminal keyencoder: Ctrl+V=C0 \\x16 需页闸先拦 / Cmd+V 零字节（bug#569 锚）", {
    std::string out;
    // encodeKey 是平台无关纯表：win 粘贴主键 Ctrl+V 仍编 \x16（SYN）。真实粘贴
    // 由 EUI pasteText 通道承载，terminal_page.cpp onKeyEvent 在 encodeKey 之前
    // 吞掉 shortcut+V——本用例锁死该分工：删掉页闸会红 + 真机 Ctrl+V 往 shell
    // 泄 \x16（bash quoted-insert 语义=吞粘贴流首字节，等价「无输入」）。
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::V, mods(true), out));
    DOCTEST_CHECK(out == "\x16");
    out.clear();
    // mac 粘贴主键 Cmd+V 走 super 门禁不编键流（keyencoderSilentKeys 的 V 补充锚）
    DOCTEST_CHECK(!terminal::encodeKey(eui::InputKey::V, mods(false, false, false, true), out));
    DOCTEST_CHECK(out.empty());
    return true;
})

REGISTER_TEST(keyencoderSilentKeys,
              "terminal keyencoder: 可打印/修饰单按/Cmd 不出字节", {
    std::string out;
    DOCTEST_CHECK(!terminal::encodeKey(eui::InputKey::A, mods(), out));
    DOCTEST_CHECK(!terminal::encodeKey(eui::InputKey::LeftShift, mods(), out));
    DOCTEST_CHECK(!terminal::encodeKey(eui::InputKey::C, mods(false, false, false, true), out));
    DOCTEST_CHECK(out.empty());
    return true;
})

REGISTER_TEST(keyencoderCtrlCDuality,
              "terminal keyencoder: Ctrl+C 二象性三态（技术卡 v2 决策 4/§5）", {
    std::string out;
    const platform::TerminalKeyConventions win{.ctrlCIsCopy = true, .ctrlVIsPaste = true};
    const platform::TerminalKeyConventions mac{.ctrlCIsCopy = false, .ctrlVIsPaste = false};

    // ① mac 惯例：恒走 keyencoder 语义（\x03），与选区无关（零行为变化锚）
    DOCTEST_CHECK(!terminal::encodeCtrlC(mac, false, false, out));
    DOCTEST_CHECK(out == "\x03");
    DOCTEST_CHECK(!terminal::encodeCtrlC(mac, true, false, out));
    DOCTEST_CHECK(out == "\x03");

    // ② win 惯例 + 无选区 → \x03 中断
    DOCTEST_CHECK(!terminal::encodeCtrlC(win, false, false, out));
    DOCTEST_CHECK(out == "\x03");

    // ③ win 惯例 + 有选区 → 复制分派（bytes 保持上次值不变即"未写"，宿主走剪贴板）
    DOCTEST_CHECK(terminal::encodeCtrlC(win, true, false, out));
    DOCTEST_CHECK(out == "\x03");

    // ④ bug510：win 惯例下 Ctrl+Shift+C 有选区 → 复制（与 Ctrl+C 同分支）；
    //    无选区仍 ；mac 惯例 Shift 不影响（恒中断，P2-2 零变化锚）
    DOCTEST_CHECK(terminal::encodeCtrlC(win, true, true, out));
    DOCTEST_CHECK(!terminal::encodeCtrlC(win, false, true, out));
    DOCTEST_CHECK(out == "\x03");
    DOCTEST_CHECK(!terminal::encodeCtrlC(mac, true, true, out));
    DOCTEST_CHECK(out == "\x03");
    return true;
})

REGISTER_TEST(keyencoderCtrlShiftC0,
              "terminal keyencoder: Ctrl+Shift+字母 走 C0 分支（bug510）", {
    std::string out;
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::A, mods(true, false, true), out));
    DOCTEST_CHECK(out == "\x01");
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Z, mods(true, false, true), out));
    DOCTEST_CHECK(out == "\x1a");
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Space, mods(true, false, true), out));
    DOCTEST_CHECK(out.size() == 1 && out[0] == '\0');
    return true;
})

REGISTER_TEST(keyencoderFunctionAndTabModifiers,
              "terminal keyencoder: F1-F4 带修饰转 CSI 1;m，Shift+Tab 保留 ctrl/alt", {
    std::string out;
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::F1, mods(false, false, true), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[1;2P"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::F2, mods(false, true, false), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[1;3Q"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::F4, mods(true, true, false), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[1;7S"));
    out.clear();
    // 无修饰仍是 SS3 形态
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::F3, mods(), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1bOR"));
    out.clear();
    // Shift+Tab 裸：CBT；带 ctrl / alt 保留修饰参数
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Tab, mods(false, false, true), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[Z"));
    out.clear();
    DOCTEST_CHECK(
        terminal::encodeKey(eui::InputKey::Tab, mods(true, false, true), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[1;6Z"));
    out.clear();
    DOCTEST_CHECK(
        terminal::encodeKey(eui::InputKey::Tab, mods(false, true, true), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[1;4Z"));
    return true;
})

REGISTER_TEST(keyencoderAltMeta,
              "terminal keyencoder: Alt+Enter/标点/字母按实际字符发 ESC 前缀", {
    std::string out;
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Enter, mods(false, true), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b\r"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Slash, mods(false, true), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b/"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Period, mods(false, true), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b."));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Space, mods(false, true), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b "));
    out.clear();
    // Alt+Shift+字母 → 大写实际字符（旧实现恒小写）
    DOCTEST_CHECK(
        terminal::encodeKey(eui::InputKey::A, mods(false, true, true), out));
    DOCTEST_CHECK_EQ(out, std::string("\x1b" "A"));
    out.clear();
    // 无 Alt 的标点仍走 TextInputEvent（不编键流）
    DOCTEST_CHECK(!terminal::encodeKey(eui::InputKey::Period, mods(), out));
    DOCTEST_CHECK(out.empty());
    return true;
})

REGISTER_TEST(keyencoderKittyFunctionalKeys,
              "terminal keyencoder: kitty disambiguate 功能键 → CSI u（含修饰与跨套对照）", {
    const int kitty = terminal::kKeyboardProtocolDisambiguate;
    std::string out;
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Enter, mods(), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[13u"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Tab, mods(), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[9u"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Tab, mods(false, false, true), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[9;2u"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Escape, mods(), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[27u"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Backspace, mods(), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[127u"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Up, mods(), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[57352u"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Left, mods(false, false, false), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[57350u"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Right, mods(true), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[57351;5u"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Home, mods(), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[57356u"));
    out.clear();
    // 未置 disambiguate（仅 reportEventTypes=2）→ 维持传统序列
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Enter, mods(), out, 2));
    DOCTEST_CHECK_EQ(out, std::string("\r"));
    out.clear();
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Up, mods(), out, 2));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[A"));
    return true;
})

REGISTER_TEST(keyencoderKittyPrintableWithModifiers,
              "terminal keyencoder: kitty disambiguate 可打印+修饰 → CSI u（纯文本仍走 IME）", {
    const int kitty = terminal::kKeyboardProtocolDisambiguate;
    std::string out;
    // Ctrl+A：传统 \x01；kitty 下 base codepoint 97 + ctrl(5)
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::A, mods(true), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[97;5u"));
    out.clear();
    // Ctrl+Shift+A → 97 + mods 6
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::A, mods(true, false, true), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[97;6u"));
    out.clear();
    // Alt+P → 112 + alt(3)
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::P, mods(false, true), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[112;3u"));
    out.clear();
    // Alt+Enter → 13 + alt(3)
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Enter, mods(false, true), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[13;3u"));
    out.clear();
    // Ctrl+Space → 32 + ctrl(5)（传统是 NUL）
    DOCTEST_CHECK(terminal::encodeKey(eui::InputKey::Space, mods(true), out, kitty));
    DOCTEST_CHECK_EQ(out, std::string("\x1b[32;5u"));
    out.clear();
    // 无修饰可打印键不编码（走 TextInputEvent），与是否 kitty 无关
    DOCTEST_CHECK_FALSE(terminal::encodeKey(eui::InputKey::A, mods(), out, kitty));
    DOCTEST_CHECK(out.empty());
    // Shift-only 可打印键同走 TextInputEvent
    DOCTEST_CHECK_FALSE(terminal::encodeKey(eui::InputKey::A, mods(false, false, true), out, kitty));
    DOCTEST_CHECK(out.empty());
    return true;
})
