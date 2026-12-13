// MCP 菜单页：页头卡（整卡可点折叠——宿主安装区 + 破坏性工具开关收在折叠区）
// + TAB 行（「MCP 任务」「注册的工具」两区归并，need#572）+ 工具卡片网格 +
// 详情弹窗 + 「试一下」。视觉基准 = 桌面 mcp-menu-demo.html（token 对齐；图标
// 用 FA7 码点；关闭态走模块门控整页注销，页内不置灰；模块启停开关在设置页
// ——settings_ui_cards.cpp 的门控承诺；页内另有工具权限（破坏性工具）开关，
// 二者不是同一个开关）。
//
// 数据源：McpToolRegistry::list() 快照（构造可注入，默认进程全局注册表）；
// 服务状态行只读消费 app::mcp 桥 status()（模块层禁 include mcp_service_bridge
// 之外的 app 装配面）。IMcpTool::execute 一律后台线程 + compose 轮询收割，
// 禁止 UI 线程直调（keep-alive shared_ptr 保证注销瞬间不悬垂，见 core/mcp_tool.h）。
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/mcp_tool.h"
#include "core/module_interface.h"
#include "core/theme.h"
#include "core/ticker.h"
#include "core/tool.h"
#include "claude_mcp_config.h"
#include "zcode_mcp_config.h"

#include <components/theme.h>

namespace module::mcp {

class McpPageModule final : public ::core::Module {
public:
    McpPageModule();  // 数据源 = core::mcp::globalMcpTools()
    explicit McpPageModule(::core::mcp::McpToolRegistry& registry);
    ~McpPageModule() override;

    ::core::PageId pageId() const override;
    std::string displayName() const override;
    std::string shortName() const override;
    // fa-plug (U+F1E6) 的 UTF-8 字节；须与 app_registry 表行 iconGlyph 列同值。
    std::string iconGlyph() const override;

    void compose(eui::Ui& ui, const eui::Screen& screen) override;

    // Esc 关闭详情弹窗（与弹窗「关闭」按钮 + backdrop 点击三通道并存）
    bool onKeyEvent(const eui::KeyEvent& event) override;

    // 页面进入（导航切入/重入）：页头卡**不**复位（need#597 #641⑥ 走查项：
    // 切页重进折叠态复位，频繁切页每次要重新展开；冷启折叠由构造/onStart 保证）。
    void onPageEnter() override;

    // 页面注销（模块开关关）时收割在途「试一下」线程：先停后注销的 join 收束点
    void onStop() override;

    // 页面装配（need 219 F-05）：注册 mcp.health 只读诊断工具（跟随模块启停）
    void onStart() override;

private:
    // mcp.health 只读诊断工具（need 219 F-05）：onStart 注册 / onStop 注销
    std::shared_ptr<::core::ITool> healthTool_;
    bool healthRegistered_ = false;

    // 打开详情弹窗（shared_ptr keep-alive；同名工具重开保留在途运行态）
    void openDetail(const std::string& name);
    void closeDetail();
    bool detailOpen() const { return detailTool_ != nullptr; }

    // 「试一下」：参数表单校验 + 组装入参 JSON 后丢后台线程，compose 每帧收割
    //（worker 置 done 后 requestUiUpdate 主动要帧，不等用户输入）
    void startTryRun();
    void harvestTryRun();
    bool tryRunning() const { return tryRunning_.load(std::memory_order_acquire); }

    // ── 参数表单（池146）──
    // 仅当 inputSchema 的 properties 全部是 string/number/integer/boolean 扁平类型
    // 且 ≤ 6 个时建表单；否则（结构不符/无参数/超上限）回退 schema JSON 框空参调用。
    struct ParamSpec {
        std::string name;
        enum class Kind { String, Number, Integer, Bool } kind = Kind::String;
        bool required = false;
    };
    void buildParamSpecs();
    // 草稿 → 入参 JSON；校验失败返回 fail（文案点名缺哪个参数/类型错在哪）
    ::core::Result<std::string> buildArgsJson();

    // 卡片 / 详情弹窗 / 模块开关行绘制（compose 专用；id 契约 = 测试定位面）
    // cardWidth = 本帧按内容宽算出的卡片列宽（自适应 340–420，见 .cpp 的列宽算法）
    void drawToolCard(eui::Ui& ui,
                      const std::shared_ptr<::core::mcp::IMcpTool>& tool,
                      const core::theme::Tokens& t,
                      const components::theme::ThemeColorTokens& comp,
                      bool serviceRunning,
                      float cardWidth);
    void drawDetailDialog(eui::Ui& ui, const eui::Screen& screen,
                          const core::theme::Tokens& t,
                          const components::theme::ThemeColorTokens& comp);
    // 「模块行」通用体（全宽 64 高轻量行卡）。
    // onToggle 必须**按值**持有：调用处构造的是临时 std::function，若按 const&
    // 传参再被 lambda 引用捕获，compose 返回后即悬垂。
    // need#572：x/y 显式定位（行迁入页头卡折叠区后不再依赖滚动列游标）。
    void drawToolSwitchRow(eui::Ui& ui, float x, float y, float contentW,
                           const core::theme::Tokens& t,
                           const components::theme::ThemeColorTokens& comp,
                           const char* idPrefix, const char* title,
                           const char* desc, uint32_t iconCodepoint,
                           const eui::Color& iconColor, bool checked,
                           std::string& errorSlot,
                           std::function<::core::Result<void>(bool)> onToggle);
    void drawDestructiveModuleRow(
        eui::Ui& ui, float x, float y, float contentW,
        const core::theme::Tokens& t,
        const components::theme::ThemeColorTokens& comp);

    // ── 页头卡折叠（默认收起宿主安装区；自包含，便于后续页内重排搬移）──
    // 折叠态仅存本会话内存、不落库，每次进页（onPageEnter）复位为收起。
    // need#572：整卡可点折叠（全卡透明 hit，非旧 28×28 钮区域）；破坏性工具
    // 开关行随宿主安装区一起收在折叠区内（展开可见）。
    struct HeadLayout {
        float pad = 0.0f;
        float titleH = 0.0f;
        float descH = 0.0f;
        float statusH = 0.0f;
        float titleY = 0.0f;
        float descY = 0.0f;
        float statusY = 0.0f;
        float dividerY = 0.0f;
        float labelY = 0.0f;
        float labelH = 0.0f;
        float hostRowH = 0.0f;
        float hostRow1Y = 0.0f;
        float hostRow2Y = 0.0f;
        float destrRowY = 0.0f;  // need#572：破坏性开关行顶（折叠区内末行）
        float cardH = 0.0f;
        float headerH = 0.0f;  // 固定区高 = 卡高 + gap (+ tab 行 + gap)
    };
    // withTabs：任务区桥可用（taskCount >= 0）时页头下有 tab 行
    HeadLayout computeHeadLayout(const core::theme::Tokens& t,
                                 bool withTabs) const;
    bool headExpanded_ = false;

    // need#572：两区 TAB 化——0 = MCP 任务（桥嵌任务区），1 = 注册的工具。
    // 持会话内存不落库；任务区桥不可用时无 tab 行、工具区回落独立区头形态。
    int activeTab_ = 0;

    // ── 宿主安装区（位于页头卡可折叠区域内）──
    // 文件内容只在首次进页 / 安装卸载后 / 服务态或端口变化时重读
    //（barrier：不逐帧读 105KB 的 ~/.claude.json），与折叠态无关。
    enum class HostKind { Claude, Zcode };
    void refreshInstallStatesIfNeeded();
    void drawHostInstallRow(eui::Ui& ui, HostKind kind, float x, float y,
                            float rowW, const core::theme::Tokens& t,
                            const components::theme::ThemeColorTokens& comp);
    bool installStatesLoaded_ = false;
    bool lastInstallServiceRunning_ = false;
    int lastInstallPort_ = 0;

    // ── 「安装到 Claude Code」（need244）──
    // 三态 = 未装可装 / 已装可卸 / 不可操作（服务未运行或无 ~/.claude.json）。
    // 状态由页头宿主行按需现读（need394：首次进页/服务态变化/安装卸载后；
    // 不跨会话缓存、不逐帧读 105KB 大文件）；写失败原因留在 ccError_ 供行内红字。
    struct CcButtonState {
        bool filePresent = false;
        bool installed = false;
        bool serviceRunning = false;  // running 且 port > 0
        bool actionable() const { return filePresent && serviceRunning; }
    };
    void refreshClaudeInstallState();
    void toggleClaudeInstall();

    CcButtonState ccState_;
    std::string ccError_;   // 安装/卸载失败原因（成功帧清空）
    std::string ccNotice_;  // 审计 P1-4：安装成功的「需重启 Claude Code 生效」提示（页头行内，卸载/重装即换）

    // ── 「安装到 ZCode」（need279；need#572 宿主判定改 cli 目录）──
    // 与 Claude 行同构 + 第四态冲突：installed 判据 = mcp.servers.devdesk 存在且
    // url == 当前 live 端点；conflict = 存在但 url ≠ 端点（或缺 url）——置灰且
    // 无卸载入口（N6：防误删用户条目）。宿主判定 = ~/.zcode/cli 目录存在
    //（目录在 = ZCode 已安装）；config.json 缺失时安装按钮可点，点击由
    // zc::installServerFile 新建默认骨架。状态由页头行按需现读。
    struct ZcButtonState {
        bool hostPresent = false;   // need#572：cli 目录存在 = ZCode 已安装
        bool installed = false;
        bool conflict = false;
        bool serviceRunning = false;  // running 且 port > 0
        bool actionable() const { return hostPresent && serviceRunning && !conflict; }
    };
    void refreshZcodeInstallState();
    void toggleZcodeInstall();

    ZcButtonState zcState_;
    std::string zcError_;   // 安装/卸载失败原因（成功帧清空）
    std::string zcNotice_;  // 安装/卸载成功的「需重启 ZCode 生效」提示（页头行内）

    ::core::mcp::McpToolRegistry* registry_;

    // 「破坏性工具」开关写盘失败反馈：setAllowDestructive fail 时存原因、
    // 成功帧清空（失败回弹 = 下一帧按桥 getter 重绘）。
    std::string destructiveSaveError_;

    // 详情态：keep-alive 指针 + 卡片 hover 集合（compose 每帧重建，成员只做存储）
    std::shared_ptr<::core::mcp::IMcpTool> detailTool_;
    std::set<std::string> hoveredCards_;

    // 在途运行：结果串走互斥锁（worker 写 / compose 读），完成位走原子
    std::thread tryThread_;
    std::atomic<bool> tryRunning_{false};
    std::atomic<bool> tryDone_{false};
    std::atomic<bool> tryError_{false};
    std::mutex tryMutex_;
    std::string tryResultText_;
    std::string tryToolName_;
    uint64_t tryRunSeq_ = 0;  // 每次发起自增：结果滚动区 measure cache 失效键（bug145）

    // 参数表单态（池146，全部 UI 线程读写）：草稿键 = 参数名。boolean 带 touched
    // 位——未拨动过的开关不写入参数 JSON（工具侧默认值语义不被显式 false 覆盖）。
    std::vector<ParamSpec> paramSpecs_;
    std::map<std::string, std::string> stringDrafts_;
    std::map<std::string, bool> boolValues_;
    std::map<std::string, bool> boolTouched_;
    std::string paramsError_;  // 校验失败就近红字（表单下方），点击「试一下」时重验


    void joinTryThread();

    // ── need#597 #640①/⑥：页内「启动服务」──
    // 模块页拿不到设置模块实例，改经 Router payload 请设置页执行
    //（"action:mcp_start"，端口由设置页从配置读）；回执 = 失败原因就地显示
    // 8s 后回退（计时走 onFrame 累计）。
    void requestServiceStart();
    std::string serviceStartLine() const;
    void openSettings() const;
    std::string serviceStartError_;
    bool serviceStartFailed_ = false;
    float serviceStartElapsed_ = 0.0f;
    static constexpr float kServiceErrorSeconds = 8.0f;

    // ── need#597 #641⑤：破坏性开关失败红字 8s 自动回退静态说明（ticker 每秒
    // 驱动；句柄 0 = 未订阅，onStart 订阅 / onStop 注销）。
    core::ticker::Handle switchErrorTick_ = 0;
    float destructiveSaveElapsed_ = 0.0f;
    static constexpr float kSwitchErrorSeconds = 8.0f;
};

} // namespace module::mcp
