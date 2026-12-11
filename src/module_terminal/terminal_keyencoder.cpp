// src/module_terminal/terminal_keyencoder.cpp — xterm 风格键表。
// 修饰变体用 CSI 1;<m> 形（m=1+位和：2=shift 3=alt 4=shift+alt 5=ctrl …）。
#include "terminal_keyencoder.h"

namespace terminal {

namespace {

// CSI 修饰参数 m = 1 + shift(1) + alt(2) + ctrl(4)（super 在入口已拒）
int modifierParam(const eui::KeyModifiers& mods) {
    int m = 1;
    if (mods.shift) m += 1;
    if (mods.alt) m += 2;
    if (mods.control) m += 4;
    return m;
}

// CSI 字母键（方向系）修饰变体：\x1b[1;<m><ch>
void csiArrow(char ch, const eui::KeyModifiers& mods, std::string& out) {
    const int m = modifierParam(mods);
    if (m == 1) {
        out += "\x1b[";
        out += ch;
    } else {
        out += "\x1b[1;" + std::to_string(m) + ch;
    }
}

void csiTilde(int n, const eui::KeyModifiers& mods, std::string& out) {
    const int m = modifierParam(mods);
    out += "\x1b[";
    out += std::to_string(n);
    if (m != 1) out += ";" + std::to_string(m);
    out += '~';
}

// F1-F4：无修饰走 SS3（\x1bOP）；带修饰转 xterm CSI 1;<m>P..S
void ss3Function(char ch, const eui::KeyModifiers& mods, std::string& out) {
    const int m = modifierParam(mods);
    if (m == 1) {
        out += "\x1bO";
        out += ch;
    } else {
        out += "\x1b[1;" + std::to_string(m) + ch;
    }
}

// Alt+标点的 xterm meta 字符（未启用 kitty 键盘协议，保留传统 ESC 前缀形态）
char altPunctChar(eui::InputKey key) {
    using IK = eui::InputKey;
    switch (key) {
        case IK::Space: return ' ';
        case IK::Apostrophe: return '\'';
        case IK::Comma: return ',';
        case IK::Minus: return '-';
        case IK::Period: return '.';
        case IK::Slash: return '/';
        case IK::Semicolon: return ';';
        case IK::Equal: return '=';
        case IK::LeftBracket: return '[';
        case IK::Backslash: return '\\';
        case IK::RightBracket: return ']';
        case IK::GraveAccent: return '`';
        default: return 0;
    }
}

// kitty 键盘协议的功能键码点（kitty keyboard-protocol 规范表）。
int kittyFunctionalCodepoint(eui::InputKey key) {
    using IK = eui::InputKey;
    switch (key) {
        case IK::Enter:
        case IK::NumpadEnter: return 13;
        case IK::Tab: return 9;
        case IK::Backspace: return 127;
        case IK::Escape: return 27;
        case IK::Insert: return 57348;
        case IK::Delete: return 57349;
        case IK::Left: return 57350;
        case IK::Right: return 57351;
        case IK::Up: return 57352;
        case IK::Down: return 57353;
        case IK::PageUp: return 57354;
        case IK::PageDown: return 57355;
        case IK::Home: return 57356;
        case IK::End: return 57357;
        default: return 0;
    }
}

// 可打印键的基码点（kitty 用「未加修饰的键位码点」，shift 只进修饰位）。
int printableCodepoint(eui::InputKey key) {
    using IK = eui::InputKey;
    if (key >= IK::A && key <= IK::Z)
        return 'a' + static_cast<int>(key) - static_cast<int>(IK::A);
    if (key >= IK::Digit0 && key <= IK::Digit9)
        return '0' + static_cast<int>(key) - static_cast<int>(IK::Digit0);
    switch (key) {
        case IK::Space: return 32;
        case IK::Apostrophe: return '\'';
        case IK::Comma: return ',';
        case IK::Minus: return '-';
        case IK::Period: return '.';
        case IK::Slash: return '/';
        case IK::Semicolon: return ';';
        case IK::Equal: return '=';
        case IK::LeftBracket: return '[';
        case IK::Backslash: return '\\';
        case IK::RightBracket: return ']';
        case IK::GraveAccent: return '`';
        default: return 0;
    }
}

// CSI u：`ESC [ <码点> [; <mods>] u`，mods==1 省略（kitty 默认值）。
void csiU(int code, const eui::KeyModifiers& mods, std::string& out) {
    const int m = modifierParam(mods);
    out += "\x1b[";
    out += std::to_string(code);
    if (m != 1) out += ";" + std::to_string(m);
    out += 'u';
}

// disambiguate 置位时的编码面：功能键恒 CSI u；可打印键仅在带 ctrl/alt 时（纯文本
// 走 TextInputEvent 通道，不经本表）。
bool encodeKittyKey(eui::InputKey key, const eui::KeyModifiers& mods, std::string& out) {
    const int fn = kittyFunctionalCodepoint(key);
    if (fn != 0) {
        csiU(fn, mods, out);
        return true;
    }
    if (!mods.control && !mods.alt) return false;
    const int cp = printableCodepoint(key);
    if (cp == 0) return false;
    csiU(cp, mods, out);
    return true;
}

} // namespace

bool encodeKey(eui::InputKey key, const eui::KeyModifiers& mods, std::string& bytes,
               int keyboardProtocolFlags) {
    using IK = eui::InputKey;
    // Cmd 系统快捷键（复制/粘贴/切换）不进终端
    if (mods.super) return false;

    // kitty 键盘协议（应用经 CSI > u 开启）：可歧义按键改 CSI u，其余回传统序列
    if ((keyboardProtocolFlags & kKeyboardProtocolDisambiguate) != 0 &&
        encodeKittyKey(key, mods, bytes)) {
        return true;
    }

    switch (key) {
        case IK::Enter:
        case IK::NumpadEnter:
            if (mods.alt) bytes += "\x1b\r"; // Alt+Enter = meta+CR
            else bytes += '\r';
            return true;
        case IK::Tab:
            if (!mods.shift) {
                bytes += '\t';
            } else {
                // Shift+Tab = CBT；带 ctrl/alt 时保留修饰参数（CSI 1;<m>Z）
                const int m = modifierParam(mods);
                bytes += "\x1b[";
                if (m > 2) bytes += "1;" + std::to_string(m);
                bytes += 'Z';
            }
            return true;
        case IK::Backspace:
            bytes += '\x7f';
            return true;
        case IK::Escape:
            bytes += '\x1b';
            return true;
        case IK::Delete:
            csiTilde(3, mods, bytes);
            return true;
        case IK::Insert:
            csiTilde(2, mods, bytes);
            return true;
        case IK::Home:
            csiArrow('H', mods, bytes);
            return true;
        case IK::End:
            csiArrow('F', mods, bytes);
            return true;
        case IK::PageUp:
            csiTilde(5, mods, bytes);
            return true;
        case IK::PageDown:
            csiTilde(6, mods, bytes);
            return true;
        case IK::Up:
            csiArrow('A', mods, bytes);
            return true;
        case IK::Down:
            csiArrow('B', mods, bytes);
            return true;
        case IK::Right:
            csiArrow('C', mods, bytes);
            return true;
        case IK::Left:
            csiArrow('D', mods, bytes);
            return true;
        case IK::F1: ss3Function('P', mods, bytes); return true;
        case IK::F2: ss3Function('Q', mods, bytes); return true;
        case IK::F3: ss3Function('R', mods, bytes); return true;
        case IK::F4: ss3Function('S', mods, bytes); return true;
        case IK::F5: csiTilde(15, mods, bytes); return true;
        case IK::F6: csiTilde(17, mods, bytes); return true;
        case IK::F7: csiTilde(18, mods, bytes); return true;
        case IK::F8: csiTilde(19, mods, bytes); return true;
        case IK::F9: csiTilde(20, mods, bytes); return true;
        case IK::F10: csiTilde(21, mods, bytes); return true;
        case IK::F11: csiTilde(23, mods, bytes); return true;
        case IK::F12: csiTilde(24, mods, bytes); return true;
        default: break;
    }

    // Ctrl+字母/符号 → C0 控制码（Ctrl+I/J/M 与 Tab/Enter/Return 同码，直出等价值）
    // bug510：Ctrl+Shift+字母同样走本分支（Win 终端习惯键；C/V 的剪贴板分派在
    // encodeCtrlC / EUI 粘贴通道先拦截，不会落到这里）
    if (mods.control) {
        char base = 0;
        if (key >= IK::A && key <= IK::Z) base = 'A' + static_cast<char>(key) - static_cast<char>(IK::A);
        else if (key == IK::Space) base = '@';
        else if (key == IK::LeftBracket) base = '[';
        else if (key == IK::RightBracket) base = ']';
        else if (key == IK::Backslash) base = '\\';
        else if (key == IK::Slash) base = '/';
        else if (key == IK::Minus) base = '_';
        else if (key == IK::GraveAccent) base = '`';
        if (base != 0) {
            bytes += static_cast<char>(base & 0x1f);
            return true;
        }
    }
    // Alt+字母/标点 → ESC 前缀（xterm meta）。字母按 shift 产出实际大小写字符。
    if (mods.alt) {
        char ch = 0;
        if (key >= IK::A && key <= IK::Z) {
            const char base = mods.shift ? 'A' : 'a';
            ch = static_cast<char>(base + static_cast<char>(key) - static_cast<char>(IK::A));
        } else {
            ch = altPunctChar(key);
        }
        if (ch != 0) {
            bytes += '\x1b';
            bytes += ch;
            return true;
        }
    }
    return false; // 可打印字符/IME 文本走 TextInputEvent
}

bool encodeCtrlC(const platform::TerminalKeyConventions& conv, bool hasSelection, bool shift,
                 std::string& bytes) {
    // bug510：win 惯例下 Ctrl+Shift+C 与 Ctrl+C 同分支（有选区即复制）；mac 惯例
    // （conv.ctrlCIsCopy=false）不受 Shift 影响，Ctrl+Shift+C 仍恒 （P2-2 锚）
    (void)shift;
    if (conv.ctrlCIsCopy && hasSelection) return true; // 宿主走复制，不发字节
    bytes.assign(1, '\x03'); // ETX 中断（Ctrl+C / Ctrl+Shift+C 恒 keyencoder 语义，P2-2）
    return false;
}

} // namespace terminal
