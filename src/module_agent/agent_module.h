// 智能体组件（need#533 R1b：非 Router 页，MCP 页经 agent_section_bridge 嵌入）。
// 线程模型：onStart/onStop/composeSectionInto/composeOverlaysInto/prepareTaskFrame
// 全在主线程；run 工作线程只触碰自己的 cancel/done atomic 与 AgentStore；
// startTaskFromMcp（外部 MCP 调用线程）触碰 runs_ / loop_ / reapFinishedRuns——
// 入口持 mcpExecMu_ 串行，与主线程 ensureLlm 的写竞争由该锁排除。
// onStop 顺序是结构契约（勿改）：全取消 → 全 join → 清容器 → 注销工具 → 放服务。
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/event_bus.h"
#include "core/module_interface.h"
#include "core/theme.h"
#include "core/tool.h"
#include "module_agent/agent_store.h"
#include "module_agent/agent_task_tools.h"
#include "module_agent/agent_time_text.h"
#include "module_agent/direct_llm_client.h"
#include "module_agent/scheduler.h"
#include "module_agent/task_draft.h"
#include "module_agent/task_draft_job.h"
#include "module_agent/tool_info.h"

#include "platform/notification.h"

#include <components/theme.h>
#include <ui_kit/toast.h>

namespace core {
class LlmProfileSource;
}

namespace module::agent {

class AgentLoop;

// UI 轮询判停唯一判定：finishRun 写库失败 → DB 行永停 'running'，若当「还有 run 在跑」
// 则 uiPolling_ 永不复位。孤儿 runId 须按 AgentRunRow::id（runId）排除，非 map 键 taskId
bool hasLiveRun(const std::map<int64_t, AgentRunRow>& latestRuns,
                const std::set<int64_t>& orphanedRunIds);

// 错误行「去 Claude 页」引导的判定：仅「配置不可用」类错误为 true——
// 前缀 = direct_llm_client.cpp 的 kConfigErrorPrefix（无激活 profile / 未配 Base URL /
// 未配 API Key / 槽位未配置，四者都由该客户端产出），按前缀匹配。
// 其余错误（网络 / 上游 4xx / 落库 / 读库）一律 false。前缀刻意钉死：文案一变，
// 测试（test_agent_ui.cpp predicate 用例）即红，防文案漂移后引导静默失效。
// 头内 inline 定义（04 号票拆分回归修正）：此前「这里非 inline 声明 + internal.h
// inline 定义」的组合，Debug/MinGW 下靠消费 TU 的弱符号侥幸链上，macOS Release
//（-O3 全内联 + dead_strip）下无人发射符号 → undefined symbol。头内唯一 inline
// 定义对任何优化等级/链接器都是同一实体，不再有这层侥幸。
inline bool needsClaudePageHint(const std::string& errorText) {
    return errorText.rfind("LLM 配置不可用", 0) == 0;
}

// run 完成通知的迁移检测（纯逻辑，refreshData 每次轮询消费）：
// prev/now = 上次/本次轮询的 runId→status 快照；notified = 已通知过的 runId。
// 返回需通知的 runId（升序）：仅「prev=running 且 now=failed/limited 且未通知过」；
// completed/cancelled 静默；prev 缺席（未观测过 running，如 run 结束后才进页）不算迁移不通知。
std::vector<int64_t> detectRunEndNotifications(
    const std::map<int64_t, std::string>& prevStatus,
    const std::map<int64_t, std::string>& nowStatus,
    const std::set<int64_t>& notifiedRunIds);

// notifiedRunIds 的收敛：只留窗口（本轮 runId→status 快照）内的 id。
// 该集合只增不减是本模块唯一的无界容器（每次 run 结束 +1、会话内不释放）；窗口外 id
// 不会再被观测到（快照只取最近 N 条 run，更老的 run 回不来），剔除不改通知语义。
void pruneNotifiedRunIds(const std::map<int64_t, std::string>& window,
                         std::set<int64_t>& notifiedRunIds);

// 测试缝（debt541）：让接下来 count 次通知 worker 线程创建失败（模拟 MinGW CreateThread
// 资源耗尽）；队列保留、pollRunEnd 下一帧重试。生产路径零调用
void failNextNotifyWorkerSpawnsForTest(int count);
// 测试缝（debt541）：让接下来 count 次通知发送直接返回 Result::fail（facade 正常内容
// 不可达的失败分支）；worker 回队重试。生产路径零调用
void failNextNotifySendsForTest(int count);
// 测试缝（bug211）：让接下来 count 次 run 线程创建失败（模拟 MinGW CreateThread 资源
// 耗尽）。失败面 = LOG_ERROR + 应用级 toast（经待发通知队列），不再只有日志。生产路径零调用
void failNextRunThreadSpawnsForTest(int count);

// 时长秒 → 紧凑中文 / 状态中文 / 各时间格式化已迁 module_agent/agent_time_text.h
//（详情弹窗 P2，spec §11；本头文件不再声明时间文案 helper）。
// 旧 formatRunResultTimeText / formatTaskRunSummaryText 已随「汇总行文本」退休。

// 任务弹窗定时分支的常用 cron 模板表：文案与表达式成对，选中即回填 editCron_。
// 表内容是产品文案不是代码结构，加条目只改这里；表达式必须能过 parseCron。
struct CronTemplate {
    const char* label;
    const char* expr;
};
inline constexpr CronTemplate kCronTemplates[] = {
    {"工作日 9 点", "0 9 * * 1-5"},
    {"每天 9 点", "0 9 * * *"},
    {"每小时", "0 * * * *"},
    {"每周一 9 点", "0 9 * * 1"},
};
inline constexpr int kCronTemplateCount =
    static_cast<int>(sizeof(kCronTemplates) / sizeof(kCronTemplates[0]));

// 冷启动兜底轮询间隔（秒）：pollRunEnd 三守卫全假时轻查询的节流窗口——外部直写库
// 插入 running run 后，观测恢复的最大延迟就等于这个值
inline constexpr int64_t kRunFallbackIntervalSec = 15;

// 常规轮询最小间隔（秒）：活跃 run 期间装配层每帧调 pollRunEnd，refreshData 一次
// N+2 条主线程 SQL 且与用户所在页无关。秒级跟进足够，run 终态观测延迟上限即此值；
// tasksDirty_（用户动作/导入）不受此闸。
inline constexpr int64_t kRunPollIntervalSec = 1;

// 非 Router 组件（need#533 R1b 收编进 MCP 页，生命周期由装配层跟随 MCP 注册态管理；
// 不再继承 core::Module，无 PageId）。
class AgentModule {
public:
    // 依赖注入：测试传 fake；生产工厂传空 Deps，onStart 内回退 appDatabase / ServiceLocator
    struct Deps {
        core::data::SqliteDb* db = nullptr;
        // 直连配置来源（nullptr = onStart/首次使用时经 ServiceLocator 解析）
        core::LlmProfileSource* profileSource = nullptr;
        // HTTP 缝（nullptr = 生产 platform::http::send；测试注入假发送）
        DirectLlmClient::HttpFn http;
        // unix 秒时钟缝（nullptr = 生产真实系统时间；测试注入假时钟驱动 cron 判定）
        Scheduler::NowFn schedulerNow;
        // 动态任务 MCP 工具注册目标（nullptr = 生产 globalMcpTools()；测试可注入局部表隔离）
        core::mcp::McpToolRegistry* mcpTools = nullptr;
    };
    explicit AgentModule(Deps d);
    // 兜底拆解：漏调 onStop 时先收 run 线程再析构，不留悬垂线程；正常路径为 no-op
    ~AgentModule();

    void onStart();
    void onStop();
    // 每帧任务区数据维护（草稿收割/导入置脏/惰性解析/脏刷/工具快照）：
    // 每帧恰一次——生产由桥 measure 跳板调（MCP 页在 scrollView 回调外每帧量一次）；
    // 测试由 composeTo/探针 helper 显式调。禁止放进 scrollView 内容回调（会随
    // EUI 量高+实绘多次进入，重置 polledThisFrame_ 同帧闸 = bug418 双刷回归）
    void prepareTaskFrame();
    // Esc 关最上层弹窗；键走得到本通道 = 焦点元素没消费（输入框聚焦时已被 onCancel 收走）
    bool onKeyEvent(const ::eui::KeyEvent& event);

    // 测试缝：输入框 onTextInput 只能追加、无法覆盖草稿（赋值把光标置 0），故草稿写入口在此
    void setEditCronDraft(const std::string& cron);
    // 测试缝（need#533）：模拟「用户动作置脏」（原 onPageEnter 入口已随 Router 页删除）
    void markTasksDirtyForTest() { tasksDirty_ = true; }
    // 闹钟时间草稿（YYYY-MM-DD HH:MM，本地时区）：与 cron 同款测试缝
    void setEditOnceDraft(const std::string& text);
    void setDialogIterDraft(int iter);
    // 测试缝（池428）：任务详情页是否展示可用 MCP 工具列表（缺偏好 = 默认 true）
    bool taskShowsMcpTools(int64_t taskId);
    // 测试缝：兜底轻查询已执行次数（节流断言用——同窗口多帧只允许一次轻查询）
    int64_t runFallbackChecksForTest() const { return runFallbackChecks_; }
    // 测试缝（debt541）：通知队列待发条数——worker 线程创建失败时断言「留队不丢」
    size_t pendingNotifyCountForTest();
    // 测试缝（bug211）：待发应用级通知条数（线程创建失败 UI 可见面的断言入口）；
    // 不清队列（消费走 takeRunEndNotice），只读
    size_t pendingNoticeCountForTest();
    // 测试缝：refreshData 已执行次数（常规轮询节流 / 双刷收敛断言用）
    int64_t refreshCountForTest() const { return refreshCount_; }
    // 测试缝：直接置页内轮询态（无头环境起不了 in-app run，双刷收敛路径需显式构造）
    void setUiPollingForTest(bool v) { uiPolling_ = v; }
    // 测试缝：库导入脏标记是否已置位（compose 收割后复位）
    bool dbImportedDirtyForTest() const {
        return dbImportedDirty_.load(std::memory_order_acquire);
    }
    // 测试缝（debt268 P3-9）：hover 碰撞守卫的显隐读 hoverHolder_（bug169 §8
    // 持有者槽位），无头环境收不到真实指针 enter/leave——直接写槽位模拟 hover
    // 进入（0 = 卡命中面持有；不带去抖账，不会被 compose 收割），false 全清。
    void setTaskHoverForTest(int64_t taskId, bool hovered) {
        if (hovered) {
            hoverHolder_[taskId] = 0;
        } else {
            hoverHolder_.erase(taskId);
            hoverHideDueMs_.erase(taskId);
        }
    }

    // ---- run 停止入口（C1）与运行态查询 ----
    // 协作式取消：只置 ActiveRun::cancel，当前迭代收尾后才生效（in-flight LLM 请求不中断，
    // 迭代边界检查在 agent_loop，用户取消优先于超限判定）。无在跑 run 时仅 LOG 落空，
    // 不崩、不新建 run——幂等
    void requestStopRun(int64_t taskId);
    // 任务是否有在跑 ActiveRun（未 done）：详情弹窗停止钮的渲染条件、列表删除禁用判据之一
    bool isTaskRunActive(int64_t taskId);
    // 在跑 run 是否已被请求停止：停止钮点击后的反馈态（「停止中」）断言面
    bool isStopRequested(int64_t taskId);

    // ---- run 完成通知的 app 级通道（fix round：页面无关） ----
    // 装配层每帧调（app::compose 内）：等价 refreshData 的检测路径，不依赖智能体页可见。
    // 离开智能体页后 AgentModule::compose 不跑，迁移检测的唯一驱动就是这里。
    void pollRunEnd();
    // 取走语义访问器：返回待发通知（title, message），取走即清；空 = 无待发。
    // 装配层拉到后经 app::showAppNotice 发应用级 toast（跨页可见）。
    std::optional<std::pair<std::string, std::string>> takeRunEndNotice();

    // ---- need#533 R1a：MCP 页嵌任务区桥（app::agent_section）----
    // onStart 尾绑定四槽 / onStop 与析构解绑（s_bound）。桥仅做转发，状态机全在
    // 本类；任务区与弹窗 compose 单源，页内路径与桥嵌路径共用，不复制两份。
    void bindSectionBridge();
    // 桥投影/判定跳板用的只读查询（tasks_ 私有，跳板在本 TU 类外）：
    // 该名字是否为本模块已注册的动态任务工具（R2-lite 投影卡闸）
    bool hasTaskToolForBridge(const std::string& toolName) const;
    // 桥量取用：区头下错误/引导行数（0/1/2，needsClaudePageHint 口径）
    int sectionErrorRowsForBridge() const;
    // 桥量取跳板用的两个只读投影（tasks_/store_ 私有，跳板在本 TU 类外）
    int taskCountForBridge() const { return static_cast<int>(tasks_.size()); }
    bool storeReadyForBridge() const { return store_ != nullptr; }
    // 区头 + 任务网格（页内与桥嵌共用真源）。页内传自身常量 (340/420/5/8)；
    // 桥嵌传桥协议常量（340/560/3/8，见 agent_section_bridge.h）。gridMinW 等四参
    // 为两宿主唯一的布局差异点。
    void composeSectionInto(::eui::Ui& ui, float x, float y, float w, float h);
    // 根级弹窗 / toast 转发（页内与桥嵌同点调用，Router 单页 compose 无双画）
    void composeOverlaysInto(::eui::Ui& ui, const ::eui::Screen& screen);
    // 桥转发：MCP 工具网格点击 task_* 投影卡时打开对应任务详情弹窗
    void openTaskDetailForBridge(int64_t taskId);
    // 取消运行中任务（in-app + scheduler cancel/join）→ 注销动态 MCP 工具 → 删除任务行
    core::Result<void> cancelAndDeleteTask(int64_t taskId);
    // LLM 端点配置可用性（供外部调用前置校验与 UI 复用）
    bool llmEndpointConfigured() const;
    // 动态任务工具注册表管理器（供 F-5 外部执行链挂接 executeFn 或查询已注册工具名）
    AgentTaskToolRegistry* taskTools() { return taskTools_.get(); }

private:
    // 一次 run：cancel 由 onStop 置位，done 由 run 线程收尾置位（reap 收割依据）
    struct ActiveRun {
        int64_t taskId = 0;
        std::thread thread;
        std::atomic<bool> cancel{false};
        std::atomic<bool> done{false};
    };

    // 惰性装配单入口：首次使用时解析 LlmProfileSource 并建 llm_/loop_/scheduler_；幂等
    void ensureLlm();
    void startTask(int64_t taskId);
    // 外部 MCP tools/call 异步启动入口（HTTP worker 线程调用；立即返回 runId，不阻塞 LLM 循环）
    core::Result<core::mcp::ToolResult> startTaskFromMcp(
        int64_t taskId, const std::string& argumentsJson);
    // 任务弹窗（新建/编辑共用表单）：cron 非法 → 弹窗内报错、不落库、不关窗
    void openNewTaskDialog();
    // 出厂模板一键套用（agent_task_templates.h）：只填表单草稿（名称/目标/触发类型/cron），
    // 不落库——保存仍是用户动作（与 applyDraftPrefill 同口径）；越界下标 no-op
    void applyTaskTemplate(int idx);
    void openTaskEditor(int64_t taskId);
    void closeTaskDialog();
    void saveTaskDialog();
    void toggleTaskEnabled(const AgentTaskRow& task);
    // 定时分支预览行：editCron_ 每变（模板回填 / 手改 / 编辑回填）后重算
    void refreshCronPreview();
    // 闹钟分支预览行：editOnceAtText_ 每变 / 切到闹钟类型后重算
    void refreshOncePreview();
    // 详情弹窗
    void openTaskDetail(int64_t taskId);
    void closeTaskDetail();
    void refreshData();
    // 冷启动兜底：pollRunEnd 三守卫全假时的低频轻查询探测（节流见 kRunFallbackIntervalSec）
    void pollRunEndFallback();
    // 系统通知授权：Module 接口没有「窗口可见」回调，由 pollRunEnd（app::compose 在 splash
    // 结束后每帧调用）触发一次；重复调用由成员闸挡住，不重复弹授权框。
    void requestNotificationAuthorizationOnce();
    // 任务级 run 汇总缓存：失效判据 = writeVersion + 7d 窗口起点（版本没变零查询零锁，
    // uiPolling_ 每帧 refreshData 也不重查；版本取查询前快照）
    void refreshRunSummaries();
    // 「下一次」/「计划 vs 实际」缓存：键判等早退，禁在 compose 逐帧回扫 cron（§8.4/§8.5）
    void updateNextRunCache(const AgentTaskRow& task, const AgentRunRow* latest,
                            int64_t nowSec);
    void updateDetailPlanCache(const AgentTaskRow& task, const AgentRunRow& run);
    void reapFinishedRuns();
    // 单条消息展开/收起（seq 定位，切 run 即清）
    void toggleMessageExpanded(int64_t seq);
    // 默认展开最近一条带 text 的 assistant 消息；目标 seq 变化才动展开集，手动收起不被顶回
    void applyDefaultMessageExpansion();
    // 「可用工具」注册表快照：惰性装载，弹窗打开时强制重装（反映模块启停变化）
    void ensureToolsCache(bool forceReload);
    // 可用工具弹窗（池170）：关闭态不建内容节点（同两张既有弹窗口径）
    void composeToolsDialog(::eui::Ui& ui, const ::eui::Screen& screen,
                            const ::core::theme::Tokens& t,
                            const components::theme::ThemeColorTokens& themeTokens);
    // 任务网格内容真源（store 错误行 / 空态 / 多列网格，:659-1185 迁入）。
    // 每帧先做任务区数据维护（reapDraftJob / 脏刷 / ensureToolsCache）——桥嵌宿主
    // 的 compose 不跑 AgentModule::compose，这些必须随区走。
    void composeTaskGridContent(::eui::Ui& inner, float cw, float gridMinW,
                                float gridMaxW, int gridMaxCols, float gridGap);
    // 工具卡渲染（池170 v2 / need178 v3）：瀑布流内按 masonry 给定 frame 绘制，
    // 高随内容自适应；长文卡（描述 >3 行）才有 hover/按下/展开态，短文查阅卡零交互
    void renderToolCard(::eui::Ui& inner, float cw, float cardH,
                        size_t visibleIdx, const ToolInfo& tool,
                        const std::string& queryLower,
                        const ::core::theme::Tokens& t);
    // 工具卡内容高测量（need178 瀑布流）：masonry 分配前按列宽测高，
    // 与 renderToolCard 同口径（含展开态）
    float measureToolCardHeight(const ToolInfo& tool, float cardW) const;
    // 长文卡展开/收起（按工具名定位——搜索过滤后下标会漂移，名字稳定）
    void toggleToolCardExpanded(const std::string& name);
    // 单条消息行渲染：徽章头行（徽章+时间+展开/复制 chip）+ 收起预览 / 展开块级全文
    //（prefix = 宿主节点前缀；refSec = 选中 run 的 startedAt，消息时间同日/跨日口径的参照）
    void renderMessageRow(::eui::Ui& inner, float cw, const std::string& prefix,
                          size_t index, const AgentMessageRow& msg,
                          int64_t refSec, const ::core::theme::Tokens& t,
                          const components::theme::ThemeColorTokens& tokens);
    // 两张弹窗的绘制（关闭态不建内容节点）
    void composeTaskDialog(::eui::Ui& ui, const ::eui::Screen& screen,
                           const ::core::theme::Tokens& t,
                           const components::theme::ThemeColorTokens& themeTokens);
    void composeTaskDetailDialog(
        ::eui::Ui& ui, const ::eui::Screen& screen, const ::core::theme::Tokens& t,
        const components::theme::ThemeColorTokens& themeTokens);
    // 详情弹窗 5 个聚焦子函数（由 composeTaskDetailDialog 调度，定义在 agent_detail_dialog.cpp）
    void composeDetailFactStrip(::eui::Ui& ui, float x, float y, float w, float h,
                                const AgentTaskRow* taskRow,
                                const AgentRunRow* latestRun,
                                const ::core::theme::Tokens& t);
    void composeDetailTabBar(::eui::Ui& ui, float x, float y, float w, float h,
                             const std::vector<AgentRunRow>* runs,
                             const AgentRunRow* selRun,
                             const ::core::theme::Tokens& t);
    void composeRunListTab(::eui::Ui& ui, float x, float y, float w, float h,
                           const std::vector<AgentRunRow>* runs,
                           const AgentTaskRow* taskRow, bool runActive,
                           int64_t nowSec, const ::core::theme::Tokens& t,
                           const components::theme::ThemeColorTokens& themeTokens);
    void composeRunCard(::eui::Ui& inner, float cardW, size_t index,
                        const AgentRunRow& run, bool selected, int64_t nowSec,
                        const ::core::theme::Tokens& t);
    void composeRunDetailTab(::eui::Ui& ui, float x, float y, float w, float h,
                             const AgentTaskRow* taskRow,
                             const std::vector<AgentRunRow>* runs,
                             const AgentRunRow* selRun, int64_t nowSec,
                             const ::core::theme::Tokens& t,
                             const components::theme::ThemeColorTokens& themeTokens);
    void composeTaskConfigTab(::eui::Ui& ui, float x, float y, float w, float h,
                              const AgentTaskRow* taskRow,
                              const ::core::theme::Tokens& t,
                              const components::theme::ThemeColorTokens& themeTokens);
    // 关窗并清局部展开态；安全跳转 Claude 配置（未注册时 toast 不回退首页）
    void closeTaskDetailLocal();
    void navigateToClaudeConfigSafe();
    // AI 草稿子弹窗（叠加在任务弹窗之上，zIndex 1100；只在任务弹窗打开时可达）
    void composeDraftDialog(::eui::Ui& ui, const ::eui::Screen& screen,
                            const ::core::theme::Tokens& t,
                            const components::theme::ThemeColorTokens& themeTokens);
    void openDraftDialog();
    void closeDraftDialog();
    // 任务删除确认弹窗（E1，破坏性操作必须确认）：叠在任务/详情弹窗上（zIndex 1100）；
    // 取消/遮罩/Esc 任一路径都不动库，确认才走 performDeleteTask
    void composeDeleteConfirmDialog(
        ::eui::Ui& ui, const ::eui::Screen& screen, const ::core::theme::Tokens& t,
        const components::theme::ThemeColorTokens& themeTokens);
    // 确认后的真删除：store 单事务级联清 runs/messages → 刷列表、关可能开着的详情弹窗；
    // 失败置页级错误行（不吞）
    void performDeleteTask(int64_t taskId);
    // 点「生成」：主线程校验输入 → 起后台线程 requestTaskDraft + parseTaskDraft。
    // 生成中重复点击被挡（按钮禁用 + 这里再挡一道）；结果由 reapDraftJob 回收。
    void startDraftGeneration();
    // 主线程收割已完成的生成线程：join → 预填表单 / 写错误行 / 丢弃过期结果。
    // compose 每帧调用（worker 置 done 后 requestUiUpdate 主动要帧，不等用户输入）。
    void reapDraftJob();
    // 把校验过的草稿填进表单：只填模型给出的可信字段（goalFilled / triggerFilled）；
    // 触发不可信时一字不动。结果永不落库——保存仍是用户动作。
    void applyDraftPrefill(const TaskDraftResult& res);

    Deps deps_;
    std::unique_ptr<AgentStore> store_;
    // 声明在 store_ 之后：逆序析构保证先注销动态工具并 detach store 引用，再释放 store_
    std::unique_ptr<AgentTaskToolRegistry> taskTools_;
    std::unique_ptr<DirectLlmClient> llm_;
    std::unique_ptr<AgentLoop> loop_;
    // 声明序契约：scheduler_ 必须在 loop_/llm_/store_ 之后——逆序析构下 Scheduler
    // 先亡，其 run 线程 join 期间被引用的 loop_/store_ 仍存活
    std::unique_ptr<Scheduler> scheduler_;
    std::shared_ptr<::core::ITool> statsTool_;
    // app.notify：构造函数注入 fallback（工作线程 → pendingNotices_ 线程安全入队）。
    // onStop 在 run 线程 join 之后注销/reset，避免工具回调碰到已析构的 this。
    std::shared_ptr<::core::ITool> notifyTool_;
    // hot.list：默认构造（defaultHotFetcher/defaultNow，生产走 platform::http + 系统时钟），
    // 缓存与限频在工具实例内自持，模块零附加状态。非破坏性只读工具，onStop 与其余
    // 自带工具同批注销。
    std::shared_ptr<::core::ITool> hotTool_;
    // app.now：本地时间快照（纯读、无状态），onStart 注册 / onStop 注销同批口径。
    std::shared_ptr<::core::ITool> nowTool_;
    // net.fetch：联网 GET 抓取（外部请求，仅 GET，10s 超时；单次调用语义，无重放/
    // 并发限制）。非破坏性只读，onStop 与其余自带工具同批注销。
    std::shared_ptr<::core::ITool> netTool_;
    // agent.runs：运行历史只读查询（need 219 F-02），onStart 注册 / onStop 注销同批口径。
    std::shared_ptr<::core::ITool> runsTool_;
    // 事件触发的 EventBus 订阅 token（ensureLlm 建 scheduler_ 时订阅三事件，emit 在
    // UI 主线程同步回调 → scheduler_->onEvent 轻入队）。RAII：onStop 清空即退订，
    // 不得漏——bus() 单例跨用例/跨生命周期共享（Task 1 concerns ④）
    std::vector<core::event::EventBus::Subscription> eventSubs_;

    // GitHub Sync 导入成功 → 置脏，compose 收割（置 tasksDirty_ 走既有重查路径）。
    // 导入线程同步回调里只碰这两个原子，不碰 UI 线程成员。闸 = 存活守卫：
    // onStop 先关闸再退订（退订拦不住 emit 已拷出的在途 handler）。
    std::atomic<bool> dbImportedDirty_{false};
    std::atomic<bool> dbImportHandlersEnabled_{false};
    core::event::EventBus::Subscription dbImportedSub_;
    // 外部 MCP 调用同步闸：stopping_ 在 onStop 首步置 true，mcpExecMu_ 护 startTaskFromMcp
    // 避免在 onStop join runs_ 之后仍向 runs_ 压入新线程；externalRunDirty_ 通知主线程开轮询
    std::atomic<bool> stopping_{false};
    std::atomic<bool> externalRunDirty_{false};
    std::mutex mcpExecMu_;

    // 任务是否有在跑 ActiveRun（未 done）。锁内判定、不外泄指针：ActiveRun 生命周期归
    // runs_（erase 即亡），裸指针逃出 runsMu_ 后再解引用就是 use-after-free——
    // 停止/查询面一律「锁内找到、锁内用完」，不把 ActiveRun* 带出锁边界
    bool hasActiveRun(int64_t taskId);
    // 通知出站队列每帧服务（debt541）：排空投递记账（worker → notifiedRunIds_）+
    // 队列非空且 worker 不在时补建（线程创建失败不丢通知，下一帧重试）。仅主线程调用
    void serviceNotifyQueue();
    // 懒建常驻 worker（队列非空才起）；创建失败返回 false，调用方留队下帧重试
    bool ensureNotifyWorker();
    // worker 主循环：FIFO 逐条消费；发送失败回队首重试（单条上限 kMaxNotifySendAttempts）
    void notifyWorkerLoop();
    // 停 worker（onStop/析构）：置停止、唤醒、join；剩余队列项直接丢弃（退出期 best-effort）
    void stopNotifyWorker();
    // 终态迁移入队（refreshData 检测侧）：有界队列（超限丢最旧），入队后立即尝试起 worker
    void enqueueRunEndNotification(int64_t runId, std::string title, std::string body);
    // bug211 线程创建失败的用户可见面：LOG_ERROR 之外把一条提示塞进待发应用级通知
    // 队列（装配层每帧 takeRunEndNotice → app::showAppNotice toast）。reason 进正文；
    // 同 kind 提示按 60s 节流，防帧驱动重试把同一句刷成 toast 洪泛
    void reportThreadSpawnFailure(const char* what, const std::string& reason);
    // run 线程表：主线程写；mutex 为纵深防御（现调用点全在主线程）
    std::mutex runsMu_;
    std::vector<std::unique_ptr<ActiveRun>> runs_;
    // 收尾写库失败的 runId（FinishFailureFn 回报，run 线程写）；判停必须排除，与 runs_ 同用 runsMu_
    std::set<int64_t> orphanedRunIds_;

    // 一次 OS 系统通知的待发项（debt541）：常驻单 worker 消费，不再按条新建线程——
    // MinGW CreateThread 资源紧张时线程创建失败曾导致通知静默丢弃。send 的授权检查
    // 在 macOS 未决期可阻塞 ≤1s，只在 worker 线程调用，不占 UI 主线程。
    // Notification 是值拷贝；attempts 只在 worker 侧（持有队内元素期间）读写
    struct NotifyJob {
        int64_t runId = 0;
        platform::notify::Notification notification;
        int attempts = 0;
    };
    std::mutex notifyQueueMu_;   // 保护下面队列与投递记账（主线程 + worker 共享）
    std::condition_variable notifyQueueCv_;
    std::deque<NotifyJob> notifyQueue_;
    // worker → 主线程的投递记账：成功投递（或重试耗尽）才入此表，主线程
    // serviceNotifyQueue 排空进 notifiedRunIds_——去重账只在投递有结论后记，失败项留队重试
    std::vector<int64_t> notifyDeliveredRunIds_;
    std::thread notifyWorker_;                  // 常驻单 worker（懒建；onStop/析构 join）
    bool notifyWorkerStop_ = false;             // 停止请求（持 notifyQueueMu_ 读写）
    bool notifySpawnErrorLogged_ = false;       // 持续创建失败只首条 ERROR，防帧驱动刷日志

    // compose 数据缓存（仅主线程读写）
    std::vector<AgentTaskRow> tasks_;
    // 按下集合（§10.0.1 hover 范式）：命中面压住卡底后，卡底自己再也拿不到 hover/press
    //（hover 全局唯一且只给最上层可交互元素），B1 三态材质要真的亮起来就得由命中面代报。
    // hover 显隐不走集合走 hoverHolder_（bug169 §8，见下）——集合语义在「低 z false
    // 晚于高 z true」的实证派发序下会被抹空，正是按钮间缝隙穿越闪没的根因。
    std::set<int64_t> pressedTaskIds_;
    // hover 持有者（bug169 §8 状态机）：hover 目标全局唯一 → 每卡只记「当前持有
    // 元素的槽位」（0=命中面 1..5=图标钮 6=启动钮）。enter 覆写持有者 + 清去抖账；
    // leave 仅在持有者=自己时移交（擦槽位 + 入 120ms 去抖账）——槽位互检挡掉陈旧
    // leave（坏序派发：低 z 的 false 晚于高 z 的 true）误清在域元素。
    std::map<int64_t, int> hoverHolder_;
    // 联合命中域离场去抖（bug169 §8）：leave 不立即隐藏，入账 now+120ms；期间任何
    // 域内 enter 清账。到期由 compose 收割（擦槽位）→ 操作组才降下。
    std::map<int64_t, int64_t> hoverHideDueMs_;
    std::map<int64_t, AgentRunRow> latestRuns_;     // taskId → 最近一次 run
    // 任务级「配置异常」缓存（taskId → 原因，仅非空入表）：纯函数判定（trigger_config.h，
    // 与 Scheduler 同源）。在 refreshData 里随任务列表算一次——不在每帧渲染里反复解析 JSON
    std::map<int64_t, std::string> taskTriggerProblems_;
    // 限次任务缓存（taskId → max_runs，仅 schedule / event 型入表；2026-10-17 加）：
    // 列表徽章与详情摘要的展示依据，同样随 refreshData 算一次。manual / resident 不入表
    // ——它们的 trigger_config 不被 Scheduler 消费，挂「一次性」徽章等于骗人
    std::map<int64_t, int> taskRunLimits_;
    // 池428 显示 MCP 工具列表偏好懒缓存（refreshData 清空；缺 id 判定侧再读，缺键=true）
    std::map<int64_t, bool> taskShowMcpTools_;
    // 详情弹窗 run 列表（每任务最近 5 次，refreshData 装载）
    std::map<int64_t, std::vector<AgentRunRow>> taskRuns_;
    std::optional<int64_t> detailTaskId_;           // 非空 = 弹窗打开
    std::optional<AgentTaskRow> detailTaskRow_;     // 配置摘要快照（getTask）
    std::optional<int64_t> selectedRunId_;          // 详情弹窗选中的 run（默认最近一次）
    std::vector<AgentMessageRow> detailMessages_;   // 选中 run 的消息
    // 展开全文的消息（按 seq 定位，切任务/切 run 清空）
    std::set<int64_t> expandedMsgSeqs_;
    // 执行记录卡错误原文原地展开集（按 runId 定位，随关窗/换任务清空，上限 ≤20）
    std::set<int64_t> expandedErrRunIds_;
    bool expandedSysPrompt_ = false;
    int64_t detailUiEpochTaskId_ = 0;
    // 消息卡按下集合（池162 果冻按压）：命中面 onPress/onRelease 维护，卡底每帧读出
    // scale 目标值（与任务卡 pressedTaskIds_ 同范式）
    std::set<int64_t> pressedMsgSeqs_;
    // 自动展开那条的 seq：目标变化才重设展开集，用户手动收起后不被刷新顶回来
    std::optional<int64_t> autoExpandedSeq_;
    // scrollView contentKey 版本号：展开/收起改变内容高，bump 触发重测（MeasureCache 按 key 缓存）
    uint64_t msgScrollVersion_ = 0;
    // 详情弹窗窄屏 tab（0=执行记录 1=运行详情；宽屏恒 0 不消费）。点时间线行自动切 1
    int detailTab_ = 0;
    // 详情弹窗配置头开合（覆盖式浮层 .config.scrim/.popover 随本位渲染，P3 起）
    bool configOpen_ = false;
    // 消息区开合（D6 默认折叠）：false 只画标题行 + `.msgs.hint`，不建 .msgscroll/
    // .msgs.body；展开时 applyDefaultMessageExpansion 降级为「展开态内规则」
    bool messagesOpen_ = false;
    // 页级复制 toast（spec D13，`agent.detail.toast`）：compose() 尾部最后绘制
    ui_kit::ToastState toast_;
    // 「可用工具」弹窗（池170）：开 = 页头钮/弹窗关闭面互斥切换；工具注册表快照
    // 同步装载（ensureToolsCache），打开即 forceReload
    bool toolsDialogOpen_ = false;
    std::vector<ToolInfo> toolsCache_;      // 注册表快照（惰性装载）
    bool toolsCacheLoaded_ = false;
    // 池170 v2 搜索/卡片态（全部仅主线程；弹窗每次打开重置）
    std::string toolsSearch_;                   // 搜索输入（空 = 全量）
    std::set<std::string> toolsExpandedNames_;  // 长文卡展开集（按工具名）
    std::string toolsHoverCard_;                // hover 中的长文卡（边框加深档每帧读）
    std::set<std::string> toolsPressedCards_;   // 按下中的长文卡（果冻 0.96 每帧读）
    bool toolsSearchFocusPending_ = false;      // Esc 清搜索后焦点回输入框（帧内消费）
    uint64_t toolsListVersion_ = 0;             // 展开/收起 bump → scrollView 重测
    // 任务弹窗：taskDialogOpen_ 控开关，editingTaskId_ 非空 = 编辑态，字段两态共用
    bool taskDialogOpen_ = false;
    int currentStep_ = 0;            // 当前步骤索引（0=基础 1=触发 2=指令 3=执行与安全）
    // 任务删除确认弹窗（E1）：非空 = 确认弹窗开着，值 = 待删任务 id（名字由 tasks_ 现查）
    std::optional<int64_t> deleteConfirmTaskId_;
    std::optional<int64_t> editingTaskId_;
    std::string editGoal_, editCron_, editSlot_, editError_;
    // UAT5 重设计：任务名称独立输入（TaskDef.name 一一对应）；空 = 保存时 deriveTaskName(goal)
    std::string editName_;
    // 闹钟时间草稿（严格 YYYY-MM-DD HH:MM，本地时区）。只在 trigger_type=once 时消费；
    // 其它类型保留草稿但不落库（切换类型后原样切回不丢用户输入）
    std::string editOnceAtText_;
    int editTriggerIdx_ = 0;      // 0=手动 1=定时 2=常驻 3=事件 4=每天 5=闹钟（kTriggerKeys 下标）
    int editIter_ = 10;
    bool editDestructive_ = false;
    // 池428：编辑弹窗草稿「显示可用 MCP 工具列表」（缺偏好回填 = true）
    bool editShowMcpTools_ = true;
    // 运行次数上限草稿（0 = 不限次数，缺省；>0 = 最多 N 次）。UI 目前只提供 1
    //（「只跑一次」开关），但草稿是整数：手改库/将来放开 N 次时编辑态能原样回写，
    // 不会被开关压回 1（往返不丢数据）
    int editMaxRuns_ = 0;
    // W4 C3 字段合并：editContextNote_ / editAutoNote_ 已移除（执行记忆并入系统提示词，
    // 自动记录固定开启），保留 systemPrompt 单字段；store/loop 读写链已清，DB 两列
    // （context_note/auto_note）删除归 W6
    std::string editSystemPrompt_;
    // 「事件」分支的勾选态（与 agent_module.cpp 的 kEventNames 一一对应；仅主线程）
    std::array<bool, 3> editEvents_{};
    bool editTriggerOpen_ = false;   // 触发类型下拉开合（UI 态）
    bool editSlotOpen_ = false;      // 模型槽位下拉弹层开合
    bool editCronTemplateOpen_ = false;   // cron 模板下拉弹层开合
    int editCronTemplateIdx_ = -1;        // 已选模板下标（-1=未选，显示 placeholder；手改 cron 时复位）
    // AI 草稿子弹窗态（全部仅主线程）：draftInput_ 跨开合保留（用户的话不因关窗丢失）；
    // 关闭子弹窗即 bump draftEpoch_（在途结果将作废），重开按 draftJob_ 存活如实显示生成中
    bool draftDialogOpen_ = false;
    std::string draftInput_;
    DraftPhase draftPhase_ = DraftPhase::Idle;
    std::string draftNotice_;    // Done：已预填字段摘要（+「请检查后点保存」）
    std::string draftWarnings_;  // Done：降级警告 + needsUserInput（空 = 不渲染）
    std::string draftError_;     // Failed：失败原因 / 输入校验错误（空 = 不渲染）
    std::mutex draftMu_;                        // 保护 draftJob_ 槽位本身的换入换出
    std::unique_ptr<DraftJob> draftJob_;        // 非空 = 有生成在途或待收割
    int draftEpoch_ = 0;                        // 会话代次（仅主线程写）
    // 预览行文案（空 = 不渲染）。合法 →「下次触发：<yyyy-MM-dd HH:mm>」；
    // 非法 → 校验文案（前置于保存期报错）；无匹配 →「一年内无触发时间」。
    std::string cronPreview_;
    bool cronPreviewIsError_ = false;   // 预览行配色：错误色 vs 次要文本色
    // 闹钟分支预览行：合法 →「将在 <yyyy-MM-dd HH:mm> 提醒（需应用运行；错过不补）」；
    // 非法 / 过去 → 错误文案（红色）。与 cronPreview_ 互斥渲染（同一行几何）
    std::string oncePreview_;
    bool oncePreviewIsError_ = false;
    // 页内错误行：弹窗之外动作失败唯一可见出口（弹窗内走 editError_）；下一次成功动作清
    std::string pageError_;
    // 已同步到页内错误行的 runId 集合。用来阻断**回弹**：用户清掉错误行后，只要那些
    // run 还是各自任务的最近一次 run，后续 refreshData 不得把同一份旧错误重新顶回来
    //（旧行为：见 pageError_ 为空即重新同步，粘到有新 run 为止）。
    // 为什么是集合而不是单个 id：多任务各有配置不可用时（A 的错展示 → 清除 → B 的错
    // 顶上），只记最后一个会让 A 的错在下一轮兜回来 —— 循环展示（用例
    // agent_ui_page_error_multi_task_order ③ 钉死）。
    // 有界性 = 任务数：每次 refreshData 按最新 run 表剪枝（任务再跑出新 run → 旧 id
    // 永不再匹配，留着只是无界增长 —— `notifiedRunIds_` 同款教训）。
    // 不在 onStop 清：换页回来也不该再弹用户已看过的旧错误。
    std::set<int64_t> pageErrorRunIds_;
    bool tasksDirty_ = false;   // onStart/写操作/markTasksDirtyForTest 置位 → 下帧重查
    bool uiPolling_ = false;    // 有 run 期间每帧跟进状态/消息，全终止后停

    // run 完成通知（refreshData 迁移检测）：上次轮询快照 + 已通知集合（同一 run 只通知一次）。
    // 通知经 pendingNotices_ 队列由装配层取走后发 app 级 toast（app::showAppNotice）——
    // 页内直发 toast 已删（页面无关，fix round 裁决）。
    std::map<int64_t, std::string> prevRunStatuses_;   // runId → status
    std::set<int64_t> notifiedRunIds_;
    // 冷启动兜底轻查询节流：lastRunFallbackSec_ = 上次执行时刻（unix 秒，0 = 从未查过——
    // 真实时刻不可能为 0）；计数供 runFallbackChecksForTest() 节流断言
    int64_t lastRunFallbackSec_ = 0;
    int64_t runFallbackChecks_ = 0;
    // 常规轮询 1s 闸（bug418）：lastRunPollSec_ = 上次常规刷新时刻（unix 秒，0 = 从未刷过）；
    // refreshCount_ 供测试断言；polledThisFrame_ = 装配层 pollRunEnd 本帧已接管刷新决策
    //（页内 compose 同帧不再重查，收敛 2×(N+2) 双刷；被 pollRunEnd 消费后复位）
    int64_t lastRunPollSec_ = 0;
    int64_t refreshCount_ = 0;
    bool polledThisFrame_ = false;
    // 任务级 run 汇总（详情弹窗摘要三卡）：writeVersion + 7d 窗口双键缓存；查询失败显形
    std::map<int64_t, AgentTaskRunSummary> runSummaries_;   // taskId → 聚合
    std::string runSummariesError_;
    uint64_t runSummariesSeenVersion_ = 0;
    bool runSummariesSeenVersionValid_ = false;   // false = 从未查过（首查强制）
    int64_t runSummariesSeenWindowStart_ = -1;    // 缓存键另一半：跨天无写入也必须重查
    // 详情弹窗「计划 vs 实际」缓存（previousCronMatch 禁逐帧回扫，spec §8.4）：
    // 键 = taskId+runId+startedAt+triggerType+triggerConfig，键不变零重算
    std::optional<RunPlanInfo> detailPlan_;
    std::string detailPlanKey_;
    // 详情弹窗「下一次」缓存（nextCronMatch 同禁逐帧回扫，spec §8.5）：
    // 键 = now 分钟 + taskId + 最近 run id/status；manual/event 等无回扫路径也走键判等
    std::optional<NextRunInfo> nextRunText_;
    int64_t nextRunMinute_ = -1;
    int64_t nextRunTaskId_ = 0;
    int64_t nextRunLatestRunId_ = 0;
    std::string nextRunLatestStatus_;
    // 详情消息读取失败显形（spec §10：红字「消息读取失败：…」，标题保留、不展示旧消息）
    std::string detailMessagesError_;
    // 待发通知队列（title, message）：唯一生产者 = app.notify 工具的系统通知失败降级
    // （AgentLoop 工作线程，构造接线处），takeRunEndNotice 取走即清；同帧多条按到达
    // 序入队；app 通道 toast 单实例，后发顶替先发（接受）。run-end 迁移不入队
    // （bug161 去双重：run 结束只走 OS 系统通知通道）。生产者在工作线程、消费者在
    // UI 线程，故读写都必须持锁；锁内只碰队列，不回调外部代码。
    std::mutex pendingNoticesMu_;
    std::vector<std::pair<std::string, std::string>> pendingNotices_;

    // 通知授权只请求一次（跨 onStop/onStart 也不重复弹框；系统对已决定状态本就幂等）
    bool notificationAuthorizationRequested_ = false;

    // bug211 线程创建失败提示的节流账：上次投递时刻（unix 秒，0 = 从未投递）。
    // serviceNotifyQueue 每帧重试创建 worker，持续失败时每帧都会走
    // reportThreadSpawnFailure——不节流会把同一句 toast 刷成洪泛
    int64_t lastSpawnFailureNoticeSec_ = 0;

    // 重入幂等守卫：double-onStart = no-op（防重复注册工具 / 重建服务）；未启动的 off = no-op
    bool started_ = false;
    // 「无配置来源」WARN 去重（惰性解析会从每帧 compose 触发）
    bool llmMissingWarned_ = false;
};

} // namespace module::agent
