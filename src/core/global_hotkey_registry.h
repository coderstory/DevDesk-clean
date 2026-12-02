// src/core/global_hotkey_registry.h
// 应用内冲突域注册表（need556 F6 底座）：单例含两个域——
//   pageBindings_  静态登记的既有页面绑定（代码枚举实测，F-1 流程规则禁凭
//                  文档/记忆）：用于录制冲突提示 + 登记清单遍历断言。
//   activeGlobal_  已生效全局动作组合（main 装配注册/改绑/清除实时维护）：
//                  用于让位判定（F6）—— main.cpp app 级 onKeyEvent 转发
//                  Module 前查本域，命中 = 组合已全局注册 → 直接消费不转发
//                  （mac monitor 不抢占模型下防双触发）。
// 组合串规范 = 平台词表（Win: Ctrl/Alt/Win；mac: Cmd/Option/Control）+
// 修饰符固定序 + InputKey 名，如 "Ctrl+Alt+D"。跨平台配置独立存储（配置键
// 带平台后缀，串不做跨平台互解析——roundtrip 只保证本平台闭环）。
//
// 页面绑定登记清单（代码枚举实测，2026-11-30）：
//   terminal_page.cpp:856 Ctrl+F（搜索条）/ :861 Ctrl+T（新会话）
//   module_terminal.cpp:218 Ctrl+T / :227 Cmd+C（复制）
//   todo_module.cpp:1435-1475 Ctrl+N / Ctrl+D / Ctrl+]/[ / Ctrl+↑↓
//   markdown_module.cpp:618-666 Ctrl+F/H / Ctrl+Shift+P / Ctrl+S / Ctrl+N / Ctrl+C(预览)
//   claude_module.cpp:233-259 Ctrl+N / Ctrl+S
//   settings_module.cpp:332 Ctrl+S
//   main.cpp:1174 Ctrl+B（侧栏折叠）
// 单修饰/无修饰裸键（Esc、PageUp 等）因禁绑规则永不进入全局域，不登记。
// 修饰键语义 shortcut() = Win:control / mac:super（与组合串平台词表同源）。
#pragma once

#include <eui/types.h>  // eui::KeyEvent / InputKey 类型桥接（core 既有惯例）

#include <cstdint>
#include <cstdlib>  // std::atoi（F 键名解析）
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace core {

// 全局热键修饰符位（与 EUI-NEO core::hotkey::HotKeyModifier 对齐；header
// 桥接不引入 EUI-NEO 内部头，位码重复定义并以编译期对照注释承担）。
enum GlobalHotKeyMod : uint32_t {
    kGlobalHotKeyModNone = 0,
    kGlobalHotKeyModControl = 1u << 0,
    kGlobalHotKeyModAlt = 1u << 1,
    kGlobalHotKeyModShift = 1u << 2,
    kGlobalHotKeyModSuper = 1u << 3,
};

// 当前平台修饰符词表顺序（组合串生成/解析共用）：
//   0=primary(shortcut: Win Ctrl / mac Cmd) 1=Alt/Option 2=Shift 3=Super/Win
inline const char* globalHotkeyModLabel(int index) {
#if defined(__APPLE__)
    static constexpr const char* kMac[] = {"Cmd", "Option", "Shift", "Control"};
    return kMac[index];
#else
    static constexpr const char* kWin[] = {"Ctrl", "Alt", "Shift", "Win"};
    return kWin[index];
#endif
}

inline const uint32_t kGlobalHotkeyModBits[] = {
    kGlobalHotKeyModControl, kGlobalHotKeyModAlt,
    kGlobalHotKeyModShift, kGlobalHotKeyModSuper};

// 修饰符位 → 当前平台词表串（固定序：primary/Alt/Shift/Super，与组合串同序）
inline std::string globalHotkeyModsToText(uint32_t mods) {
    std::string out;
    for (int i = 0; i < 4; ++i) {
        if (mods & kGlobalHotkeyModBits[i]) {
            if (!out.empty()) out += "+";
            out += globalHotkeyModLabel(i);
        }
    }
    return out;
}

// 键名表：InputKey 值 → 显示名（组合串主键成分；与 EUI-NEO 侧 VK 映射同收发面）。
inline std::string globalHotkeyKeyName(int inputKey) {
    // 字母 A..Z 用单字母名（终端/笔记可读性优先）；数字 Digit0..9 → "0".."9"；
    // F1..F12 → "F1"..；其余编辑键用固定名。
    const auto key = static_cast<eui::InputKey>(inputKey);
    if (key >= eui::InputKey::A && key <= eui::InputKey::Z) {
        return std::string(1, static_cast<char>('A' + (inputKey - static_cast<int>(eui::InputKey::A))));
    }
    if (key >= eui::InputKey::Digit0 && key <= eui::InputKey::Digit9) {
        return std::string(1, static_cast<char>('0' + (inputKey - static_cast<int>(eui::InputKey::Digit0))));
    }
    if (key >= eui::InputKey::F1 && key <= eui::InputKey::F12) {
        return "F" + std::to_string(inputKey - static_cast<int>(eui::InputKey::F1) + 1);
    }
    switch (key) {
        case eui::InputKey::Space: return "Space";
        case eui::InputKey::Enter: return "Enter";
        case eui::InputKey::Tab: return "Tab";
        case eui::InputKey::Backspace: return "Backspace";
        case eui::InputKey::Delete: return "Delete";
        case eui::InputKey::Insert: return "Insert";
        case eui::InputKey::Home: return "Home";
        case eui::InputKey::End: return "End";
        case eui::InputKey::PageUp: return "PageUp";
        case eui::InputKey::PageDown: return "PageDown";
        case eui::InputKey::Left: return "Left";
        case eui::InputKey::Right: return "Right";
        case eui::InputKey::Up: return "Up";
        case eui::InputKey::Down: return "Down";
        case eui::InputKey::Escape: return "Escape";
        case eui::InputKey::PrintScreen: return "PrintScreen";
        case eui::InputKey::ScrollLock: return "ScrollLock";
        case eui::InputKey::Pause: return "Pause";
        case eui::InputKey::CapsLock: return "CapsLock";
        case eui::InputKey::NumLock: return "NumLock";
        default: return {};
    }
}

inline int globalHotkeyKeyFromName(const std::string& name) {
    if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z') {
        return static_cast<int>(eui::InputKey::A) + (name[0] - 'A');
    }
    if (name.size() == 1 && name[0] >= '0' && name[0] <= '9') {
        return static_cast<int>(eui::InputKey::Digit0) + (name[0] - '0');
    }
    if (name.size() >= 2 && name[0] == 'F') {
        const int n = std::atoi(name.c_str() + 1);
        if (n >= 1 && n <= 12) {
            return static_cast<int>(eui::InputKey::F1) + (n - 1);
        }
    }
    const struct { const char* n; eui::InputKey k; } kKeys[] = {
        {"Space", eui::InputKey::Space}, {"Enter", eui::InputKey::Enter},
        {"Tab", eui::InputKey::Tab}, {"Backspace", eui::InputKey::Backspace},
        {"Delete", eui::InputKey::Delete}, {"Insert", eui::InputKey::Insert},
        {"Home", eui::InputKey::Home}, {"End", eui::InputKey::End},
        {"PageUp", eui::InputKey::PageUp}, {"PageDown", eui::InputKey::PageDown},
        {"Left", eui::InputKey::Left}, {"Right", eui::InputKey::Right},
        {"Up", eui::InputKey::Up}, {"Down", eui::InputKey::Down},
        {"Escape", eui::InputKey::Escape}, {"PrintScreen", eui::InputKey::PrintScreen},
        {"ScrollLock", eui::InputKey::ScrollLock}, {"Pause", eui::InputKey::Pause},
        {"CapsLock", eui::InputKey::CapsLock}, {"NumLock", eui::InputKey::NumLock},
    };
    for (const auto& [n, k] : kKeys) {
        if (name == n) return static_cast<int>(k);
    }
    return -1;
}

// mods 位 + key → 组合串（装配/序列化用；key 非法返回空串）
inline std::string globalHotkeyComboFromParts(uint32_t mods, int inputKey) {
    const std::string keyLabel = globalHotkeyKeyName(inputKey);
    if (keyLabel.empty()) return {};
    const std::string modsText = globalHotkeyModsToText(mods);
    return modsText.empty() ? keyLabel : (modsText + "+" + keyLabel);
}

// key == 0 或仅修饰位输入的中间态 → 空串（录制态标识「尚未捕获主键」）
inline std::string globalHotkeyComboFromPartsText(uint32_t mods, int inputKey) {
    if (inputKey <= 0) return {};
    return globalHotkeyComboFromParts(mods, inputKey);
}

// KeyEvent → 组合串（当前平台词表；仅 isDown 取 1 拍语义——调用方已过滤）。
// 修饰键位映射：shortcut()（Win Ctrl / mac Cmd）→ primary 位；alt/super 按
// 平台词表归位（Win 的 Win 键 = super；mac 的 Cmd = primary、Control = super）。
inline std::string globalHotkeyComboFromKeyEvent(const eui::KeyEvent& keyEvent) {
    uint32_t mods = 0;
#if defined(__APPLE__)
    if (keyEvent.modifiers.super) mods |= kGlobalHotKeyModControl;   // Cmd
    if (keyEvent.modifiers.alt) mods |= kGlobalHotKeyModAlt;         // Option
    if (keyEvent.modifiers.shift) mods |= kGlobalHotKeyModShift;
    if (keyEvent.modifiers.control) mods |= kGlobalHotKeyModSuper;   // Control
#else
    if (keyEvent.modifiers.shortcut()) mods |= kGlobalHotKeyModControl;  // Ctrl
    if (keyEvent.modifiers.alt) mods |= kGlobalHotKeyModAlt;
    if (keyEvent.modifiers.shift) mods |= kGlobalHotKeyModShift;
    if (keyEvent.modifiers.super) mods |= kGlobalHotKeyModSuper;    // Win
#endif
    return globalHotkeyComboFromPartsText(mods, static_cast<int>(keyEvent.key));
}

// 组合串 → (mods 位, InputKey)；解析失败 = std::nullopt。修饰符词表按当前
// 平台识别（跨平台配置不互解析，roundtrip 只保证本平台闭环）。
inline std::optional<std::pair<uint32_t, int>> globalHotkeyParseCombo(
    const std::string& combo) {
    uint32_t mods = 0;
    std::string rest = combo;
    bool any = true;
    while (any) {
        any = false;
        for (int i = 0; i < 4; ++i) {
            const std::string label = globalHotkeyModLabel(i);
            const std::string prefix = label + "+";
            if (rest.compare(0, prefix.size(), prefix) == 0) {
                mods |= kGlobalHotkeyModBits[i];
                rest = rest.substr(prefix.size());
                any = true;
                break;
            }
        }
    }
    if (rest.empty()) return std::nullopt;  // 纯修饰非法（禁绑）
    const int key = globalHotkeyKeyFromName(rest);
    if (key < 0) return std::nullopt;
    return std::make_pair(mods, key);
}

// 禁绑规则（F12）：
//   Win：F12 单独及含 F12 组合一律禁绑（系统调试器保留）；
//   mac：无 F12 保留（F12 系统可用），但保留同判据避免双平台键盘肌肉岔开——
//   实为 Win 平台独有，本函数按编译平台生效；
//   双平台：单修饰键（mods≠0 且 key 非法）与无修饰裸主键（mods==0）禁绑
//   （会吞系统行为/正常输入；VS Code 同惯例）。
inline bool globalHotkeyIsForbidden(uint32_t mods, int inputKey) {
#if !defined(__APPLE__)
    if (inputKey == static_cast<int>(eui::InputKey::F12)) {
        return true;
    }
#endif
    if (mods == 0) return true;                 // 无修饰裸主键
    if (globalHotkeyKeyName(inputKey).empty()) {
        return true;                            // 修饰键位拼接出不来合法主键
    }
    return false;
}

// 应用内冲突域注册表（进程级单例；header-only 供 headless 单测直接 include）。
class GlobalHotkeyRegistry {
public:
    static GlobalHotkeyRegistry& instance() {
        static GlobalHotkeyRegistry reg;
        return reg;
    }

    // 页面绑定域：登记既有页面内绑定（seedPageBindings 一次性；冲突提示/清单断言）。
    bool bindPage(const std::string& combo, const std::string& description) {
        return pageBindings_.emplace(combo, description).second;
    }
    // 全局动作域：登记已生效全局组合（让位判定）；覆盖 = 先 unbindGlobal。
    void bindGlobal(const std::string& combo, const std::string& actionId) {
        activeGlobal_[combo] = actionId;
    }
    void unbindGlobal(const std::string& combo) {
        const auto it = activeGlobal_.find(combo);
        if (it != activeGlobal_.end()) activeGlobal_.erase(it);
    }
    bool isGlobalBound(const std::string& combo) const {
        return activeGlobal_.count(combo) != 0;
    }

    // 冲突查询：页面绑定域优先（说明既有页面内绑定），其次全局动作域。
    std::optional<std::string> findConflicting(const std::string& combo) const {
        const auto pit = pageBindings_.find(combo);
        if (pit != pageBindings_.end()) return pit->second;
        const auto git = activeGlobal_.find(combo);
        if (git != activeGlobal_.end()) return git->second;
        return std::nullopt;
    }

    const std::map<std::string, std::string>& pageBindings() const {
        return pageBindings_;
    }
    const std::map<std::string, std::string>& activeGlobals() const {
        return activeGlobal_;
    }

    // 测试缝（resetCaseGlobals 消费）：用例经设置模块注册的全域残留（模块 onStart
    // 门控注册、fail-fast 跳过尾部注销）会让后续用例的「注册表空态」断言吃到脏数据。
    // 全域清空；pageBindings/seeded_ 一并清回未播态——仅有的两个消费用例都自行
    // seedPageBindings() 先行，清场不破坏它们。
    void resetForTest() {
        activeGlobal_.clear();
        pageBindings_.clear();
        seeded_ = false;
    }

    // main 装配区初始化：登记静态页面绑定（代码枚举实测，见文件头清单）。
    void seedPageBindings() {
        if (seeded_) return;
        seeded_ = true;
        // Terminal 页内（terminal_page.cpp:854-863，shortcut 系）
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::F)),
                 "终端页面内绑定（搜索）");
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::T)),
                 "终端页面内绑定（新建会话）");
        // Todo 看板（todo_module.cpp:1435-1475）
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::N)),
                 "待办页面内绑定（新建任务）");
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::D)),
                 "待办页面内绑定（完成/取消完成）");
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::LeftBracket)),
                 "待办页面内绑定（左移列）");
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::RightBracket)),
                 "待办页面内绑定（右移列）");
        // Markdown 笔记（markdown_module.cpp:618-666）
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::F)),
                 "笔记页面内绑定（查找）");
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::H)),
                 "笔记页面内绑定（替换）");
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl | kGlobalHotKeyModShift,
                                            static_cast<int>(eui::InputKey::P)),
                 "笔记页面内绑定（切换模式）");
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::S)),
                 "笔记页面内绑定（保存）");
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::N)),
                 "笔记页面内绑定（新建笔记）");
        // Claude 代理（claude_module.cpp:233-259）
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::S)),
                 "代理页面内绑定（保存表单）");
        // 设置页（settings_module.cpp:332 Ctrl+S 端口提交）
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::S)),
                 "设置页内绑定（保存）");
        // app 级侧栏折叠（main.cpp:1174）
        bindPage(globalHotkeyComboFromParts(kGlobalHotKeyModControl,
                                            static_cast<int>(eui::InputKey::B)),
                 "侧边栏折叠");
    }

private:
    GlobalHotkeyRegistry() = default;
    bool seeded_ = false;
    std::map<std::string, std::string> pageBindings_;
    std::map<std::string, std::string> activeGlobal_;
};

} // namespace core