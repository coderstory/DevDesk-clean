// core/hotkey/global_hotkey_stub.cpp
// 非 Win/mac（Linux 等）stub：全局热键当前只有 Windows（RegisterHotKey）与
// macOS（addGlobalMonitor/RegisterEventHotKey）两平台实现（DevDesk need#556）。
// Linux 对应用层依赖 DBus/portal 或 X11 抓键，待有真实宿主需求再补；现在
// 注册恒 false（调用方按「占用」处理）、注销与探测安全空操作——宿主侧
// 「热键永不生效」等价于功能不启用，编译与链接零差异。
#include "core/hotkey/global_hotkey.h"

namespace core::hotkey {

bool registerHotKey(const HotKey& /*hotkey*/, HotKeyHandler /*cb*/) {
    return false;
}

bool unregisterHotKey(const HotKey& /*hotkey*/) {
    return true;
}

bool isAvailable(const HotKey& /*hotkey*/) {
    return false;
}

bool isPermissionGranted() {
    return false;
}

void drainPendingEvents() {}

std::vector<HotKey> takeTriggeredEvents() {
    return {};
}

} // namespace core::hotkey