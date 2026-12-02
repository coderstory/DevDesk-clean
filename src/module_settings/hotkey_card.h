// src/module_settings/hotkey_card.h
// 设置页「快捷键」卡（need556 F5）：2 行动作平铺（显示/隐藏窗口、直达终端，
// 按 kGlobalHotkeyActions 表遍历 = 注册表驱动扩展位），行内三栏
//（动作名 | 组合显示框 | 录制/清除钮），行下提示槽承载四类提示（无效拦截 /
// 应用内冲突 / OS 域占用 / 模块禁用联动）；底部「恢复默认键位」与动作行同左缘。
// 视觉参数 = docs/mockups/hotkey-settings-design.md v3（§1.5 左对齐硬约束、
// §3.3 行高 48、§3.5 提示槽 66、2 行平铺无分组、keycap 键帽自排）。
//
// 组合框 = 普通 input + onKeyEvent 透传（B2 已证 input.h:262 用户回调先于
// 内置编辑，无需新上游能力）；录制状态机为纯逻辑（本头内，headless 可测）：
//   Idle → Capturing（等待主键）→ 修饰键按下实时反白 → Enter 提交（经禁绑/
//   冲突校验）→ 回 Idle；Esc 取消回旧值；Backspace 逐位清除回 Capturing。
#pragma once

#include "core/global_hotkey_actions.h"
#include "core/global_hotkey_registry.h"

#include <eui/dsl_base.h>  // eui::KeyEvent 类型桥接（core 既有惯例）

#include <string>
#include <vector>

namespace module::settings {

// 前置声明（断 include 环）：CardDrawArgs 由 settings_ui_cards.h 定义，本头
// 只被其包含（快照类型），绘制入口以引用参数使用。
struct CardDrawArgs;

// ── 录制状态机（纯逻辑，单测直挂）──────────────────────────────
enum class HotkeyRecordState { Idle, Capturing };

// 单行录制现场：捕获的修饰键 + 待定主键（主键未定时展示「按下组合键…」）。
struct HotkeyCapture {
    uint32_t mods = 0;          // 已按下修饰键位（global_hotkey_registry 位码）
    int pendingKey = 0;         // 已捕获主键（InputKey 值；0 = 尚未捕获）
};

// 六态驱动：喂 KeyEvent 更新现场；返回 false = 本次按键未被录制消费（如
// 无修饰裸主键在等主键阶段前的按下事件），调用方决定是否吞。
// 状态机只记录「修饰键位 + 主键」，不直接提交——提交由上层按禁绑/冲突
// 规则裁决（本层不持配置，保持纯逻辑）。
bool hotkeyCaptureFeed(HotkeyCapture& capture, const eui::KeyEvent& key);

// 捕获现场 → 组合串（主键未捕获 = 空串 = 展示「按下组合键…」）。
std::string hotkeyCaptureComboText(const HotkeyCapture& capture);

// ── 卡 ──────────────────────────────────────────────────────
// 动作行当前可见状态（settings_module compose 装配快照）。
struct HotkeyCardRow {
    const char* actionId = nullptr;
    const char* displayName = nullptr;
    std::string combo;            // 当前组合（空 = 未设置）
    bool canClear = false;        // 行是否可清空（窗口开关不可清空）
    bool moduleEnabled = true;    // 联动模块开关（终端禁用 → 行置灰）
    bool capturing = false;       // 本行录制中（全局唯一）
    HotkeyCapture capture;        // 录制现场
    // 行提示槽（一次性提示，提交失败/冲突后置位；Combo 变化/取消/进入录制清空）
    std::string hint;             // 提示文案（红字）
    bool hintError = false;       // true = 红字提示；false = 普通说明
    bool hintBlocked = false;     // true = OS 域硬冲突（仅 [换个组合]，无覆盖）
    std::string pendingCombo;     // Enter 提交候选（应用内冲突待覆盖，空 = 无）
};

struct HotkeyCardSnapshot {
    std::vector<HotkeyCardRow> rows;   // 按 kGlobalHotkeyActions 序
    int recordingRow = -1;             // -1 = 无录制；否则 = rows 下标
    bool restoringDefaults = false;    // 恢复默认进行中
};

// 卡高（视觉 §3.3：行 48，提示槽展开 66；区头 40 + 间距 + 2 行）——compose
// 按快照计算传 hotkeyH（与注册表高度种类同构，见 settings_module.cpp）。
float hotkeyCardHeightFor(const HotkeyCardSnapshot& snap);

// 绘制入口（settings_ui_cards.h 注册表接线；args.h = 卡高，由 compose 传入）
void drawHotkeyCard(const CardDrawArgs& args);

} // namespace module::settings