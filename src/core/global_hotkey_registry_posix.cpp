// global_hotkey_registry 的 posix（Linux/X11）平台注入：修饰键词表 / KeyEvent
// 修饰位映射 / 系统保留键。接口与语义见 global_hotkey_registry.h「平台注入」段
//（另两头 _macos / _win）。非当前开发目标平台，作用是让「接口隔离」在非 Windows
// / 非 macOS 构建里仍有确定实现。语义与 Windows 档一致（Ctrl/Alt/Shift/Win 词表、
// shortcut()→primary、F12 系统保留）。
#include "global_hotkey_registry.h"

#include <cstdint>
#include <string>

namespace core {

const char* globalHotkeyModLabel(int index) {
    static constexpr const char* kWin[] = {"Ctrl", "Alt", "Shift", "Win"};
    return kWin[index];
}

std::string globalHotkeyComboFromKeyEvent(const eui::KeyEvent& keyEvent) {
    uint32_t mods = 0;
    if (keyEvent.modifiers.shortcut()) mods |= kGlobalHotKeyModControl;  // Ctrl
    if (keyEvent.modifiers.alt) mods |= kGlobalHotKeyModAlt;
    if (keyEvent.modifiers.shift) mods |= kGlobalHotKeyModShift;
    if (keyEvent.modifiers.super) mods |= kGlobalHotKeyModSuper;    // Win
    return globalHotkeyComboFromPartsText(mods, static_cast<int>(keyEvent.key));
}

bool globalHotkeyPlatformReservesKey(int inputKey) {
    // 与 Windows 同口径：F12 系统调试器保留（Linux 调试器亦常用 F12）
    return inputKey == static_cast<int>(eui::InputKey::F12);
}

} // namespace core
