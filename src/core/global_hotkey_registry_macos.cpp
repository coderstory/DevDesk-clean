// global_hotkey_registry 的 macOS 平台注入：修饰键词表 / KeyEvent 修饰位映射 /
// 系统保留键。接口与语义见 global_hotkey_registry.h「平台注入」段（另两头
// _win / _posix）。词表顺序与组合串固定序绑定：0=primary 1=Alt 2=Shift 3=Super。
#include "global_hotkey_registry.h"

#include <cstdint>
#include <string>

namespace core {

const char* globalHotkeyModLabel(int index) {
    static constexpr const char* kMac[] = {"Cmd", "Option", "Shift", "Control"};
    return kMac[index];
}

std::string globalHotkeyComboFromKeyEvent(const eui::KeyEvent& keyEvent) {
    uint32_t mods = 0;
    if (keyEvent.modifiers.super) mods |= kGlobalHotKeyModControl;   // Cmd
    if (keyEvent.modifiers.alt) mods |= kGlobalHotKeyModAlt;         // Option
    if (keyEvent.modifiers.shift) mods |= kGlobalHotKeyModShift;
    if (keyEvent.modifiers.control) mods |= kGlobalHotKeyModSuper;   // Control
    return globalHotkeyComboFromPartsText(mods, static_cast<int>(keyEvent.key));
}

bool globalHotkeyPlatformReservesKey(int inputKey) {
    (void)inputKey;
    return false;  // mac 无系统保留键（F12 系统可用）
}

} // namespace core
