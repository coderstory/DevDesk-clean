// 设置页模块：Module 实现、生命周期、设置变更动作、日志 tail 与外部状态快照、卡片注册表。
// GitHub Sync 的编排（push/pull/firstsync/节流驱动面之外的动作执行）在 github_sync_engine，
// 本文件只留 UI 接线 + 后台线程 + 每帧收割 + 弹窗渲染。
// 依赖边界：module_* 互不依赖 —— claude 经 core 窄接口、模块开关经 module_toggle_bridge.h。
// 渲染路径不做 fs 查询：外部状态统一在 refreshExternalState 装载，compose 只读快照。

#include <ui_kit/density.h>  // need534：平台布局密度档
#include "app_tools.h"
#include "settings_config.h"
#include "settings_ui_cards.h"
#include "github_sync_card.h"
#include "github_sync_config.h"
#include "github_sync_engine.h"
#include "github_sync_logic.h"
#include "git_error_dialog.h"
#include "github_sync_test_seam.h"
#include "local_git_probe.h"
#include "project_card_store.h"
#include "settings_ui_logic.h"
#include "notepad_assoc_card.h"   // drawNotepadAssocCard（F-18 开关行卡）
#include "notepad_assoc_logic.h"  // 状态字四态 / 卡高契约 / 未生效摘要（F-18 判定）
#include "web_access_card.h"      // drawWebAccessCard（need#490 W6 网页终端专区）
#include "hotkey_card.h"          // drawHotkeyCard + 录制状态机（need556 快捷键卡）
#include "platform/open_settings.h"  // oneClickAvailable（引导行卡高平台档）
#include "platform/prevent_sleep.h"  // need575 防系统休眠（仅 Windows 真实生效）
#include "platform/show_desktop.h"   // need:31 多显示器显示桌面（Win+D 接管）
#include "platform/taskbar.h"        // need:31 多显示器任务栏按屏（注册表）
#include "platform/file_open.h"      // openPathOrUrl（网页终端地址点击→系统浏览器）

#include "core/claude_proxy_service.h"
#include "core/database.h"
#include "core/event_bus.h"
#include "core/logging.h"
#include "core/module_interface.h"
#include "core/paths.h"
#include "core/service_locator.h"
#include "core/theme.h"
#include "core/platform_info.h"   // isApplePlatform（need556 热键配置键平台分流）
#include "core/web_terminal_service.h"
#include "core/tool.h"
#include "core/component_theme.h"
#include "platform/github_api.h"     // platform::github::ApiLogEntry（弹窗日志源；GithubApi 由同步引擎持有）
#include <core/platform/platform.h>
#include "home_anim_bridge.h"  // need506：档位写运行时镜像   // core::platform::requestUiUpdate（唤醒主循环）
#include <core/window/window_backend.h>   // core::window::setClipboardText（复制详情）
#include "platform/autostart.h"      // platform::autostart（开机自启动注册态回读/写入，UAT6）
#include "platform/system_theme.h"
#include "platform/wallpaper_capability.h"  // platform::wallpaper::supported（壁纸格可见性 + 插拔卡卡高二值）

// 模块开关即时生效桥：函数指针缝 + 默认 no-op，真 handler 由 main.cpp 装配段注入。
#include "module_toggle_bridge.h"

// MCP 服务桥（app 层缝，模式同 module_toggle_bridge）：设置卡只经此读状态/发指令，
// 不 include module_mcp（module_settings 与 module_mcp 互不依赖）。
#include "mcp_service_bridge.h"
#include "core/router.h"  // need#597 #640①：消费 MCP 页「启动服务」payload

#include <ui_kit/columns.h>
#include <ui_kit/dialog_form.h>  // 155 批：同步说明弹窗正文（drawDialogText）
#include <ui_kit/dialog_shell.h>  // need156：标准弹窗壳（同步说明弹窗）
#include <ui_kit/metrics.h>  // kHeaderH（页头行高；kSettingsHeaderH 已并入共享源）
#include <ui_kit/toast.h>
#include <ui_kit/wtab.h>

#include <core/render/text.h>  // core::TextPrimitive::measureTextWidth

// 全局快捷键（need556）：EUI-NEO 侧全局热键注册 API（模块层可依赖 EUI-NEO）。
#include <core/hotkey/global_hotkey.h>

#include <eui/dsl_layout.h>
#include <eui/dsl_shapes.h>
#include <eui/dsl_text.h>

#include <components/scrollview.h>
#include <components/tabs.h>
#include <components/theme.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

// 动态背景运行时镜像的单一符号桥（实现见 app_sidebar.cpp，compose 门控读它）：
// 模块层不 include app 层头文件（层级方向 app→module），此处前置声明、链接期
// 合并到同一 `app` 命名空间（与 EUI-NEO 的 app:: 前置声明并存，函数名不冲突）。
namespace app {
void setFluidBackgroundEnabled(bool enabled);
void setFluidBackgroundIntensity(int percent);
}

namespace module::settings {

namespace {

// 卡片注册表：每行 = 一张卡（tab / 门控 / 卡高种类 / 是否吃页面几何 / 半宽配对 / 绘制函数），
// 顺序 = 绘制顺序（半宽卡相邻者两两成行，见 drawCardRegion 双游标）。
enum class CardHeightKind {
    Fixed,
    ProxyWarnings,
    McpCard,      // MCP 配置卡：行几何求和（mcpCardHeightFor），不写死高度
    FillRemainder,
    GithubSync,   // 恒满高（UAT4 起不按启用态折叠；UAT5 方案 A 三段式，见 kGithubSyncCardHeight）
    ModulesGrid,  // 模块插拔卡：格数 × 列数派生（modulesCardHeightFor，>1.15 档降单列）
    NotepadAssoc, // 动态高（F-18）：状态字未生效时引导行有无 + 平台档（Win 按钮
                  // 行盒 28 / mac 文字行盒 16）→ compose 按四态算好传 notepadAssocH
    WebAccess,    // 网页访问卡（need#490 W6）：服务态 + 地址行数派生（webAccessCardHeight）
    HotkeyCard,   // 快捷键卡（need556）：动作行数（恒 2）× 行高（提示槽展开 66）
};

struct CardSpec {
    int tab;
    const char* id;
    const char* gate;       // nullptr = 恒显；否则 = 模块开关门控键
    CardHeightKind heightKind;
    float height;           // Fixed 档生效
    bool pageGeom;          // 下发卡顶页面绝对 y + 屏高（下拉 openUp 几何）
    bool half;              // 半宽卡：与相邻半宽卡两两成行（双列配对，UAT3 多列分栏）
    void (*draw)(const CardDrawArgs&);
    bool (*visible)();      // nullptr = 恒显；否则返回 false 时整卡跳过（不占高度）
};

// need:31 多显示器卡可见性：平台能力支持才建整卡
static bool showDesktopCardVisible() {
    return platform::show_desktop::supported() || platform::taskbar::supported();
}

// 新增/调整字段必须同步**全部行**（聚合初始化按位置匹配，漏补 = 静默错位）。
const CardSpec kCardSpecs[] = {
    {kTabGeneral, "settings.card.appearance", nullptr, CardHeightKind::Fixed,
     kAppearanceCardHeight, false, /*half=*/true, &drawAppearanceCard, nullptr},
    {kTabGeneral, "settings.card.editor", nullptr, CardHeightKind::Fixed,
     kEditorFontCardHeight, true, /*half=*/true, &drawEditorFontCard, nullptr},
    // UAT5：Claude 代理卡自「模块」tab 迁「通用」tab（appearance|editor 配对行
    // 下方、保持全宽）；gate 语义保留（claude 模块关 → 整卡隐藏）。
    {kTabGeneral, "settings.card.proxy", kModuleIdClaudeProxy,
     CardHeightKind::ProxyWarnings, 0.0f, false, /*half=*/false, &drawProxyCard,
     nullptr},
    // 2026-10-27 用户真机拍板：壁纸开关收进插拔卡末格，独立全宽壁纸卡删除。
    // schedule 开关加入后开关格恒 7 = 4 行，卡高两档收敛同值 310
    //（supported → 壁纸第 8 格；不支持 → 格不建，仍 310），
    // 注册表静态行内运行期取值：visible 门控从「整卡」降级为「格内」判据，
    // 判据仍是 platform::wallpaper::supported()，开关链路同走 applyModuleEnabled。
    // MCP 配置卡：排在代理卡后；模块关 → 整卡隐藏（不占高度）。
    {kTabGeneral, "settings.card.mcp", kModuleIdMcp, CardHeightKind::McpCard,
     0.0f, false, /*half=*/false, &drawMcpCard, nullptr},
    // 网页访问卡（need#490 W6）：独立「网页访问」tab 全宽卡，tab 随终端开关显隐
    //（settingTabGate）；服务未装配也不隐藏，卡内以「服务未装配」故障占位降级。
    // 独立 tab 而非并入通用 tab：卡高 > 四 tab 最小窗零滚动预算，并入会破
    // 既有零滚动守卫。
    {kTabWebAccess, "settings.card.web_access", nullptr, CardHeightKind::WebAccess,
     0.0f, false, /*half=*/false, &drawWebAccessCard, nullptr},
    {kTabModules, "settings.card.modules", nullptr, CardHeightKind::ModulesGrid,
     0.0f, false, /*half=*/false, &drawModulesCard, nullptr},
    // 提醒弹窗卡（模块 tab 半宽配对左卡）：唯一行随 schedule 开关，关则整卡不建。
    {kTabModules, "settings.card.reminder", nullptr, CardHeightKind::Fixed,
     kReminderCardHeight, false, /*half=*/true, &drawReminderCard, nullptr},
    // 「记事本文件关联」卡（F-18，need263 批 4 棒 B，接管退役的 md 关联卡）：
    // 模块 tab 末位半宽配对右卡（应用级能力开关，壁纸开关已入插拔卡，同 tab
    // 语义先例）。卡高动态（引导带有无/平台档），compose 按状态字四态算好传
    // notepadAssocH；模块 tab 零滚动预算见 need260 §6（默认 402 / Win 引导
    // 414 ≤ 可用 420，含旧设计溢出的引导态）。
    {kTabModules, "settings.card.notepad_assoc", nullptr,
     CardHeightKind::NotepadAssoc,
     0.0f, false, /*half=*/true, &drawNotepadAssocCard, nullptr},
    // 快捷键卡（need556）：模块 tab 全宽卡（录制六态行 + 提示槽，半宽放不下），
    // 动态高（hotkeyCardHeightFor：动作行恒 2，行高按提示槽展开 48→66）；无模块
    // 门控——热键是应用级能力，与模块开关分离（F8 联动在行内置灰，不藏整卡）。
    {kTabModules, "settings.card.hotkey", nullptr, CardHeightKind::HotkeyCard,
     0.0f, false, /*half=*/false, &drawHotkeyCard, nullptr},
    // 多显示器卡（need:31）：模块 tab 全宽；仅 Windows 能力支持时整卡可见
    //（macOS/POSIX 能力恒 false → 整卡跳过不占位）。
    {kTabModules, "settings.card.show_desktop", nullptr,
     CardHeightKind::Fixed, kShowDesktopCardHeight, true, /*half=*/false,
     &drawShowDesktopCard, &showDesktopCardVisible},
    {kTabLog, "settings.card.log", nullptr, CardHeightKind::Fixed,
     kLogSettingsCardHeight, true, /*half=*/false, &drawLogCard, nullptr},
    // 数据库自动备份卡（need455）：固定高、单开关行；日志 tab 的查看卡是
    // FillRemainder，本卡只压缩查看区、不产生页级滚动（通用/模块 tab 已贴预算上限）。
    {kTabLog, "settings.card.backup", nullptr, CardHeightKind::Fixed,
     kDatabaseBackupCardHeight, false, /*half=*/false, &drawDatabaseBackupCard,
     nullptr},
    {kTabLog, "settings.tab.log", nullptr, CardHeightKind::FillRemainder,
     0.0f, false, /*half=*/false, &drawLogViewCard, nullptr},
    {kTabSync, "settings.card.github_sync", nullptr, CardHeightKind::GithubSync,
     0.0f, false, /*half=*/false, &drawGithubSyncCard, nullptr},
};

// ── GitHub Sync（纯 API 方案，无 git 依赖）──
// 远端路径常量在 github_sync_logic.h（kRemoteSqlPath / remoteNotePath）。
// skip 表清单单一来源 = core::sql_dump::defaultSkipTables()，不得本地另抄。

// epoch 秒（节流窗口与备份文件名共用）。
int64_t nowSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

class SettingsModule;

namespace {
// 退出钩子目标：onStart 挂上、onStop/析构摘掉；main 的 atexit 经
// runGithubSyncExitPush 间接调用（见 github_sync_exit_hook.h 的注册序约定）。
SettingsModule* gExitHookTarget = nullptr;

// 测试缝目标（见 github_sync_test_seam.h）：与 gExitHookTarget 同款生命周期，
// 但刻意分开两个指针——退出钩子在真实运行时也活跃，测试缝只在测试门开时用，
// 混用一个指针会让「谁把目标清空」变得不可分辨。
SettingsModule* gSyncTestTarget = nullptr;
}  // namespace

class SettingsModule : public ::core::Module {
public:
    // 退出钩子目标兜底摘除：用例/异常路径下 onStop 未跑时，atexit 不得打到悬垂指针。
    ~SettingsModule() override {
        if (gExitHookTarget == this) gExitHookTarget = nullptr;
        if (gSyncTestTarget == this) gSyncTestTarget = nullptr;
    }

    ::core::PageId pageId() const override { return ::core::PageId::Settings; }
    std::string displayName() const override { return "设置"; }
    std::string shortName() const override { return "设置"; }
    std::string iconGlyph() const override { return eui::utf8(0xF013); }  // fa-gear

    // ── 测试缝（见 github_sync_test_seam.h；只有该头的自由函数经 gSyncTestTarget 调它）──
    // 公开是因为自由函数不是友元；不构成生产 API——门禁未开时自由函数根本不转发。
    GithubSyncTestResult runGithubSyncForTest(GithubSyncTestAction action,
                                              bool manual, int timeoutMs);
    int runLocalGitProbeForTest();

    void onStart() override {
        store_ = std::make_unique<SettingsStore>(::core::appDatabase());
        cfg_ = store_->load();
        githubSyncStore_ = std::make_unique<GithubSyncStore>(::core::appDatabase());
        githubSyncCfg_ = githubSyncStore_->load();
        // 需-11 项目卡：启动时装载列表快照（后续刷新点 = 进页面 + 增删改后）
        // 上次退出推送未完成 → 卡片黄字「有未同步改动」，同步成功即清。
        if (auto notice = githubSyncStore_->hasUnsyncedNotice();
            notice.isOk() && notice.value()) {
            githubSyncUnsyncedNotice_ = true;
        }
        // 本地 git 探测：后台线程 + 结果缓存，UI 线程不因
        // xcode-select 卡住启动；配置变更置脏重探。
        githubSyncLocalGitProbeDirty_ = true;
        gExitHookTarget = this;   // 进程退出钩子的目标，onStop 注销
        gSyncTestTarget = this;   // 测试缝目标（见 github_sync_test_seam.h），onStop 注销
        // dirty 触发源：笔记写入/新建/重命名/删除 + 待办增删改 + 待办列增删改重排改色——
        // 每个写路径事件都要订上，漏一个 = 那类改动永远不自动同步。token 必须存成员，
        // 丢了就退订。事件名直接作 source：日志里看得出是哪条写路径置的位。
        for (const char* ev :
             {::core::event::kMdSaved, ::core::event::kMdCreated,
              ::core::event::kMdRenamed, ::core::event::kMdDeleted,
              ::core::event::kMdTagsChanged,
              ::core::event::kTodoCreated, ::core::event::kTodoUpdated,
              ::core::event::kTodoMoved, ::core::event::kTodoCompleted,
              ::core::event::kTodoUncompleted, ::core::event::kTodoDeleted,
              ::core::event::kTodoChangedByTool}) {
            githubSyncSubs_.push_back(::core::event::bus().subscribe(
                ev,
                [this, ev](const std::string&) { markGithubSyncDirty(ev); }));
        }
        // 注册 app.read_settings；name 冲突记日志不中断。
        appReadSettingsTool_ =
            makeAppReadSettingsTool(::core::appDatabase());
        auto toolReg =
            ::core::ToolRegistry::instance().registerTool(appReadSettingsTool_);
        if (toolReg.isFail()) {
            LOG_ERROR("Settings: app.read_settings 注册失败: " +
                      toolReg.errorMessage());
        }
        applyThemeRuntime();
        // 启动时恢复强调色（load 期写入 cfg_.accentTheme，sanitized 已保证合法值）
        {
            ::core::theme::Accent a;
            if (cfg_.accentTheme == "purple")      a = ::core::theme::Accent::Purple;
            else if (cfg_.accentTheme == "pink")   a = ::core::theme::Accent::Pink;
            else if (cfg_.accentTheme == "blue")   a = ::core::theme::Accent::Blue;
            else                                    a = ::core::theme::Accent::Clay;
            ::core::theme::setAccent(a);
        }
        ::core::theme::setFontScale(
            static_cast<float>(cfg_.fontScalePercent) / 100.0f);
        // 编辑器字号经 core::theme 通道传给 markdown（模块隔离）。
        ::core::theme::setEditorFontSize(
            static_cast<float>(cfg_.editorFontSize));
        ::core::log::setLevel(parseLogLevel(cfg_.logLevel));
        LOG_INFO("Settings 模块启动（主题=" + ::core::theme::currentThemeName() +
                 "（模式=" + cfg_.themeMode + "）" +
                 ", 字号=" + std::to_string(cfg_.fontScalePercent) + "%" +
                 ", 编辑器字号=" + std::to_string(cfg_.editorFontSize) + "px" +
                 ", 日志级别=" + cfg_.logLevel +
                 ", 日志保留=" + retentionLabel(cfg_.logRetentionDays) + "）");
        // 日志 tail 首次装载同步做一次：首帧必须有值，异步首刷会闪一帧「暂无日志内容」。
        applyLogTail(readLogTailLines());
        // need:31 启动恢复多显示器配置（仅 Windows 能力支持时生效）：判定方式 +
        // Win+D 接管（必须在 refreshExternalState 回读真值之前按持久化意图安装，
        // 否则接管真值先被覆盖为关闭）
        if (platform::show_desktop::supported()) {
            auto& rt = platform::show_desktop::runtime();
            rt.setTargetMode(
                platform::show_desktop::targetModeFromInt(cfg_.showDesktopTargetMode));
            cfg_.showDesktopTakeover = rt.setTakeover(cfg_.showDesktopTakeover);
        }
        refreshExternalState();
        // need556 启动装配：登记应用内页面绑定清单 + 按持久化注册已生效全局热键
        ::core::GlobalHotkeyRegistry::instance().seedPageBindings();
        ensureHotkeyRows();
        for (std::size_t i = 0; i < hotkeyRows_.size(); ++i) {
            const std::string combo = hotkeyRows_[i].combo;
            if (combo.empty()) continue;
            if (registerHotkeyCombo(combo)) {
                ::core::GlobalHotkeyRegistry::instance().bindGlobal(
                    combo, hotkeyRows_[i].actionId);
            } else {
                LOG_WARN("Settings: 全局快捷键 " + combo +
                         " 注册失败（占用），行保持显示待改");
            }
        }
    }

    void onStop() override {
        // 先收后台线程再放资源：GitHub Sync 线程体捕获 this，join 前释放任何成员都会悬垂。
        if (githubSyncThread_.joinable()) githubSyncThread_.join();
        // 本地 git 探测在途的 future 也捕获 this → 等它收束（探测本身有 3s 超时上界）。
        if (githubSyncLocalGitProbeFuture_.valid()) {
            githubSyncLocalGitProbeFuture_.wait();
            githubSyncLocalGitProbeFuture_ = {};
        }
        if (gExitHookTarget == this) gExitHookTarget = nullptr;
        if (gSyncTestTarget == this) gSyncTestTarget = nullptr;
        // 退订 dirty 事件（token 析构即退订；不清会留下悬垂 this 的 handler）。
        githubSyncSubs_.clear();
        // 先注销工具再释放（registry find() 返回 shared_ptr keep-alive，在跑 run 不会悬垂）。
        ::core::ToolRegistry::instance().unregisterTool("app.read_settings");
        appReadSettingsTool_.reset();
        store_.reset();
        LOG_INFO("Settings 模块停止");
    }

    void onPageEnter() override {
        // 重载整份 cfg_（bug181）：他页直写 app_config 的键（如 md 页 editorFontSize）
        // 在进本页时收编，防后续 persist() 整份 save 用陈旧内存值回滚外部写入。
        cfg_ = store_->load();
        // auto 模式的跟随点：EUI-NEO 无系统主题变更回调，只能回本页时重新解析。
        if (cfg_.themeMode == kThemeModeAuto) {
            applyThemeRuntime();
        }
        // 进页面 = 外部状态刷新点；变化频率低，不需要每帧重查。
        refreshExternalState();
        // 需-11 项目卡：进页面重查列表（覆盖「MCP 侧/他页改动后回来」的陈旧快照）
        // H1: 进页面不自动弹错误弹窗——错误留在卡片里、用户点「查看详情」才弹
        githubSyncErrorDialog_.open = false;
        // Token 显形仅本页停留期有效（manual 13 章「离开页面恢复掩码」）：
        // Module/Router 无离开钩子，重置挂进页通知——该标志唯一读取方是同步卡
        // compose（离页期间不渲染），回本页（navigateTo 含同页重入）必经本钩，
        // 下次渲染前已恢复掩码，观测语义等价于「离开即恢复」。
        githubSyncTokenVisible_ = false;
    }

    // Ctrl+S：端口草稿非空且 ≠ 已应用端口 → applyProxyPort，否则重写配置 + 回显「已保存」。
    bool onKeyEvent(const eui::KeyEvent& key) override {
        // need556 录制态兜底：键盘焦点不在组合框时（点击空白/切换焦点），
        // 模块级 onKeyEvent 接住录制按键喂同一状态机（与组合框 onKeyEvent 同路）
        if (hotkeyRecordingRow_ >= 0) {
            const int rowIndex = hotkeyRecordingRow_;
            auto& row = hotkeyRows_[static_cast<std::size_t>(rowIndex)];
            if (key.isDown() && key.key == eui::InputKey::Escape) {
                hotkeyCancelRecordImpl(rowIndex);
                return true;
            }
            if (hotkeyCaptureFeed(row.capture, key)) {
                row.pendingCombo.clear();
                return true;
            }
            return false;
        }
        if (key.action != eui::KeyAction::Press) {
            return false;
        }
        // Esc 关当前打开的下拉（下拉独占打开 → 关它 = 关最上层）；全关时不消费。
        if (key.key == eui::InputKey::Escape) {
            if (openDropdown_ < 0) return false;
            openDropdown_ = -1;
            return true;
        }
        if (!key.modifiers.shortcut() || key.modifiers.alt) {
            return false;
        }
        if (key.key != eui::InputKey::S) {
            return false;
        }
        if (!proxyPortDraft_.empty() &&
            proxyPortDraft_ != std::to_string(cfg_.proxyPort)) {
            applyProxyPort();
            return true;
        }
        // MCP 端口草稿同段提交：非空且 ≠ 已应用端口 → 走「应用」路径
        if (!mcpPortDraft_.empty() &&
            mcpPortDraft_ != std::to_string(cfg_.mcpPort)) {
            applyMcpPort();
            return true;
        }
        persist();
        setStatus("设置已保存（本页变更本就即时持久化）");
        LOG_INFO("Settings: Ctrl+S 显式保存");
        return true;
    }

    // 按 themeMode 解析并应用深浅（系统检测在模块层：module 可依赖 platform 而 core 不可）。
    void applyThemeRuntime() {
        const bool dark =
            resolveThemeDark(cfg_.themeMode, platform::prefersDarkTheme());
        if (dark) {
            ::core::theme::setDark();
        } else {
            ::core::theme::setLight();
        }
        cfg_.darkTheme = dark;
    }

    void applyThemeMode(int index) {
        if (index < 0 || index >= kThemeModePresetCount) return;
        cfg_.themeMode = kThemeModePresets[index];
        applyThemeRuntime();
        persist();
        setStatus(std::string("主题模式：") + kThemeModePresetLabels[index] +
                  "（当前=" + (::core::theme::current().isDark ? "深色" : "浅色") +
                  "）");
        LOG_INFO("Settings: 主题模式 → " + cfg_.themeMode + "（生效=" +
                 ::core::theme::currentThemeName() + "）");
    }

    // 字号无级调节（UAT6.2，80-130%）：钳制后沿用切档链路（setFontScale → 唤醒
    // compose → 落盘）。
    // 2026-11-06 老板实测「拖动过程中有些值文本全不显示」修复：拖拽期按 **5% 量化**
    // （原 1%）——每个百分点都让全站文本换一个 fontSize，而 EUI 字体栈缓存按
    // (fontPath, fontPointSize, weight) 建 key、容量仅 16（text_internal.h:98）；
    // 快速拖动瞬间打满并淘汰，新建 stack 构建失败时返回空 holder → 全站文本消失。
    // 5% 量化把拖拽期重建次数 51→11（80..130），观感仍连续；最终值由松手后的
    // 精确档落盘。
    void applyFontScalePercent(int percent) {
        percent = std::clamp(percent, kMinFontScalePercent, kMaxFontScalePercent);
        // 拖拽期量化到 5 的倍数（80/85/…/130）；整档仍可精确选中
        const int quantized = std::clamp((percent / 5) * 5,
                                         kMinFontScalePercent, kMaxFontScalePercent);
        if (quantized == cfg_.fontScalePercent) return;
        cfg_.fontScalePercent = quantized;
        ::core::theme::setFontScale(
            static_cast<float>(cfg_.fontScalePercent) / 100.0f);
        // 切档即生效不依赖点击输入顺带触发的 composeRequested：apply 路径显式
        // 唤醒下一帧 compose（幂等——同帧已请求时多一次重排无害，但把「立即
        // 反映」变成 apply 链自带属性；UAT6 字号设置实时生效）。
        core::platform::requestUiUpdate();
        persist();
        setStatus("字号缩放：" + std::to_string(cfg_.fontScalePercent) +
                  "%（下一帧全局生效）");
        LOG_INFO("Settings: 字号缩放 → " + std::to_string(cfg_.fontScalePercent) +
                 "%（core::theme token 层全局缩放）");
    }

    void applyEditorFontPreset(int index) {
        if (index < 0 || index >= kEditorFontPresetCount) return;
        cfg_.editorFontSize = kEditorFontPresets[index];
        ::core::theme::setEditorFontSize(
            static_cast<float>(cfg_.editorFontSize));
        persist();
        setStatus("编辑器字号：" + std::to_string(cfg_.editorFontSize) +
                  "px（Markdown 编辑器下一帧生效）");
        LOG_INFO("Settings: 编辑器字号 → " + std::to_string(cfg_.editorFontSize) +
                 "px（core::theme 全局通道）");
    }

    // 窗口效果三档切换：即时生效；系统不支持时自动降级（UAT3 #10 起降级提示行
    // 不再显示，行为静默但档位照常落）。
    void applyWindowEffectPreset(int index) {
        if (index < 0 || index >= kWindowEffectPresetCount) return;
        cfg_.windowEffect = kWindowEffectPresets[index];
        persist();
        applyWindowVisuals(cfg_);
        setStatus(std::string("窗口效果：") + kWindowEffectPresetLabels[index] +
                  "（即时生效）");
        LOG_INFO("Settings: 窗口效果 → " + cfg_.windowEffect);
    }

    // 窗口效果不透明度滑杆（当前档为半透/磨砂时拖动实时生效，按档各自持久化；
    // off 档行渲染为置灰说明，action 不会被触发——双保险早退）。量化 1% 步进
    //（照字号滑杆 fontScalePercentFromRatio 口径；字号拖拽期 5% 量化是字体栈
    // 缓存容量的专项防御，本滑杆无逐档重建成本，1% 即可）。
    void applyWindowOpacityPercent(int percent) {
        if (cfg_.windowEffect != kWindowEffectTranslucent &&
            cfg_.windowEffect != kWindowEffectFrosted) {
            return;
        }
        const bool frosted = cfg_.windowEffect == kWindowEffectFrosted;
        const int lo = frosted ? kMinWindowFrostedOpacityPercent
                               : kMinWindowTranslucentOpacityPercent;
        percent = std::clamp(percent, lo, kMaxWindowOpacityPercent);
        int& slot = frosted ? cfg_.windowFrostedOpacityPercent
                            : cfg_.windowTranslucentOpacityPercent;
        if (percent == slot) return;
        slot = percent;
        // 实时生效：clearColor 纱当帧重绘、材质层经 EUI-NEO 主循环 revision 漏斗
        // 下一帧重挂（同档位 setWindowEffect 会被去重，不能只依赖它）
        applyWindowVisuals(cfg_);
        persist();
        setStatus(std::string("不透明度：") + std::to_string(percent) + "%（" +
                  (frosted ? "磨砂" : "半透") + "档，实时生效）");
        LOG_INFO("Settings: 窗口不透明度 → " + std::to_string(percent) + "%（" +
                  cfg_.windowEffect + " 档）");
    }

    void applyRetentionPreset(int index) {
        if (index < 0 || index >= kRetentionPresetCount) return;
        cfg_.logRetentionDays = kRetentionPresets[index];
        persist();
        // 0 = 永久：跳过清理；否则切档立即执行一次滚动清理并反馈条数。
        if (cfg_.logRetentionDays == 0) {
            setStatus("日志保留：永久保留（不清理历史日志）");
            LOG_INFO("Settings: 日志保留 → 永久保留（跳过清理）");
            return;
        }
        auto* db = ::core::appDatabase();
        if (db == nullptr) {
            setStatus("日志保留：" + retentionLabel(cfg_.logRetentionDays) +
                      "（数据库未就绪，重启后生效）");
            LOG_WARN("Settings: appDatabase 未注册，跳过立即清理");
            return;
        }
        auto pruned = ::core::pruneCallLogs(*db, cfg_.logRetentionDays);
        if (pruned.isOk()) {
            setStatus("日志保留：" + retentionLabel(cfg_.logRetentionDays) +
                      "，已清理 " +
                      std::to_string(pruned.value()) + " 条历史日志");
            LOG_INFO("Settings: 日志保留 → " +
                     retentionLabel(cfg_.logRetentionDays) + "，已清理 " +
                     std::to_string(pruned.value()) + " 条");
        } else {
            setStatus("日志保留：" + retentionLabel(cfg_.logRetentionDays) +
                      "（清理失败：" + pruned.errorMessage() + "）", true);
            LOG_ERROR("Settings: 立即清理失败: " + pruned.errorMessage());
        }
    }

    // 「随应用启动代理」开关（默认关，false 时 main 只注册单例、不拉起 8888）。
    void applyAutoStart(bool on) {
        cfg_.claudeProxyAutoStart = on;
        persist();
        setStatus(on ? "代理将随应用启动（下次启动生效）"
                     : "代理不再随应用启动（下次启动生效）");
        LOG_INFO("Settings: claudeProxyAutoStart → " +
                 std::string(on ? "true" : "false"));
    }

    // 「调度全屏弹窗」开关（默认关）：落库后经第四桥转发 schedule 渠道开关，
    // 会话内即时生效（桥未装配 = 启动早期/测试环境，落库为主、无转发）。
    void applyFullscreenPopup(bool on) {
        cfg_.fullscreenPopup = on;
        persist();
        setStatus(on ? "调度全屏弹窗已开启（即时生效）"
                     : "调度全屏弹窗已关闭（即时生效）");
        LOG_INFO("Settings: fullscreenPopup → " +
                 std::string(on ? "true" : "false"));
        app::toggle::notifyFullscreenPopupSetting(on);
    }

    // 「数据库自动备份」开关（need455，默认开）：落库后经第五桥转发 schedule 侧
    // 进程级开关，会话内即时生效（桥未装配 = 启动早期/测试环境，落库为主、无转发）。
    void applyHourlyBackup(bool on) {
        cfg_.hourlyBackupEnabled = on;
        persist();
        setStatus(on ? "数据库自动备份已开启（即时生效）"
                     : "数据库自动备份已关闭（即时生效）");
        LOG_INFO("Settings: hourlyBackupEnabled → " +
                 std::string(on ? "true" : "false"));
        app::toggle::notifyHourlyBackupSetting(on);
    }

    // 「开机自启动」开关（UAT6）：先写平台注册项（Windows HKCU Run / macOS
    // LaunchAgents，注册内容带 --minimized），回读真值后再持久化——写失败时
    // cfg/开关回到真值，不停留在错态。设置页显示的恒是注册真值（防漂移）。
    void applyAutostartEnabled(bool on) {
        platform::autostart::AutostartController ctl(
            platform::autostart::systemOps());
        const auto r = ctl.setRegistered(on);
        autostartRegistered_ = ctl.isRegistered();  // 成败都回读真值
        cfg_.autostartEnabled = autostartRegistered_;  // 意图对齐真值再落库
        persist();
        if (r.isFail()) {
            setStatus((on ? "开启开机自启动失败: " : "关闭开机自启动失败: ") +
                          r.errorMessage(), true);
            LOG_ERROR("Settings: 开机自启动注册态写入失败（→ " +
                      std::string(on ? "on" : "off") +
                      "）: " + r.errorMessage());
            return;
        }
        setStatus(autostartRegistered_
                      ? "开机自启动已开启：下次开机自动运行并最小化到托盘"
                      : "开机自启动已关闭");
        LOG_INFO("Settings: 开机自启动 → " +
                 std::string(autostartRegistered_ ? "启用" : "停用") +
                 "（注册态已写入平台）");
    }

    // 「动态背景」开关（UAT6 主窗活体流质）：cfg 落库 + app 层运行时镜像同步
    // （compose 门控读镜像，app_sidebar 持有），下一帧即撤/挂帧泵——关闭后当帧
    // 不再挂泵（零成本），开启当帧恢复漂移。app::setFluidBackgroundEnabled 经
    // 前置声明接入（模块不 include app 层头，单一符号桥）。
    void applyFluidBackgroundEnabled(bool on) {
        cfg_.fluidBackgroundEnabled = on;
        ::app::setFluidBackgroundEnabled(on);
        core::platform::requestUiUpdate();  // 唤醒下一帧 compose（开→挂泵/关→撤泵）
        persist();
        setStatus(on ? "动态背景已开启（主窗口背景液态流质）"
                     : "动态背景已关闭（恢复静态背景）");
        LOG_INFO("Settings: fluidBackgroundEnabled → " +
                 std::string(on ? "true" : "false"));
    }

    // 动态背景浓度滑杆（need#578，%）：拖动逐帧回调 1% 量化落 cfg（同档值早退防
    // 重落库）+ app 侧运行时镜像同步（drawFluidBackground 每帧读）+ requestUiUpdate
    // 唤醒下一帧重画晕层——即时生效，无重启概念。
    void applyFluidBackgroundIntensityPercent(int percent) {
        percent = std::clamp(percent, kMinFluidBackgroundIntensityPercent,
                             kMaxFluidBackgroundIntensityPercent);
        if (percent == cfg_.fluidBackgroundIntensityPercent) return;
        cfg_.fluidBackgroundIntensityPercent = percent;
        ::app::setFluidBackgroundIntensity(percent);
        core::platform::requestUiUpdate();  // 唤醒下一帧 compose（晕层浓度重画）
        persist();
        setStatus("动态背景浓度：" + std::to_string(percent) + "%（实时生效）");
        LOG_INFO("Settings: fluidBackgroundIntensityPercent → " +
                 std::to_string(percent) + "%");
    }

    // need506 定稿：留白动画开关——写运行时镜像（home_anim 缝）+ 落库 + 唤醒 compose。
    // 即时生效：下一帧首页重画/移除；泵随 wantsPlay 自动挂/撤。
    void applyHomeAnimEnabled(bool on) {
        cfg_.homeAnimEnabled = on;
        ::home_anim::setEnabled(on);
        core::platform::requestUiUpdate();  // 唤醒下一帧 compose（撤层/恢复）
        persist();
        setStatus(on ? "留白动画已开启（点阵波纹 × 打字机）" : "留白动画已关闭");
        LOG_INFO("Settings: homeAnimEnabled → " + std::string(on ? "true" : "false"));
    }

    // need575：防系统休眠开关——cfg 落库 + platform 即时下发（仅 Windows 真实
    // 生效，mac no-op；幂等见 prevent_sleep.h）。开关拨动自身触发重绘，无需
    // requestUiUpdate（同 applyHourlyBackup——无布局/图层联动）。
    void applyPreventSleepEnabled(bool on) {
        cfg_.preventSleepEnabled = on;
        platform::prevent_sleep::setPreventSleep(on);
        persist();
        setStatus(on ? "防系统休眠已开启（应用运行期间系统不自动休眠）"
                     : "防系统休眠已关闭（恢复系统默认）");
        LOG_INFO("Settings: preventSleepEnabled → " +
                 std::string(on ? "true" : "false"));
    }

    // need:31 Win+D 接管开关：先写平台（装/卸 WH_KEYBOARD_LL）再回读真值落库
    void applyShowDesktopTakeover(bool on) {
        if (!platform::show_desktop::supported()) {
            showDesktopHint_ = "当前平台不支持 Win+D 接管";
            showDesktopHintError_ = true;
            setStatus(showDesktopHint_, true);
            return;
        }
        const bool truth = platform::show_desktop::runtime().setTakeover(on);
        cfg_.showDesktopTakeover = truth;
        showDesktopHintError_ = on != truth;
        showDesktopHint_ =
            truth ? "Win+D 接管已开启（仅最小化当前显示器窗口）"
                  : (on ? "Win+D 接管安装失败（保持系统原生 Win+D）"
                        : "Win+D 接管已关闭（恢复系统原生 Win+D）");
        setStatus(showDesktopHint_, showDesktopHintError_);
        persist();
        LOG_INFO("Settings: showDesktopTakeover → " +
                 std::string(truth ? "true" : "false"));
    }

    // need:31 当前屏判定方式（0 前台窗口所在屏 / 1 始终鼠标屏）：写运行期并回读落库
    void applyShowDesktopTargetMode(int mode) {
        if (!platform::show_desktop::supported()) {
            showDesktopHint_ = "当前平台不支持当前屏判定设置";
            showDesktopHintError_ = true;
            setStatus(showDesktopHint_, true);
            return;
        }
        auto& rt = platform::show_desktop::runtime();
        rt.setTargetMode(platform::show_desktop::targetModeFromInt(mode));
        const auto truth = rt.targetMode();
        cfg_.showDesktopTargetMode = static_cast<int>(truth);
        showDesktopHintError_ = false;
        showDesktopHint_ =
            truth == platform::show_desktop::TargetMode::ForegroundWindow
                ? "当前屏判定：前台窗口所在屏（前台为桌面时取鼠标所在屏）"
                : "当前屏判定：始终取鼠标所在屏";
        setStatus(showDesktopHint_, false);
        persist();
        LOG_INFO("Settings: showDesktopTargetMode → " +
                 std::to_string(cfg_.showDesktopTargetMode));
    }

    // need:31 任务栏按屏模式下拉草稿（不立即写注册表，点「应用」才写）
    void setTaskbarModeDraft(int idx) {
        taskbarModeDraft_ = platform::taskbar::isValidMode(idx) ? idx : 0;
    }

    // need:31 副屏按钮模式（MMTaskbarGlomLevel）下拉草稿，点「应用」才写注册表
    void setTaskbarGlomDraft(int idx) {
        taskbarGlomDraft_ =
            platform::taskbar::isValidGlomLevel(idx) ? idx : 0;
    }

    // need:31 应用任务栏按屏设置：写注册表 → 回读真值 → 落库；重置草稿并进入
    //「确认后重启资源管理器」态（开发批不自动重启）
    void applyTaskbarMode() {
        if (!platform::taskbar::supported()) {
            showDesktopHint_ = "当前平台不支持任务栏按屏显示设置";
            showDesktopHintError_ = true;
            setStatus(showDesktopHint_, true);
            return;
        }
        const int mode = taskbarModeDraft_ >= 0 ? taskbarModeDraft_
                                                 : cfg_.taskbarPerMonitorMode;
        const int glom = taskbarGlomDraft_ >= 0 ? taskbarGlomDraft_
                                                 : cfg_.taskbarGlomLevel;
        platform::taskbar::Controller ctl(platform::taskbar::systemOps());
        const auto applied = ctl.apply(true, mode, glom);
        if (applied.isFail()) {
            showDesktopHint_ = "写入任务栏设置失败：" + applied.errorMessage();
            showDesktopHintError_ = true;
            setStatus(showDesktopHint_, true);
            LOG_ERROR("Settings: applyTaskbarMode 失败: " + applied.errorMessage());
            return;
        }
        cfg_.taskbarPerMonitorMode = applied.value().mode;
        cfg_.taskbarGlomLevel = applied.value().glomLevel;
        taskbarModeDraft_ = -1;
        taskbarGlomDraft_ = -1;
        taskbarRestartConfirm_ = true;
        showDesktopHintError_ = false;
        showDesktopHint_ =
            std::string("已写入注册表（") +
            platform::taskbar::modeLabel(cfg_.taskbarPerMonitorMode) + " / " +
            platform::taskbar::glomLevelLabel(cfg_.taskbarGlomLevel) +
            "），重启资源管理器后生效";
        setStatus(showDesktopHint_, false);
        persist();
        LOG_INFO("Settings: taskbarPerMonitor → mode=" +
                 std::to_string(cfg_.taskbarPerMonitorMode) +
                 ", glomLevel=" + std::to_string(cfg_.taskbarGlomLevel));
    }

    // need:31 用户点「确认重启」后才调重启资源管理器接口
    void confirmTaskbarRestart() {
        taskbarRestartConfirm_ = false;
        if (!platform::taskbar::supported()) return;
        platform::taskbar::Controller ctl(platform::taskbar::systemOps());
        const auto r = ctl.restartExplorer();
        if (r.isFail()) {
            showDesktopHint_ = "重启资源管理器失败：" + r.errorMessage();
            showDesktopHintError_ = true;
            setStatus(showDesktopHint_, true);
            LOG_ERROR("Settings: restartExplorer 失败: " + r.errorMessage());
            return;
        }
        showDesktopHint_ = "已重启资源管理器，任务栏按屏显示生效";
        showDesktopHintError_ = false;
        setStatus(showDesktopHint_, false);
        LOG_INFO("Settings: 已按用户确认重启资源管理器");
    }

    void cancelTaskbarRestart() {
        taskbarRestartConfirm_ = false;
        showDesktopHint_ = "任务栏设置已写入，稍后重启资源管理器后生效";
        showDesktopHintError_ = false;
    }

    // 应用代理端口（need155：反馈位在卡内说明列，机制=MCP 端口行同款；setStatus
    // 无页头渲染面，不再作反馈通道）。重启失败时代理已停、sidecar 已还原。
    void applyProxyPort() {
        int port = 0;
        if (!parseProxyPortInput(proxyPortDraft_, port)) {
            proxyPortFeedback_ =
                "端口无效：请输入 " + std::to_string(kMinProxyPort) + " - " +
                std::to_string(kMaxProxyPort) + " 的纯数字";
            proxyPortFeedbackError_ = true;
            return;
        }
        if (port == cfg_.proxyPort) {
            proxyPortFeedback_ = "端口未变化（" + std::to_string(port) + "）";
            proxyPortFeedbackError_ = false;
            return;
        }
        const int oldPort = cfg_.proxyPort;
        cfg_.proxyPort = port;
        persist();
        proxyPortDraft_ = std::to_string(port);   // 规范化显示（"08888" → "8888"）

        auto* svc = claudeProxy();
        if (svc) {
            svc->setConfiguredProxyPort(port);
        }
        if (!svc || !svc->isProxyRunning()) {
            // 端口生效时机两处必须同步：① main.cpp assembleClaudeServiceNow 装配注入；② 会话内启用 claude 模块时的惰性装配。
            proxyPortFeedback_ = "已保存：" + std::to_string(oldPort) + " → " +
                                 std::to_string(port) +
                                 "（代理未运行：启动后生效）";
            proxyPortFeedbackError_ = false;
            LOG_INFO("Settings: 代理端口 " + std::to_string(oldPort) + " → " +
                     std::to_string(port) +
                     "（代理未运行；手动启动代理 / 本会话内启用 claude 模块时生效）");
            return;
        }
        svc->stopProxy();
        auto r = svc->startProxy("127.0.0.1", port);
        // stop→start 会改写/删除 sidecar；就地刷新快照（成败都刷）。
        refreshExternalState();
        if (r.isFail()) {
            proxyPortFeedback_ = "已保存 " + std::to_string(port) +
                                 "，重启失败（" + r.errorMessage() + "）";
            proxyPortFeedbackError_ = true;
            LOG_ERROR("Settings: 代理端口改 " + std::to_string(port) +
                      " 重启失败: " + r.errorMessage());
            return;
        }
        // 成功 → 反馈位回静态提示
        proxyPortFeedback_.clear();
        proxyPortFeedbackError_ = false;
        LOG_INFO("Settings: 代理端口 " + std::to_string(oldPort) + " → " +
                 std::to_string(port) + "，代理已自动重启");
    }

    // 日志级别切档同时置 logTailDirty_：否则同屏 tail 快照不动，用户看不到切档效果。
    void applyLogLevelPreset(int index) {
        if (index < 0 || index >= kLogLevelPresetCount) return;
        cfg_.logLevel = kLogLevelPresets[index];
        ::core::log::setLevel(parseLogLevel(cfg_.logLevel));
        persist();
        logTailDirty_ = true;   // 切档后可见面即时跟随
        setStatus("日志级别：" + cfg_.logLevel + "（即时生效）");
        LOG_INFO("Settings: 日志级别 → " + cfg_.logLevel + "（core::log::setLevel）");
    }

    void setProxyPortDraft(const std::string& v) {
        proxyPortDraft_ = v;
        // 输入变化即清反馈位（回静态提示，红字不跨输入存活；MCP 端口行同款）。
        proxyPortFeedback_.clear();
        proxyPortFeedbackError_ = false;
        // 校验错误态随下一次输入清除（UAT5 页头小字删除后 status* 仅内部状态，
        // 无渲染面；清错逻辑保留给后续可能的新反馈通道）。
        if (statusIsError_) {
            statusMessage_.clear();
            statusIsError_ = false;
        }
    }

    // ── MCP 端口行（草稿 + 提交语义与代理端口同款；反馈位在卡内说明列）──

    void setMcpPortDraft(const std::string& v) {
        mcpPortDraft_ = v;
        // 输入变化即清错：反馈位回静态提示（红字不跨输入存活）
        mcpPortFeedback_.clear();
        mcpPortFeedbackError_ = false;
    }

    void applyMcpPort() {
        int port = 0;
        if (!parseMcpPortInput(mcpPortDraft_, port)) {
            mcpPortFeedback_ = mcpPortDraft_.empty()
                ? "请输入端口（1-65535）"
                : "端口无效：请输入 " + std::to_string(kMinMcpPort) +
                      " - " + std::to_string(kMaxMcpPort) + " 的纯数字";
            mcpPortFeedbackError_ = true;
            return;  // 非法草稿不落库
        }
        if (port == cfg_.mcpPort) {
            mcpPortFeedback_ = "端口未变化";
            mcpPortFeedbackError_ = false;
            return;
        }
        cfg_.mcpPort = port;
        persist();
        mcpPortDraft_ = std::to_string(port);   // 规范化显示（"08931" → "8931"）
        // 成功 → 反馈位给显式确认（池 #652④：此前成功静默 = 无确认）；生效语义：
        // 运行中桥内 restart，未运行下次启动生效。
        mcpPortFeedback_ = mcpRunning_ ? "已保存并重启，端口 " + std::to_string(port)
                                        : "已保存，端口 " + std::to_string(port) +
                                              "（服务未运行：下次启动生效）";
        mcpPortFeedbackError_ = false;
        if (mcpRunning_) {
            auto r = app::mcp::applyPort(port);
            if (r.isFail()) {
                mcpPortFeedback_ = "端口已保存，运行中重启失败：" + r.errorMessage();
                mcpPortFeedbackError_ = true;
                LOG_ERROR("Settings: MCP 端口改 " + std::to_string(port) +
                          " 重启失败: " + r.errorMessage());
                return;
            }
            LOG_INFO("Settings: MCP 端口 → " + std::to_string(port) +
                     "，服务已自动重启");
        } else {
            LOG_INFO("Settings: MCP 端口 → " + std::to_string(port) +
                     "（服务未运行：下次启动生效）");
        }
    }

    void applyModuleEnabled(const std::string& moduleId, bool on) {
        auto& v = cfg_.enabledModules;
        auto it = std::find(v.begin(), v.end(), moduleId);
        if (on && it == v.end()) {
            v.push_back(moduleId);
        } else if (!on && it != v.end()) {
            v.erase(it);
        } else {
            return;  // 状态没变（重复点击），不写盘
        }
        // 用户显式关闭默认模块 → 记进自校验豁免集（池 bug246）：否则下次 load 的
        // 内容自校验会把它当「漂移掉了」重开。重新打开 → 从豁免集移除。
        // 只在**用户动作**处记账（不靠 save 反推）：save 也被侧栏折叠/退出存窗体
        // 等后台路径调用，那些路径上的清单缺席可能是漂移，不能当成用户意愿。
        auto& exempt = cfg_.userDisabledModules;
        auto eit = std::find(exempt.begin(), exempt.end(), moduleId);
        if (!on && eit == exempt.end()) {
            exempt.push_back(moduleId);
        } else if (on && eit != exempt.end()) {
            exempt.erase(eit);
        }
        persist();
        app::toggle::onModuleToggled(moduleId, on);   // 即时生效（桥内处理反馈）
        setStatus((on ? "模块已开启：" : "模块已关闭：") + moduleId);
        LOG_INFO("Settings: 模块开关 " + moduleId + " → " +
                 (on ? "启用" : "关闭"));
        // need556 F8：终端模块禁用联动——关 = unregister 其热键 + 行置灰；
        // 开 = 重新注册（占用则红字提示，见 ensureHotkeyRows → onTerminalGatingChanged）
        if (moduleId == kModuleIdTerminal) {
            applyTerminalGatingHotkey(on);
        }
    }

    // ── need556 全局快捷键：注册生命周期 / 录制六态 / 双域冲突 ──
    // 组合 → 平台配置键（F12 键名平台后缀 + isApplePlatform 分流，零平台宏）
    std::string& hotkeyConfigSlot(int rowIndex) {
        return ::core::platform_info::isApplePlatform()
                   ? (rowIndex == 0 ? cfg_.globalHotkeyMacToggleWindow
                                    : cfg_.globalHotkeyMacJumpTerminal)
                   : (rowIndex == 0 ? cfg_.globalHotkeyWinToggleWindow
                                    : cfg_.globalHotkeyWinJumpTerminal);
    }

    // 当前平台的动作默认组合（PRD §5.2，动作表唯一取数源）
    std::string hotkeyDefaultCombo(int rowIndex) {
        const auto& def = ::core::kGlobalHotkeyActions[rowIndex];
        return ::core::platform_info::isApplePlatform() ? def.defaultComboMac
                                                        : def.defaultComboWin;
    }

    // 行快照幂等初始化（配置变更后调用：rows 重建但录制/提示态保留）
    void ensureHotkeyRows() {
        if (hotkeyRows_.size() == ::core::kGlobalHotkeyActionCount) {
            return;
        }
        hotkeyRows_.clear();
        hotkeyRecordingRow_ = -1;
        for (std::size_t i = 0; i < ::core::kGlobalHotkeyActionCount; ++i) {
            const auto& def = ::core::kGlobalHotkeyActions[i];
            HotkeyCardRow row;
            row.actionId = def.id;
            row.displayName = def.displayName;
            row.combo = hotkeyConfigSlot(static_cast<int>(i));
            row.canClear = def.canClear;
            row.moduleEnabled =
                def.gatingKey == nullptr ||
                moduleEnabled(cfg_, def.gatingKey);
            hotkeyRows_.push_back(row);
        }
    }

    // 实际注册（组合串 → core::hotkey::HotKey；注册失败返回 false）
    bool registerHotkeyCombo(const std::string& combo) {
        const auto parsed = ::core::globalHotkeyParseCombo(combo);
        if (!parsed) return false;
        const auto [mods, key] = *parsed;
        if (::core::globalHotkeyIsForbidden(mods, key)) return false;
        ::core::hotkey::HotKey hk;
        hk.key = key;
        hk.modifiers = mods;
        return ::core::hotkey::registerHotKey(hk, nullptr);  // 占位注册，回调走 app 级
    }

    void unregisterHotkeyCombo(const std::string& combo) {
        const auto parsed = ::core::globalHotkeyParseCombo(combo);
        if (!parsed) return;
        ::core::hotkey::HotKey hk;
        hk.key = parsed->second;
        hk.modifiers = parsed->first;
        ::core::hotkey::unregisterHotKey(hk);
    }

    // 改动组合后同步：OS 注册 + 应用内全局域登记
    void syncGlobalHotkeyRow(int rowIndex) {
        auto& row = hotkeyRows_[static_cast<std::size_t>(rowIndex)];
        // 本行动作 → 对应平台配置键（旧组合 = 当前落盘值）
        const std::string oldCombo = hotkeyConfigSlot(rowIndex);
        // 全量清场重注册（本行旧组合注销；其余行不动）：改动只有一行
        const std::string combo = row.combo;
        // 先注销旧组合（改绑 = 旧组合释放；清除 = 同样路径）
        unregisterHotkeyCombo(oldCombo);
        auto& registry = ::core::GlobalHotkeyRegistry::instance();
        registry.unbindGlobal(oldCombo);
        if (!combo.empty()) {
            if (registerHotkeyCombo(combo)) {
                registry.bindGlobal(combo, row.actionId);
            } else {
                // 注册失败（探测-注册间隙被抢占）：保持旧值 + 红字提示
                row.combo = oldCombo;
                row.hint = "注册失败：组合被占用，已保留原组合";
                row.hintError = true;
                row.hintBlocked = true;
                row.pendingCombo.clear();
            }
        }
        // 回写配置（空串 = 停用也写）
        hotkeyConfigSlot(rowIndex) = row.combo;
        persist();
    }

    // 录制读键（模块级 onKeyEvent 兜底入口；input 聚焦时事件已被组合框吞走）
    void hotkeyRecordKeyImpl(int rowIndex, const eui::KeyEvent& key) {
        if (rowIndex < 0 ||
            rowIndex >= static_cast<int>(hotkeyRows_.size())) {
            return;
        }
        if (hotkeyRecordingRow_ != rowIndex) return;
        HotkeyCardRow& row = hotkeyRows_[static_cast<std::size_t>(rowIndex)];
        if (key.isDown() && key.key == eui::InputKey::Escape) {
            // Esc 取消回旧值
            row.capturing = false;
            row.capture = HotkeyCapture{};
            row.pendingCombo.clear();
            row.hint.clear();
            hotkeyRecordingRow_ = -1;
            return;
        }
        if (key.isDown() && key.key == eui::InputKey::Enter) {
            // Enter 提交：禁绑 / 双域冲突 / 注册链
            row.capture.mods = [&] {
                uint32_t m = row.capture.mods;
                if (key.modifiers.shortcut()) m |= core::kGlobalHotKeyModControl;
                if (key.modifiers.alt) m |= core::kGlobalHotKeyModAlt;
                if (key.modifiers.shift) m |= core::kGlobalHotKeyModShift;
                if (key.modifiers.super) m |= core::kGlobalHotKeyModSuper;
                return m;
            }();
            submitHotkeyCapture(rowIndex);
            return;
        }
        if (key.isDown() && key.key == eui::InputKey::Backspace) {
            // 退格：清主键回等待
            row.capture.pendingKey = 0;
            return;
        }
        // 其余键进状态机（修饰键刷新 / 主键捕获）
        const bool consumed = hotkeyCaptureFeed(row.capture, key);
        row.hint.clear();
        row.pendingCombo.clear();
        (void)consumed;
    }

    // 提交裁决链：禁绑 → 应用内域 → OS 域（isAvailable）→ 注册
    void submitHotkeyCapture(int rowIndex) {
        HotkeyCardRow& row = hotkeyRows_[static_cast<std::size_t>(rowIndex)];
        const std::string combo = hotkeyCaptureComboText(row.capture);
        if (combo.empty()) {
            row.hint = "请先按下组合键";
            row.hintError = true;
            return;
        }
        const auto parsed = ::core::globalHotkeyParseCombo(combo);
        if (!parsed) {
            row.hint = "无效组合";
            row.hintError = true;
            return;
        }
        const auto [mods, key] = *parsed;
        if (::core::globalHotkeyIsForbidden(mods, key)) {
            row.hint = "该组合不可绑定（F12 或单修饰键/裸单键为系统保留）";
            row.hintError = true;
            row.pendingCombo.clear();
            return;
        }
        // 应用内域冲突（页面绑定优先；再查已生效全局动作——自身旧组合放行）
        const std::string oldCombo = hotkeyConfigSlot(rowIndex);
        auto& registry = ::core::GlobalHotkeyRegistry::instance();
        if (auto conflict = registry.findConflicting(combo);
            conflict.has_value() && combo != oldCombo) {
            row.pendingCombo = combo;   // [仍要使用] 覆盖入口
            row.hint = "组合已被「" + *conflict + "」占用（应用内绑定）";
            row.hintError = true;
            row.hintBlocked = false;
            return;
        }
        // OS 域探测（Win 探测法；探测即注销，TOCTOU 窗口由注册失败兜底）
        ::core::hotkey::HotKey hk;
        hk.key = key;
        hk.modifiers = mods;
        if (!::core::hotkey::isAvailable(hk)) {
            row.hint = "组合已被其他应用占用（OS 域冲突）";
            row.hintError = true;
            row.hintBlocked = true;
            row.pendingCombo.clear();
            return;
        }
        // 通过：写入 + 注册 + 退出录制
        row.combo = combo;
        row.capturing = false;
        row.capture = HotkeyCapture{};
        row.pendingCombo.clear();
        row.hint.clear();
        hotkeyRecordingRow_ = -1;
        syncGlobalHotkeyRow(rowIndex);
    }

    // [仍要使用]：应用内域覆盖（unbind 冲突页绑定 → 强制写入）
    void hotkeyForceUseImpl(int rowIndex) {
        if (rowIndex < 0 ||
            rowIndex >= static_cast<int>(hotkeyRows_.size())) {
            return;
        }
        HotkeyCardRow& row = hotkeyRows_[static_cast<std::size_t>(rowIndex)];
        if (row.pendingCombo.empty()) return;
        const std::string combo = row.pendingCombo;
        ::core::GlobalHotkeyRegistry::instance().unbindGlobal(combo);
        // 页面绑定域不摘（登记为「应用内绑定」的存在是为了提示；覆盖后同样
        // 保留提示源——双绑定以全局生效为准）
        row.combo = combo;
        row.pendingCombo.clear();
        row.hint.clear();
        row.capturing = false;
        row.capture = HotkeyCapture{};
        hotkeyRecordingRow_ = -1;
        syncGlobalHotkeyRow(rowIndex);
    }

    // 恢复默认：全部行写默认组合并重注册
    void restoreHotkeyDefaultsImpl() {
        for (std::size_t i = 0; i < hotkeyRows_.size(); ++i) {
            HotkeyCardRow& row = hotkeyRows_[i];
            row.combo = hotkeyDefaultCombo(static_cast<int>(i));
            row.capture = HotkeyCapture{};
            row.capturing = false;
            row.hint.clear();
            row.pendingCombo.clear();
            syncGlobalHotkeyRow(static_cast<int>(i));
        }
        hotkeyRecordingRow_ = -1;
        hotkeyCardHeight_ = hotkeyCardHeightFor(
            HotkeyCardSnapshot{hotkeyRows_, -1, false});
        persist();
        setStatus("已恢复默认快捷键");
    }

    // F8 终端禁用联动：关 = unregister + 行置灰；开 = 重注册（占用红字）
    void applyTerminalGatingHotkey(bool enabled) {
        constexpr int kTerminalRow = 1;  // 动作表序：jumpTerminal
        if (kTerminalRow >= static_cast<int>(hotkeyRows_.size())) {
            ensureHotkeyRows();
        }
        HotkeyCardRow& row = hotkeyRows_[static_cast<std::size_t>(kTerminalRow)];
        row.moduleEnabled = enabled;
        if (enabled) {
            if (!row.combo.empty() && !registerHotkeyCombo(row.combo)) {
                row.hint = "组合已被「显示/隐藏窗口」占用，请重新录制或保持禁用";
                row.hintError = true;
            } else {
                row.hint.clear();
            }
            ::core::GlobalHotkeyRegistry::instance().bindGlobal(
                row.combo, row.actionId);
        } else {
            unregisterHotkeyCombo(row.combo);
            ::core::GlobalHotkeyRegistry::instance().unbindGlobal(row.combo);
            row.hint.clear();
        }
        persist();  // 终端门控已在 applyModuleEnabled 持久化，本处只搬行态
    }

    void persist() {
        if (!store_) return;
        // 托盘/外部改动接管真值后，设置页内存旧值不得把库覆盖回退（refreshExternalState 同口径）
        if (platform::show_desktop::supported()) {
            cfg_.showDesktopTakeover =
                platform::show_desktop::runtime().takeoverActive();
        }
        auto r = store_->save(cfg_);
        if (r.isFail()) {
            setStatus("配置保存失败：" + r.errorMessage(), true);
            LOG_ERROR("Settings: 配置保存失败: " + r.errorMessage());
            // bug#648：status 无渲染面（:2284 注释），失败必须走 toast 才可见——
            // 磁盘满/权限坏时静默 = 用户以为已保存，重启回退旧值。
            showToast("设置保存失败", r.errorMessage(), true);
        }
    }

    void setStatus(const std::string& msg, bool isError = false) {
        statusMessage_ = msg;
        statusIsError_ = isError;
    }

    // 桥失败分支走 toast（页头副标题反馈太弱）；节点 id = settings.toast。
    void showToast(const std::string& title, const std::string& msg = "",
                   bool isError = false) {
        toast_.show(title, msg, isError);
    }

    void drawToast(eui::Ui& ui, const eui::Screen& screen,
                   const core::theme::Tokens& t) {
        ui_kit::drawToast(ui, screen, "settings.toast", toast_,
                          core::theme::componentTokensWeChat(t));
    }

    // ── GitHub Sync 操作方法 ──

    // ── 「记事本文件关联」开关（F-18，接管 F-10）──
    // 开 = 全清单登记（platform setAsDefaultFor，含旧 DevDesk.md 注册迁移）→
    // 写后聚合回查 overallState，归本应用才显「已关联」；仍非 ours（others/
    // unknown）→「未生效」+ 平台引导（F-07 判定规则：写入成功≠行为生效，一切
    // 以查询回读为准）。
    // 关 = 落盘停自愈 + 撤销已注册关联（F-18 新语义「关闭=撤销」，老板
    // 2026-11-17 裁；仅回读归己才清不误删他者；macOS 无注销 API 如实失败日志）；
    // notepadAssocEverEnabled 只置位不翻转（关+曾开过=「已停止自动维护」判据）。
    void applyNotepadAssocEnabled(bool on) {
        if (on) {
            if (auto w = platform::file_association::setAsDefaultFor();
                w.isFail()) {
                LOG_WARN("Settings: 记事本关联登记失败: " + w.errorMessage());
            }
            cfg_.notepadAssocEnabled = true;
            cfg_.notepadAssocEverEnabled = true;
        } else {
            cfg_.notepadAssocEnabled = false;
            if (auto u = platform::file_association::unregisterAll(); u.isFail()) {
                LOG_WARN("Settings: 撤销已注册关联失败（macOS 无注销 API 属预期，"
                         "关闭语义=停止自愈）: " + u.errorMessage());
            }
        }
        refreshNotepadAssocState();
        if (auto r = store_->save(cfg_); r.isFail()) {
            LOG_WARN("Settings: 保存记事本关联开关失败: " + r.errorMessage());
        }
        LOG_INFO(std::string("Settings: 记事本文件关联已") +
                 (on ? "开启（已请求全量登记，状态以回读为准）"
                     : "关闭（撤销已注册关联/停自愈，以平台能力为准）"));
    }

    // 聚合 + 逐扩展回读快照刷新（compose 节流回查与开关动作共用单点）
    void refreshNotepadAssocState() {
        if (auto q = platform::file_association::overallState(); q.isOk()) {
            notepadAssocState_ = q.value();
        }
        const auto pc = platform::file_association::productionConfig();
        if (notepadExtStates_.size() != pc.extensions.size()) {
            notepadExtStates_.assign(pc.extensions.size(),
                                     platform::file_association::AssocState::Unknown);
        }
        for (size_t i = 0; i < pc.extensions.size(); ++i) {
            if (auto s = platform::file_association::isDefaultFor(pc.extensions[i]);
                s.isOk()) {
                notepadExtStates_[i] = s.value();
            }
        }
        notepadGuideText_ = notepadAssocFailingSummary(pc.extensions,
                                                       notepadExtStates_);
        notepadAssocQueryAtSec_ = nowSec();
    }

    // F-10 起家的回显节流回查（PRD §八「打开设置页/重获焦点时回读校正」）：
    // 见 compose 调用点 POC 结论注释。查询失败保持上次快照（PRD §八错误态：
    // 显示本地已知值）。关+从未开过 = 状态字不渲染 → 整个查询跳过（零系统触达）。
    void updateNotepadAssocStateIfStale() {
        if (!cfg_.notepadAssocEnabled && !cfg_.notepadAssocEverEnabled) return;
        const int64_t now = nowSec();
        if (now - notepadAssocQueryAtSec_ < 1) return;
        refreshNotepadAssocState();
    }

    void applyGithubSyncEnabled(bool on) {
        githubSyncCfg_.enabled = on;
        if (githubSyncStore_) {
            if (auto sr = githubSyncStore_->save(githubSyncCfg_); sr.isFail()) {
                // 落盘失败=重启后开关回跳，必须留痕（need295）
                LOG_WARN("Settings: GitHub Sync 开关落盘失败: " + sr.errorMessage());
            }
        }
        setStatus(on ? "GitHub 同步已启用" : "GitHub 同步已禁用");
        LOG_INFO("Settings: GitHub Sync " + std::string(on ? "启用" : "关闭"));
        if (on) maybeStartFirstGithubSync();
    }

    // 配置字段（仓库URL/分支/自动推送）改后落盘（池 358）：此前只有启用开关
    // 切换才顺带全量 save，单独改字段只改内存 → 重启丢配置。与 applyGithubSyncEnabled
    // 同一口径：落盘失败只 WARN 留痕（need295），不打断输入。
    void saveGithubSyncCfg(const char* what) {
        if (!githubSyncStore_) return;
        if (auto sr = githubSyncStore_->save(githubSyncCfg_); sr.isFail()) {
            LOG_WARN(std::string("Settings: GitHub Sync 配置落盘失败（") + what +
                     "）: " + sr.errorMessage());
        }
    }

    // 首次方向：启用开关打开且配置齐全时跑一次首次同步
    //（先校验连通性，过了才判方向：远端有数据 → 拉取覆盖；没有 → 首次上传）。
    // 只跑一次：成功后落 first_sync_done，repoUrl/branch 变更即清除（换仓 = 重新判定方向）。
    // 配置不齐（URL/Token 缺）静默跳过——用户手动操作时自会得到明确报错，
    // 不能在拨开关的瞬间弹错误弹窗。
    void maybeStartFirstGithubSync() {
        if (githubSyncThread_.joinable()) return;
        if (!githubSyncStore_) return;
        if (githubSyncCfg_.repoUrl.empty()) return;
        auto done = githubSyncStore_->isFirstSyncDone();
        if (done.isOk() && done.value()) return;
        const bool hasToken = !githubSyncTokenDraft_.empty() ||
                              githubSyncStore_->loadToken().isOk();
        if (!hasToken) return;
        startGithubSyncAction(SyncAction::ValidateFirstSync, /*manual=*/true);
    }

    // 目标仓库/分支变了 → 首次方向重新判定（下次启用或手动同步生效）。
    void clearGithubSyncFirstSyncFlag(const char* what) {
        if (!githubSyncStore_) return;
        if (auto r = githubSyncStore_->clearFirstSyncDone(); r.isFail()) {
            LOG_WARN(std::string("Settings: 清除首次同步标记失败（") + what +
                     "）: " + r.errorMessage());
        }
    }

    void githubSyncPush() {
        // 换仓/换分支会清 first_sync_done → 手动同步先重跑首次方向判定
        //（否则用户必须重拨启用开关才有方向判定）。FirstSync 内含测试连接三步校验，
        // 与启用流程同一道闸：首次方向判定会覆盖本地库或上传全量，不能跳过校验。
        if (githubSyncStore_ && !githubSyncCfg_.repoUrl.empty()) {
            auto done = githubSyncStore_->isFirstSyncDone();
            if (done.isOk() && !done.value()) {
                LOG_INFO("Settings: 首次方向标记缺失（换仓/换分支或首次启用），"
                         "手动同步改跑 FirstSync");
                startGithubSyncAction(SyncAction::FirstSync, /*manual=*/true);
                return;
            }
        }
        startGithubSyncAction(SyncAction::Push, true);
    }

    void githubSyncPull() { startGithubSyncAction(SyncAction::Pull, true); }

    void applyGithubSyncTestConnection() {
        startGithubSyncAction(SyncAction::Test, true);
    }

    // 409 冲突弹窗的主动作：拉取远端后再推（二次确认已在弹窗内完成）。
    void githubSyncPullThenPush() {
        startGithubSyncAction(SyncAction::PullThenPush, true);
    }

    // 失败弹窗「重试」：按上次动作重跑（无上次 → 测试连接）。
    void retryGithubSync() {
        closeGithubSyncErrorDialog();
        startGithubSyncAction(githubSyncLastAction_ == SyncAction::None
                                  ? SyncAction::Test
                                  : githubSyncLastAction_,
                              true);
    }

    void showGithubSyncErrorDetail() { githubSyncErrorDialog_.open = true; }

    void closeGithubSyncErrorDialog() {
        githubSyncErrorDialog_.open = false;
        githubSyncErrorDialog_.conflictConfirmArmed = false;
    }

    // 复制详情：文本由弹窗拼好，这里只落 EUI-NEO 剪贴板 + 回执。
    void copyGithubSyncDetail(const std::string& text) {
        ::core::window::setClipboardText(text);
        showToast("已复制详情");
    }

    // 自动同步判定：过 gsync::autoPushDue 才推（启用 + 自动推送开关 + dirty +
    // 节流窗口）；手动「立即同步」不走本函数，故不受开关与窗口限制。
    void maybeAutoGithubSync() {
        if (!gsync::autoPushDue(githubSyncCfg_.enabled, githubSyncCfg_.autoPush,
                                githubSyncDirty_, githubSyncLastCommitSec_,
                                nowSec())) {
            return;
        }
        if (githubSyncThread_.joinable()) return;
        startGithubSyncAction(SyncAction::Push, /*manual=*/false);
    }

    // dirty 触发源：笔记写入 + 待办增删改。其他配置变更不主动触发。
    void markGithubSyncDirty(const char* source) {
        if (githubSyncDirty_) return;
        githubSyncDirty_ = true;
        LOG_INFO(std::string("Settings: GitHub Sync 置 dirty（来源=") + source + "）");
    }

    // 无 git 警告：用户改配置时提示一次，不阻塞同步、不在启动/失败时弹。
    void maybeWarnNoLocalGit() {
        if (githubSyncLocalGitProbe_.load(std::memory_order_acquire) != 0 ||
            githubSyncNoGitWarned_) {
            return;   // 探测未回（-1）/ 可用（1）/ 已警告过 → 不弹
        }
        githubSyncNoGitWarned_ = true;
        showToast("本地未检测到 git",
                  "同步仍可用，但没有本地版本历史（远端 + 本地备份兜底）", false);
    }

    // 本地 git 探测：后台线程跑 + 结果缓存，UI 线程零阻塞；配置变更
    // （仓库/分支/Token）置脏 → 下一帧重探，会话内装好 git 灰字会消失。
    // 探测自身带超时上界（平台实现层），在途 future 由 onStop 收束。
    void maybeRefreshLocalGitProbe() {
        if (githubSyncLocalGitProbeFuture_.valid()) {
            if (githubSyncLocalGitProbeFuture_.wait_for(
                    std::chrono::seconds(0)) != std::future_status::ready) {
                return;   // 在途
            }
            githubSyncLocalGitProbeFuture_ = {};   // 就绪即回收，避免 valid() 恒真
            return;
        }
        if (!githubSyncLocalGitProbeDirty_) return;
        githubSyncLocalGitProbeDirty_ = false;
        githubSyncLocalGitProbeFuture_ = std::async(std::launch::async, [this] {
            const bool available = localGitAvailable();
            githubSyncLocalGitProbe_.store(available ? 1 : 0,
                                           std::memory_order_release);
            core::platform::requestUiUpdate();
        });
    }

    // 退出补推：dirty 且距上次 commit ≥60s 且自动推送开关开着才推；最多等 5s，
    // 到点未完即放弃并置未同步提示键 → 下次启动卡片黄字。manual=true 绕开 5 分钟
    // 节流（退出补推是一次性的）。
    // 等待/放行逻辑见 waitOrDetachSyncThread；已有任务在飞时也走同一条等待，
    // 否则 onStop 的无界 join 会把退出拖到整轮推送结束（断网时数十秒~分钟）。
    void runExitSyncPush() {
        if (githubSyncStore_ == nullptr) return;
        if (githubSyncThread_.joinable()) {
            // 自动/手动同步在飞：退出不等它跑完（onStop 的 join 也不得等）
            waitOrDetachSyncThread();
            return;
        }
        if (!githubSyncCfg_.enabled || !githubSyncCfg_.autoPush ||
            !githubSyncDirty_) {
            // 关掉自动推送 = 用户明确选择「只手动推」：不推，但「有改动没上传」这个
            // 事实必须留信号——否则退出后既不推也没黄字，用户会以为已经同步过了。
            if (githubSyncCfg_.enabled && !githubSyncCfg_.autoPush &&
                githubSyncDirty_) {
                if (auto r = githubSyncStore_->setUnsyncedNotice(); r.isFail()) {
                    LOG_WARN("Settings: 未同步提示落库失败: " + r.errorMessage());
                }
            }
            return;
        }
        if (!gsync::exitPushDue(githubSyncLastCommitSec_, nowSec())) return;
        LOG_INFO("Settings: 退出补推启动");
        startGithubSyncAction(SyncAction::Push, /*manual=*/true);
        waitOrDetachSyncThread();
    }

    // 线程侧取消判据（退出闸置位后，各阶段边界尽快收束）。
    bool syncAborted() const {
        return githubSyncAbortRequested_.load(std::memory_order_acquire);
    }

    // 退出路径的等待闸：最多等 5s（50 × 100ms），到点 detach 放行。
    // detach 后仍有窗口：SettingsModule 与 appDatabase 都是函数局部 static，析构
    // 晚于本 atexit 钩子但仍在退出过程中 → 残留下限 = 取消位把窗口压到「一次网络
    // 调用 + 一个阶段边界」；残余风险 = 退出瞬间线程撞 static 析构（表现为退出期
    // 崩溃，SQLite 事务性保证不脏库）。彻底方案是同步线程挂进程生命期持有（未做）。
    // detach 后 githubSyncThread_.joinable()==false，onStop 的 join 直接跳过，退出
    // 不被整轮推送阻塞。
    void waitOrDetachSyncThread() {
        // 先置取消位再等：线程在下一个阶段边界收束，多数情况下 5s 内自然完成，
        // 无需走到 detach。
        githubSyncAbortRequested_.store(true, std::memory_order_release);
        for (int i = 0; i < 50; ++i) {
            if (githubSyncDone_.load(std::memory_order_acquire)) {
                LOG_INFO("Settings: 退出补推 5 秒内完成");
                return;   // 已完成：onStop 的 join 瞬间返回
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (githubSyncDirty_) {
            if (auto r = githubSyncStore_->setUnsyncedNotice(); r.isFail()) {
                LOG_WARN("Settings: 未同步提示落库失败: " + r.errorMessage());
            }
        }
        if (githubSyncThread_.joinable()) githubSyncThread_.detach();
        LOG_WARN("Settings: 退出补推 5 秒内未完成，已放弃等待并放行线程"
                 "（下次启动卡片提示）");
    }

    // 前置校验失败等 UI 线程内的即时错误：进错误行，不自动弹弹窗。
    // H1: 错误留在卡片内（警告色+图标），用户点「查看详情」才弹。
    void setGithubSyncError(const std::string& msg) {
        githubSyncStatus_ = msg;
        githubSyncStatusError_ = true;
        githubSyncError_ = msg;
        githubSyncErrorDialog_.variant = GitErrorDialogVariant::Error;
        githubSyncErrorDialog_.conflictConfirmArmed = false;
        githubSyncErrorDialog_.selectedLogIndex = 0;
        LOG_WARN("Settings: GitHub Sync " + msg);
    }

    // 发起一个后台同步动作。三按钮在运行中已禁用，这里的 joinable 判定是兜底；
    // 但失败弹窗「重试」不在按钮禁用面内（弹窗按钮恒可点）——已有同步在飞时必须
    // 给反馈（G 批遗留：静默返回被用户当「重试点了没反应」），自动路径保持静默。
    // runExitSyncPush 不受影响：joinable 时它先走 waitOrDetachSyncThread 早退，
    // 不会进入本分支（atexit 阶段弹 toast 也无人可见）。
    void startGithubSyncAction(SyncAction action, bool manual) {
        harvestGithubSync();
        if (githubSyncThread_.joinable()) {
            if (manual) {
                showToast("已有同步在进行中", "请等待本轮同步结束后再操作");
                LOG_INFO("Settings: GitHub Sync 已有任务在飞，忽略手动请求（action=" +
                         std::to_string(static_cast<int>(action)) + "）");
            }
            return;
        }
        if (githubSyncCfg_.repoUrl.empty()) {
            setGithubSyncError("未配置仓库 URL");
            return;
        }
        // 节流：自动同步 5 分钟内最多一次；手动「立即同步」绕开。
        if (!manual && !gsync::throttleDue(githubSyncLastCommitSec_, nowSec())) {
            return;
        }
        std::string token = githubSyncTokenDraft_;
        if (token.empty() && githubSyncStore_) {
            auto t = githubSyncStore_->loadToken();
            if (t.isOk()) token = t.value();
        }
        if (token.empty()) {
            setGithubSyncError("未配置 Token（请在上方填写后再操作）");
            return;
        }
        // 用户在本次会话里填过 Token → 落库（下次启动仍可用）。
        if (!githubSyncTokenDraft_.empty() && githubSyncStore_) {
            auto saved = githubSyncStore_->saveToken(githubSyncTokenDraft_);
            if (saved.isFail()) {
                LOG_WARN("Settings: GitHub Sync Token 落库失败: " +
                         saved.errorMessage());
            }
        }

        githubSyncLastAction_ = action;
        githubSyncLastManual_ = manual;
        githubSyncRunning_ = true;
        githubSyncAbortRequested_.store(false, std::memory_order_release);
        githubSyncError_.clear();
        githubSyncStatus_.clear();
        githubSyncStatusError_ = false;
        githubSyncLogs_.clear();
        githubSyncBranchHint_.clear();
        {
            std::lock_guard<std::mutex> lk(githubSyncMutex_);
            githubSyncStagedOverwriteFiles_.clear();
            githubSyncStagedDeleteSkipHint_.clear();
        }
        githubSyncOverwriteFiles_.clear();
        githubSyncDeleteSkipHint_.clear();
        publishGithubSyncProgress("① 准备中…");
        githubSyncProgress_ = "① 准备中…";

        const std::string repoUrl = githubSyncCfg_.repoUrl;
        const std::string branch = githubSyncCfg_.branch;
        githubSyncThread_ = std::thread([this, action, repoUrl, token, branch] {
            // 编排已抽进 GithubSyncEngine（依赖注入面见 github_sync_engine.h）：
            // 引擎不持线程，run() 同步阻塞跑完 → 结果一次性搬进 staged_*，
            // harvest 的搬运点不变（join 即 happens-before，Result 无需原子）。
            SyncEngineDeps deps;
            deps.db = ::core::appDatabase();
            deps.store = githubSyncStore_.get();
            deps.nowSec = [] { return nowSec(); };
            deps.progress = [this](const std::string& text) {
                publishGithubSyncProgress(text);
            };
            deps.aborted = [this] { return syncAborted(); };
            GithubSyncEngine engine(std::move(deps));
            const SyncRunResult result =
                engine.run(action, repoUrl, token, branch);
            {
                std::lock_guard<std::mutex> lk(githubSyncMutex_);
                githubSyncStagedLogs_ = result.logs;
                githubSyncStagedOk_ = result.ok;
                githubSyncStagedSummary_ = result.summary;
                githubSyncStagedConflict_ = result.conflict;
                githubSyncStagedRepoMissing_ = result.repoMissing;
                githubSyncStagedPublicRepo_ = result.publicRepo;
                githubSyncStagedBranchHint_ = result.branchHint;
                githubSyncStagedOverwriteFiles_ = result.overwriteFiles;
                if (!result.deleteSkipHint.empty()) {
                    githubSyncStagedDeleteSkipHint_ = result.deleteSkipHint;
                }
                if (result.dbImported) {
                    githubSyncStagedDbImported_.store(
                        true, std::memory_order_release);
                }
            }
            githubSyncDone_.store(true, std::memory_order_release);
            if (!syncAborted()) {
                // 就绪之后才唤醒（次序反了 UI 抢跑读不到结果）；退出中不唤醒
                core::platform::requestUiUpdate();
            }
        });
        LOG_INFO("Settings: GitHub Sync 后台任务启动（action=" +
                 std::to_string(static_cast<int>(action)) +
                 (manual ? "，手动" : "，自动") + "）");
    }

    // 本地 git 探测：平台差异在 local_git_probe_*.cpp
    //（macOS 直接调 /usr/bin/git 会弹 CLT 安装 GUI，故按平台拆、只查不执行）。

    // 后台线程写阶段文案（UI 每帧消费）。
    void publishGithubSyncProgress(const std::string& text) {
        std::lock_guard<std::mutex> lk(githubSyncMutex_);
        githubSyncProgressPending_ = text;
    }

    // compose 每帧：① 消费进度；② 任务完成则 join + 落结果（失败弹详情 / 409 弹冲突）。
    void harvestGithubSync() {
        {
            std::lock_guard<std::mutex> lk(githubSyncMutex_);
            if (!githubSyncProgressPending_.empty()) {
                githubSyncProgress_ = githubSyncProgressPending_;
                githubSyncProgressPending_.clear();
            }
        }
        if (!githubSyncThread_.joinable()) return;
        if (!githubSyncDone_.load(std::memory_order_acquire)) return;
        githubSyncThread_.join();   // join 即 happens-before，之后读 staged_* 安全
        githubSyncDone_.store(false, std::memory_order_release);
        githubSyncRunning_ = false;
        githubSyncProgress_.clear();
        bool conflict = false;
        bool repoMissing = false;
        {
            std::lock_guard<std::mutex> lk(githubSyncMutex_);
            githubSyncLogs_ = githubSyncStagedLogs_;
            githubSyncResultOk_ = githubSyncStagedOk_;
            githubSyncResultSummary_ = githubSyncStagedSummary_;
            conflict = githubSyncStagedConflict_;
            repoMissing = githubSyncStagedRepoMissing_;
            if (githubSyncStagedPublicRepo_) githubSyncRepoPublic_ = true;
            if (!githubSyncStagedBranchHint_.empty()) {
                githubSyncBranchHint_ = githubSyncStagedBranchHint_;
            }
            githubSyncStagedLogs_.clear();
            githubSyncProgressPending_.clear();
            githubSyncOverwriteFiles_ = githubSyncStagedOverwriteFiles_;
            githubSyncStagedOverwriteFiles_.clear();
            if (!githubSyncStagedDeleteSkipHint_.empty()) {
                githubSyncDeleteSkipHint_ = githubSyncStagedDeleteSkipHint_;
                githubSyncStagedDeleteSkipHint_.clear();
            }
        }
        // 导入覆盖过库 → 本模块缓存重载（store 指针仍有效，只重读配置）。
        const bool dbImportedThisRun =
            githubSyncStagedDbImported_.exchange(false, std::memory_order_acq_rel);
        githubSyncLastConflict_ = conflict;
        githubSyncLastRepoMissing_ = repoMissing;
        githubSyncLastDbImported_ = dbImportedThisRun;
        if (dbImportedThisRun) {
            if (githubSyncStore_) {
                githubSyncCfg_ = githubSyncStore_->load();
                LOG_INFO("Settings: 库导入后已重载 GitHub Sync 配置缓存");
            }
        }
        githubSyncStatus_ = githubSyncResultSummary_;
        githubSyncStatusError_ = !githubSyncResultOk_;
        if (githubSyncResultOk_) {
            // 清 dirty / 记节流时点 / 清退出未同步提示只认「真推送过」的动作——
            // 测试连接与纯拉取不推本地改动，点了它们不得抹掉未同步语义。
            const bool pushedToRemote =
                githubSyncLastAction_ == SyncAction::Push ||
                githubSyncLastAction_ == SyncAction::PullThenPush ||
                githubSyncLastAction_ == SyncAction::FirstSync ||
                githubSyncLastAction_ == SyncAction::CreateRepo ||
                githubSyncLastAction_ == SyncAction::ValidateFirstSync;
            if (pushedToRemote) {
                // commit 成功 → 清 dirty + 记时刻（节流窗口起点）。
                githubSyncDirty_ = false;
                githubSyncLastCommitSec_ = nowSec();
                // 同步成功即清「退出时未同步」提示（黄字随下一帧消失）。
                if (githubSyncUnsyncedNotice_) {
                    githubSyncUnsyncedNotice_ = false;
                    if (githubSyncStore_) {
                        if (auto r = githubSyncStore_->clearUnsyncedNotice();
                            r.isFail()) {
                            LOG_WARN("Settings: 未同步提示清除失败: " +
                                     r.errorMessage());
                        }
                    }
                }
            }
            githubSyncError_.clear();
            // 首次方向跑成功 → 落「首次已完成」（repoUrl/branch 变更时清除）。
            if ((githubSyncLastAction_ == SyncAction::FirstSync ||
                 githubSyncLastAction_ == SyncAction::CreateRepo ||
                 githubSyncLastAction_ == SyncAction::ValidateFirstSync) &&
                githubSyncStore_) {
                if (auto r = githubSyncStore_->setFirstSyncDone(); r.isFail()) {
                    LOG_WARN("Settings: 首次同步标记落库失败: " +
                             r.errorMessage());
                }
            }
            LOG_INFO("Settings: GitHub Sync 完成: " + githubSyncResultSummary_);
            return;
        }
        githubSyncError_ = githubSyncResultSummary_;
        // 失败也记节流时点（与成功路径同一变量）：dirty 不清（改动仍待推），但不
        // 记的话线程完成唤醒下一帧 maybeAutoGithubSync 立即重启 → 每轮全库 dump +
        // 多次 API 的自持重试风暴。手动重试不受影响（throttle 只拦自动路径）。
        githubSyncLastCommitSec_ = nowSec();
        githubSyncErrorDialog_.selectedLogIndex = 0;
        githubSyncErrorDialog_.conflictConfirmArmed = false;
        // 变体判定抽在 git_error_dialog 的纯函数里（可离线单测）：409 走冲突变体、
        // 401 走定向引导、其余通用。判据 = 请求日志状态码（SyncRunResult 不带错误码）。
        githubSyncErrorDialog_.variant =
            variantForSyncFailure(githubSyncLogs_, conflict, repoMissing);
        // H1: 手动失败不再自动弹弹窗——错误留在卡片内，用户点「查看详情」才弹。
        // 自动同步失败只留卡片红字 + 详情入口（无变更：本来就不弹）。
        // 启用流程的校验失败同自动路径（无变更：本来就不弹）。
        LOG_ERROR("Settings: GitHub Sync 失败: " + githubSyncResultSummary_);
    }

    // 错误详情弹窗（compose 每帧绘制；open=false 时整树仍建、面板透明）。
    void drawGithubSyncErrorDialog(eui::Ui& ui, const eui::Screen& screen,
                                   const core::theme::Tokens& t) {
        GitErrorDialogIn in;
        in.summary = githubSyncError_;
        in.logs = [this] { return githubSyncLogs_; };
        in.overwriteFiles = githubSyncOverwriteFiles_;

        GitErrorDialogActions a;
        a.retry = [this] { retryGithubSync(); };
        a.pullThenPush = [this] { githubSyncPullThenPush(); };
        a.createRepo = [this] {
            // 107：确认建库（private、令牌账号名下）→ 引擎 CreateRepo 建完直接接
            // 首次同步。取消 = 关闭弹窗，干净中止（不动任何配置）。
            closeGithubSyncErrorDialog();
            startGithubSyncAction(SyncAction::CreateRepo, /*manual=*/true);
        };
        a.updateToken = [this] {
            // 401 定向引导：关弹窗把用户送回卡片（Token 输入框就在卡片顶部），
            // 并给一句可执行的下一步。不动 githubSyncError_ —— 401 红字要留着，
            // 用户更新 Token 后点同步会自然覆盖它。
            closeGithubSyncErrorDialog();
            showToast("请在上方 Token 输入框更新后重新同步");
        };
        a.close = [this] { closeGithubSyncErrorDialog(); };
        a.copyDetail = [this](const std::string& text) {
            copyGithubSyncDetail(text);
        };
        a.selectLog = [this](int idx) {
            githubSyncErrorDialog_.selectedLogIndex = idx;
        };
        a.logScrolled = [this](float v) {
            githubSyncErrorDialog_.logScrollOffset = v;
        };
        drawGitErrorDialog(ui, screen, t, githubSyncErrorDialog_, in, a);

        // 155 批：同步「查看详细说明」弹窗（githubSyncDetailExpanded_ 语义改 =
        // 「弹窗开」，复用同一 bool 免新状态位）。need156：壳改标准弹窗壳——
        // 原自绘「关闭」文字钮退役，改由壳 .cancel 承担（唯一动作，confirm 留空）。
        if (githubSyncDetailExpanded_) {
            ui_kit::DialogShellSpec shell;
            shell.id = "settings.github.disclosure";
            shell.width = ui_kit::DialogWidth::Standard;
            shell.height = 240.0f;
            shell.open = true;
            shell.title = "同步说明";
            shell.cancel = {"关闭", [this] { githubSyncDetailExpanded_ = false; }};
            shell.onOpenChange =
                [this](bool v) { githubSyncDetailExpanded_ = v; };
            ui_kit::drawDialogShell(
                ui, screen, shell, t, core::theme::componentTokensWeChat(t),
                [&](const ui_kit::DialogContentArea& area) {
                    ui_kit::drawDialogText(
                        ui, "settings.github.disclosure.body",
                        area.w + ui_kit::kDialogBodyInsetX,
                        githubSyncDisclosureText(), t.sizes.fontSizeSmall,
                        t.colors.textSecondary,
                        {.x = area.x, .y = area.y, .height = roundFs(72.0f),
                         .lineHeight = roundFs(20.0f), .wrap = true});
                });
        }
    }

    void compose(eui::Ui& ui, const eui::Screen& screen) override {
        const auto& t = core::theme::current();
        // GitHub Sync 后台任务的每帧收割（进度 + 完成落结果）；与 tab 无关，恒跑。
        harvestGithubSync();
        // 自动同步判定（dirty + 节流窗口）；手动按钮不走这里。
        maybeAutoGithubSync();
        // 本地 git 探测收割/重探：非阻塞，结果驱动卡片灰字。
        maybeRefreshLocalGitProbe();
        // need#597 #640①：MCP 页「启动服务」入口的落地页——消费 Router payload
        //（"action:mcp_start"）启动服务；失败 toast 回执（跨页可见）。桥未装配
        //（设置页自身不存在时）只留痕，不制造假成功。
        if (auto* router = ::core::appRouter(); router != nullptr) {
            if (router->consumePendingPayload(::core::PageId::Settings) ==
                "action:mcp_start") {
                const auto r = app::mcp::start(cfg_.mcpPort);
                if (r.isFail()) {
                    showToast("MCP 服务未启动", r.errorMessage(), true);
                    LOG_ERROR("MCP 页请求启动失败: " + r.errorMessage());
                } else {
                    showToast("MCP 服务已启动",
                              "127.0.0.1:" + std::to_string(cfg_.mcpPort));
                }
            }
        }
        // need534：页级内边距改走平台密度档（mac 32 不变 / Windows 24 紧凑）。
        const float pad = ui_kit::density::pageInsetV();
        const float contentW = screen.width - pad * 2.0f;   // 宽 = 窗口宽 − 双侧内边距

        // 页面底色 = 主窗口 clearColor，不自铺不透明底。

        // UAT5 全局顶部收紧：共享 kHeaderH 已 64→40（本页先行档并入共享源，
        // kSettingsHeaderH 删除）。cardsTopY 公式不变（100% 档 40+40+16+40+16=152）。
        const float headerH = ui_kit::density::headerH();
        const float tabH = kSettingsTabHeight;
        // 日志 tail 读盘在后台线程，渲染恒读快照 → 切 tab / 首帧不闪空。
        if (settingsTab_ == kTabLog) {
            refreshLogTailCache();
        }
        auto* svc = claudeProxy();
        if (!externalStateLoaded_) {
            refreshExternalState();
        }
        size_t warnLines = 0;
        if (svc) {
            // 警告行不以「已接管」为门：takeOver 写 sidecar 前失败时 sidecar 不存在，但失败原因恰是最该看见的一条。
            warnLines = std::min<size_t>(
                svc->lastSyncWarnings().size(), 2);
        }
        const float proxyH = proxyCardHeightFor(warnLines);
        // F-10 起家的回显（PRD §八）：设置页可见期间以平台回读校正状态字（先显
        // 本地值同帧用回读值画，无加载态）。POC 结论（实现期核实）：EUI-NEO 有
        // core::window::windowIsFocused（window_backend.h:53），但 DevDesk 侧
        // 模块拿不到 runtime 句柄（src 全仓零消费先例）→ 降级 = compose 节流
        // 重查：设置页 compose 只在本页可见时发生，注册表查询毫秒级，1s 节流
        // 下用户在页期间的归属漂移 ≤1s 被校正，可观察行为与焦点方案一致。
        updateNotepadAssocStateIfStale();
        const auto notepadAssocKind =
            notepadAssocStatusKind(cfg_.notepadAssocEnabled,
                                   cfg_.notepadAssocEverEnabled,
                                   notepadAssocState_);
        const bool notepadAssocGuide =
            notepadAssocKind == NotepadAssocStatusKind::NotEffective;
        // review 260 P2-1：None 态（关+从未开过）无状态带 → 卡高不预留该带
        const bool notepadAssocHasStatus =
            notepadAssocStatusLabel(notepadAssocKind)[0] != '\0';
        const bool notepadAssocOneClick =
            platform::open_settings::oneClickAvailable();
        // review 260 P2-2：内容宽 <640（≈ 820 窗）→ 半宽配对卡改单列堆叠，说明 2 行，
        // 卡高同步派生（断点按内容宽判——1000 档内容宽 728 两卡并排是设计基线，
        // 不能拿窗宽对 960 直接比）
        const bool narrowCards = settingsCardsNarrow(contentW);
        // review P2-1（承接 md 卡）：mac 文字引导档卡高随实测行数派生（600 最小
        // 窗/130% 字号指引超两行）。卡宽 = 配对列宽（ui_kit::columnX 半宽口径，
        // 与 drawCardRegion 同源；窄窗堆叠档卡宽 = 内容宽），行数实测与卡绘制共用
        // notepad_assoc_card.h 函数；文案 = notepadAssocMacGuideText 组装（logic.h
        // 单一来源）。
        int notepadAssocTextLines = 2;
        if (notepadAssocGuide && !notepadAssocOneClick) {
            float mdCardW = contentW;
            if (!narrowCards) {
                ui_kit::columnX(contentW, t.sizes.spacing, &mdCardW, nullptr);
            }
            notepadAssocTextLines = notepadAssocMacGuideLineCount(
                mdCardW, notepadAssocMacGuideText(notepadGuideText_));
        }
        const float notepadAssocH = roundFs(
            notepadAssocCardHeight(notepadAssocGuide, notepadAssocOneClick,
                                   notepadAssocTextLines, notepadAssocHasStatus,
                                   narrowCards));
        // 模块插拔门控：读 cfg_（启动注册状态的来源），拨开关即时预览下次启动的布局。
        // UAT5 删目录卡后 markdown 开关不再影响设置页卡集，contentKey 签 claude + mcp。
        const bool claudeOn =
            moduleEnabled(cfg_, kModuleIdClaudeProxy);
        const bool mcpOn = moduleEnabled(cfg_, kModuleIdMcp);
        // MCP 桥状态快照（加锁快照 O(1)，spec 允许每帧）：状态行/命令行只读快照。
        const app::mcp::LiveStatus mcpLive = app::mcp::status();
        mcpRunning_ = mcpLive.running;
        mcpLivePort_ = mcpLive.port;
        mcpLastError_ = mcpLive.lastError;
        // 网页访问快照（need#490 W6）：服务未装配 → 空快照（卡内故障占位）；
        // start/stop 失败原因覆盖快照 error 槽。
        auto* webSvc = webService();
        webSnapshot_ =
            webSvc ? webSvc->snapshot() : ::core::WebAccessSnapshot{};
        if (!webError_.empty()) webSnapshot_.error = webError_;
        webAccessHeight_ = webAccessCardHeight(webSnapshot_, contentW);
        const auto compTheme = core::theme::componentTokensWeChat(t);

        ui.column("settings.root")
            .size(screen.width, screen.height)
            .padding(pad, 0.0f, pad, pad)  // 上=0 标题顶格（2026-10-25 拍板）——EUI padding 序=(left,top,right,bottom)
            .gap(t.sizes.spacingLarge)
            .content([&] {
                drawHeader(ui, contentW, headerH, t);

                // 池167 补偿（设计 §2 F2）：tab 行 36→40 吃掉内容区 4px，设计 =
                // 第二个 spacingLarge 16→12 找平。根列 gap 是均匀值、做不到逐对生效
                // （header↔tab 与 tab↔卡区吃同一个 gap，只改一个会溢出 4px），tab 行
                // +卡区收进内层列：根列 header↔tabsblock、tabsblock↔提示行仍 16，
                // 内层 tab↔卡区 12。滚动根真实页 y 与改造前逐值一致（108）。
                constexpr float kTabContentGap = 12.0f;
                // cardsTopY = 可视高预算（含 pad：列 bottom padding 占高，内容正好
                // 填满内高）；scrollRootPageY = 滚动根真实页 y（列流式布局、顶 padding
                // =0：页头 40 + gap + tab + tabContentGap）。bug176：openUp 几何
                // pageY 必须用后者——前者含 pad 会把 fieldBottom 判低 32px，openUp
                // 提前翻转。滚动根本身是列流式子件（与 memory 页绝对画布不同构），
                // 无需 .position。
                const float cardsTopY = pad + headerH + t.sizes.spacingLarge +
                    tabH + kTabContentGap;
                const float scrollRootPageY = headerH + t.sizes.spacingLarge +
                    tabH + kTabContentGap;
                // 底部提示行（§6 item 11）：12px 三级灰居中「所有设置即时生效…」
                const float bottomHintH = roundFs(20.0f);
                // cardsH S4.2 弹性：底 padding 已为 0（列 .padding 底=0），cardsH 底缘贴 bottomHint 上方 gap 处
                const float cardsH =
                    screen.height - cardsTopY - bottomHintH -
                    t.sizes.spacingLarge;
                ui.column("settings.tabsblock")
                    .size(contentW, tabH + kTabContentGap + cardsH)
                    .gap(kTabContentGap)
                    .content([&] {
                        // tab 栏：need501 B 页面级大 Tab（2026-11-24 翻案）——内容宽（文字实宽+水平内边距 16×2）、
                        // 枚间 4px、左对齐；等宽铺满会使单枚内边距远超 16 口径。文字实宽
                        // 与 wtab 渲染同参（kWtabFontSize/默认字重 400）。4 Tab 顺序 +
                        // 标签不动（kSettingTabLabels）；hit area id =
                        // settings.tabs.N.hit（测试按此点击）。
                        ui.stack("settings.tabs.wrap")
                            .size(contentW, tabH)
                            .content([&] {
                                constexpr float kTabPadH = 16.0f;  // S2.2 水平内边距
                                constexpr float kTabGap = 4.0f;    // S2.2 Tab 间距
                                float tabX = 0.0f;
                                // 选中页被开关隐藏（配置在页外被改）时回落到通用页，
                                // 避免无高亮 tab 却渲染其卡区。
                                settingsTab_ = resolveSettingTab(settingsTab_, cfg_);
                                for (int i = 0; i < kSettingTabCount; ++i) {
                                    if (!settingTabVisible(i, cfg_)) continue;
                                    // B6：量宽必须用**渲染同字号**（wtab 内部走 scaled），
                                    // 否则放大档标签比盒宽 → 溢到邻枚上（转写文字量宽与排版差同因）
                                    const float tabW =
                                        core::TextPrimitive::measureTextWidth(
                                            kSettingTabLabels[i], {},
                                            core::theme::scaled(
                                                ui_kit::kWtabFontSize),
                                            400) +
                                        2.0f * kTabPadH;
                                    ui_kit::wtab(
                                        ui,
                                        std::string("settings.tabs.") +
                                            std::to_string(i),
                                        kSettingTabLabels[i], settingsTab_ == i,
                                        tabX, 0.0f, tabW, tabH, t,
                                        [this, i]() {
                                            settingsTab_ = i;
                                            if (i == kTabLog) logTailDirty_ = true;
                                            if (i == kTabModules)
                                                refreshExternalState();
                                        });
                                    tabX += tabW + kTabGap;
                                }
                            })
                            .build();

                        // 当前 tab 的卡区仍套 scrollView（4+ 卡总高可超小窗口可视高）。
                        // 半宽配对列宽桶（.c348 / .c648 …）：换窗宽后列宽变 → 配对行高随
                        // 对内卡高变，内容高缓存必须失效重测（UAT3 多列分栏）。
                        const float cardGap = narrowCards ? t.sizes.spacingLarge
                                                          : t.sizes.spacing;
                        float pairColW = contentW;
                        ui_kit::columnX(contentW, cardGap, &pairColW, nullptr);
                        components::scrollView(ui, "settings.cards.scroll")
                            .size(contentW, cardsH)
                            // 卡间距全 tab 统一 8px（与 drawCardRegion 同源，保模块 tab 零滚动）；
                            // 仅窄窗单列堆叠档走 16px。
                            .gap(cardGap)
                            .step(60.0f)
                            .theme(compTheme)
                            // contentKey 带 tab 索引 + 代理卡高 + 卡片显隐签名 + 列宽桶：
                            // 切 tab / 卡片增减 / 换窗宽（列宽桶变）时缓存失效重测。
                            .contentKey("settings.cards.t" +
                                        std::to_string(settingsTab_) + "." +
                                        std::to_string(static_cast<int>(proxyH)) +
                                        (claudeOn ? "C" : "c") +
                                        // MCP 门控态必须进签名：模块 Tab 打开 mcp → 回通用
                                        // Tab 时命中旧内容高缓存会裁掉 514 高的开启态内容
                                        (mcpOn ? "M" : "m") +
                                        // F-18 引导行有无及提醒卡显隐必须进签名：状态字切换或
                                        // schedule 开关致提醒卡显隐/记事本落单时行高变化，防旧缓存失真
                                        (notepadAssocGuide ? "D" : "d") +
                                        (reminderCardVisible(cfg_) ? "R" : "r") +
                                        ".c" +
                                        std::to_string(static_cast<int>(
                                            pairColW + 0.5f)) +
                                        // 卡间距档签名：卡间 gap 变 → 内容总高变，
                                        // 旧缓存高失真（need224 批3 gapY 16→8）
                                        ".g8" +
                                        // 网页访问卡高（四态/确认行）进签名：状态切换
                                        // 卡高变 → 旧内容高缓存会裁掉增长部分
                                        ".w" +
                                        std::to_string(static_cast<int>(
                                            webAccessHeight_ + 0.5f)))
                            .offset(cardsScrollOffset_)
                            .onChange([this](float v) {
                                cardsScrollOffset_ = v;
                            })
                            .content([&](eui::Ui& inner, float contentWidth,
                                         float viewportHeight) {
                                (void)viewportHeight;
                                drawCardRegion(inner, contentWidth,
                                               scrollRootPageY, cardsH,
                                               screen.height, t, proxyH,
                                               notepadAssocH, svc, narrowCards);
                            })
                            .build();
                    })
                    .build();

                // 底部生效提示（§6 item 11）：12px wechat.textTertiary 居中
                ui.text("settings.bottom.hint")
                    .size(contentW, bottomHintH)
                    .text("所有设置即时生效，自动保存到本地数据库")
                    .fontSize(fs(12.0f))
                    .lineHeight(bottomHintH)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .color(t.colors.textTertiary)
                    .build();
            })
            .build();

        drawToast(ui, screen, t);
        drawGithubSyncErrorDialog(ui, screen, t);
        LOG_DEBUG("Settings 模块 compose 完成");
    }

private:
    // 跨模块服务取用：经 core 只读服务定位器；未注册 → nullptr，调用点按「服务不可用」降级。
    static ::core::IClaudeProxyService* claudeProxy() {
        auto r =
            ::core::ServiceLocator::requireService<::core::IClaudeProxyService>();
        return r.isOk() ? r.value() : nullptr;
    }

    // ── 网页访问卡（need#490 W6）：服务经 ServiceLocator；未装配 = nullptr，
    // 卡内按「服务未装配」故障占位降级（不隐藏卡、不崩）。
    static ::core::IWebTerminalService* webService() {
        auto r =
            ::core::ServiceLocator::requireService<::core::IWebTerminalService>();
        return r.isOk() ? r.value() : nullptr;
    }

    void setWebPortDraft(const std::string& v) {
        webPortDraft_ = v;
        webPortFeedback_.clear();
        webPortFeedbackError_ = false;
    }

    void applyWebPort() {
        int port = 0;
        bool digits = !webPortDraft_.empty();
        for (const char c : webPortDraft_) {
            if (c < '0' || c > '9') {
                digits = false;
                break;
            }
            port = port * 10 + (c - '0');
            if (port > 65535) break;
        }
        if (!digits || port < 1024 || port > 65535) {
            webPortFeedback_ = "端口范围 1024–65535";
            webPortFeedbackError_ = true;
            return;
        }
        auto* svc = webService();
        if (svc == nullptr) {
            webPortFeedback_ = "网页服务未装配，端口未保存";
            webPortFeedbackError_ = true;
            return;
        }
        ::core::TerminalSettingsPatch patch;
        patch.webPort = port;
        auto r = svc->writeSettings(patch);
        if (r.isFail()) {
            webPortFeedback_ = r.errorMessage();
            webPortFeedbackError_ = true;
            return;
        }
        webPortDraft_ = std::to_string(port);  // 规范化显示
        webPortFeedback_.clear();
        webPortFeedbackError_ = false;
    }

    void applyWebAccessEnabled(bool on) {
        auto* svc = webService();
        webError_.clear();
        if (svc == nullptr) {
            webError_ = "网页服务未装配，无法开启";
            return;
        }
        auto r = on ? svc->start() : svc->stop();
        if (r.isFail()) {
            // 开关真值来自快照（下一帧 running 仍 false → 自动回弹）+ 红字原因
            webError_ = r.errorMessage();
            LOG_WARN("Settings: 网页访问" +
                     std::string(on ? "开启" : "关闭") + "失败: " +
                     r.errorMessage());
        }
    }

    // 7 个下拉共用一个「谁打开着」索引（取值语义见 settings_ui_logic.h）。
    void setDropdownOpen(Dropdown d, bool v) {
        openDropdown_ = applyDropdownOpen(openDropdown_, d, v);
    }

    // 卡片回调装配（compose 每帧）：lambda 只捕获 this；卡片按值拷进元素回调 → 不悬垂。
    SettingsCardActions cardActions() {
        SettingsCardActions a;
        a.applyThemeMode = [this](int idx) { applyThemeMode(idx); };
        a.applyFontScalePercent = [this](int percent) { applyFontScalePercent(percent); };
        a.applyWindowEffect = [this](int idx) { applyWindowEffectPreset(idx); };
        a.applyWindowOpacityPercent = [this](int percent) {
            applyWindowOpacityPercent(percent);
        };
        a.applyModuleEnabled = [this](const std::string& moduleId, bool on) {
            applyModuleEnabled(moduleId, on);
        };
        a.setDropdownOpen = [this](Dropdown d, bool v) { setDropdownOpen(d, v); };
        a.applyProxyAutoStart = [this](bool on) { applyAutoStart(on); };
        a.applyFullscreenPopup = [this](bool on) { applyFullscreenPopup(on); };
        a.applyHourlyBackup = [this](bool on) { applyHourlyBackup(on); };
        a.applyProxyPort = [this] { applyProxyPort(); };
        a.setProxyPortDraft = [this](const std::string& v) {
            setProxyPortDraft(v);
        };
        // Esc=丢弃端口草稿（不触发 applyProxyPort；不清红字状态）。
        a.discardProxyPortDraft = [this] { proxyPortDraft_.clear(); };
        a.setMcpPortDraft = [this](const std::string& v) { setMcpPortDraft(v); };
        a.applyMcpPort = [this] { applyMcpPort(); };
        a.discardMcpPortDraft = [this] {
            mcpPortDraft_.clear();
            mcpPortFeedback_.clear();
            mcpPortFeedbackError_ = false;
        };
        a.applyRetentionPreset = [this](int idx) { applyRetentionPreset(idx); };
        a.applyLogLevelPreset = [this](int idx) { applyLogLevelPreset(idx); };
        a.applyEditorFontPreset = [this](int idx) { applyEditorFontPreset(idx); };
        a.applyAutostartEnabled = [this](bool on) { applyAutostartEnabled(on); };
        a.applyFluidBackgroundEnabled = [this](bool on) { applyFluidBackgroundEnabled(on); };
        a.applyFluidBackgroundIntensityPercent = [this](int pct) {
            applyFluidBackgroundIntensityPercent(pct);
        };
        a.applyHomeAnimEnabled = [this](bool on) { applyHomeAnimEnabled(on); };
        a.applyPreventSleepEnabled = [this](bool on) { applyPreventSleepEnabled(on); };
        a.applyShowDesktopTakeover = [this](bool on) { applyShowDesktopTakeover(on); };
        a.applyShowDesktopTargetMode = [this](int mode) {
            applyShowDesktopTargetMode(mode);
        };
        a.setTaskbarModeDraft = [this](int idx) { setTaskbarModeDraft(idx); };
        a.setTaskbarGlomDraft = [this](int idx) { setTaskbarGlomDraft(idx); };
        a.applyTaskbarMode = [this] { applyTaskbarMode(); };
        a.confirmTaskbarRestart = [this] { confirmTaskbarRestart(); };
        a.cancelTaskbarRestart = [this] { cancelTaskbarRestart(); };
        a.applyNotepadAssocEnabled = [this](bool on) { applyNotepadAssocEnabled(on); };
        a.requestLogTailReload = [this] { logTailDirty_ = true; };
        a.clearLogFile = [this] {
            ::core::log::clearFileOutput();
            logViewScrollOffset_ = 0.0f;
            logTailDirty_ = true;
            setStatus("运行日志已清理");
        };
        a.logViewScrolled = [this](float v) { logViewScrollOffset_ = v; };

        // GitHub Sync 回调
        a.applyGithubSyncEnabled = [this](bool on) { applyGithubSyncEnabled(on); };
        a.applyGithubSyncRepoUrl = [this](const std::string& url) {
            githubSyncCfg_.repoUrl = url;
            saveGithubSyncCfg("repoUrl");   // 池 358：改后即落盘（重启不丢）
            clearGithubSyncFirstSyncFlag("repoUrl");
            githubSyncLocalGitProbeDirty_ = true;   // 配置变更 → 探测失效
            maybeWarnNoLocalGit();
        };
        a.applyGithubSyncBranch = [this](const std::string& branch) {
            githubSyncCfg_.branch = branch;
            saveGithubSyncCfg("branch");
            clearGithubSyncFirstSyncFlag("branch");
            githubSyncLocalGitProbeDirty_ = true;
            maybeWarnNoLocalGit();
        };
        a.setGithubSyncTokenDraft = [this](const std::string& token) {
            githubSyncTokenDraft_ = token;
            githubSyncLocalGitProbeDirty_ = true;
            maybeWarnNoLocalGit();
        };
        a.applyGithubSyncAutoPush = [this](bool on) {
            githubSyncCfg_.autoPush = on;
            saveGithubSyncCfg("autoPush");
        };
        a.githubSyncPush = [this] { githubSyncPush(); };
        a.githubSyncPull = [this] { githubSyncPull(); };
        a.githubSyncTestConnection = [this] { applyGithubSyncTestConnection(); };
        a.githubSyncShowErrorDetail = [this] { showGithubSyncErrorDetail(); };
        a.toggleGithubSyncTokenVisibility = [this] { githubSyncTokenVisible_ = !githubSyncTokenVisible_; };
        a.toggleGithubSyncDetail = [this] { githubSyncDetailExpanded_ = !githubSyncDetailExpanded_; };

        // 网页访问（need#490 W6）
        a.applyWebAccessEnabled = [this](bool on) { applyWebAccessEnabled(on); };
        a.setWebPortDraft = [this](const std::string& v) { setWebPortDraft(v); };
        a.applyWebPort = [this] { applyWebPort(); };
        a.discardWebPortDraft = [this] {
            webPortDraft_.clear();
            webPortFeedback_.clear();
            webPortFeedbackError_ = false;
        };
        a.openWebAddress = [](const std::string& url) {
            const auto r = ::platform::file_open::openPathOrUrl(url);
            if (r.isFail()) LOG_WARN("设置页: 打开网页终端地址失败 " + url);
        };
        // need556 快捷键卡回调（录制六态 + 双域冲突 + 恢复默认 + F8 联动）
        a.hotkeyToggleRecord = [this](int rowIndex) {
            if (hotkeyRecordingRow_ == rowIndex) {
                // 二次点击 = 取消（Esc 同路径）
                hotkeyCancelRecordImpl(rowIndex);
                return;
            }
            if (rowIndex < 0 ||
                rowIndex >= static_cast<int>(hotkeyRows_.size())) {
                return;
            }
            auto& row = hotkeyRows_[static_cast<std::size_t>(rowIndex)];
            if (!row.moduleEnabled) {
                setStatus("模块已禁用，先开启再录制");
                return;
            }
            // 已有录制行先收走
            if (hotkeyRecordingRow_ >= 0) {
                hotkeyRows_[static_cast<std::size_t>(hotkeyRecordingRow_)]
                    .capturing = false;
            }
            hotkeyRecordingRow_ = rowIndex;
            row.capturing = true;
            row.capture = HotkeyCapture{};
            row.hint.clear();
            row.pendingCombo.clear();
        };
        a.hotkeyRecordKey = [this](int rowIndex,
                                   const eui::KeyEvent& key) {
            hotkeyRecordKeyImpl(rowIndex, key);
        };
        a.hotkeyCancelRecord = [this](int rowIndex) {
            hotkeyCancelRecordImpl(rowIndex);
        };
        a.hotkeyClearCombo = [this](int rowIndex) {
            if (rowIndex < 0 ||
                rowIndex >= static_cast<int>(hotkeyRows_.size())) {
                return;
            }
            auto& row = hotkeyRows_[static_cast<std::size_t>(rowIndex)];
            row.combo.clear();
            row.pendingCombo.clear();
            row.hint.clear();
            syncGlobalHotkeyRow(rowIndex);
        };
        a.restoreHotkeyDefaults = [this] { restoreHotkeyDefaultsImpl(); };
        a.hotkeyDisabledRowTapped = [this](int rowIndex) {
            (void)rowIndex;
            setStatus("模块已禁用，需先开启才可录制快捷键");
        };
        a.hotkeyForceUse = [this](int rowIndex) {
            hotkeyForceUseImpl(rowIndex);
        };

        return a;
    }

    // 取消录制（Esc / 换个组合 / 二次点击）：回旧值、清提示
    void hotkeyCancelRecordImpl(int rowIndex) {
        if (hotkeyRecordingRow_ != rowIndex) return;
        if (rowIndex < 0 ||
            rowIndex >= static_cast<int>(hotkeyRows_.size())) {
            hotkeyRecordingRow_ = -1;
            return;
        }
        auto& row = hotkeyRows_[static_cast<std::size_t>(rowIndex)];
        row.capturing = false;
        row.capture = HotkeyCapture{};
        row.pendingCombo.clear();
        row.hint.clear();
        hotkeyRecordingRow_ = -1;
    }

    // 注册表卡高解析：Fixed = 表内常量；ProxyWarnings = 警告行数推导；FillRemainder = 剩余视口高。
    // 非 static：McpCard 档要读成员（mcpCardHeightFor）
    float cardHeight(const CardSpec& spec, float proxyH,
                     float notepadAssocH, float remain,
                     bool narrowCards = false) {
        // bug#524：提醒卡与记事本关联卡非窄窗成对时同取配对行高，两卡等高顶对齐；
        // 提醒卡不建（落单）或窄窗单列堆叠时各自回自身高，不留空洞。
        const bool pairReminderNotepad =
            !narrowCards && reminderCardVisible(cfg_);
        switch (spec.heightKind) {
        case CardHeightKind::Fixed:
            if (pairReminderNotepad && spec.draw == &drawReminderCard) {
                return reminderNotepadPairHeight(notepadAssocH);
            }
            // spec.height 是 100% 档基准，运行期随生效字号放大：卡高不同步放大就会把尾行挤出卡外。
            return roundFs(spec.height);
        case CardHeightKind::ProxyWarnings:
            return proxyH;
        case CardHeightKind::McpCard:
            return mcpCardHeightFor();
        case CardHeightKind::NotepadAssoc:
            // F-10：compose 按状态字四态 + 平台档算好（roundFs 已含）
            return pairReminderNotepad
                       ? reminderNotepadPairHeight(notepadAssocH)
                       : notepadAssocH;
        case CardHeightKind::WebAccess:
            // need#490 W6：compose 按快照四态 + 删除确认行算好（roundFs 已含）
            return webAccessHeight_;
        case CardHeightKind::HotkeyCard:
            // need556：compose 按动作行快照（提示槽展开）算好，成员读回
            return hotkeyCardHeight_;
        case CardHeightKind::FillRemainder:
            // UAT6 零滚动收口：日志 tab 的查看卡吃掉固定卡之后的剩余高。1000×640
            // 最小窗 100% 档 cardsH 424；前置 = 日志卡 144 + 数据备份卡 108
            //（need455）+ 两道 8px 卡距 = 268 → remain 156，恰好填满。下限取 156：
            // 只在比真实最小窗更矮的退化视口兜底，真实最小窗内容高 = 可用高 →
            // 零页级滚动。下限高于 156 会把查看卡强行抬高、内容 > 可用高溢滚动条
            //（旧下限 160 在备份卡落位后正是此症：424−268=156 < 160 → 溢出 4px）。
            return std::max(156.0f, remain);
        case CardHeightKind::GithubSync:
            // 恒满高（UAT4）：未启用态也全字段渲染（去门控），启用/未启用只差
            // 表单区是否可交互，不参与卡高决策。UAT5 方案 A 三段式后的最坏行序
            // 复算见 kGithubSyncCardHeight 注释（settings_ui_logic.h）。
            return roundFs(kGithubSyncCardHeight);
        case CardHeightKind::ModulesGrid:
            // 壁纸格按平台能力增减（与 drawModulesCard 同判据，单一来源）
            return modulesCardHeightFor(
                kModuleToggleCellCount(::platform::wallpaper::supported()));
        }
        return spec.height;  // 兜底：枚举穷举，仅为满足「所有路径有返回」
    }

    // 遍历注册表画本 tab 的卡。UAT3 多列分栏：单游标改双游标——半宽卡两两成行
    //（行高 = max(对内卡高)，左卡 x=0、右卡 x=colW+gap，包一层全宽 row 作内容列子元素）；
    // 全宽卡独占一行并清掉挂起的半宽游标（落单半宽卡直接作内容列子元素，宽=colW）。
    // 分组标题/组间分隔线机制随 UAT5 删目录卡一并拆除（代理卡迁通用 tab 后
    // 各卡自带标题、无全宽卡再需要组题锚）。UAT4：模块插拔卡按用户拍板改全宽
    //（原 cols1 批落单半宽），卡内 2×2 开关格随全宽拉开；落单半宽兜底逻辑保留不动。
    // 纵向游标只累计参与绘制的卡，带下拉的卡需页面绝对 Y（openUp）。
    void drawCardRegion(eui::Ui& ui, float contentWidth, float cardsTopY,
                        float cardsH, float screenH,
                        const core::theme::Tokens& t, float proxyH,
                        float notepadAssocH, ::core::IClaudeProxyService* svc,
                        bool narrowCards) {
        // logTail_ 保持原始不预过滤——过滤在装配期做，切档零额外磁盘 IO、下一帧立即生效；
        // 若在 readLogTailLines/applyLogTail 里过滤，切到低级别要重读磁盘才能看到更多行。
        auto filteredLogTail = filterLogTailByLevel(logTail_, parseLogLevel(cfg_.logLevel));
        SettingsCardsIn in{cfg_, proxyPortDraft_, filteredLogTail};
        in.logTailVersion = logTailVersion_;
        in.logViewScrollOffset = logViewScrollOffset_;
        in.takeoverManaged = takeoverManaged_;
        in.openDropdown = openDropdown_;
        in.proxy = svc;
        // 代理端口行反馈位（need155，机制=MCP 端口行同款）
        in.proxyPortFeedback = proxyPortFeedback_;
        in.proxyPortFeedbackError = proxyPortFeedbackError_;
        // 开机自启动（UAT6）：注册真值快照（POSIX 兜底 false → 行整行不建）
        in.autostartSupported = autostartSupported_;
        // 防止系统休眠行：仅 Windows 真实生效 → 不支持平台整行不建（池 #652②）
        in.preventSleepSupported = platform::prevent_sleep::supported();
        in.autostartRegistered = autostartRegistered_;
        // GitHub Sync 快照
        in.githubSyncEnabled = githubSyncCfg_.enabled;
        in.githubSyncRepoUrl = githubSyncCfg_.repoUrl;
        in.githubSyncBranch = githubSyncCfg_.branch;
        in.githubSyncTokenDraft = githubSyncTokenDraft_;
        in.githubSyncAutoPush = githubSyncCfg_.autoPush;
        in.githubSyncStatus = githubSyncStatus_;
        in.githubSyncStatusError = githubSyncStatusError_;
        in.githubSyncRunning = githubSyncRunning_;
        in.githubSyncProgress = githubSyncProgress_;
        in.githubSyncError = githubSyncError_;
        in.githubSyncRepoPublic = githubSyncRepoPublic_;
        in.githubSyncBranchHint = githubSyncBranchHint_;
        in.githubSyncLocalGitUnavailable =
            githubSyncLocalGitProbe_.load(std::memory_order_acquire) == 0;
        in.githubSyncUnsyncedNotice = githubSyncUnsyncedNotice_;
        in.githubSyncDeleteSkipHint = githubSyncDeleteSkipHint_;
        in.githubSyncTokenVisible = githubSyncTokenVisible_;
        in.githubSyncDetailExpanded = githubSyncDetailExpanded_;
        // MCP 卡快照（草稿 + 反馈 + 桥状态——compose 每帧刷新的成员拷贝）
        in.mcpPortDraft = mcpPortDraft_;
        in.mcpPortFeedback = mcpPortFeedback_;
        in.mcpPortFeedbackError = mcpPortFeedbackError_;
        in.mcpRunning = mcpRunning_;
        in.mcpLivePort = mcpLivePort_;
        in.mcpLastError = mcpLastError_;
        // .md 文件关联（F-10）：回读归属快照（compose 节流查询写入）
        in.notepadAssocState = notepadAssocState_;
        in.notepadExtStates = notepadExtStates_;
        in.notepadGuideText = notepadGuideText_;
        // 网页访问卡（need#490 W6 + need#583）：服务指针 + 本帧快照（含面板状态
        // 机三槽）+ 端口/六位码草稿。D1 弹窗与轻提示为模块级 overlay。
        in.webService = webService();
        in.webAccess = webSnapshot_;
        in.webPortDraft = webPortDraft_;
        in.webPortFeedback = webPortFeedback_;
        in.webPortFeedbackError = webPortFeedbackError_;
        in.webStarting = false;
        // need556 快捷键卡：动作行快照（含录制现场/提示）+ 卡高派生
        ensureHotkeyRows();
        in.hotkey.rows = hotkeyRows_;
        in.hotkey.recordingRow = hotkeyRecordingRow_;
        hotkeyCardHeight_ = hotkeyCardHeightFor(in.hotkey);
        // need:31 多显示器卡快照（接管真值/任务栏草稿/重启确认/提示）
        in.showDesktopTakeover = cfg_.showDesktopTakeover;
        in.taskbarModeDraft = taskbarModeDraft_;
        in.taskbarGlomDraft = taskbarGlomDraft_;
        in.taskbarRestartConfirm = taskbarRestartConfirm_;
        in.showDesktopHint = showDesktopHint_;
        in.showDesktopHintError = showDesktopHintError_;
        const SettingsCardActions a = cardActions();
        // 越界 tab（不可达）回落通用页
        const int tab = (settingsTab_ >= 0 && settingsTab_ < kSettingTabCount)
                            ? settingsTab_
                            : kTabGeneral;
        // 卡与卡纵向间距全 tab 统一 8px（列表统一规范 §4.3，同步保模块 tab 零滚动）；
        // 窄窗单列堆叠档维持 16px。
        const float gapY =
            narrowCards ? t.sizes.spacingLarge : t.sizes.spacing;
        // 窄窗堆叠只作用于模块 tab 的两张半宽卡（其它 tab 本就单列全宽）
        const bool narrowHalfStack = narrowCards && tab == kTabModules;
        float cardY = 0.0f;
        // 半宽配对列几何：列宽/右列 x 单一来源 ui_kit::columnX（gap 与卡间距一致）。
        float colW = contentWidth;
        ui_kit::columnX(contentWidth, gapY, &colW, nullptr);
        int pairSeq = 0;  // 配对行 id 序号（每次绘制从 0 起，帧内稳定可测）
        // 挂起的半宽卡：等相邻半宽卡成对；全宽卡/收尾时落单冲刷。
        const CardSpec* pendingHalf = nullptr;

        // 落单半宽卡：直接作内容列子元素（列起始对齐 START → x=0，宽 = colW）。
        auto flushLoneHalf = [&]() {
            if (pendingHalf == nullptr) return;
            const float h = cardHeight(*pendingHalf, proxyH, notepadAssocH,
                                      cardsH - cardY, narrowCards);
            CardDrawArgs args{ui, pendingHalf->id, colW, h, t,
                              cardsTopY + cardY - cardsScrollOffset_, screenH,
                              in, a};
            pendingHalf->draw(args);
            cardY += h + gapY;
            pendingHalf = nullptr;
        };
        // 成对半宽卡：包一层全宽 row（行高 = max(对内卡高)；提醒/记事本配对在
        // cardHeight 侧统一为配对行高，两卡等高顶对齐）。对内两卡 pageY 同为行顶。
        auto flushHalfPair = [&](const CardSpec& rightSpec) {
            const CardSpec& leftSpec = *pendingHalf;
            const float hL = cardHeight(leftSpec, proxyH, notepadAssocH,
                                        cardsH - cardY, narrowCards);
            const float hR = cardHeight(rightSpec, proxyH, notepadAssocH,
                                        cardsH - cardY, narrowCards);
            const float rowH = std::max(hL, hR);
            const float rowY = cardY;
            ui.row(std::string("settings.cards.pair.") +
                   std::to_string(pairSeq++))
                .size(contentWidth, rowH)
                .gap(gapY)
                .content([&] {
                    CardDrawArgs left{ui, leftSpec.id, colW, hL, t,
                                      cardsTopY + rowY - cardsScrollOffset_,
                                      screenH, in, a};
                    leftSpec.draw(left);
                    CardDrawArgs right{ui, rightSpec.id, colW, hR, t,
                                       cardsTopY + rowY - cardsScrollOffset_,
                                       screenH, in, a};
                    rightSpec.draw(right);
                })
                .build();
            cardY = rowY + rowH + gapY;
            pendingHalf = nullptr;
        };

        // 卡高解析：窄窗堆叠档模块 tab 的两类卡改走窄档派生（提醒卡说明 2 行、
        // 模块网格降 2 列 2 行描述）；其余沿用注册表卡高种类。
        auto heightOf = [&](const CardSpec& spec) {
            if (narrowHalfStack) {
                if (spec.heightKind == CardHeightKind::Fixed) {
                    return roundFs(kReminderCardHeightNarrow);
                }
                if (spec.heightKind == CardHeightKind::ModulesGrid) {
                    return modulesCardHeightFor(
                        kModuleToggleCellCount(
                            ::platform::wallpaper::supported()),
                        /*narrow=*/true);
                }
            }
            return cardHeight(spec, proxyH, notepadAssocH, cardsH - cardY,
                              narrowCards);
        };

        for (const CardSpec& spec : kCardSpecs) {
            if (spec.tab != tab) continue;
            if (spec.visible != nullptr && !spec.visible()) {
                continue;  // 平台能力不支持 → 整卡不建（不占高度、不留空白）
            }
            if (spec.gate != nullptr && !moduleEnabled(cfg_, spec.gate)) {
                continue;  // 模块关 → 整卡隐藏（不显示故障态）
            }
            // 提醒弹窗卡唯一行属 schedule：关则整卡不建
            if (spec.draw == &drawReminderCard && !reminderCardVisible(cfg_)) {
                continue;
            }
            if (spec.half && narrowHalfStack) {
                // 窄窗（review 260 P2-2）：半宽卡改全宽单列上下堆叠，间距 16
                flushLoneHalf();
                const float h = heightOf(spec);
                CardDrawArgs args{ui, spec.id, contentWidth, h, t,
                                  cardsTopY + cardY - cardsScrollOffset_,
                                  screenH, in, a, /*narrow=*/true};
                spec.draw(args);
                cardY += h + gapY;
                continue;
            }
            if (spec.half) {
                if (pendingHalf == nullptr) {
                    pendingHalf = &spec;   // 等相邻半宽卡成对
                    continue;
                }
                flushHalfPair(spec);
                continue;
            }
            flushLoneHalf();   // 全宽卡先清掉挂起的半宽游标
            const float h = heightOf(spec);
            CardDrawArgs args{ui, spec.id, contentWidth, h, t,
                              cardsTopY + cardY - cardsScrollOffset_, screenH,
                              in, a, /*narrow=*/narrowHalfStack};
            spec.draw(args);
            cardY += h + gapY;
        }
        flushLoneHalf();   // 收尾：tab 末尾落单的半宽卡
        // D-12 滚动兜底：内容高过视口（MCP 卡开启态即此档）时补 16 尾部留白，
        // 滚到底时末卡底边与固定底栏之间留 16 刻度、不贴死裁切；未超视口不画，
        // 最小窗四 tab 零滚动判据（content ≤ viewport）不受影响。
        if (cardY - gapY > cardsH) {
            ui.rect("settings.cards.tail")
                .size(contentWidth, roundFs(16.0f))
                .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                .build();
        }
    }

    void drawHeader(eui::Ui& ui, float contentW, float headerH,
                    const core::theme::Tokens& t) {
        // UAT5：标题下的说明/状态小字行（settings.subtitle）整行删除——页头只留
        // 「设置」大标题；headerH 由共享 64 收紧为本页专用 40（不留空洞）。
        // statusMessage_/statusIsError_ 仍是模块内部状态（端口草稿输入清错逻辑
        // 读 statusIsError_），但不再有页头渲染面。
        ui.row("settings.header")
            .size(contentW, headerH)
            .alignItems(eui::Align::CENTER)
            .content([&] {
                ui.column("settings.header.text")
                    .size(contentW, headerH)
                    .content([&] {
                        ui.text("settings.h1")
                            .size(contentW, roundFs(34.0f))
                            .text("设置")
                            .fontSize(t.sizes.fontSizePage)
                            .lineHeight(roundFs(34.0f))
                            .fontWeight(600)
                            .color(t.colors.textPrimary)
                            .build();
                    })
                    .build();
            })
            .build();
    }

    // 纯读盘（static → 可后台跑）：只读文件末尾窗口防大日志进内存，滑动裁剪避免 O(n²)。
    static std::vector<std::string> readLogTailLines() {
        std::vector<std::string> lines;
        std::ifstream f(::core::paths::logFile(), std::ios::binary);
        if (f) {
            f.seekg(0, std::ios::end);
            const std::streamoff size = f.tellg();
            if (size > static_cast<std::streamoff>(kLogTailReadWindow)) {
                f.seekg(size - static_cast<std::streamoff>(
                              kLogTailReadWindow));
                // 落点在半行中：丢掉开头半行
                std::string partial;
                std::getline(f, partial);
            } else {
                f.seekg(0);
            }
            std::string line;
            while (std::getline(f, line)) {
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();  // CRLF 行尾去 \r
                }
                lines.push_back(std::move(line));
                if (lines.size() >
                    static_cast<size_t>(kLogTailMaxLines) * 2) {
                    lines.erase(lines.begin(), lines.begin() +
                        static_cast<long>(lines.size() -
                                          kLogTailMaxLines));
                }
            }
            if (lines.size() > static_cast<size_t>(kLogTailMaxLines)) {
                lines.erase(lines.begin(), lines.begin() +
                    static_cast<long>(lines.size() - kLogTailMaxLines));
            }
        }
        return lines;
    }

    // 把读盘结果落成快照（只在渲染线程调：onStart 首次装载 + compose 收割/兜底）
    void applyLogTail(std::vector<std::string> lines) {
        const size_t n = lines.size();
        logTail_ = std::move(lines);
        ++logTailVersion_;
        logTailLoaded_ = true;   // 快照已装载：此后重读全走后台
        LOG_INFO("Settings: 日志 tail 刷新，读取 " + std::to_string(n) + " 行");
    }

    // compose 只收割快照 + 只发意图，不阻塞；可见时机最多晚一个 tick。
    void refreshLogTailCache() {
        if (logTailFuture_.valid() &&
            logTailFuture_.wait_for(std::chrono::seconds(0)) ==
                std::future_status::ready) {
            auto lines = logTailFuture_.get();   // shared_future::get 不失效
            logTailFuture_ = {};                 // 显式清空 = 让出「在途」判据
            applyLogTail(std::move(lines));
        }
        if (!logTailLoaded_) {
            // 冷启动兜底：快照从未装载过时本帧同步读一次（首帧必须有值，只发生一次）。
            applyLogTail(readLogTailLines());
            logTailDirty_ = false;
            return;
        }
        if (!logTailDirty_ || logTailFuture_.valid()) {
            return;
        }
        logTailDirty_ = false;
        // 先 set_value 后唤醒：std::async 在 callable 返回后才发布值，任务内先唤醒会让 UI 抢跑收割到未就绪。
        auto promise =
            std::make_shared<std::promise<std::vector<std::string>>>();
        logTailFuture_ = promise->get_future().share();
        logTailWorker_ = std::async(std::launch::async, [promise] {
            try {
                promise->set_value(readLogTailLines());
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
            core::platform::requestUiUpdate();            // 就绪之后才唤醒
        });
    }

    // 外部状态只读快照刷新点（读一次存成员，compose 只读）；调用点全在非渲染路径 + compose 冷启动兜底。
    void refreshExternalState() {
        auto* svc = claudeProxy();
        takeoverManaged_ = svc && svc->isClaudeCodeManaged();
        // 开机自启动（UAT6）：真值回读（HKCU Run / LaunchAgents 有项 = 开，只读不写）
        // 防漂移——手改注册表 / 上次注销失败在开页时自愈；cfg 意图对齐真值
        //（下次 persist 落库，开关显示恒走 autostartRegistered_ 真值）
        autostartSupported_ = platform::autostart::supported();
        autostartRegistered_ = platform::autostart::AutostartController(
            platform::autostart::systemOps()).isRegistered();
        cfg_.autostartEnabled = autostartRegistered_;
        // need:31 接管真值回读（托盘/外部改动对齐开关显示）
        if (platform::show_desktop::supported()) {
            cfg_.showDesktopTakeover =
                platform::show_desktop::runtime().takeoverActive();
        }
        // need:31 任务栏按屏：注册表真值回读对齐显示（只读不写）
        if (platform::taskbar::supported()) {
            platform::taskbar::Controller ctl(platform::taskbar::systemOps());
            const auto reg = ctl.read();
            if (reg.isOk()) {
                cfg_.taskbarPerMonitorMode = reg.value().mode;
                cfg_.taskbarGlomLevel = reg.value().glomLevel;
            }
        }
        externalStateLoaded_ = true;
    }

    std::unique_ptr<SettingsStore> store_;
    SettingsConfig cfg_;
    // 记事本文件关联（F-18，接管 F-10）：聚合回读快照 + 逐扩展快照 + 未生效
    // 摘要 + 节流戳（仅 UI 线程读写，compose 消费）
    platform::file_association::AssocState notepadAssocState_ =
        platform::file_association::AssocState::Unknown;
    std::vector<platform::file_association::AssocState> notepadExtStates_;
    std::string notepadGuideText_;
    int64_t notepadAssocQueryAtSec_ = 0;  // 上次回读时刻（nowSec 秒）；0=从未查过（首帧即查）
    // GitHub Sync
    std::unique_ptr<GithubSyncStore> githubSyncStore_;
    GithubSyncConfig githubSyncCfg_;
    std::string githubSyncTokenDraft_;        // Token 输入草稿（不存明文）
    std::string githubSyncStatus_;
    bool githubSyncStatusError_ = false;
    // GitHub Sync 后台任务：原子完成位 + 每帧 compose 收割（与详情页测试连接线程同款模式）。
    std::thread githubSyncThread_;
    std::atomic<bool> githubSyncDone_{false};
    // 后台线程写、UI 线程读的共享面一律经此锁（进度文案 + 结果暂存）。
    std::mutex githubSyncMutex_;
    std::string githubSyncProgressPending_;   // 后台写的阶段文案（UI 每帧消费）
    std::vector<platform::github::ApiLogEntry> githubSyncStagedLogs_;
    std::string githubSyncStagedSummary_;
    bool githubSyncStagedOk_ = false;
    bool githubSyncStagedConflict_ = false;
    bool githubSyncStagedRepoMissing_ = false;   // getRepo 404（bug 107）
    bool githubSyncStagedPublicRepo_ = false;
    std::string githubSyncStagedBranchHint_;
    // 409 时「拉取将覆盖的本地未推文件」清单（后台线程产出 → UI 搬运）。
    std::vector<std::string> githubSyncStagedOverwriteFiles_;
    // 本轮导入成功 → harvest 在 UI 线程重载本模块配置缓存（app_config 被
    // DROP 重建过）。
    std::atomic<bool> githubSyncStagedDbImported_{false};
    // 退出取消位。退出闸超时前先置位——同步线程在每个阶段边界与
    // 笔记循环体内查它，尽快收束（碰 store_/db/stateSet/requestUiUpdate 前）。
    std::atomic<bool> githubSyncAbortRequested_{false};
    // 删除传播安全栏跳过（本地仍在但读失败）的 UI 提示。
    std::string githubSyncStagedDeleteSkipHint_;
    // 以下成员仅 UI 线程读写（harvest 在 join 后搬运）。
    bool githubSyncRunning_ = false;
    std::string githubSyncProgress_;          // 卡片进度行快照
    std::string githubSyncError_;             // 卡片错误行快照（非空 = 显示 + 详情按钮）
    std::vector<platform::github::ApiLogEntry> githubSyncLogs_;  // 弹窗日志源
    std::string githubSyncResultSummary_;
    bool githubSyncResultOk_ = false;
    // 上一轮完成的动作是否走了 409 冲突 / 是否导入过远端库：harvest 从 staged 搬来
    //（conflict 原本只进弹窗 variant、dbImported 原本被 exchange 消费掉，测试缝读不到）。
    bool githubSyncLastConflict_ = false;
    bool githubSyncLastRepoMissing_ = false;   // 404 弹窗「自动创建仓库」变体判据
    bool githubSyncLastDbImported_ = false;
    SyncAction githubSyncLastAction_ = SyncAction::None;  // 弹窗「重试」按原动作重跑
    bool githubSyncLastManual_ = false;   // 手动失败才弹窗；自动失败只留卡片红字
    GitErrorDialogState githubSyncErrorDialog_;
    // 编排状态
    bool githubSyncDirty_ = false;          // 笔记写入 / 待办增删改
    int64_t githubSyncLastCommitSec_ = 0;   // 上次 commit 时刻（节流窗口起点）
    bool githubSyncRepoPublic_ = false;     // 测试连接发现 public 仓 → 黄字提醒
    std::string githubSyncBranchHint_;      // 分支被自动创建提示
    std::vector<std::string> githubSyncOverwriteFiles_;  // 确认框覆盖清单（UI 侧）
    // 本地 git 探测：-1 未知/在途、0 不可用、1 可用（后台线程原子写）。
    std::atomic<int> githubSyncLocalGitProbe_{-1};
    std::future<void> githubSyncLocalGitProbeFuture_;  // 在途探测（仅 UI 线程碰）
    bool githubSyncLocalGitProbeDirty_ = false;        // 首探 + 配置变更置位
    bool githubSyncNoGitWarned_ = false;    // 无 git 警告只弹一次（改配置时触发）
    bool githubSyncUnsyncedNotice_ = false;  // 退出时未推完 → 卡片黄字
    bool githubSyncTokenVisible_ = false;      // S3.7#6 Token 显隐切换
    bool githubSyncDetailExpanded_ = false;    // S3.7#4 同步说明折叠展开
    std::string githubSyncDeleteSkipHint_;   // 删远端跳过提示（UI 侧）
    // EventBus 订阅 token 必须持有：token 析构即退订（丢弃 = 订阅立刻失效）。
    std::vector<::core::event::EventBus::Subscription> githubSyncSubs_;
    // app.read_settings 工具：onStart 注册 / onStop 注销；与注册表同寿（注销对未注册名是 no-op）。
    std::shared_ptr<core::ITool> appReadSettingsTool_;
    // 当前打开的下拉（7 个 bool 收成一个索引，-1 = 全关）；取值 = static_cast<int>(Dropdown)。
    int openDropdown_ = -1;
    // 代理端口输入草稿：空 = 未编辑（compose 显示 cfg_.proxyPort），应用成功后刷新。
    std::string proxyPortDraft_;
    std::string proxyPortFeedback_;           // 端口行反馈位（need155，卡内说明列）
    bool proxyPortFeedbackError_ = false;     // true = 红字
    // MCP 端口行（草稿 + 卡内反馈位）与桥状态快照（compose 每帧刷新）。
    std::string mcpPortDraft_;
    std::string mcpPortFeedback_;             // 非空 = 反馈位文案（替代静态提示）
    bool mcpPortFeedbackError_ = false;       // true = 红字
    bool mcpRunning_ = false;                 // 桥快照
    int mcpLivePort_ = 0;                     // 桥快照：实际监听端口
    std::string mcpLastError_;                // 桥快照：Failed 时非空
    // 网页访问卡（need#490 W6；need#661 剥除绑定面板）：本帧服务快照 + 派生卡高 +
    // 端口草稿/反馈 + start/stop 失败原因（覆盖快照 error 槽）。
    ::core::WebAccessSnapshot webSnapshot_;
    float webAccessHeight_ = 0.0f;
    // need556 快捷键卡：动作行快照（compose 每帧装配；录制/提示状态在此）+ 卡高
    std::vector<HotkeyCardRow> hotkeyRows_;
    float hotkeyCardHeight_ = 0.0f;
    int hotkeyRecordingRow_ = -1;         // -1 = 无录制；否则 = rows 下标
    std::string webPortDraft_;
    std::string webPortFeedback_;
    bool webPortFeedbackError_ = false;
    std::string webError_;
    float cardsScrollOffset_ = 0.0f;      // 卡片区 scrollView 滚动位置
    int settingsTab_ = 0;                 // 当前 tab（通用/模块/日志/同步）
    std::vector<std::string> logTail_;    // 日志文件末尾行内存快照（compose 只渲染）
    unsigned logTailVersion_ = 0;         // tail 读取版本号（进日志查看卡 contentKey）
    bool logTailDirty_ = true;            // 待重读标记（切日志 tab / 点刷新置位）
    bool logTailLoaded_ = false;          // 快照是否装载过（冷启动兜底，见 refreshLogTailCache）
    // 后台读盘：结果槽 = shared_future（set_value 后再 requestUiUpdate 唤醒），在途判据 = logTailFuture_.valid()。
    std::shared_future<std::vector<std::string>> logTailFuture_;
    std::future<void> logTailWorker_;
    bool externalStateLoaded_ = false;    // 首次装载标记（compose 冷启动兜底）
    bool takeoverManaged_ = false;        // Claude Code 接管（sidecar 存在性）
    // 开机自启动（UAT6）：注册真值快照（开关显示源，防漂移）；supported=false → 卡内行整行不建
    bool autostartSupported_ = true;
    bool autostartRegistered_ = false;
    // need:31 多显示器卡 UI 状态（任务栏模式草稿 -1=未编辑 / 重启确认 / 提示行）
    int taskbarModeDraft_ = -1;
    int taskbarGlomDraft_ = -1;
    bool taskbarRestartConfirm_ = false;
    std::string showDesktopHint_;
    bool showDesktopHintError_ = false;
    float logViewScrollOffset_ = 0.0f;    // 日志查看卡内滚动位置
    std::string statusMessage_;
    bool statusIsError_ = false;
    // toast 单实例状态位（EUI-NEO toast 无队列，见 ui_kit/toast.h）
    ui_kit::ToastState toast_;
};

} // namespace module::settings

namespace module::settings {

// ── 测试缝实现（见 github_sync_test_seam.h）──
GithubSyncTestResult SettingsModule::runGithubSyncForTest(
    GithubSyncTestAction action, bool manual, int timeoutMs) {
    GithubSyncTestResult out;
    // 先收掉上一轮残留：结果成员是「最近一次 harvest 的产物」，不清会把旧值当本轮。
    harvestGithubSync();
    githubSyncLastConflict_ = false;
    githubSyncLastRepoMissing_ = false;
    githubSyncLastDbImported_ = false;
    SyncAction a = SyncAction::None;
    switch (action) {
        case GithubSyncTestAction::Push: a = SyncAction::Push; break;
        case GithubSyncTestAction::Pull: a = SyncAction::Pull; break;
        case GithubSyncTestAction::PullThenPush: a = SyncAction::PullThenPush; break;
        case GithubSyncTestAction::FirstSync: a = SyncAction::FirstSync; break;
        case GithubSyncTestAction::CreateRepo: a = SyncAction::CreateRepo; break;
        case GithubSyncTestAction::ValidateFirstSync:
            a = SyncAction::ValidateFirstSync;
            break;
        case GithubSyncTestAction::Test: a = SyncAction::Test; break;
    }
    startGithubSyncAction(a, manual);
    // 启动被拒（无 URL / 无 token / 线程在飞）：running 与 done 都假 → 不空等。
    if (!githubSyncRunning_ && !githubSyncDone_.load(std::memory_order_acquire)) {
        out.summary = githubSyncError_;
        return out;
    }
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (!githubSyncDone_.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() >= deadline) return out;  // ran=false
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    harvestGithubSync();   // join + 搬 staged → UI 侧成员，之后读结果安全
    out.ran = true;
    out.ok = githubSyncResultOk_;
    out.summary = githubSyncResultSummary_;
    out.error = githubSyncError_;
    out.conflict = githubSyncLastConflict_;
    out.repoMissing = githubSyncLastRepoMissing_;
    out.dbImported = githubSyncLastDbImported_;
    out.overwriteFiles = githubSyncOverwriteFiles_;
    out.branchHint = githubSyncBranchHint_;
    return out;
}

int SettingsModule::runLocalGitProbeForTest() {
    // 探测平时由 compose 每帧调起，无头驱动没有帧 → 显式触发并等 future 收束
    //（平台实现自带 3s 上界，wait() 不会无限挂）。
    githubSyncLocalGitProbeDirty_ = true;
    maybeRefreshLocalGitProbe();
    if (githubSyncLocalGitProbeFuture_.valid()) {
        githubSyncLocalGitProbeFuture_.wait();
        githubSyncLocalGitProbeFuture_ = {};
    }
    return githubSyncLocalGitProbe_.load(std::memory_order_acquire);
}

bool githubSyncTestSeamAvailable() { return githubTestModeEnabled(); }

GithubSyncTestResult githubSyncRunForTest(GithubSyncTestAction action,
                                          bool manual, int timeoutMs) {
    if (!githubSyncTestSeamAvailable() || gSyncTestTarget == nullptr) return {};
    return gSyncTestTarget->runGithubSyncForTest(action, manual, timeoutMs);
}

int githubSyncLocalGitProbeForTest() {
    if (!githubSyncTestSeamAvailable() || gSyncTestTarget == nullptr) return -1;
    return gSyncTestTarget->runLocalGitProbeForTest();
}

void runGithubSyncExitPush() {
    if (gExitHookTarget != nullptr) gExitHookTarget->runExitSyncPush();
}

}  // namespace module::settings

extern "C" ::core::Module* create_settings_module() {
    return new module::settings::SettingsModule();
}
