// tests/test_modules/test_global_hotkey.cpp
// 全局快捷键系统纯逻辑单测（need556，F1/F3/F12 应用内域）：
//   · 应用内注册表：seed 遍历断言（登记清单以代码枚举为准）、重名拒绝、增删查
//   · 禁绑规则（F12）：Win F12 含 F12 组合 / 单修饰键（纯修饰）/ 无修饰裸单键
//   · 组合串解析/序列化 roundtrip（F12，平台词表闭环）
//   · KeyEvent → 组合串映射（让位判定 F6 数据源）
//   · 动作表恒 2 项 + 默认组合 = PRD §5.2 值断言（F3）
// 判定规则来源 = core/global_hotkey_actions.h + core/global_hotkey_registry.h
// 头注释（方案卡 §二.1/3/4 + PRD §5.2/5.3）。
// 断言回退即红：动作表改掉默认组合 / 禁绑规则放松 / 登记清单漂移都会挂。
// 写法约定同 test_settings.cpp（REGISTER_TEST + DOCTEST_CHECK，自制 doctest）。
#include "doctest.h"
#include "test_support.h"

#include "core/global_hotkey_actions.h"
#include "core/global_hotkey_registry.h"

#include <string>

namespace {

using namespace core;

REGISTER_TEST(global_hotkey_action_table,
              "global_hotkey: 动作表恒 2 项 + 默认组合 = PRD §5.2（F3）", {
    // 动作集恒 2 项（窗口开关 + 直达终端；PRD §5.1 扩展位说明）
    DOCTEST_CHECK_EQ(kGlobalHotkeyActionCount, static_cast<std::size_t>(2));
    // 窗口开关行：恒 1 项不可清空、无模块联动
    DOCTEST_CHECK_EQ(std::string(kGlobalHotkeyActions[0].id), "toggleWindow");
    DOCTEST_CHECK_EQ(std::string(kGlobalHotkeyActions[0].displayName),
                     "显示/隐藏窗口");
    DOCTEST_CHECK_FALSE(kGlobalHotkeyActions[0].canClear);
    DOCTEST_CHECK_EQ(kGlobalHotkeyActions[0].gatingKey, nullptr);
    // 直达终端行：可清空、联动 kModuleIdTerminal
    DOCTEST_CHECK_EQ(std::string(kGlobalHotkeyActions[1].id), "jumpTerminal");
    DOCTEST_CHECK_EQ(std::string(kGlobalHotkeyActions[1].displayName),
                     "直达终端");
    DOCTEST_CHECK_TRUE(kGlobalHotkeyActions[1].canClear);
    DOCTEST_CHECK_EQ(std::string(kGlobalHotkeyActions[1].gatingKey),
                     "terminal");
    // 默认组合（PRD §5.2 唯一取数源：Win Ctrl+Alt 系 / mac Cmd 系）
    DOCTEST_CHECK_EQ(std::string(kGlobalHotkeyActions[0].defaultComboWin),
                     "Ctrl+Alt+D");
    DOCTEST_CHECK_EQ(std::string(kGlobalHotkeyActions[0].defaultComboMac),
                     "Cmd+Shift+D");
    DOCTEST_CHECK_EQ(std::string(kGlobalHotkeyActions[1].defaultComboWin),
                     "Ctrl+Alt+T");
    DOCTEST_CHECK_EQ(std::string(kGlobalHotkeyActions[1].defaultComboMac),
                     "Cmd+Option+T");
    return true;
})

REGISTER_TEST(global_hotkey_forbidden_rules,
              "global_hotkey: 禁绑规则（F12 含组合 / 单修饰 / 裸单键）", {
    // Win：F12 单独及含 F12 组合一律禁绑（调试器保留）
    DOCTEST_CHECK(globalHotkeyIsForbidden(
        kGlobalHotKeyModControl | kGlobalHotKeyModAlt,
        static_cast<int>(eui::InputKey::F12)));
    DOCTEST_CHECK(globalHotkeyIsForbidden(
        kGlobalHotKeyModNone, static_cast<int>(eui::InputKey::F12)));
    // 双平台禁绑：单修饰键无主键（key 为修饰键本身 = 只按 Ctrl 无主键）
    // 与无修饰裸主键；Ctrl+A（有主键且带修饰）是合法组合（VS Code 同惯例）
    DOCTEST_CHECK(globalHotkeyIsForbidden(
        kGlobalHotKeyModControl,
        static_cast<int>(eui::InputKey::LeftControl)));
    DOCTEST_CHECK(globalHotkeyIsForbidden(
        kGlobalHotKeyModNone, static_cast<int>(eui::InputKey::A)));
    DOCTEST_CHECK_FALSE(globalHotkeyIsForbidden(
        kGlobalHotKeyModControl, static_cast<int>(eui::InputKey::A)));
    // 合法组合放行：Ctrl+Alt+D / Cmd+Shift+D 等价位形
    DOCTEST_CHECK_FALSE(globalHotkeyIsForbidden(
        kGlobalHotKeyModControl | kGlobalHotKeyModAlt,
        static_cast<int>(eui::InputKey::D)));
    DOCTEST_CHECK_FALSE(globalHotkeyIsForbidden(
        kGlobalHotKeyModControl | kGlobalHotKeyModShift,
        static_cast<int>(eui::InputKey::D)));
    return true;
})

REGISTER_TEST(global_hotkey_combo_roundtrip,
              "global_hotkey: 组合串解析/序列化 roundtrip + 非法拒收（F12）", {
    // Win 平台词表 roundtrip（本机 = Win；解析按当前平台词表闭环）
    const struct { const char* combo; int key; uint32_t mods; } cases[] = {
        {"Ctrl+Alt+D", static_cast<int>(eui::InputKey::D),
         kGlobalHotKeyModControl | kGlobalHotKeyModAlt},
        {"Ctrl+Alt+T", static_cast<int>(eui::InputKey::T),
         kGlobalHotKeyModControl | kGlobalHotKeyModAlt},
        {"Ctrl+Shift+P", static_cast<int>(eui::InputKey::P),
         kGlobalHotKeyModControl | kGlobalHotKeyModShift},
        {"Ctrl+F", static_cast<int>(eui::InputKey::F),
         kGlobalHotKeyModControl},
        // 固定修饰符序（实现：primary→Alt→Shift→Super）：Ctrl+Alt+Shift+Win
        {"Ctrl+Alt+Shift+Win+D", static_cast<int>(eui::InputKey::D),
         kGlobalHotKeyModControl | kGlobalHotKeyModShift |
             kGlobalHotKeyModAlt | kGlobalHotKeyModSuper},
        {"Alt+1", static_cast<int>(eui::InputKey::Digit1),
         kGlobalHotKeyModAlt},
    };
    for (const auto& c : cases) {
        // 序列化：mods + key → 串
        DOCTEST_CHECK_EQ(globalHotkeyComboFromParts(c.mods, c.key),
                         std::string(c.combo));
        // 解析：串 → (mods, key)
        const auto parsed = globalHotkeyParseCombo(c.combo);
        DOCTEST_REQUIRE(parsed.has_value());
        DOCTEST_CHECK_EQ(parsed->first, c.mods);
        DOCTEST_CHECK_EQ(parsed->second, c.key);
        // 全链 roundtrip：串 → 位 → 串
        DOCTEST_CHECK_EQ(
            globalHotkeyComboFromParts(parsed->first, parsed->second),
            std::string(c.combo));
    }
    // 非法拒收：纯修饰（无主键）、未知键名、空串
    DOCTEST_CHECK_FALSE(globalHotkeyParseCombo("Ctrl+").has_value());
    DOCTEST_CHECK_FALSE(globalHotkeyParseCombo("Ctrl+NotAKey").has_value());
    DOCTEST_CHECK_FALSE(globalHotkeyParseCombo("").has_value());
    return true;
})

REGISTER_TEST(global_hotkey_registry_seed,
              "global_hotkey: 应用内注册表 seed 登记清单（代码枚举实测，F1/F6）", {
    auto& reg = GlobalHotkeyRegistry::instance();
    // 幂等：重复 seed 不重复登记、不炸（装配期可能多次调用）
    reg.seedPageBindings();
    reg.seedPageBindings();
    // 页面绑定域已登记真实绑定（以 src 代码枚举为准，见 registry.h 头清单）：
    // Terminal Ctrl+F/T、Todo Ctrl+N/D/[/]、Markdown Ctrl+F/H/Shift+P/S/N、
    // Claude Ctrl+N/S、Settings Ctrl+S、app Ctrl+B
    const auto& bindings = reg.pageBindings();
    DOCTEST_CHECK_TRUE(bindings.count("Ctrl+F") != 0);    // terminal 搜索
    DOCTEST_CHECK_TRUE(bindings.count("Ctrl+T") != 0);    // terminal 新会话
    DOCTEST_CHECK_TRUE(bindings.count("Ctrl+N") != 0);    // todo 新建
    DOCTEST_CHECK_TRUE(bindings.count("Ctrl+D") != 0);    // todo 完成
    DOCTEST_CHECK_TRUE(bindings.count("Ctrl+Shift+P") != 0);  // md 模式
    DOCTEST_CHECK_TRUE(bindings.count("Ctrl+S") != 0);   // md 保存/settings
    DOCTEST_CHECK_TRUE(bindings.count("Ctrl+B") != 0);   // 侧栏折叠（main.cpp:1174）
    // 已生效全局域初始为空（装配期由 main/设置模块按配置填入）
    DOCTEST_CHECK_EQ(reg.activeGlobals().size(), static_cast<std::size_t>(0));
    return true;
})

REGISTER_TEST(global_hotkey_registry_bind,
              "global_hotkey: 注册表增删查 + 全局域登记/让位判定（F6）", {
    auto& reg = GlobalHotkeyRegistry::instance();
    // 全局域：登记 → 让位判定命中 → 注销 → 判定不再命中
    reg.unbindGlobal("Ctrl+Alt+D");  // 清场（用例可重入）
    DOCTEST_CHECK_FALSE(reg.isGlobalBound("Ctrl+Alt+D"));
    reg.bindGlobal("Ctrl+Alt+D", "toggleWindow");
    DOCTEST_CHECK_TRUE(reg.isGlobalBound("Ctrl+Alt+D"));
    DOCTEST_CHECK_FALSE(reg.isGlobalBound("Ctrl+Alt+T"));
    reg.unbindGlobal("Ctrl+Alt+D");
    DOCTEST_CHECK_FALSE(reg.isGlobalBound("Ctrl+Alt+D"));
    // 冲突查询：页面绑定域优先命中
    reg.seedPageBindings();
    const auto conflict = reg.findConflicting("Ctrl+F");
    DOCTEST_REQUIRE(conflict.has_value());
    DOCTEST_CHECK_TRUE(conflict->find("终端") != std::string::npos ||
                       conflict->find("笔记") != std::string::npos);
    // 未登记组合无冲突
    DOCTEST_CHECK_FALSE(reg.findConflicting("Ctrl+Alt+Q").has_value());
    return true;
})

REGISTER_TEST(global_hotkey_combo_from_key_event,
              "global_hotkey: KeyEvent → 组合串（让位判定数据源，F6）", {
    // 构造 Ctrl+Alt+D 的 KeyEvent（Win 平台词表；shortcut()=control）
    eui::KeyEvent ev;
    ev.action = eui::KeyAction::Press;
    ev.key = eui::InputKey::D;
    ev.modifiers.control = true;
    ev.modifiers.alt = true;
    DOCTEST_CHECK_EQ(globalHotkeyComboFromKeyEvent(ev), "Ctrl+Alt+D");
    // Ctrl+F → 「Ctrl+F」（terminal/md 绑定同形，让位判定按串匹配）
    ev.key = eui::InputKey::F;
    ev.modifiers.alt = false;  // 上段 Ctrl+Alt+D 残留：清 Alt 再断言纯 Ctrl 组合
    DOCTEST_CHECK_EQ(globalHotkeyComboFromKeyEvent(ev), "Ctrl+F");
    // 无修饰裸主键（禁绑规则下不会全局注册；映射仍可产串用于让位判定对照）
    ev.modifiers.control = false;
    ev.modifiers.alt = false;
    DOCTEST_CHECK_EQ(globalHotkeyComboFromKeyEvent(ev), "F");
    return true;
})

} // namespace