// src/core/global_hotkey_actions.h
// 全局快捷键动作表（need556 F3）：2 项写死（窗口开关恒 1 项不可清空 +
// 直达终端可空），注册表驱动扩展位 = 本表加行即 UI 自动多行（热键卡按表遍历）。
//
// 默认组合值唯一取数源 = PRD §5.2：
//   显示/隐藏窗口  Win Ctrl+Alt+D / mac Cmd+Shift+D（避开系统 Dock 组 Cmd+Option+D）
//   直达终端      Win Ctrl+Alt+T / mac Cmd+Option+T
// 组合字符串格式 = 半角修饰符名 + "+" + 键名（InputKey 名），如 "Ctrl+Alt+D"；
// 空串 = 停用（未绑定）。
#pragma once

#include <cstddef>
#include <string>

namespace core {

// 动作行定义（热键卡与装配共用；改表 = 扩动作集）
struct GlobalHotkeyActionDef {
    const char* id;            // 动作标识（也作注册表动作名）
    const char* displayName;   // 设置页动作行文案
    const char* defaultComboWin;   // PRD §5.2 Win 默认组合（空 = 无默认）
    const char* defaultComboMac;   // PRD §5.2 mac 默认组合（空 = 无默认）
    bool canClear;             // false = 恒 1 项不可清空（窗口开关）
    const char* gatingKey;     // 联动模块开关 id（nullptr = 无联动；终端 = kModuleIdTerminal）
};

// 动作表（恒 2 项；顺序 = 设置页行序：窗口开关在前）
inline constexpr GlobalHotkeyActionDef kGlobalHotkeyActions[] = {
    {"toggleWindow", "显示/隐藏窗口", "Ctrl+Alt+D", "Cmd+Shift+D",
     /*canClear=*/false, /*gatingKey=*/nullptr},
    {"jumpTerminal", "直达终端", "Ctrl+Alt+T", "Cmd+Option+T",
     /*canClear=*/true, /*gatingKey=*/"terminal"},
};

inline constexpr std::size_t kGlobalHotkeyActionCount =
    sizeof(kGlobalHotkeyActions) / sizeof(kGlobalHotkeyActions[0]);

} // namespace core