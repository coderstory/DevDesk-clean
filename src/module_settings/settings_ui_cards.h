// settings 模块 7 张卡的绘制单元（+ GitHub Sync 卡在 github_sync_card.h，共 8 卡），
// 全部是自由函数：吃只读入参（SettingsCardsIn）与回调（SettingsCardActions），
// 不捕获 this、不写模块成员。
// 回调约定：卡片在元素回调里按值捕获用到的 std::function（`[f = a.xxx]`），不捕获
// 本文件内的临时对象——元素树比一帧活得久，捕引用会悬垂；写回模块状态一律经
// SettingsCardActions。
#pragma once

#include "platform/file_association.h"

#include "hotkey_card.h"  // HotkeyCardSnapshot（need556 快捷键卡快照）

#include "settings_config.h"
#include "settings_ui_logic.h"
#include "project_card_store.h"

#include <components/theme.h>
#include <core/claude_proxy_service.h>
#include <core/theme.h>
#include <core/web_terminal_service.h>
#include <eui/dsl_base.h>

#include <functional>
#include <string>
#include <vector>

namespace module::settings {

// 卡片的只读入参（compose 每帧装配；引用指向模块的存活成员，只在绘制期读）
struct SettingsCardsIn {
    const SettingsConfig& cfg;                 // 配置（模块成员 cfg_）
    const std::string& proxyPortDraft;         // 端口草稿（空 = 未编辑）
    const std::vector<std::string>& logTail;   // 日志 tail 快照
    unsigned logTailVersion = 0;               // tail 版本号（进查看卡 contentKey）
    float logViewScrollOffset = 0.0f;          // 日志查看卡内滚动位置
    bool takeoverManaged = false;              // 接管状态快照
    int openDropdown = -1;                     // 下拉唯一持有者
    ::core::IClaudeProxyService* proxy = nullptr;  // 代理运行面（null = 未装配）

    // 开机自启动（UAT6）：显示的是平台注册真值（HKCU Run / LaunchAgents 有项 = 开，
    // 页面打开时回读防漂移），不是 cfg 意图；POSIX 兜底 false → 行整行不建（卡高不变）
    bool autostartSupported = true;
    bool autostartRegistered = false;

    // 防止系统休眠（need575）：仅 Windows 真实生效 → 平台不支持时整行不建
    //（与开机自启动行同款策略，池 #652②：不显示点了也没用的开关）
    bool preventSleepSupported = true;

    // GitHub Sync 快照
    bool githubSyncEnabled = false;
    std::string githubSyncRepoUrl;
    std::string githubSyncBranch;
    std::string githubSyncTokenDraft;   // Token 输入草稿（不存明文）
    bool githubSyncAutoPush = true;
    std::string githubSyncStatus;
    bool githubSyncStatusError = false;
    bool githubSyncRunning = false;      // 同步/拉取/测试进行中 → 三按钮禁用
    std::string githubSyncProgress;      // 阶段文案（如「① 校验 token…」）
    std::string githubSyncError;         // 非空 = 错误行（红字摘要）+「详情」小按钮
    bool githubSyncRepoPublic = false;   // 仓库是 public → 黄字提醒（不硬拦）
    std::string githubSyncBranchHint;    // 分支被自动创建时的提示
    bool githubSyncLocalGitUnavailable = false;  // 本地 git 不可用 → 灰字
    bool githubSyncUnsyncedNotice = false;       // 退出推送未完成 → 黄字
    std::string githubSyncDeleteSkipHint;        // 删远端跳过提示 → 黄字
    bool githubSyncTokenVisible = false;          // S3.7#6 Token 显隐切换
    bool githubSyncDetailExpanded = false;        // S3.7#4 同步说明折叠展开

    // MCP 卡（B3）：桥状态快照（compose 每帧刷新，加锁快照 O(1)）+ 端口草稿与反馈。
    // 运行态文案三态 = running / (!running && lastError 空) / (!running && lastError 非空)。
    std::string mcpPortDraft;            // 端口输入草稿（空 = 未编辑，显示 cfg.mcpPort）
    std::string mcpPortFeedback;         // 非空 = 反馈位文案（替代静态提示）
    bool mcpPortFeedbackError = false;   // true = 红字；false = 三级字
    bool mcpRunning = false;             // 桥快照：服务运行中
    int mcpLivePort = 0;                 // 桥快照：实际监听端口（运行中有效）
    std::string mcpLastError;            // 桥快照：Failed 时非空

    // 需-11 项目卡快照（「同步」tab 项目卡卡）

    // 代理端口行反馈位（need155 §5.2，机制=MCP 端口行同款；追加末尾——本结构
    // compose 侧按位置聚合初始化，中段插字段会错位）
    std::string proxyPortFeedback;             // 非空 = 端口行反馈位文案（替代静态提示）
    bool proxyPortFeedbackError = false;       // true = 红字；false = 三级字

    // 记事本文件关联（F-18，接管 F-10 mdAssocState）：聚合回读快照 + 逐扩展
    // 快照（与 productionConfig().extensions 平行，引导摘要数据源）+ 未生效
    // 摘要文案（compose 节流查询组装，见 settings_module::
    // updateNotepadAssocStateIfStale 的 POC 结论注释）
    platform::file_association::AssocState notepadAssocState =
        platform::file_association::AssocState::Unknown;
    std::vector<platform::file_association::AssocState> notepadExtStates;
    std::string notepadGuideText;              // 未生效摘要（空 = 无摘要兜底文案）

    // 网页访问卡（need#490 W6；need#661 剥除绑定面板）：服务指针（null = 未装配，
    // 卡显示故障占位）+ compose 每帧取的只读快照 + 端口输入草稿/反馈。
    ::core::IWebTerminalService* webService = nullptr;
    ::core::WebAccessSnapshot webAccess;
    std::string webPortDraft;                 // 端口输入草稿（空 = 未编辑）
    std::string webPortFeedback;              // 非空 = 端口行反馈文案
    bool webPortFeedbackError = false;        // true = 红字
    bool webStarting = false;                 // 开关进行中（≤2s 文案）
    // 快捷键卡快照（need556）：动作行状态 + 录制现场，模块 compose 逐帧装配；
    // 置于结构尾避免破坏既有聚合初始化序（fixtures 按 cfg/proxyPortDraft/logTail…）
    ::module::settings::HotkeyCardSnapshot hotkey;

    // need:31 多显示器（仅 Windows）：接管真值/任务栏草稿/重启确认/提示
    bool showDesktopTakeover = false;
    int taskbarModeDraft = -1;     // -1 = 未编辑（显示已应用值）
    int taskbarGlomDraft = -1;     // 副屏按钮模式草稿，-1 = 未编辑
    bool taskbarRestartConfirm = false;
    std::string showDesktopHint;
    bool showDesktopHintError = false;
};

// 卡片回写模块的回调（compose 每帧装配；lambda 只捕获 this → SBO 无堆分配）
struct SettingsCardActions {
    std::function<void(int)> applyThemeMode;                 // 主题模式三档
    std::function<void(int)> applyFontScalePercent;          // 字号缩放（%，无级 80-130）
    std::function<void(int)> applyWindowEffect;              // 窗口效果三档
    std::function<void(int)> applyWindowOpacityPercent;      // 窗口不透明度滑杆（%，当前档）
    std::function<void(const std::string&, bool)> applyModuleEnabled;  // 模块插拔
    std::function<void(Dropdown, bool)> setDropdownOpen;      // 下拉唯一持有者
    std::function<void(bool)> applyProxyAutoStart;            // 随应用启动代理
    std::function<void()> applyProxyPort;                     // 应用代理端口
    std::function<void(const std::string&)> setProxyPortDraft;  // 端口输入（含清错误态）
    std::function<void()> discardProxyPortDraft;              // 端口草稿 Esc 丢弃
    std::function<void(int)> applyRetentionPreset;            // 日志保留档
    std::function<void(int)> applyLogLevelPreset;             // 日志级别档
    std::function<void(int)> applyEditorFontPreset;           // 编辑器字号档
    std::function<void(bool)> applyAutostartEnabled;          // 开机自启动开关（UAT6）
    std::function<void(bool)> applyFullscreenPopup;           // 调度全屏弹窗开关（默认关）
    std::function<void(bool)> applyHourlyBackup;              // 数据库每小时自动备份开关（need455，默认开）
    std::function<void(bool)> applyFluidBackgroundEnabled;   // 动态背景开关（UAT6 活体流质）
    std::function<void(int)> applyFluidBackgroundIntensityPercent;  // 动态背景浓度滑杆（need#578，% 80-170）
    std::function<void(bool)> applyHomeAnimEnabled;           // need506 留白动画开关
    std::function<void(bool)> applyPreventSleepEnabled;        // need575 防系统休眠开关（仅 Windows 真实生效）
    std::function<void(bool)> applyNotepadAssocEnabled;      // 记事本文件关联开关（F-18）
    std::function<void()> requestLogTailReload;               // 日志查看卡刷新
    std::function<void()> clearLogFile;                       // 清理运行日志文件（need#549）
    std::function<void(float)> logViewScrolled;               // 日志查看卡内滚动

    // GitHub Sync 回调
    std::function<void(bool)> applyGithubSyncEnabled;           // 启用开关
    std::function<void(const std::string&)> applyGithubSyncRepoUrl;  // 仓库 URL
    std::function<void(const std::string&)> applyGithubSyncBranch;   // 分支
    std::function<void(const std::string&)> setGithubSyncTokenDraft;  // Token 输入
    std::function<void(bool)> applyGithubSyncAutoPush;          // 自动推送
    std::function<void()> githubSyncPush;                       // 立即同步
    std::function<void()> githubSyncPull;                       // 拉取
    std::function<void()> githubSyncTestConnection;             // 测试连接
    std::function<void()> githubSyncShowErrorDetail;            // 错误行「详情」
    std::function<void()> toggleGithubSyncTokenVisibility;   // S3.7#6 Token 显隐切换
    std::function<void()> toggleGithubSyncDetail;            // S3.7#4 同步说明折叠展开

    // MCP 端口行（草稿 + 提交语义与代理端口同款）；新回调一律追加末尾。
    std::function<void(const std::string&)> setMcpPortDraft;  // 输入草稿（含清错）
    std::function<void()> applyMcpPort;                        // 回车 /「应用」提交
    std::function<void()> discardMcpPortDraft;                 // Esc 丢弃

    // 需-11 项目卡回调

    // 网页访问（need#490 W6；need#661 剥除绑定）：新回调一律追加末尾。
    std::function<void(bool)> applyWebAccessEnabled;  // 开关（start/stop）
    std::function<void(const std::string&)> setWebPortDraft;  // 端口输入草稿
    std::function<void()> applyWebPort;               // 端口提交（1024-65535）
    std::function<void()> discardWebPortDraft;        // Esc 丢弃端口草稿
    std::function<void(const std::string&)> openWebAddress;  // 点击访问地址→系统浏览器打开

    // 快捷键卡回调（need556）：录制六态 + 冲突裁决 + 恢复默认 + F8 禁用联动
    std::function<void(int)> hotkeyToggleRecord;      // 进入/退出录制（行下标）
    std::function<void(int, const eui::KeyEvent&)> hotkeyRecordKey;  // 录制按键投喂
    std::function<void(int)> hotkeyCancelRecord;      // 取消录制（Esc / 换个组合）
    std::function<void(int)> hotkeyClearCombo;        // 清除该行动作组合
    std::function<void()> restoreHotkeyDefaults;      // 恢复默认键位（写回 + 重注册）
    std::function<void(int)> hotkeyDisabledRowTapped; // 禁用行点击（toast「模块已禁用」）
    std::function<void(int)> hotkeyForceUse;          // 应用内冲突 [仍要使用] 覆盖

    // need:31 多显示器卡回调（新回调一律追加末尾）
    std::function<void(bool)> applyShowDesktopTakeover;  // Win+D 接管开关
    std::function<void(int)> applyShowDesktopTargetMode; // 当前屏判定（0 前台/1 鼠标）
    std::function<void(int)> setTaskbarModeDraft;        // 任务栏模式下拉草稿
    std::function<void(int)> setTaskbarGlomDraft;        // 副屏按钮模式下拉草稿
    std::function<void()> applyTaskbarMode;              // 应用：写注册表+回读
    std::function<void()> confirmTaskbarRestart;         // 用户确认后重启资源管理器
    std::function<void()> cancelTaskbarRestart;          // 取消重启
};

// 单卡绘制入参（注册表按序调用；签名统一，未用到的字段忽略）
struct CardDrawArgs {
    eui::Ui& ui;
    std::string id;               // 卡根 id（注册表给的字面量）
    float w = 0.0f;               // 卡宽（= scrollView 内容宽）
    float h = 0.0f;               // 卡高（注册表按卡高种类解析）
    const core::theme::Tokens& t;
    float pageY = 0.0f;           // 卡顶页面绝对 y（仅 openUp 几何卡读）
    float screenH = 0.0f;         // 页面逻辑高（同上）
    const SettingsCardsIn& in;
    const SettingsCardActions& a;
    // 窄窗（内容宽 < kHalfPairStackBreakpoint）：半宽卡已改全宽单列堆叠，
    // 说明文案可容 2 行、模块网格降 2 列（review 260 P2-2 / P3-2）
    bool narrow = false;

    // 卡片绘制函数共用的 7 个入参视图：结构化绑定
    // `auto [ui, id, w, h, t, in, a] = args.ctx();` 替代手写解包。
    struct Ctx {
        eui::Ui& ui;
        const std::string& id;
        float w;
        float h;
        const core::theme::Tokens& t;
        const SettingsCardsIn& in;
        const SettingsCardActions& a;
    };
    Ctx ctx() const { return {ui, id, w, h, t, in, a}; }
};

// 设置卡统一底（白卡 + Sm 阴影 + 1px 描边）：阴影参数与 ui_kit::cardFrame 的
// panelShadow 不同（这里 3/1/0.04/0.02），合并会改视觉，故不换实现。
void drawCardBg(eui::Ui& ui, const std::string& id, float w, float h,
                const core::theme::Tokens& t,
                const components::theme::ThemeColorTokens& compTheme);

// 6 张卡（签名统一，注册表按 tab 分派；绘制顺序 = 注册表顺序）
void drawAppearanceCard(const CardDrawArgs& args);   // 通用：外观（主题/字号/窗口效果）
void drawEditorFontCard(const CardDrawArgs& args);   // 通用：编辑器字号
void drawModulesCard(const CardDrawArgs& args);      // 模块：插拔开关（标题右含 MCP 开关；壁纸末格，平台能力门控在格内）
void drawProxyCard(const CardDrawArgs& args);        // 通用：Claude 代理（开关门控；UAT5 自模块 tab 迁入）
void drawMcpCard(const CardDrawArgs& args);          // 通用：MCP 服务（kModuleIdMcp 门控）
void drawLogCard(const CardDrawArgs& args);          // 日志：保留天数 + 级别
void drawLogViewCard(const CardDrawArgs& args);      // 日志：tail 查看
void drawReminderCard(const CardDrawArgs& args);     // 模块：上线提醒弹窗开关（默认关）
void drawShowDesktopCard(const CardDrawArgs& args);  // 模块：多显示器（Win+D 接管/任务栏按屏，need:31）
void drawDatabaseBackupCard(const CardDrawArgs& args);  // 日志：每小时数据库自动备份开关（need455）

} // namespace module::settings
