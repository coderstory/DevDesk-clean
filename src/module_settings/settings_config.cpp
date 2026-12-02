// src/module_settings/settings_config.cpp
#include "settings_config.h"

#include <algorithm>

#include <utility>

#include "core/app_config.h"
#include "core/logging.h"
#include "core/theme.h"
#include "core/window_effect_state.h"  // 档位单值写口（sidebar/about 铺色 alpha 读）
#include "platform/json.h"

#include <eui/app.h>
#include <eui/types.h>

namespace module::settings {

namespace {
constexpr const char* kKeyTheme = "theme";
constexpr const char* kKeyThemeMode = "themeMode";
constexpr const char* kKeyEditorFontSize = "editorFontSize";
constexpr const char* kKeyLogLevel = "logLevel";
// 字号键用 V3（fontScalePercent/V2 旧键一律不读，回落默认 100）
constexpr const char* kKeyFontScale = "fontScalePercentV3";
constexpr const char* kKeyLogRetention = "logRetentionDays";
constexpr const char* kKeyProxyAutoStart = "claudeProxyAutoStart";
constexpr const char* kKeyAutostart = "autostartEnabled";
// 防系统休眠开关（need575；缺键 = 存量库 → 默认关）；仅 Windows 真实生效
constexpr const char* kKeyPreventSleep = "preventSleepEnabled";
// 调度全屏弹窗总开关（默认关；缺键 = 存量库 → 默认关）
constexpr const char* kKeyFullscreenPopup = "fullscreenPopup";
// 数据库每小时自动备份（need455；缺键 = 存量库 → 默认开）
constexpr const char* kKeyHourlyBackup = "hourlyBackupEnabled";
// 动态背景（UAT6 主窗活体流质）：bool 直存；键缺失（存量库/旧版本升级）→ 默认开
constexpr const char* kKeyFluidBackground = "fluidBackgroundEnabled";
// 动态背景浓度滑杆（need#578，int % 直存 = alpha 链乘数；键缺失 = 存量库 →
// 默认 120 = Win 固定值时代 ×1.2 观感锚；越界由 sanitized 钳回 [80,170]）
constexpr const char* kKeyFluidBackgroundIntensity =
    "fluidBackgroundIntensityPercent";
// need506 定稿：首页留白动画组合开关 bool 直存；键缺失（存量库）→ 默认开
constexpr const char* kKeyHomeAnimEnabled = "homeAnimEnabled";
constexpr const char* kKeyProxyPort = "claudeProxyPort";
constexpr const char* kKeyMcpPort = "mcpPort";
// MCP 页「破坏性工具」开关：bool 直存；键缺失（存量库/旧版本升级）→ 默认关
constexpr const char* kKeyMcpAllowDestructive = "mcpAllowDestructive";
constexpr const char* kKeyWindowEffect = "windowEffect";
// 两档不透明度滑杆（int 百分比直存；键缺失 = 存量库 → 默认值 = 固定值时代终点）
constexpr const char* kKeyWindowTranslucentOpacity =
    "windowTranslucentOpacityPercent";
constexpr const char* kKeyWindowFrostedOpacity = "windowFrostedOpacityPercent";
constexpr const char* kKeyEnabledModules = "enabledModules";
// 默认模块清单迁移标记：键缺失 = 旧版本配置（见 kModuleDefaultsVersion）
constexpr const char* kKeyModuleDefaultsVersion = "moduleDefaultsVersion";

// need380 C-5：日志保留 6 档砍 3 档（永久/30/365）的存量迁移映射——
// 7/90 天（短期观察）→ 30；180 天（长期归档）→ 365；其余原样。load 时归一，幂等。
static int normalizeLegacyLogRetention(int days) {
    if (days == 7 || days == 90) return 30;
    if (days == 180) return 365;
    return days;
}
// 用户显式关闭的默认模块（自校验豁免集，见 kModuleDefaultsVersion 注释）
constexpr const char* kKeyUserDisabledModules = "userDisabledModules";
constexpr const char* kKeySidebarCollapsed = "sidebarCollapsed";
// 「记事本文件关联」（F-10 起家，F-18 改字段名 notepadAssoc*，键名沿用 F-10
// 字面量保存量兼容）：bool 直存；键缺失（存量库/旧版本升级）→ 默认关
constexpr const char* kKeyNotepadAssocEnabled = "mdAssocEnabled";
constexpr const char* kKeyNotepadAssocEverEnabled = "mdAssocEverEnabled";
// need#583：绑定面板 S4 收起标志（暂不绑定/解绑后落点，跨重启保留用户意图）
constexpr const char* kKeyWebBindDismissed = "webBindDismissed";
constexpr const char* kKeyAccentTheme = "accentTheme";
// 窗体记忆（UAT6）：还原态尺寸 0 = 无记录；sanitized 负值/越此上限归 0
//（巨值/微值的可用性由恢复侧钳制链兜底，这里只防脏数据落账）
constexpr const char* kKeyWindowRestoreWidth = "windowRestoreWidth";
constexpr const char* kKeyWindowRestoreHeight = "windowRestoreHeight";
constexpr const char* kKeyWindowMaximized = "windowMaximized";
// need556：全局快捷键组合（平台后缀键 = 跨平台隔离）
constexpr const char* kKeyGlobalHotkeyWinToggleWindow = "globalHotkeyWinToggleWindow";
constexpr const char* kKeyGlobalHotkeyWinJumpTerminal = "globalHotkeyWinJumpTerminal";
constexpr const char* kKeyGlobalHotkeyMacToggleWindow = "globalHotkeyMacToggleWindow";
constexpr const char* kKeyGlobalHotkeyMacJumpTerminal = "globalHotkeyMacJumpTerminal";
constexpr int kMaxWindowRestoreSide = 65535;

// 合法模块 ID 清单（sanitized 过滤未知项；与 kModuleId* 一一对应）
const char* const kKnownModuleIds[] = {
    kModuleIdHome, kModuleIdMarkdown,     kModuleIdGit,   kModuleIdTodo,
    kModuleIdSchedule, kModuleIdClaudeProxy, kModuleIdSettings,
    kModuleIdWallpaper, kModuleIdMcp, kModuleIdTerminal};

bool isKnownModuleId(const std::string& id) {
    for (const char* known : kKnownModuleIds) {
        if (id == known) return true;
    }
    return false;
}

// 版本化默认模块迁移表：一行 = 「该版本起新增的默认启用模块」。
// 只并入这些 ID、绝不整体重置清单。本表同时是**内容自校验**的唯一来源
//（池 bug246）：默认启用模块里「可能因漂移而缺席」的就是这些后加的模块。
struct ModuleDefaultMigration {
    int version;
    const char* moduleId;
};
constexpr ModuleDefaultMigration kModuleDefaultMigrations[] = {
    {2, kModuleIdSchedule},
    // v3：terminal（need:122）。v3 从未发版（全量本地工作），槽位安全复用。
    {3, kModuleIdTerminal},
    // v4：git（need:7 只读 git 管理器，默认启用）。v3 两行已随既有本地包落过盘，
    // git 落新槽位 v4，防「同一版本号两批不同默认清单」的歧义。
    {4, kModuleIdGit},
};

// 是否「后加的默认启用模块」（可被自校验补回，也可被用户显式关闭豁免）。
// 判据 = 在迁移表里；markdown/todo/claude_proxy 这类从首版就在默认清单的模块
// 不在表内——它们的缺席只可能来自用户关闭，不需要（也不该）自校验。
bool isMigratedDefaultModule(const std::string& id) {
    for (const auto& m : kModuleDefaultMigrations) {
        if (id == m.moduleId) return true;
    }
    return false;
}

// 默认模块清单内容自校验（池 bug246）：迁移表里每个默认 ID 逐个核对是否在清单，
// 缺则补回；exempt = 用户显式关闭的集合，命中即跳过（绝不重开用户关掉的）。
// 判据纯内容、不看版本号——「版本已到位但清单漂移少模块」（某次 save 把不含该
// 模块的内存态写回磁盘）只有内容核对能自愈。返回是否真的补了（零改动 → 零写盘）。
bool reconcileDefaultModules(std::vector<std::string>& ids,
                             const std::vector<std::string>& exempt) {
    bool changed = false;
    for (const auto& m : kModuleDefaultMigrations) {
        const std::string id = m.moduleId;
        if (std::find(exempt.begin(), exempt.end(), id) != exempt.end()) continue;
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
            ids.push_back(id);
            changed = true;
        }
    }
    return changed;
}
} // namespace

std::vector<std::string> defaultEnabledModules() {
    // wallpaper 默认关闭（平台能力因机而异）；mcp 后台监听端口，同样默认关闭
    //（开关在设置 → 模块卡）。need#533 R1b：agent 独立页摘除，智能体任务区
    // 随 MCP 开关注册（AgentModule 生命周期由装配层跟随 MCP 页接驳）。
    // schedule 默认启用（此前恒注册，开关卡补齐后存量配置经迁移 v2 并入）。
    return {kModuleIdHome, kModuleIdMarkdown, kModuleIdGit, kModuleIdTodo,
            kModuleIdSchedule, kModuleIdClaudeProxy, kModuleIdTerminal,
            kModuleIdSettings};
}

bool moduleEnabled(const SettingsConfig& cfg, const std::string& moduleId) {
    // home/settings 不可关闭（落地页 + 开关 UI 宿主）
    if (moduleId == kModuleIdHome || moduleId == kModuleIdSettings) return true;
    return std::find(cfg.enabledModules.begin(), cfg.enabledModules.end(),
                     moduleId) != cfg.enabledModules.end();
}

bool parseProxyPortInput(const std::string& text, int& out) {
    // 纯数字约束：任一非数字字符即拒绝（不静默截取，避免 "88ab" 悄悄变 88）
    if (text.empty() || text.size() > 5) return false;  // 5 位封顶（65535）
    int value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    if (value < kMinProxyPort || value > kMaxProxyPort) return false;
    out = value;
    return true;
}

bool parseMcpPortInput(const std::string& text, int& out) {
    // 与 parseProxyPortInput 同口径：只接受范围内纯数字
    if (text.empty() || text.size() > 5) return false;
    int value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    if (value < kMinMcpPort || value > kMaxMcpPort) return false;
    out = value;
    return true;
}

bool resolveThemeDark(const std::string& themeMode, bool systemPrefersDark) {
    if (themeMode == kThemeModeLight) return false;
    if (themeMode == kThemeModeDark) return true;
    // auto（含未知值，sanitized 后理论不可达）：跟随系统检测
    return systemPrefersDark;
}

core::log::Level parseLogLevel(const std::string& mode) {
    if (mode == kLogLevelDebug) return core::log::Level::Debug;
    if (mode == kLogLevelWarn) return core::log::Level::Warn;
    if (mode == kLogLevelError) return core::log::Level::Error;
    // INFO 与一切未知值（sanitized 保证正常路径只会是四档之一）
    return core::log::Level::Info;
}

// 关于卡文案。宏缺失回退（手工编译/其他 target）
#ifndef DEVDESK_VERSION
#define DEVDESK_VERSION "dev"
#endif
#ifndef DEVDESK_BUILD_TYPE
#define DEVDESK_BUILD_TYPE "?"
#endif
#ifndef DEVDESK_EUI_NEO_REV
#define DEVDESK_EUI_NEO_REV "unknown"
#endif

std::string aboutVersionLine() {
    // 版本号 = CMake project(VERSION)；__DATE__/__TIME__ 为本 TU 编译时刻。
    return std::string("DevDesk ") + DEVDESK_VERSION + " · " +
           DEVDESK_BUILD_TYPE + " · 构建 " __DATE__ " " __TIME__;
}

std::string aboutEuiNeoLine() {
    // EUI-NEO 同级源码集成，rev 取 configure 期 git rev-parse。
    // 消费政策（ADR 0006）：不锁版本、每次用最新源码——无「最低依赖 rev」；
    // 版本匹配由 scripts/check-eui-neo-version.sh 内容级守卫把关。
    return std::string("EUI-NEO rev ") + DEVDESK_EUI_NEO_REV;
}

SettingsStore::SettingsStore(core::data::SqliteDb* db) : db_(db) {}

// save() 写出的顶层键清单（与 save rows[] 由 static_assert 互锁，当前 34 个；
// #532 删上线提醒键 releaseReminderPopup 后 31→30，need#560 窗口滑杆再加 2，
// need#575 防休眠开关 +1，need#578 动态背景浓度滑杆 +1）。
constexpr const char* kTopLevelKeys[] = {
    kKeyTheme,
    kKeyThemeMode,
    kKeyEditorFontSize,
    kKeyLogLevel,
    kKeyFontScale,
    kKeyLogRetention,
    kKeyProxyAutoStart,
    kKeyAutostart,
    kKeyPreventSleep,
    kKeyFullscreenPopup,
    kKeyHourlyBackup,
    kKeyFluidBackground,
    kKeyFluidBackgroundIntensity,
    kKeyHomeAnimEnabled,
    kKeyProxyPort,
    kKeyMcpPort,
    kKeyMcpAllowDestructive,
    kKeyWindowEffect,
    kKeySidebarCollapsed,
    kKeyNotepadAssocEnabled,
    kKeyNotepadAssocEverEnabled,
    kKeyWebBindDismissed,
    kKeyAccentTheme,
    kKeyWindowRestoreWidth,
    kKeyWindowRestoreHeight,
    kKeyWindowMaximized,
    kKeyGlobalHotkeyWinToggleWindow,
    kKeyGlobalHotkeyWinJumpTerminal,
    kKeyGlobalHotkeyMacToggleWindow,
    kKeyGlobalHotkeyMacJumpTerminal,
    kKeyEnabledModules,
    kKeyModuleDefaultsVersion,
    kKeyUserDisabledModules,
    kKeyWindowTranslucentOpacity,
    kKeyWindowFrostedOpacity,
};

const char* SettingsStore::keyNamespace() { return "config.json:"; }

std::size_t SettingsStore::topLevelKeyCount() {
    return sizeof(kTopLevelKeys) / sizeof(kTopLevelKeys[0]);
}

SettingsConfig SettingsStore::sanitized(const SettingsConfig& cfg) {
    SettingsConfig out = cfg;
    if (out.fontScalePercent < kMinFontScalePercent) {
        out.fontScalePercent = kMinFontScalePercent;
    }
    if (out.fontScalePercent > kMaxFontScalePercent) {
        out.fontScalePercent = kMaxFontScalePercent;
    }
    if (out.logRetentionDays < 0) out.logRetentionDays = 0;
    if (out.logRetentionDays > kMaxLogRetentionDays) {
        out.logRetentionDays = kMaxLogRetentionDays;
    }
    if (out.logLevel != kLogLevelDebug && out.logLevel != kLogLevelWarn &&
        out.logLevel != kLogLevelError) {
        out.logLevel = kLogLevelInfo;
    }
    // 钳制区间与 core::theme::setEditorFontSize 同口径。
    if (out.editorFontSize < kMinEditorFontSize) {
        out.editorFontSize = kMinEditorFontSize;
    }
    if (out.editorFontSize > kMaxEditorFontSize) {
        out.editorFontSize = kMaxEditorFontSize;
    }
    // 越界/0/负数不钳边界、回落默认 8888（0 钳到 1 会得到必然 bind 失败/被特权的端口）。
    if (out.proxyPort < kMinProxyPort || out.proxyPort > kMaxProxyPort) {
        out.proxyPort = kDefaultProxyPort;
    }
    // mcpPort 同口径：越界/0/负回落 8931（不钳边界）。
    if (out.mcpPort < kMinMcpPort || out.mcpPort > kMaxMcpPort) {
        out.mcpPort = kDefaultMcpPort;
    }
    // 只认三档，未知值收敛 auto；不在此解析 auto→darkTheme（保持纯函数）。
    if (out.themeMode != kThemeModeLight && out.themeMode != kThemeModeDark) {
        out.themeMode = kThemeModeAuto;
    }
    // 窗体记忆：负值/越上限归 0 = 无记录（0 是「无记录」哨兵，不能钳到别的合法值——
    // 负值钳 1 会把脏数据变成 1px 窗口记录；巨值由恢复侧收缩链兜底，这里只防落账）
    if (out.windowRestoreWidth < 0 || out.windowRestoreWidth > kMaxWindowRestoreSide) {
        out.windowRestoreWidth = 0;
    }
    if (out.windowRestoreHeight < 0 || out.windowRestoreHeight > kMaxWindowRestoreSide) {
        out.windowRestoreHeight = 0;
    }
    if (out.windowEffect != kWindowEffectTranslucent &&
        out.windowEffect != kWindowEffectFrosted) {
        out.windowEffect = kWindowEffectOff;
    }
    // 滑杆值域钳制（护栏：下限 = 最透可用值，见 settings_config.h 常量注释）
    out.windowTranslucentOpacityPercent = std::clamp(
        out.windowTranslucentOpacityPercent, kMinWindowTranslucentOpacityPercent,
        kMaxWindowOpacityPercent);
    out.windowFrostedOpacityPercent =
        std::clamp(out.windowFrostedOpacityPercent, kMinWindowFrostedOpacityPercent,
                   kMaxWindowOpacityPercent);
    // 动态背景浓度钳 [80,170]（护栏依据见 settings_config.h 常量注释）
    out.fluidBackgroundIntensityPercent = std::clamp(
        out.fluidBackgroundIntensityPercent,
        kMinFluidBackgroundIntensityPercent,
        kMaxFluidBackgroundIntensityPercent);
    if (out.accentTheme != "clay" && out.accentTheme != "purple" &&
        out.accentTheme != "pink" && out.accentTheme != "blue") {
        out.accentTheme = "clay";
    }
    // 未知 ID 过滤（防手改 config）+ 去重 + 强制补齐恒启用项（home/settings）。
    std::vector<std::string> modules;
    modules.reserve(out.enabledModules.size());
    for (const auto& id : out.enabledModules) {
        if (isKnownModuleId(id) &&
            std::find(modules.begin(), modules.end(), id) == modules.end()) {
            modules.push_back(id);
        }
    }
    for (const char* alwaysOn : {kModuleIdHome, kModuleIdSettings}) {
        if (std::find(modules.begin(), modules.end(), alwaysOn) ==
            modules.end()) {
            modules.push_back(alwaysOn);
        }
    }
    out.enabledModules = std::move(modules);
    // 豁免集归一（池 bug246）：只保留「迁移表里的默认模块 + 当前不在启用清单」的
    // ID，去重。写入方是**用户关闭动作**（settings_module::applyModuleEnabled），
    // 这里只做清理：重新打开 → 清单里有它 → 自动移出豁免集，避免残留误豁免。
    // 刻意不在此处「从清单缺席反推新豁免」——那会把漂移态（某次 save 写回了不含
    // 该模块的内存态）永久固化成「用户的选择」，正是本 bug 要修的成因。
    std::vector<std::string> userDisabled;
    for (const auto& id : out.userDisabledModules) {
        if (!isMigratedDefaultModule(id)) continue;
        if (std::find(out.enabledModules.begin(), out.enabledModules.end(), id) !=
            out.enabledModules.end()) {
            continue;
        }
        if (std::find(userDisabled.begin(), userDisabled.end(), id) ==
            userDisabled.end()) {
            userDisabled.push_back(id);
        }
    }
    out.userDisabledModules = std::move(userDisabled);
    return out;
}

// clearColor 纱 = 全窗唯一透出层（macOS NSWindow 背景层已退役；两层串联会把桌面
// 透出压到个位数百分比，历轮定标史见 git log）。半透/磨砂 alpha 由 cfg 滑杆值
// 驱动（无 cfg 版 = 默认 SettingsConfig，即滑杆默认值）：越界钳回值域——对比度
// 护栏（test_settings settings_window_effect_contrast_guard）只保「更不透明」
// 方向：更不透明只会抬高对比度（两主题正文/次要文字仍 ≥ 4.5:1），更透则塌破，
// 故滑杆下限锚护栏测算过的最透可用值、上限 100 = 纱全实。
float windowEffectAlpha(const std::string& mode, const SettingsConfig& cfg) {
    if (mode == kWindowEffectTranslucent) {
        return static_cast<float>(std::clamp(cfg.windowTranslucentOpacityPercent,
                                             kMinWindowTranslucentOpacityPercent,
                                             kMaxWindowOpacityPercent)) /
               100.0f;
    }
    if (mode == kWindowEffectFrosted) {
        return static_cast<float>(std::clamp(cfg.windowFrostedOpacityPercent,
                                             kMinWindowFrostedOpacityPercent,
                                             kMaxWindowOpacityPercent)) /
               100.0f;
    }
    return 1.0f;  // off / 未知值：实色
}

float windowEffectAlpha(const std::string& mode) {
    return windowEffectAlpha(mode, SettingsConfig{});
}

float windowEffectTitleBarAlpha(const std::string& mode) {
    // bug274：winbg（NSWindow backgroundColor）层从透出叠加链**退役**——半透/磨砂档
    // 传 0（macOS 窗口背景全透明，标题栏条带观感改由 GL 纱（半透）或标题栏条材质视图
    //（磨砂，EUI-NEO BehindWindow）承担，与内容区天然融为一体）；Windows 自绘壳无系统
    // 标题栏，本值历来 inert。仅 off 档保 1.0（实色档窗口背景 = 主题实色兜底）。
    if (mode == kWindowEffectTranslucent) return 0.0f;
    if (mode == kWindowEffectFrosted) return 0.0f;
    return 1.0f;
}

float windowEffectThemeOpacity(const std::string& mode) {
    return windowEffectThemeOpacity(mode, SettingsConfig{});
}

float windowEffectThemeOpacity(const std::string& mode,
                               const SettingsConfig& cfg) {
    // 有效不透明度 = 1 − (1−标题栏α)(1−内容区α)；对无材质档精确成立，磨砂档不适用。
    const float content = windowEffectAlpha(mode, cfg);
    const float bar = windowEffectTitleBarAlpha(mode);
    return 1.0f - (1.0f - bar) * (1.0f - content);
}

// 磨砂滑杆（%）→ 材质窗不透明度：两端锚 30%→240/255（下限态 = 材质叠加缺省值，
// 桌面透出 6%）、100%→1.0；与磨砂纱同源线性单调（「磨砂更实」单一语义）。
float windowEffectMaterialOpacity(int frostedOpacityPercent) {
    const int clamped = std::clamp(frostedOpacityPercent,
                                   kMinWindowFrostedOpacityPercent,
                                   kMaxWindowOpacityPercent);
    constexpr float kMaterialBase = 240.0f / 255.0f;
    const float t =
        static_cast<float>(clamped - kMinWindowFrostedOpacityPercent) /
        static_cast<float>(kMaxWindowOpacityPercent -
                           kMinWindowFrostedOpacityPercent);
    return kMaterialBase + t * (1.0f - kMaterialBase);
}

core::platform::WindowEffect windowEffectRequest(const std::string& mode) {
    if (mode == kWindowEffectFrosted) {
        // UAT6 真机两连「磨砂直接没半透效果了，底色变成灰色」：Acrylic→Mica。
        // DWMSBT_TRANSIENTWINDOW 是系统给菜单/浮层的 transient 材质，用于常驻主窗
        // 时落进系统的回退策略高发区（最大化/失焦态常见表现 = 材质不渲、窗底成实
        // 色灰——真机症状同形；本机 1920×1080@125% 工作区 1680×860，主窗自 9-27 起
        // 「放不下即启动最大化」恒常驻最大化态，e554acde 又记忆最大化标志）。
        // Mica（DWMSBT_MAINWINDOW）是主窗材质，无 transient 回退类；最大化态窗后
        // 无活物，blur 实时性差异视觉不可辨。M-3 门控桥已把 Mica 映射 "frosted"
        //（main.cpp activeWindowEffectTier），降级 UX 不变；macOS Mica 族挂同一
        // NSVisualEffectView 材质视图（window_effect_macos.mm），不受影响。若换
        // Mica 后真机仍灰底，根因收敛到 EUI-NEO 自绘壳系列（逐像素透明/backdrop
        // 渲染）——见本批报告取证项，非本层请求。
        return core::platform::WindowEffect::Mica;
    }
    // off / translucent（含未知值）：显式关 backdrop，视觉由 clearColor alpha 决定
    return core::platform::WindowEffect::None;
}

std::string windowEffectDegradedHint(const std::string& mode,
                                     core::platform::WindowEffect active) {
    // UAT3 #10（用户拍板删除）：「当前系统不支持窗口半透/磨砂」提示行不再显示——
    // 恒返回空串，设置页外观卡的提示行按 empty 条件渲染整行不建。自动降级行为原样
    // 保留：降级判定在 applyWindowVisuals（按请求档落 clearColor/backdrop）与
    // EUI-NEO 主循环 activeWindowEffect 回写，与提示文案互不依赖。签名保留（调用方
    // settings_ui_cards.cpp 仍按此取行文案；mode/active 照传，空串即不渲染）。
    (void)mode;
    (void)active;
    return {};
}

void applyWindowVisuals(const SettingsConfig& cfg) {
    const std::string& mode = cfg.windowEffect;
    // bug274 定标指纹（装机 --verify-app-str 校验串来源；每进程首调用记一条）
    static const bool s_bug274Calib = [] {
        LOG_INFO("窗口效果定标 bug274：半透 clearColor 单层 0.80 / winbg 退役");
        return true;
    }();
    (void)s_bug274Calib;
    // 档位单值先落 core（sidebar/about 的磨砂铺色按档带 alpha 读它；
    // 启动恢复 / 切档 / 主题切换三处都走本漏斗，写这里即全覆盖）
    core::window_effect_state::setCurrent(mode);
    const core::theme::Tokens& theme = core::theme::current();
    const eui::Color& bg = theme.colors.background;
    app::setClearColor(eui::Color{bg.r, bg.g, bg.b, windowEffectAlpha(mode, cfg)});
    // 标题栏底：同主题色独立 alpha；显式 customColor 避开 EUI-NEO 按 clearColor 推导的兜底（那条把两处 alpha 绑成同值）。
    const auto channel = [](float v) -> unsigned {
        const float c = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        return static_cast<unsigned>(c * 255.0f + 0.5f);
    };
    core::platform::TitleBarAppearance appearance{theme.isDark};
    appearance.customColor = true;
    appearance.colorAbgr = (channel(bg.b) << 16) | (channel(bg.g) << 8) |
                           channel(bg.r);   // COLORREF 0x00BBGGRR
    appearance.colorAlpha = windowEffectTitleBarAlpha(mode);
    // macOS：内容区延伸进标题栏 —— 让动态背景覆盖标题栏（否则标题栏是 AppKit
    // 非客户区，只能落一块静态底色，与窗体割裂）。
    appearance.extendContentIntoTitleBar = true;
    app::setTitleBarAppearance(appearance);
    // 材质层不透明度统一按磨砂滑杆值下发（半透/off 档材质不在合成链，值 inert；
    // 切回磨砂档时本漏斗重跑即取到当前滑杆值）。setter 只存值，重挂靠 EUI-NEO
    // 主循环 revision 漏斗下一帧生效。
    core::platform::setMaterialWindowOpacity(
        windowEffectMaterialOpacity(cfg.windowFrostedOpacityPercent));
    // backdrop 请求下一帧应用；实际生效值经 activeWindowEffect() 回查、降级由设置页提示。
    app::setWindowEffect(windowEffectRequest(mode));
}

namespace {

// app_config 表里「某顶层键对应的行」：键名 = 命名空间前缀 + 顶层键名。
inline std::string configKey(const char* topKey) {
    return std::string(SettingsStore::keyNamespace()) + topKey;
}

// 按 key 取值；键缺失 → fail(NotFound)。「键缺失」用默认值，「值为空串」按字面生效。
core::Result<std::string> rowValue(
    const std::vector<core::appconfig::Entry>& rows, const std::string& key) {
    for (const auto& r : rows) {
        if (r.key == key) return core::Result<std::string>::ok(r.value);
    }
    return core::Result<std::string>::fail(
        core::ErrorCode::NotFound, "app_config 无此键: " + key);
}

// 行文本 → JsonValue；解析失败报错（不静默当默认值，否则坏写会悄悄换掉用户设置）。
core::Result<platform::json::JsonValue> parseRow(const std::string& key,
                                                  const std::string& text) {
    auto parsed = platform::json::parse(text);
    if (parsed.isFail()) {
        return core::Result<platform::json::JsonValue>::fail(
            parsed.errorCode(), "app_config[" + key + "] 值不是合法 JSON: " +
                                    parsed.errorMessage());
    }
    return parsed;
}

// JsonValue → 行文本。失败（序列化异常）如实报错。
core::Result<std::string> encodeRow(const char* topKey,
                                    const platform::json::JsonValue& v) {
    auto text = platform::json::stringify(v, /*pretty=*/false);
    if (text.isFail()) {
        return core::Result<std::string>::fail(
            text.errorCode(),
            std::string("配置字段序列化失败（") + topKey + "): " +
                text.errorMessage());
    }
    return text;
}

} // namespace

SettingsConfig SettingsStore::load() const {
    auto loaded = loadChecked();
    if (loaded.isFail()) {
        // load 不能返回 Result，故把「读不到」升级成 ERROR 日志：配置已回退默认。
        LOG_ERROR("Settings: 读取应用配置失败，回退默认值（本次改动将无法保存）: " +
                  loaded.errorMessage());
        return sanitized(SettingsConfig{});
    }
    return loaded.value();
}

core::Result<SettingsConfig> SettingsStore::loadChecked() const {
    SettingsConfig cfg;  // 全默认值兜底
    if (db_ == nullptr) {
        return core::Result<SettingsConfig>::fail(
            core::ErrorCode::NotFound,
            "应用数据库未就绪（core::appDatabase() 为空：装配段漏 "
            "registerAppDatabase，或已注销）");
    }
    auto rows = core::appconfig::listWithPrefix(*db_, keyNamespace());
    if (rows.isFail()) {
        return core::Result<SettingsConfig>::fail(
            rows.errorCode(),
            "读取 app_config 失败（表不存在或 SQL 失败）: " + rows.errorMessage());
    }
    const std::vector<core::appconfig::Entry>& all = rows.value();

    const auto readRow = [&](const char* topKey)
        -> core::Result<std::string> {
        return rowValue(all, configKey(topKey));
    };

    if (auto raw = readRow(kKeyTheme); raw.isOk()) {
        auto v = parseRow(configKey(kKeyTheme), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isString()) {
            // 只认 "light" 为浅色，其余一律深色（默认值安全）
            cfg.darkTheme = (v.value().asString() != "light");
        }
    }
    if (auto raw = readRow(kKeyThemeMode); raw.isOk()) {
        auto v = parseRow(configKey(kKeyThemeMode), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isString()) {
            const std::string mode = v.value().asString();
            if (mode == kThemeModeAuto || mode == kThemeModeLight ||
                mode == kThemeModeDark) {
                cfg.themeMode = mode;
            }
        }
    }
    if (auto raw = readRow(kKeyFontScale); raw.isOk()) {
        auto v = parseRow(configKey(kKeyFontScale), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) cfg.fontScalePercent = static_cast<int>(v.value().asInt());
    }
    if (auto raw = readRow(kKeyLogRetention); raw.isOk()) {
        auto v = parseRow(configKey(kKeyLogRetention), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) {
            cfg.logRetentionDays = static_cast<int>(v.value().asInt());
        }
    }
    // need380 C-5：加载处一次性归一到新 3 档（不丢用户原意图）
    cfg.logRetentionDays = normalizeLegacyLogRetention(cfg.logRetentionDays);
    if (auto raw = readRow(kKeyEditorFontSize); raw.isOk()) {
        auto v = parseRow(configKey(kKeyEditorFontSize), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) {
            cfg.editorFontSize = static_cast<int>(v.value().asInt());
        }
    }
    if (auto raw = readRow(kKeyLogLevel); raw.isOk()) {
        auto v = parseRow(configKey(kKeyLogLevel), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isString()) cfg.logLevel = v.value().asString();
    }
    if (auto raw = readRow(kKeyProxyAutoStart); raw.isOk()) {
        auto v = parseRow(configKey(kKeyProxyAutoStart), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.claudeProxyAutoStart = v.value().asBool();
    }
    if (auto raw = readRow(kKeyAutostart); raw.isOk()) {
        auto v = parseRow(configKey(kKeyAutostart), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.autostartEnabled = v.value().asBool();
    }
    // need575：防系统休眠；缺键（存量库/旧版本升级）→ 默认关
    if (auto raw = readRow(kKeyPreventSleep); raw.isOk()) {
        auto v = parseRow(configKey(kKeyPreventSleep), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.preventSleepEnabled = v.value().asBool();
    }
    if (auto raw = readRow(kKeyFullscreenPopup); raw.isOk()) {
        auto v = parseRow(configKey(kKeyFullscreenPopup), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.fullscreenPopup = v.value().asBool();
    }
    if (auto raw = readRow(kKeyHourlyBackup); raw.isOk()) {
        auto v = parseRow(configKey(kKeyHourlyBackup), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.hourlyBackupEnabled = v.value().asBool();
    }
    if (auto raw = readRow(kKeyFluidBackground); raw.isOk()) {
        auto v = parseRow(configKey(kKeyFluidBackground), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.fluidBackgroundEnabled = v.value().asBool();
    }
    // 动态背景浓度滑杆（need#578）：键缺失（存量库）→ 默认 120；越界由 sanitized 钳回
    if (auto raw = readRow(kKeyFluidBackgroundIntensity); raw.isOk()) {
        auto v = parseRow(configKey(kKeyFluidBackgroundIntensity), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) {
            cfg.fluidBackgroundIntensityPercent =
                static_cast<int>(v.value().asInt());
        }
    }
    // need506 定稿：首页留白动画开关；缺键 → 默认开。
    if (auto raw = readRow(kKeyHomeAnimEnabled); raw.isOk()) {
        auto v = parseRow(configKey(kKeyHomeAnimEnabled), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.homeAnimEnabled = v.value().asBool();
    }
    if (auto raw = readRow(kKeyProxyPort); raw.isOk()) {
        auto v = parseRow(configKey(kKeyProxyPort), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) cfg.proxyPort = static_cast<int>(v.value().asInt());
    }
    // MCP 端口：键缺失（存量库/旧版本升级）→ 默认 8931；越界由 sanitized 回落。
    if (auto raw = readRow(kKeyMcpPort); raw.isOk()) {
        auto v = parseRow(configKey(kKeyMcpPort), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) cfg.mcpPort = static_cast<int>(v.value().asInt());
    }
    if (auto raw = readRow(kKeyWindowEffect); raw.isOk()) {
        auto v = parseRow(configKey(kKeyWindowEffect), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isString()) cfg.windowEffect = v.value().asString();
    }
    // 两档不透明度滑杆（键缺失 = 存量库 → 默认值；越界由 sanitized 钳回值域）
    if (auto raw = readRow(kKeyWindowTranslucentOpacity); raw.isOk()) {
        auto v = parseRow(configKey(kKeyWindowTranslucentOpacity), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) {
            cfg.windowTranslucentOpacityPercent =
                static_cast<int>(v.value().asInt());
        }
    }
    if (auto raw = readRow(kKeyWindowFrostedOpacity); raw.isOk()) {
        auto v = parseRow(configKey(kKeyWindowFrostedOpacity), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) {
            cfg.windowFrostedOpacityPercent = static_cast<int>(v.value().asInt());
        }
    }
    if (auto raw = readRow(kKeySidebarCollapsed); raw.isOk()) {
        auto v = parseRow(configKey(kKeySidebarCollapsed), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.sidebarCollapsed = v.value().asBool();
    }
    // 「记事本文件关联」（F-18）：键缺失（存量库/旧版本升级）→ 默认关/从未开过
    if (auto raw = readRow(kKeyNotepadAssocEnabled); raw.isOk()) {
        auto v = parseRow(configKey(kKeyNotepadAssocEnabled), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.notepadAssocEnabled = v.value().asBool();
    }
    if (auto raw = readRow(kKeyNotepadAssocEverEnabled); raw.isOk()) {
        auto v = parseRow(configKey(kKeyNotepadAssocEverEnabled), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.notepadAssocEverEnabled = v.value().asBool();
    }
    // need#583：键缺失（存量库/旧版本升级）→ 默认收起前的展开态按 false 处理
    if (auto raw = readRow(kKeyWebBindDismissed); raw.isOk()) {
        auto v = parseRow(configKey(kKeyWebBindDismissed), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.webBindDismissed = v.value().asBool();
    }
    // MCP 页「破坏性工具」开关：缺键 = 存量库 → 默认关；坏值原样 fail，不静默当 false
    if (auto raw = readRow(kKeyMcpAllowDestructive); raw.isOk()) {
        auto v = parseRow(configKey(kKeyMcpAllowDestructive), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.mcpAllowDestructive = v.value().asBool();
    }
    // 窗体记忆（UAT6）：键缺失（首启动/旧版本升级）→ 默认 0/0/false = 无记录
    if (auto raw = readRow(kKeyWindowRestoreWidth); raw.isOk()) {
        auto v = parseRow(configKey(kKeyWindowRestoreWidth), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) cfg.windowRestoreWidth = static_cast<int>(v.value().asInt());
    }
    if (auto raw = readRow(kKeyWindowRestoreHeight); raw.isOk()) {
        auto v = parseRow(configKey(kKeyWindowRestoreHeight), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) cfg.windowRestoreHeight = static_cast<int>(v.value().asInt());
    }
    if (auto raw = readRow(kKeyWindowMaximized); raw.isOk()) {
        auto v = parseRow(configKey(kKeyWindowMaximized), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isBool()) cfg.windowMaximized = v.value().asBool();
    }
    // need556：全局快捷键组合串（键缺失 = 空串 = 未绑定，属合法默认）
    if (auto raw = readRow(kKeyGlobalHotkeyWinToggleWindow); raw.isOk()) {
        auto v = parseRow(configKey(kKeyGlobalHotkeyWinToggleWindow), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isString()) cfg.globalHotkeyWinToggleWindow = v.value().asString();
    }
    if (auto raw = readRow(kKeyGlobalHotkeyWinJumpTerminal); raw.isOk()) {
        auto v = parseRow(configKey(kKeyGlobalHotkeyWinJumpTerminal), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isString()) cfg.globalHotkeyWinJumpTerminal = v.value().asString();
    }
    if (auto raw = readRow(kKeyGlobalHotkeyMacToggleWindow); raw.isOk()) {
        auto v = parseRow(configKey(kKeyGlobalHotkeyMacToggleWindow), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isString()) cfg.globalHotkeyMacToggleWindow = v.value().asString();
    }
    if (auto raw = readRow(kKeyGlobalHotkeyMacJumpTerminal); raw.isOk()) {
        auto v = parseRow(configKey(kKeyGlobalHotkeyMacJumpTerminal), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isString()) cfg.globalHotkeyMacJumpTerminal = v.value().asString();
    }
    if (auto raw = readRow(kKeyAccentTheme); raw.isOk()) {
        auto v = parseRow(configKey(kKeyAccentTheme), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isString()) cfg.accentTheme = v.value().asString();
    }
    // 字符串数组；未知 ID 忽略 + WARN（防脏数据打死模块）；键缺失 → 默认全启用。
    bool enabledModulesStored = false;
    if (auto raw = readRow(kKeyEnabledModules); raw.isOk()) {
        auto v = parseRow(configKey(kKeyEnabledModules), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isArray()) {
            std::vector<std::string> ids;
            for (int i = 0; i < v.value().size(); ++i) {
                platform::json::JsonValue item = v.value()[i];
                if (!item.isString()) continue;
                const std::string id = item.asString();
                if (!isKnownModuleId(id)) {
                    LOG_WARN("Settings: enabledModules 含未知模块 ID \"" + id +
                             "\"，已忽略");
                    continue;
                }
                ids.push_back(id);
            }
            cfg.enabledModules = std::move(ids);
            enabledModulesStored = true;
        }
    }
    // 用户显式关闭的默认模块（自校验豁免集）。未知 ID / 非默认模块一律丢弃——
    // 只有迁移表里的默认启用模块需要豁免，其余模块的缺席本来就是默认态。
    if (auto raw = readRow(kKeyUserDisabledModules); raw.isOk()) {
        auto v = parseRow(configKey(kKeyUserDisabledModules), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isArray()) {
            std::vector<std::string> disabled;
            for (int i = 0; i < v.value().size(); ++i) {
                platform::json::JsonValue item = v.value()[i];
                if (!item.isString()) continue;
                const std::string id = item.asString();
                if (!isMigratedDefaultModule(id)) continue;
                if (std::find(disabled.begin(), disabled.end(), id) ==
                    disabled.end()) {
                    disabled.push_back(id);
                }
            }
            cfg.userDisabledModules = std::move(disabled);
        }
    }
    // 默认模块清单内容自校验（池 bug246；替代原先「只在版本号落后时迁移」的判据）：
    // 逐个核对迁移表的每个默认 ID 是否在清单，缺则补——豁免用户显式关闭的
    //（userDisabledModules）。这同时覆盖老路径「版本号落后 → 并入新默认模块」：
    // 落后处必然「清单缺该模块且无豁免记录」，结果一致。
    // 版本号只作为回写标记保留（表示本配置已见过该档默认清单）。
    // 无缺失则一个键都不写（零写放大）；只回写受影响的键，不借 load 重写整份配置。
    int storedDefaultsVersion = 0;
    if (auto raw = readRow(kKeyModuleDefaultsVersion); raw.isOk()) {
        auto v = parseRow(configKey(kKeyModuleDefaultsVersion), raw.value());
        if (v.isFail()) return core::Result<SettingsConfig>::fail(
            v.errorCode(), v.errorMessage());
        if (v.value().isNumber()) {
            storedDefaultsVersion = static_cast<int>(v.value().asInt());
        }
    }
    cfg.moduleDefaultsVersion = std::max(storedDefaultsVersion, kModuleDefaultsVersion);
    if (enabledModulesStored) {
        const bool reconciled =
            reconcileDefaultModules(cfg.enabledModules, cfg.userDisabledModules);
        const bool versionBehind = storedDefaultsVersion < kModuleDefaultsVersion;
        if (reconciled) {
            LOG_WARN("Settings: enabledModules 清单缺默认启用模块，已自校验补回");
        }
        if (reconciled || versionBehind) {
            const auto modsText = encodeRow(
                kKeyEnabledModules,
                platform::json::makeStringArray(cfg.enabledModules));
            const auto versionText = encodeRow(
                kKeyModuleDefaultsVersion,
                platform::json::makeInt(kModuleDefaultsVersion));
            if (modsText.isFail() || versionText.isFail()) {
                LOG_WARN("Settings: 模块默认清单迁移文本编码失败（本次会话内存态已生效，"
                         "下次启动重试）");
            } else {
                std::vector<core::appconfig::Entry> entries = {
                    {configKey(kKeyEnabledModules), modsText.value(), 0},
                    {configKey(kKeyModuleDefaultsVersion), versionText.value(), 0}};
                auto wrote = db_->transaction([&]() -> core::Result<void> {
                    return core::appconfig::setMany(*db_, entries);
                });
                if (wrote.isFail()) {
                    LOG_WARN("Settings: 模块默认清单迁移回写失败（本次会话内存态已生效，"
                             "下次启动重试）: " + wrote.errorMessage());
                }
            }
        }
    }
    return core::Result<SettingsConfig>::ok(sanitized(cfg));
}

core::Result<void> SettingsStore::save(const SettingsConfig& cfgRaw) const {
    const SettingsConfig cfg = sanitized(cfgRaw);
    if (db_ == nullptr) {
        // 绝不静默成功：调用方刚改的设置会被丢掉，用户却看不到任何报错
        return core::Result<void>::fail(
            core::ErrorCode::NotFound,
            "应用数据库未就绪（core::appDatabase() 为空），配置未保存");
    }

    struct Row { const char* key; platform::json::JsonValue value; };
    const Row rows[] = {
        {kKeyTheme,
         platform::json::makeString(cfg.darkTheme ? "dark" : "light")},
        // themeMode 与 theme 双写：前者 = 用户意图，后者 = 当前解析档（main.cpp 启动路径只认 theme）。
        {kKeyThemeMode, platform::json::makeString(cfg.themeMode)},
        {kKeyEditorFontSize, platform::json::makeInt(cfg.editorFontSize)},
        {kKeyLogLevel, platform::json::makeString(cfg.logLevel)},
        {kKeyFontScale, platform::json::makeInt(cfg.fontScalePercent)},
        {kKeyLogRetention, platform::json::makeInt(cfg.logRetentionDays)},
        {kKeyProxyAutoStart, platform::json::makeBool(cfg.claudeProxyAutoStart)},
        {kKeyAutostart, platform::json::makeBool(cfg.autostartEnabled)},
        {kKeyPreventSleep, platform::json::makeBool(cfg.preventSleepEnabled)},
        {kKeyFullscreenPopup, platform::json::makeBool(cfg.fullscreenPopup)},
        {kKeyHourlyBackup, platform::json::makeBool(cfg.hourlyBackupEnabled)},
        {kKeyFluidBackground, platform::json::makeBool(cfg.fluidBackgroundEnabled)},
        {kKeyFluidBackgroundIntensity,
         platform::json::makeInt(cfg.fluidBackgroundIntensityPercent)},
        {kKeyHomeAnimEnabled, platform::json::makeBool(cfg.homeAnimEnabled)},
        {kKeyProxyPort, platform::json::makeInt(cfg.proxyPort)},
        {kKeyMcpPort, platform::json::makeInt(cfg.mcpPort)},
        {kKeyMcpAllowDestructive,
         platform::json::makeBool(cfg.mcpAllowDestructive)},
        {kKeyWindowEffect, platform::json::makeString(cfg.windowEffect)},
        {kKeyWindowTranslucentOpacity,
         platform::json::makeInt(cfg.windowTranslucentOpacityPercent)},
        {kKeyWindowFrostedOpacity,
         platform::json::makeInt(cfg.windowFrostedOpacityPercent)},
        {kKeySidebarCollapsed, platform::json::makeBool(cfg.sidebarCollapsed)},
        {kKeyNotepadAssocEnabled, platform::json::makeBool(cfg.notepadAssocEnabled)},
        {kKeyNotepadAssocEverEnabled, platform::json::makeBool(cfg.notepadAssocEverEnabled)},
        {kKeyWebBindDismissed, platform::json::makeBool(cfg.webBindDismissed)},
        {kKeyAccentTheme, platform::json::makeString(cfg.accentTheme)},
        {kKeyWindowRestoreWidth, platform::json::makeInt(cfg.windowRestoreWidth)},
        {kKeyWindowRestoreHeight, platform::json::makeInt(cfg.windowRestoreHeight)},
        {kKeyWindowMaximized, platform::json::makeBool(cfg.windowMaximized)},
        // need556：全局快捷键组合（空串 = 停用，字符串直接存取不 sanitize）
        {kKeyGlobalHotkeyWinToggleWindow,
         platform::json::makeString(cfg.globalHotkeyWinToggleWindow)},
        {kKeyGlobalHotkeyWinJumpTerminal,
         platform::json::makeString(cfg.globalHotkeyWinJumpTerminal)},
        {kKeyGlobalHotkeyMacToggleWindow,
         platform::json::makeString(cfg.globalHotkeyMacToggleWindow)},
        {kKeyGlobalHotkeyMacJumpTerminal,
         platform::json::makeString(cfg.globalHotkeyMacJumpTerminal)},
        {kKeyEnabledModules,
         platform::json::makeStringArray(cfg.enabledModules)},
        {kKeyModuleDefaultsVersion, platform::json::makeInt(cfg.moduleDefaultsVersion)},
        {kKeyUserDisabledModules,
         platform::json::makeStringArray(cfg.userDisabledModules)},
    };
    static_assert(sizeof(rows) / sizeof(rows[0]) ==
                      sizeof(kTopLevelKeys) / sizeof(kTopLevelKeys[0]),
                  "SettingsStore::save rows[] 必须与 kTopLevelKeys 保持同数");

    std::vector<core::appconfig::Entry> entries;
    std::vector<std::string> keep;
    entries.reserve(sizeof(rows) / sizeof(rows[0]));
    keep.reserve(sizeof(rows) / sizeof(rows[0]));
    for (const auto& r : rows) {
        auto text = encodeRow(r.key, r.value);
        if (text.isFail()) return core::Result<void>::fail(
            text.errorCode(), text.errorMessage());
        entries.push_back(core::appconfig::Entry{configKey(r.key),
                                                 text.value(), 0});
        keep.push_back(configKey(r.key));
    }

    // 写入与清除非本前缀键放同一个事务：避免中间态被别线程读到。
    return db_->transaction([&]() -> core::Result<void> {
        auto wrote = core::appconfig::setMany(*db_, entries);
        if (wrote.isFail()) return wrote;
        return core::appconfig::eraseWithPrefixExcept(*db_, keyNamespace(), keep);
    });
}

} // namespace module::settings
