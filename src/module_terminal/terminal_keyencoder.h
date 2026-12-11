// KeyEvent→VT/转义字节表（技术卡 §5.4）。平台中立纯逻辑、表驱动可单测。
// 分工：可打印字符/IME 组合文本走 TextInputEvent（clue #4 同款分工），本表只编码
// 非文本键（方向/Ctrl 组合/Home-End/PgUp-Dn/F1-F12/Enter/Backspace/Delete/Tab/Esc）。
#pragma once

#include <string>

#include <eui/types.h>

#include "platform/terminal/terminal_backend.h"

namespace terminal {

// kitty 键盘协议 disambiguate 位（CSI ? u 查询值 bit0）。置位时 encodeKey 对可歧义
// 按键输出 CSI u（Enter/Tab/Esc/Backspace/方向/导航/可打印+修饰），否则传统序列。
constexpr int kKeyboardProtocolDisambiguate = 1;

// 编码一个按键事件；返回 false = 不产生字节（可打印键、修饰键单独按下、Cmd 系统快捷键）。
// bytes 追加编码结果。keyboardProtocolFlags=0（默认）= 传统 xterm 序列；bit0 置位时
// 按 kitty 协议输出 CSI u（见 terminal_backend.h keyboardProtocolFlags()）。
bool encodeKey(eui::InputKey key, const eui::KeyModifiers& mods, std::string& bytes,
               int keyboardProtocolFlags = 0);

// Ctrl+C 二象性分派（技术卡 v2 决策 4/§5，纯函数可单测）：
// win 惯例（conv.ctrlCIsCopy）且选区非空 → 返回 true、bytes 不写（宿主走复制；
// bug510 起 Ctrl+Shift+C 同分支）；其余 → 返回 false、bytes=\x03。
// mac 惯例 conv.ctrlCIsCopy=false，Ctrl+Shift+C 恒中断（P2-2 零变化锚），shift 参数保留不影响分派。
bool encodeCtrlC(const platform::TerminalKeyConventions& conv, bool hasSelection, bool shift,
                 std::string& bytes);

} // namespace terminal
