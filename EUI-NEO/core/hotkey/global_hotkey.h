#pragma once
// core/hotkey/global_hotkey.h
// 全局热键桥（need#556 DevDesk 全局快捷键系统）：宿主注册进程级热键，在
// 任意前台应用聚焦时生效（窗口外可用）。
//
// 线程模型（Windows）：RegisterHotKey(NULL, ...) 把 WM_HOTKEY 投递到注册
// 线程的消息队列，实现用一个专用泵线程专泵 WM_HOTKEY → 查表 → 入线程安全
// 事件队列，不跨线程直调回调（EUI 渲染态非线程安全）。宿主在主循环每帧
// 调 drainPendingEvents() 消费队列，回调运行在主线程。
//
// 平台差异：macOS 走 addGlobalMonitor（需辅助功能权限，见 *_macos.mm），
// 回调天然在主 RunLoop；Linux/其他走 stub（恒 false/空操作）。注册窗口期
// 任意时刻可改绑：unregister + register 即实时生效。
//
// key 统一用 core::InputKey 枚举值（core/input/input_types.h），与 EUI 键盘
// 事件同坐标系——宿主录制/匹配组合时零转换；modifiers 为位掩码。

#include <cstdint>
#include <functional>
#include <vector>

namespace core::hotkey {

// 修饰键位掩码（与 KeyModifiers 语义对齐：bit0=Ctrl bit1=Alt bit2=Shift
// bit3=Super；跨平台统一编码，Win 侧映射到 MOD_CONTROL 等，mac 侧映射到
// Command 等键位）。
enum HotKeyModifier : uint32_t {
    HotKeyModNone = 0,
    HotKeyModControl = 1u << 0,  // Win: Ctrl / mac: Command（shortcut 同源）
    HotKeyModAlt = 1u << 1,      // Win: Alt / mac: Option
    HotKeyModShift = 1u << 2,
    HotKeyModSuper = 1u << 3,    // Win: Win 键 / mac: Control 键
};

struct HotKey {
    int key = 0;               // core::InputKey 枚举值
    uint32_t modifiers = HotKeyModNone;
};

using HotKeyHandler = std::function<void(const HotKey&)>;

// 注册全局热键（进程级单实例映射：同一组合重复注册返回 false = 已被本进程
// 占用；OS 层占用返回 false = 注册失败）。cb 为空 = 占位注册只生效不回调
//（触发由 takeTriggeredEvents 统一取走，宿主自 dispatch；非空 = 触发时直调）。
bool registerHotKey(const HotKey& hotkey, HotKeyHandler cb);
// 注销热键（未注册 = 空操作）。注册的线程退出时 OS 自动回收（POC P1 已验）。
bool unregisterHotKey(const HotKey& hotkey);
// 探测组合是否可用（Win = RegisterHotKey 探测后立即注销；mac = 同进程表查）。
bool isAvailable(const HotKey& hotkey);
// 平台能力查询：mac = AXIsProcessTrusted；非 mac 恒 true。
bool isPermissionGranted();
// 主循环每帧消费待处理热键事件（事件队列 → 主线程回调；占位注册的组合
// 经 takeTriggeredEvents 返回）。无事件时零开销。
void drainPendingEvents();
// 取走占位注册（cb 为空）的组合本次触发清单（drain 后调用；每次取走清空）。
// 宿主在 app 级 onGlobalHotKey 统一分发时用。
std::vector<HotKey> takeTriggeredEvents();

} // namespace core::hotkey