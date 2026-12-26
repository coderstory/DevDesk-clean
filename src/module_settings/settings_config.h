// 设置页配置模型 + 持久化（SQLite app_config 表）；关键契约：load() 返回值已 sanitized
//（越界钳制 / 未知枚举收敛 / 模块 ID 过滤）；themeMode 是用户意图、darkTheme 是生效档；
// logRetentionDays 0 = 永久。
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include "core/platform/window_effect.h"
#include "core/logging.h"
#include "core/mcp_port.h"
#include "core/proxy_port.h"
#include "core/result.h"
#include "core/sqlite_db.h"
#include "core/global_hotkey_actions.h"  // kGlobalHotkeyActions（热键键缺失态默认组合，need556）

namespace module::settings {

// 编辑器字号范围（px；与 core::theme::setEditorFontSize 钳制区间一致）
constexpr int kDefaultEditorFontSize = 15;
constexpr int kMinEditorFontSize = 10;
constexpr int kMaxEditorFontSize = 32;

constexpr int kMinFontScalePercent = 80;
constexpr int kMaxFontScalePercent = 130;
// 日志保留天数上限（0 = 永久）
constexpr int kMaxLogRetentionDays = 3650;
// Claude 代理端口：取值唯一来源 = core/proxy_port.h（避免各处自定义同值常量）。
constexpr int kDefaultProxyPort = ::core::kDefaultProxyPort;
constexpr int kMinProxyPort = ::core::kMinProxyPort;
constexpr int kMaxProxyPort = ::core::kMaxProxyPort;
// MCP 服务端口：取值唯一来源 = core/mcp_port.h（module_* 互不 include，共用 core 常量头）。
constexpr int kDefaultMcpPort = ::core::kDefaultMcpPort;
constexpr int kMinMcpPort = ::core::kMinMcpPort;
constexpr int kMaxMcpPort = ::core::kMaxMcpPort;

// 模块开关 ID：与 pageIdToString 的小写对齐；pet 不是 Router 页面模块，同经门控。
inline constexpr const char* kModuleIdHome = "home";
inline constexpr const char* kModuleIdMarkdown = "markdown";
inline constexpr const char* kModuleIdTodo = "todo";
// schedule：默认启用（定时调度页 + 引擎宿主；此前恒注册，开关卡补齐后走通用门控）。
inline constexpr const char* kModuleIdSchedule = "schedule";
inline constexpr const char* kModuleIdClaudeProxy = "claude_proxy";
inline constexpr const char* kModuleIdSettings = "settings";
// wallpaper：默认关闭，用户主动启用；平台能力不支持时工厂仍返回 nullptr（开关不生效）。
inline constexpr const char* kModuleIdWallpaper = "wallpaper";
// mcp：默认关闭的后台服务型模块——不是 Router 页面（不进注册表遍历），
// 开关即时生效走 app_assembly 的 mcp 特例分发。
inline constexpr const char* kModuleIdMcp = "mcp";
// terminal：默认启用（macOS 终端页 need:122；Windows 占位页 Phase 2）。
inline constexpr const char* kModuleIdTerminal = "terminal";
// git：默认启用（只读 git 管理器，need:7；无后台服务面，零成本常驻）。
inline constexpr const char* kModuleIdGit = "git";
// pool：默认启用（池台账可视化，need#14）。
inline constexpr const char* kModuleIdPool = "pool";

// 默认全启用（字段缺失/解析失败回退）
std::vector<std::string> defaultEnabledModules();

// enabledModules 默认清单的迁移版本（当前值）。语义：配置里记录的版本 < 本值，
// 说明该配置写于新增默认模块（schedule）之前——此时它的缺席代表「从未存在」，
// load 会把新默认 ID 并入存储清单并回写本版本标记。新增默认启用模块时：迁移表追加
// 一行 + 本常量 +1。
//
// 版本号之外 load 还做一次**内容自校验**（池 bug246）：迁移表里每个默认启用 ID
// 都逐个核对是否在清单里，缺了就补回。只比版本号时，「版本已到位但清单漂移少了
// 模块」的库会永久卡死（某次 save 把不含该模块的内存态写回磁盘即形成此态）。
// 豁免 = userDisabledModules 记录集（用户显式关闭的模块绝不重开）。
inline constexpr int kModuleDefaultsVersion = 5;

// 窗口效果三档（档位字符串直接持久化进 app_config）
inline constexpr const char* kWindowEffectOff = "off";
inline constexpr const char* kWindowEffectTranslucent = "translucent";
inline constexpr const char* kWindowEffectFrosted = "frosted";

// 窗口效果两档不透明度滑杆值域（int 百分比量化落 cfg，照 fontScalePercent 口径）。
// 下限 = 固定值时代的终点值：对比度护栏（settings_config.cpp windowEffectAlpha
// 实现处注释）只保「更不透明」方向——更透会让两主题正文/次要文字对比度塌破
// 4.5:1，滑杆不许往更透调。上限 100 = 纱全实（视觉等价实色）。
constexpr int kDefaultWindowTranslucentOpacityPercent = 88;  // 半透 0.88
constexpr int kDefaultWindowFrostedOpacityPercent = 30;      // 磨砂纱 0.30
constexpr int kMinWindowTranslucentOpacityPercent =
    kDefaultWindowTranslucentOpacityPercent;
constexpr int kMinWindowFrostedOpacityPercent =
    kDefaultWindowFrostedOpacityPercent;
constexpr int kMaxWindowOpacityPercent = 100;

// 动态背景浓度滑杆值域（need#578，% = 晕层 alpha 链乘数，120 = ×1.2）。
// 下限 80：守「0.11 时代透不出卡面」教训（0.19×0.8 = 0.152 仍高于旧基线 0.11）；
// 上限 170：防多层半透明叠浊发灰（×1.4 固定值时代用户实测「整体更灰暗」）。
// 默认 120 跨平台单一值 = Win 固定值时代 ×1.2 的观感锚；mac 由 ×1.0 微增浓到
// ×1.2（取舍见 need#578 报告——观感主观值交滑杆，不再平台分档）。
constexpr int kDefaultFluidBackgroundIntensityPercent = 120;
constexpr int kMinFluidBackgroundIntensityPercent = 80;
constexpr int kMaxFluidBackgroundIntensityPercent = 170;

// 主题模式三档："auto"（默认，跟随系统）|"light"|"dark"；字符串直接持久化。
inline constexpr const char* kThemeModeAuto = "auto";
inline constexpr const char* kThemeModeLight = "light";
inline constexpr const char* kThemeModeDark = "dark";

// 日志级别四档：大写字符串直接持久化；Trace/Fatal 不开放。
inline constexpr const char* kLogLevelDebug = "DEBUG";
inline constexpr const char* kLogLevelInfo = "INFO";
inline constexpr const char* kLogLevelWarn = "WARN";
inline constexpr const char* kLogLevelError = "ERROR";

struct SettingsConfig {
    bool darkTheme = true;         // 实际生效的深浅档（auto 模式下 = 解析结果）
    // 主题模式："auto"|"light"|"dark"。themeMode 是用户意图、darkTheme 是生效档；
    // save 双写 themeMode + theme（theme 供 main.cpp 启动路径读到上次解析值）。
    std::string themeMode = kThemeModeAuto;
    // Markdown 编辑器字号（px），生效走 core::theme::setEditorFontSize；sanitized 钳制到 [min,max]。
    int editorFontSize = kDefaultEditorFontSize;
    // 日志级别："DEBUG"|"INFO"(默认)|"WARN"|"ERROR"，未知值收敛 INFO。
    std::string logLevel = kLogLevelInfo;
    int fontScalePercent = 100;    // 100 = 设计字号原样（正文 15px token）
    int logRetentionDays = 30;     // 0 = 永久保留
    // false 时 main 只注册单例、不拉起 8888。
    bool claudeProxyAutoStart = false;
    // 开机自启动（UAT6 设置-通用）：持久化的是用户意图；真值 = 平台注册态
    //（HKCU Run / LaunchAgents），设置页打开时回读对齐、拨开关时双写（先写平台再落库）。
    bool autostartEnabled = false;
    // 调度全屏弹窗总开关（默认关）：schedule fullscreen 渠道是否自动全屏置顶。
    bool fullscreenPopup = false;
    // 数据库每小时整点自动备份（need455，默认开）：关 = 不产出备份（相位照常推进，
    // 重新打开不补旧小时）；运行期经 module_toggle_bridge 第五桥转发 schedule 侧开关。
    bool hourlyBackupEnabled = true;
    // 动态背景（UAT6 主窗活体流质）：默认开——效果是用户主动拍板的交付物，
    // 关闭是给省电/静音偏好的出口（关闭 = 主窗恢复静态背景、帧泵零成本）。
    // 运行时镜像在 app 侧（app_sidebar 持有，设置页经 setFluidBackgroundEnabled 写）。
    bool fluidBackgroundEnabled = true;
    // 动态背景浓度（need#578，% = 晕层 alpha 链乘数）：sanitized 钳 [80,170]；
    // 运行时镜像在 app 侧（app_fluid 缓存，设置页滑杆拖动经 setFluidBackgroundIntensity
    // 写 + requestUiUpdate 下一帧重画晕层）。键缺失（存量库）→ 默认 120。
    int fluidBackgroundIntensityPercent = kDefaultFluidBackgroundIntensityPercent;
    // need506 定稿：首页留白动画组合（点阵波纹 × 打字机）开关，默认开。
    // 运行时镜像在 home_anim 缝（home_anim_impl.cpp），设置页经 applyHomeAnimEnabled 写。
    bool homeAnimEnabled = true;
    // 防系统休眠（need575，默认关）：仅 Windows 真实生效（应用运行期间系统不
    // 自动休眠，不阻息屏）；mac 恒 no-op（设置页行显示，描述标注仅 Windows）。
    // 启动按 cfg 应用一次 + 设置页拨动即时生效（经 platform::prevent_sleep）。
    bool preventSleepEnabled = false;
    // need:31 多显示器（仅 Windows 真实生效）：Win+D 接管开关 + 当前屏判定
    //（0 前台窗口所在屏 / 1 始终鼠标屏）+ 任务栏按屏模式（MMTaskbarMode 镜像：
    // 0 所有任务栏 / 1 主+窗口所在屏 / 2 仅窗口所在屏；应用时固定写 MMTaskbarEnabled=1）
    // + 副屏按钮模式（MMTaskbarGlomLevel 镜像：0 始终合并隐藏标签 / 1 满时合并 /
    // 2 从不合并显示标题）。
    bool showDesktopTakeover = false;
    int showDesktopTargetMode = 0;
    int taskbarPerMonitorMode = 0;
    int taskbarGlomLevel = 0;
    // Claude 代理监听端口：非法值回落默认 8888；运行中改端口自动 stop→start 重启。
    int proxyPort = kDefaultProxyPort;
    // MCP 服务监听端口：非法值回落默认 8931（与 proxyPort 同口径，不钳边界）；
    // 运行中改端口经桥 restart，未运行则下次启动生效。
    int mcpPort = kDefaultMcpPort;
    // 窗口效果："off"|"translucent"|"frosted"，未知值收敛 off。
    std::string windowEffect = kWindowEffectOff;
    // 两档不透明度滑杆值（%，按档各自持久化，缺省 = 固定值时代终点值）：
    // 半透档控 clearColor 窗口透明度；磨砂档控磨砂纱 + 材质层（材质映射见
    // windowEffectMaterialOpacity）。sanitized 钳回各自值域。
    int windowTranslucentOpacityPercent = kDefaultWindowTranslucentOpacityPercent;
    int windowFrostedOpacityPercent = kDefaultWindowFrostedOpacityPercent;
    // 强调色："clay"|"purple"|"pink"|"blue"
    std::string accentTheme = "clay";
    // true = 启动恢复 72px 图标栏；运行时切换在 app_sidebar，经 SettingsStore 持久化到这里。
    bool sidebarCollapsed = false;
    // 「记事本文件关联」开关（F-18，need263 批 4 棒 B，接管 F-10 单 .md 版）：
    // 持久化的是用户意图；真值 = 平台聚合查询回读（F-07 判定规则：写入成功≠
    // 行为生效，设置页回显以回读校正）。DB 键名沿用 F-10 时代字面量（存量兼容）。
    bool notepadAssocEnabled = false;
    // 是否曾开启过（状态字四态判据：关+曾开过=「已停止自动维护」/关+从未开过=
    // 无状态字）。只置位不翻转：开路径置 true，关路径不动。
    bool notepadAssocEverEnabled = false;
    // 窗体记忆（UAT6）：上次退出时的还原态客户区尺寸（逻辑单位）+ 最大化标志；0 = 无记录
    //（首次启动 / 异常退出未落盘），启动回退默认尺寸。恢复钳制链见
    // core/window_layout::restoreInitialWindow；sanitized 负值/越上限归 0
    int windowRestoreWidth = 0;
    int windowRestoreHeight = 0;
    bool windowMaximized = false;
    // 全局快捷键组合（need556 F12）：组合字符串（"Ctrl+Alt+D" 平台词表）或
    // 空串 = 停用；键名平台后缀 = 跨平台隔离（Win 配置不污染 mac）。
    // 缺省 = 动作表默认组合（PRD §5.2）：键缺失（首次/从未配置）→ 默认即生效
    // 启动注册；空串（用户主动清除）→ 停用。两态区分见 test_settings.cpp
    // settings_global_hotkey_missing_keys_use_default。
    std::string globalHotkeyWinToggleWindow =
        ::core::kGlobalHotkeyActions[0].defaultComboWin;  // 显示/隐藏窗口（Win）
    std::string globalHotkeyWinJumpTerminal =
        ::core::kGlobalHotkeyActions[1].defaultComboWin;  // 直达终端（Win）
    std::string globalHotkeyMacToggleWindow =
        ::core::kGlobalHotkeyActions[0].defaultComboMac;  // 显示/隐藏窗口（mac）
    std::string globalHotkeyMacJumpTerminal =
        ::core::kGlobalHotkeyActions[1].defaultComboMac;  // 直达终端（mac）
    // 模块开关：home/settings 恒启用（sanitized 强制补齐）；pet 默认关闭。
    std::vector<std::string> enabledModules = defaultEnabledModules();
    // 本配置已应用过的「新增默认启用模块」迁移版本（见 kModuleDefaultsVersion）：
    // 键缺失 = 0 = 旧版本写出的配置；load 迁移后回写，save 原样持久化。
    int moduleDefaultsVersion = kModuleDefaultsVersion;
    // 用户显式关闭过的**默认启用**模块 ID（池 bug246 自校验豁免集）：
    // 只记录 kModuleDefaultMigrations 里的模块——用户关掉默认模块后，内容自校验
    // 不得把它当「漂移掉了」重新打开。非默认模块（wallpaper/mcp）永不进此集
    //（它们的缺席就是默认态，无需豁免）。键缺失 = 空集 = 旧版本配置。
    std::vector<std::string> userDisabledModules;
};

// 模块开关判定（home/settings 恒 true，未知 ID 恒 false）；装配门控与卡片显隐共用。
bool moduleEnabled(const SettingsConfig& cfg, const std::string& moduleId);

// 代理端口输入解析（纯函数）：只接受范围内纯数字，越界/带符号一律 false。
bool parseProxyPortInput(const std::string& text, int& out);

// MCP 端口输入解析（纯函数）：与 parseProxyPortInput 同实现口径。
bool parseMcpPortInput(const std::string& text, int& out);

// 主题模式解析（纯函数）：core 不可依赖 platform，系统深浅由 module 层探测后传入；未知 mode 按 auto。
bool resolveThemeDark(const std::string& themeMode, bool systemPrefersDark);

// 日志级别解析（纯函数）：只认四档大写字符串，未知值（含 Trace/Fatal）→ Info。
core::log::Level parseLogLevel(const std::string& mode);

// 关于卡文案（纯函数）：版本/构建信息来自 CMake 注入宏，宏缺失回退 "dev"/"unknown"。
std::string aboutVersionLine();
std::string aboutEuiNeoLine();

// 窗口效果档位 → 参数映射（纯函数，供单测）

// 档位 → clearColor alpha（内容区「主题色纱」）：off=1.0 实色；取值依据见 .cpp。
// 两版：无 cfg 版 = 滑杆默认值档（等价默认 SettingsConfig）；cfg 版由滑杆值驱动
//（越界钳回值域，护栏只保「更不透明」方向）。
float windowEffectAlpha(const std::string& mode);
float windowEffectAlpha(const std::string& mode, const SettingsConfig& cfg);

// 档位 → 标题栏底 alpha。与 windowEffectAlpha 分开：两层串联，同 α 喂两层必然劈叉。
float windowEffectTitleBarAlpha(const std::string& mode);

// 无材质档（off/translucent）主题色有效不透明度 = 1−(1−标题栏α)(1−内容区α)，供单测锁目标带；磨砂档不适用。
float windowEffectThemeOpacity(const std::string& mode);
float windowEffectThemeOpacity(const std::string& mode, const SettingsConfig& cfg);

// 磨砂滑杆值（%）→ 材质窗不透明度（EUI-NEO setMaterialWindowOpacity 的取值源）：
// 30%（下限）→ 240/255、100% → 1.0，线性单调；与磨砂纱同源同向（单一「磨砂更实」
// 语义，两层一起抬，不会纱抬材质降劈叉）。
float windowEffectMaterialOpacity(int frostedOpacityPercent);

// 档位 → EUI-NEO backdrop 请求：off/translucent 显式关，frosted 请求 Mica
//（UAT6：Acrylic→Mica，主窗材质；见 settings_config.cpp 实现处注释）。
core::platform::WindowEffect windowEffectRequest(const std::string& mode);

// 降级提示文案：UAT3 #10 起恒返回空串（提示行已按用户拍板删除，empty = 渲染侧
// 整行不建）；自动降级行为不依赖本函数。签名保留是因设置页外观卡仍按此取文案。
std::string windowEffectDegradedHint(const std::string& mode,
                                     core::platform::WindowEffect active);

// 按配置应用窗口视觉，启动恢复 / 切档 / 主题切换 / 滑杆拖动四处共用（滑杆值经
// cfg 传入：clearColor 纱按档读滑杆值，材质层不透明度统一读磨砂滑杆值经
// EUI-NEO setMaterialWindowOpacity 下发——半透/off 档材质不在合成链，值 inert）。
// 同时把档位写入 core::window_effect_state 单值（sidebar / about 页铺色按档带
// alpha 的读口，UAT2 B 批）。
void applyWindowVisuals(const SettingsConfig& cfg);

// 应用配置读写（不抛异常）。落点 = SQLite app_config 表，键前缀 "config.json:"，按顶层键一行一个——整份单行会让多个写者互相覆盖。
// load 是一次前缀查询，save 是一事务内 UPSERT + 清掉不再写出的旧键；库里没有键 = 默认值。
class SettingsStore {
public:
    // db：应用共享连接（生产传 ::core::appDatabase()，测试传临时库）；
    // nullptr = 数据库没就绪：save() 返回 fail，load() 回退默认值 + LOG_ERROR。
    explicit SettingsStore(core::data::SqliteDb* db);

    // 键缺失 → 默认值；库未就绪 / 表不存在 → 默认值 + LOG_ERROR。
    SettingsConfig load() const;

    // 与 load() 同源，但把「库未就绪 / 表不存在 / 单键读失败」如实报出（ErrorCode + 原因）。
    core::Result<SettingsConfig> loadChecked() const;

    // 写入配置：全部顶层键（数量与 topLevelKeyCount() 同一来源，当前 33 个：
    // #532 移除 releaseReminderPopup 后 31→30，need#560 窗口滑杆再加 2 → 32，
    // need#575 防休眠开关 +1 → 33，need#578 动态背景浓度滑杆 +1 → 34，
    // need#617 删破坏性开关 −1 → 33）
    // 在一个事务里 UPSERT，并清掉本轮不再写出的旧键。
    core::Result<void> save(const SettingsConfig& cfg) const;

    // 数值越界收敛到合法范围（load 时应用；也供单测直接验证）
    static SettingsConfig sanitized(const SettingsConfig& cfg);

    // 键的命名空间前缀（供测试与工具层拼键名；实现与 save/load 同一来源）
    static const char* keyNamespace();

    // save() 写出的顶层键总数（与 save rows 表 static_assert 互锁，测试派生期望用）
    static std::size_t topLevelKeyCount();

private:
    core::data::SqliteDb* db_ = nullptr;
};

} // namespace module::settings
