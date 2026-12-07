// global_hotkey_registry 的 Windows 平台注入：修饰键词表 / KeyEvent 修饰位映射 /
// 系统保留键。接口与语义见 global_hotkey_registry.h「平台注入」段（另两头
// _macos / _posix）。词表顺序与组合串固定序绑定：0=primary 1=Alt 2=Shift 3=Super。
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
    // F12 = 系统调试器保留键，单独及含 F12 组合一律禁绑
    return inputKey == static_cast<int>(eui::InputKey::F12);
}

} // namespace core
