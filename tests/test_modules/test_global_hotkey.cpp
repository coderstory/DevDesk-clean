// tests/test_modules/test_global_hotkey.cpp
// 全局快捷键系统纯逻辑单测（need556，F1/F3/F12 应用内域）：
//   · 应用内注册表：seed 遍历断言（登记清单以代码枚举为准）、重名拒绝、增删查
//   · 禁绑规则（F12）：Win F12 含 F12 组合（mac 编译期不编入 = 不禁，bug#538）/
//     单修饰键（纯修饰）/ 无修饰裸单键
//   · 组合串解析/序列化 roundtrip（F12，平台词表闭环）
//   · KeyEvent → 组合串映射（让位判定 F6 数据源）
//   · 动作表恒 2 项 + 默认组合 = PRD §5.2 值断言（F3）
// 判定规则来源 = core/global_hotkey_actions.h + core/global_hotkey_registry.h
// 头注释（方案卡 §二.1/3/4 + PRD §5.2/5.3）。
// 断言回退即红：动作表改掉默认组合 / 禁绑规则放松 / 登记清单漂移都会挂。
// bug#538：期望串全部由 registry 暴露的 globalHotkeyModLabel（当前平台词表）运行时
// 派生——测试零硬编码词表、零平台宏（AGENTS §三；平台判定走
// core::platform_info::isApplePlatform 运行时查询）。Windows CI 静态核对：
// registry.h:52-54 非 Apple 词表 {"Ctrl","Alt","Shift","Win"} + :169
// shortcut()→Control 映射 → 本文件全部期望串在 Win 上退化为 "Ctrl+Alt+D" 等原值。
// 写法约定同 test_settings.cpp（REGISTER_TEST + DOCTEST_CHECK，自制 doctest）。
#include "doctest.h"
#include "test_support.h"

#include "core/global_hotkey_actions.h"
#include "core/global_hotkey_registry.h"
#include "core/platform_info.h"

#include <string>
#include <vector>

namespace {

using namespace core;

// 词表位（registry 固定序）：0=primary(Win Ctrl / mac Cmd) 1=Alt/Option
// 2=Shift 3=Super(Win) / Control(mac)
const std::string kPrimary = globalHotkeyModLabel(0);
const std::string kAlt = globalHotkeyModLabel(1);
const std::string kShift = globalHotkeyModLabel(2);
const std::string kSuper = globalHotkeyModLabel(3);
// F12 调试器保留规则 Win 独有（registry.h:210 #if !defined(__APPLE__) 编译期裁剪；
// 平台差异落点在产品侧，测试只按运行时平台翻转期望）
const bool kIsApple = core::platform_info::isApplePlatform();

// 修饰符串 + 主键 → 组合串期望（拼法与 registry 固定序一致，词表取自产品查询）
std::string joinMods(const std::vector<std::string>& mods, const char* key) {
    std::string out;
    for (const std::string& m : mods) {
        if (!out.empty()) out += "+";
        out += m;
    }
    return out.empty() ? std::string(key) : out + "+" + key;
}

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
    // 默认组合（PRD §5.2 唯一取数源：Win Ctrl+Alt 系 / mac Cmd 系；双平台字面
    // 值断言保留——动作表字段本身分 Win/Mac 两列，无平台分叉）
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
    // F12 含组合：Win 一律禁绑（调试器保留）；mac 该规则编译期不编入 = 不禁
    //（registry.h:210；裸 F12 仍落下方「无修饰裸主键」规则被禁，双平台一致）
    DOCTEST_CHECK_EQ(globalHotkeyIsForbidden(
                         kGlobalHotKeyModControl | kGlobalHotKeyModAlt,
                         static_cast<int>(eui::InputKey::F12)),
                     !kIsApple);
    DOCTEST_CHECK(globalHotkeyIsForbidden(
        kGlobalHotKeyModNone, static_cast<int>(eui::InputKey::F12)));
    // 双平台禁绑：单修饰键无主键（key 为修饰键本身 = 只按 Ctrl 无主键）
    // 与无修饰裸主键；primary+A（有主键且带修饰）是合法组合（VS Code 同惯例）
    DOCTEST_CHECK(globalHotkeyIsForbidden(
        kGlobalHotKeyModControl,
        static_cast<int>(eui::InputKey::LeftControl)));
    DOCTEST_CHECK(globalHotkeyIsForbidden(
        kGlobalHotKeyModNone, static_cast<int>(eui::InputKey::A)));
    DOCTEST_CHECK_FALSE(globalHotkeyIsForbidden(
        kGlobalHotKeyModControl, static_cast<int>(eui::InputKey::A)));
    // 合法组合放行：primary+Alt+D / primary+Shift+D 等价位形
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
    // 平台词表 roundtrip（期望串由 globalHotkeyModLabel 派生，bug#538；
    // 解析按当前平台词表闭环）。mods 位断言平台无关。
    const struct { std::string combo; int key; uint32_t mods; } cases[] = {
        {joinMods({kPrimary, kAlt}, "D"), static_cast<int>(eui::InputKey::D),
         kGlobalHotKeyModControl | kGlobalHotKeyModAlt},
        {joinMods({kPrimary, kAlt}, "T"), static_cast<int>(eui::InputKey::T),
         kGlobalHotKeyModControl | kGlobalHotKeyModAlt},
        {joinMods({kPrimary, kShift}, "P"), static_cast<int>(eui::InputKey::P),
         kGlobalHotKeyModControl | kGlobalHotKeyModShift},
        {joinMods({kPrimary}, "F"), static_cast<int>(eui::InputKey::F),
         kGlobalHotKeyModControl},
        // 固定修饰符序（实现：primary→Alt→Shift→Super）
        {joinMods({kPrimary, kAlt, kShift, kSuper}, "D"),
         static_cast<int>(eui::InputKey::D),
         kGlobalHotKeyModControl | kGlobalHotKeyModShift |
             kGlobalHotKeyModAlt | kGlobalHotKeyModSuper},
        {joinMods({kAlt}, "1"), static_cast<int>(eui::InputKey::Digit1),
         kGlobalHotKeyModAlt},
    };
    for (const auto& c : cases) {
        // 序列化：mods + key → 串
        DOCTEST_CHECK_EQ(globalHotkeyComboFromParts(c.mods, c.key), c.combo);
        // 解析：串 → (mods, key)
        const auto parsed = globalHotkeyParseCombo(c.combo);
        DOCTEST_REQUIRE(parsed.has_value());
        DOCTEST_CHECK_EQ(parsed->first, c.mods);
        DOCTEST_CHECK_EQ(parsed->second, c.key);
        // 全链 roundtrip：串 → 位 → 串
        DOCTEST_CHECK_EQ(
            globalHotkeyComboFromParts(parsed->first, parsed->second), c.combo);
    }
    // 非法拒收：纯修饰（无主键）、未知键名、空串
    DOCTEST_CHECK_FALSE(globalHotkeyParseCombo(joinMods({kPrimary}, "")).has_value());
    DOCTEST_CHECK_FALSE(
        globalHotkeyParseCombo(joinMods({kPrimary}, "NotAKey")).has_value());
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
    // Terminal primary+F/T、Todo primary+N/D/[/]、Markdown primary+F/H/Shift+P/S/N、
    // Claude primary+N/S、Settings primary+S、app primary+B（键名平台无关，
    // 修饰符词表按平台派生，bug#538）
    const auto& bindings = reg.pageBindings();
    DOCTEST_CHECK_TRUE(bindings.count(joinMods({kPrimary}, "F")) != 0);    // terminal 搜索
    DOCTEST_CHECK_TRUE(bindings.count(joinMods({kPrimary}, "T")) != 0);    // terminal 新会话
    DOCTEST_CHECK_TRUE(bindings.count(joinMods({kPrimary}, "N")) != 0);    // todo 新建
    DOCTEST_CHECK_TRUE(bindings.count(joinMods({kPrimary}, "D")) != 0);    // todo 完成
    DOCTEST_CHECK_TRUE(bindings.count(joinMods({kPrimary, kShift}, "P")) != 0);  // md 模式
    DOCTEST_CHECK_TRUE(bindings.count(joinMods({kPrimary}, "S")) != 0);    // md 保存/settings
    DOCTEST_CHECK_TRUE(bindings.count(joinMods({kPrimary}, "B")) != 0);    // 侧栏折叠（main.cpp:1174）
    // 已生效全局域初始为空（装配期由 main/设置模块按配置填入）
    DOCTEST_CHECK_EQ(reg.activeGlobals().size(), static_cast<std::size_t>(0));
    return true;
})

REGISTER_TEST(global_hotkey_registry_bind,
              "global_hotkey: 注册表增删查 + 全局域登记/让位判定（F6）", {
    auto& reg = GlobalHotkeyRegistry::instance();
    const std::string primaryAltD = joinMods({kPrimary, kAlt}, "D");
    const std::string primaryAltT = joinMods({kPrimary, kAlt}, "T");
    const std::string primaryF = joinMods({kPrimary}, "F");
    const std::string primaryAltQ = joinMods({kPrimary, kAlt}, "Q");
    // 全局域：登记 → 让位判定命中 → 注销 → 判定不再命中
    reg.unbindGlobal(primaryAltD);  // 清场（用例可重入）
    DOCTEST_CHECK_FALSE(reg.isGlobalBound(primaryAltD));
    reg.bindGlobal(primaryAltD, "toggleWindow");
    DOCTEST_CHECK_TRUE(reg.isGlobalBound(primaryAltD));
    DOCTEST_CHECK_FALSE(reg.isGlobalBound(primaryAltT));
    reg.unbindGlobal(primaryAltD);
    DOCTEST_CHECK_FALSE(reg.isGlobalBound(primaryAltD));
    // 冲突查询：页面绑定域优先命中
    reg.seedPageBindings();
    const auto conflict = reg.findConflicting(primaryF);
    DOCTEST_REQUIRE(conflict.has_value());
    DOCTEST_CHECK_TRUE(conflict->find("终端") != std::string::npos ||
                       conflict->find("笔记") != std::string::npos);
    // 未登记组合无冲突
    DOCTEST_CHECK_FALSE(reg.findConflicting(primaryAltQ).has_value());
    return true;
})

REGISTER_TEST(global_hotkey_combo_from_key_event,
              "global_hotkey: KeyEvent → 组合串（让位判定数据源，F6）", {
    // 构造 primary 位 + Alt + D 的 KeyEvent：primary 位按平台接线（Win Ctrl /
    // mac Cmd，registry.h:163-173 修饰位映射），平台判定走运行时查询（bug#538）
    eui::KeyEvent ev;
    ev.action = eui::KeyAction::Press;
    ev.key = eui::InputKey::D;
    ev.modifiers.control = !kIsApple;   // Win：control = primary 位
    ev.modifiers.super = kIsApple;      // mac：super(Cmd) = primary 位
    ev.modifiers.alt = true;
    DOCTEST_CHECK_EQ(globalHotkeyComboFromKeyEvent(ev),
                     joinMods({kPrimary, kAlt}, "D"));
    // primary+F（terminal/md 绑定同形，让位判定按串匹配）
    ev.key = eui::InputKey::F;
    ev.modifiers.alt = false;  // 上段残留：清 Alt 再断言纯 primary 组合
    DOCTEST_CHECK_EQ(globalHotkeyComboFromKeyEvent(ev),
                     joinMods({kPrimary}, "F"));
    // 无修饰裸主键（禁绑规则下不会全局注册；映射仍可产串用于让位判定对照）
    ev.modifiers.control = false;
    ev.modifiers.super = false;
    ev.modifiers.alt = false;
    DOCTEST_CHECK_EQ(globalHotkeyComboFromKeyEvent(ev), "F");
    return true;
})

} // namespace
