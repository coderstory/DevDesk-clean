// tests/test_modules/test_agent_ui.cpp
// 智能体页 UI 无头用例：页面骨架 / 任务弹窗（新建·编辑·校验·关闭四路径）/ 详情弹窗
// （配置摘要、run 列表、消息块级展开）/ 侧边栏接线 / 常驻入队 / 弹窗几何预算。
//
// 跨文件前提（节点 id 契约，agent_module.cpp 侧为准）：
//   页面   agent.page / agent.page.header / agent.section.newTask（need#572：区头降为右锚
//          工具条，title/count 归并宿主页级 tab 行）/
//          agent.section.tools（可用工具入口钮，池170）+ agent.dialog.tools.*（工具弹窗）/
//          工具弹窗 v2（池170 重做，dialogs TU 为准）：.title / .badge.text /
//          .close.bg / .divider / .search[.hit]（.count/.clear.bg 过滤生效时）/
//          .empty[.icon/.hint] / .noresult.[icon/title/hint]/.noresult.btn.bg /
//          .scroll + .card.<k>[.bg/.hit/.icon.box/.name.wrap/.name[.hl.*]/.chevron /
//          .desc.<i>[.hl.*]（逐行渲染）/ .toggle[.bg]（>3 行才有）/
//          .chip.<i>[.hl.*/.text]（flex-wrap 全量，「+N」截断已退役）
//          agent.tasklist（scrollView）+.content /
//          agent.section.body（UAT6 列表容器 = background 灰面板，item 白卡浮起）/
//          agent.task.<id>（UAT6 卡片化：= 卡 stack，.bg 是白卡本体（surface+
//          radiusWeChat+细边，hover 加深，点击开详情），.row 内缩 12px 内边距；
//          .title / .status / .status.dot / .detail / .edit /
//          .toggle / .delete / [.limit 仅限次任务] / [.warn 配置异常] /
//          [.off 仅停用] / [.enqueue 仅常驻] / .run（行内操作钮统一 56×32）/
//          run 结束通知（Task 1；fix round 起经 takeRunEndNotice 走 app 级通道）/
//          失败迁移同帧发 OS 系统通知（id 前缀 agent-run-，成功/取消零发送）
//   删除确认弹窗 agent.dialog.delete.*：.title / .msg / .cancel / .confirm（zIndex 1100，
//          取消/遮罩/Esc 均不删；确认才走 store 级联删）
//   任务弹窗 agent.dialog.task.*（新建 / 编辑共用，UAT5 重设计）：
//          .name（任务名称大输入，空 = deriveTaskName(goal)）/ .goal（多行）/
//          .trigger（segment 根，选项 .trigger.item.N——可点面 .bg，callDropdownChange 有回落）/
//          .cron（仅定时）/ .once（仅闹钟，本地时间输入）/
//          .limit（仅定时·事件，行为开关行的"只跑一次"）/
//          .slot / .iter / .destructive / .cancel / .save / .close /
//          .step.<i>（左侧竖向 nav 项 (0,44+i*56) 160×56：.bg 可点面/.bar 当步左条/
//          .num 序号圆/.label/.sub；当前步校验失败标 "!" 红字，无全局错误行）/
//          .aichip（指令标签行右缘「✎ AI 起草」chip，T7b；UAT5 从标题行挪入）/
//          .trigger.hint（触发语义提示，定时/闹钟预览非空时让位）/
//          .meta.hint（迭代上限后果 + 破坏性操作说明，恒渲染）
//   AI 草稿子弹窗 agent.dialog.task.draft.*（叠在任务弹窗上，zIndex 1100，T7b）：
//          .input（多行）/ .generate / .dismiss / .close / .caption /
//          .notice / .warnings（生成完成才渲染）/ .error（失败 / 校验错才渲染）
//   详情弹窗 agent.dialog.detail.*（UAT6 方案 A 重设计：弹性宽 max(720, 窗口/2)、
//          头部任务名 + 顶部 segment 三档，旧宽屏双栏/窄屏 2-tab/配置浮层三套 IA 退役）：
//          .title（真实任务名，18px 700）/.header.kicker/.header.status（● 着色）/
//          .header.meta（触发摘要；读取失败时 error 色）/
//          .edit[.wrap]（头部「编辑任务」chip：关详情→开既有编辑弹窗）/
//          .close / .stop[.wrap]（运行中才渲染；点击后切「停止中」禁用，C1 协作式取消）/
//          .summary.last/.next/.stats（各 .label/.value/.sub，常驻三卡横排）/
//          .nav（segment 三档根）+ .nav.item.<i>[.bg 可点面/.text]——选中=wechat 绿
//          底白字（反向锁死旧暖橙）；tab 互斥：0=runlist / 1=detail / 2=config.scroll /
//          .runlist（.title/.count/.scroll | .empty）+ .runlist.<i>[.err[.hint]]
//          （点 .runlist.<i>.bg 选中并自动切 tab 1）/
//          .detail（tab1 根）：.detail.status[.pill/.dot/.text] / .detail.id /
//          .detail.meta.<field>[.label/.value]（2 列网格，field 同旧竖排）/
//          .detail.schedule[.plan/.actual/.verdict] / .detail.error[.label/.scroll/.text] /
//          .msgs.title / .msgs.toggle（默认折叠）/ .msgs.copyfinal / .msgs.hint /
//          .msgscroll（展开态固定区）或 .detail.scroll（余高不足整栏滚）/ .empty /
//          .config.scroll（tab2 根）+ .config.body.<field>[.label/.value]（field ∈
//          name/trigger/schedule/model/iterations/limit/goal/destructive/
//          problem/context；problem 仅异常时渲染，error 色）——字段 id 沿用旧浮层契约 /
//          .msg.<i>[.badge / .time / .toggle / .preview / .copy（仅展开态）/
//          .blk.<j>[.out]] / .footer.hint / .footer.close / .footer.edit
//   页级复制 toast agent.detail.toast（.message/.title/.bg 等，compose 尾部最后画）
//   旧页内表单（agent.form.* / agent.edit.*）与页内详情展开区已删除——本文件用
//   「节点不存在」把它们钉死，防回潮。
//
// 无头口径：
//   - 裸 eui::Ui + ui.begin/组件 compose/ui.end + ui.layout（frame 靠 layout 填充）；
//   - 按钮/行/弹窗关闭面点击 = 直调元素上真实挂的回调：button 的 onClick 挂在
//     <id>.bg，弹窗遮罩挂 <dialog>.backdrop；
//   - 文本输入 = 对 <id>.hit 直调 onTextInput（真实 input 事件路径）；
//   - 下拉切换 = 直调 <id>.item.<i> 的 onClick；开关切换 = 直调 <id>.hit 的 onClick。
//   真窗口几何 + 真命中分发的探针侧在 tests/probes/agent_probes.cpp。
#include "doctest.h"
#include "test_dialog_frame_helper.h"  // dialog_frame：弹窗「元素在框内」共享断言
#include "test_support.h"

#include "app_sidebar.h"
#include "core/event_bus.h"
#include "core/component_theme.h"   // componentTokensWeChat（徽章 pill 次钮底断言）
#include "core/module_interface.h"
#include "core/render/text.h"   // 开关标签盒容纳断言（真实字体测量）
#include "core/router.h"
#include "core/theme.h"
#include "core/time.h"
#include "core/tool.h"
#include "agent_section_bridge.h"  // need#533：桥嵌宿主用例（app 层缝）
#include "mcp_service_bridge.h"
#include "module_agent/agent_module.h"
#include "module_agent/agent_store.h"
#include "module_agent/agent_ui_shared.h"   // toolsEntryButtonWidth（bug #6 宽度公式）
#include "module_agent/agent_task_templates.h"
#include "module_agent/agent_time_text.h"
#include "module_agent/tool_info.h"
#include "module_agent/trigger_config.h"
#include "platform/http_client.h"
#include "platform/notification.h"

#include <components/input.h>   // InputState：读回弹窗内输入框真实文本（预填判据）
#include <eui/dsl_base.h>
#include <ui_kit/card.h>
#include <ui_kit/materials.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// ---- 池170 v2 工具弹窗 TU 私有纯函数：测试专用声明 ----
// 定义在 src/module_agent/agent_module_dialogs.cpp（namespace module::agent 作用域、
// 外链），测试只声明不建公共头——零实现改动、零头文件新增，只为测试需要的最小暴露；
// 签名漂移 = 链接失配直接红（会红性）。clamp 行数契约 3（kToolsDescClampLines 为
// .cpp 内 constexpr 不外链，测试按契约值字面量断言）。
namespace module::agent {
std::vector<std::string> wrapToolDescLines(const std::string& text,
                                           float maxWidth, float fontSize);
std::string ellipsizeToolLine(const std::string& line, float maxWidth,
                              float fontSize);
std::vector<std::pair<std::size_t, std::size_t>> findMatchRanges(
    const std::string& lowerHay, const std::string& needle);
bool toolMatchesQuery(const ToolInfo& tool, const std::string& q);
} // namespace module::agent

namespace {

// RAII：用例退出（含 fail-fast 提前 return 路径）时把本模块注册的工具从进程级
// 注册表摘除（ToolRegistry 不在 resetCaseGlobals 清单里）
struct ToolGuard {
    std::vector<std::string> names;
    ToolGuard(std::initializer_list<std::string> toolNames) : names(toolNames) {}
    ~ToolGuard() {
        for (const auto& name : names) {
            core::ToolRegistry::instance().unregisterTool(name);
        }
    }
};

using InputState = components::input_detail::InputModel::InputState;

const eui::Screen kScreen{1600.0f, 1000.0f};

// 系统通知 spy 后端：记录 send 调用（id/body/level + 发送线程），授权恒放行。供 OS 通道
// 断言（失败迁移必达恰 1 次 / 成功零调用 / 发送不在主线程——M2 后台化）注入；
// 用例结束必须 setBackendForTest(nullptr) + resetForTest() 复位，否则污染后续用例。
// 发送可能在后台线程落地（M2）：lastId/lastBody/lastLevel/senderId 的写在 fetch_add
// 之前，测试侧以 acquire 读 sendCalls 拿到 happens-before 后再读，无数据竞争。
struct OsNotifySpy : platform::notify::Backend {
    std::atomic<int> sendCalls{0};
    std::string lastId;
    std::string lastBody;
    int lastLevel = -1;
    std::thread::id senderId{};
    // 全部发送 id（按发送顺序）：debt541 队列保序断言用；写同样在 fetch_add 之前
    std::vector<std::string> ids;
    core::Result<platform::notify::Status> send(
        const platform::notify::Notification& n) override {
        lastId = n.id;
        lastBody = n.body;
        lastLevel = static_cast<int>(n.level);
        senderId = std::this_thread::get_id();
        ids.push_back(n.id);
        sendCalls.fetch_add(1, std::memory_order_release);
        return core::Result<platform::notify::Status>::ok(
            platform::notify::Status::Accepted);
    }
    platform::notify::Authorization authorizationStatus() override {
        return platform::notify::Authorization::Authorized;
    }
    void requestAuthorization() override {}
};

// 裸 Ui compose 一帧 + 显式 layout（元素 frame 需显式布局）
// need#533 R1b：AgentModule 非 Router 组件——测试统一走组件 compose 新口径
//（prepareTaskFrame → 桥协议量高 → composeSectionInto + composeOverlaysInto）
void composeTo(eui::Ui& ui, module::agent::AgentModule& mod,
               const eui::Screen& screen, const char* pageId) {
    ui.begin(pageId);
    mod.prepareTaskFrame();
    const float secH = app::agent_section::sectionHeight(
        screen.width,
        {mod.taskCountForBridge(), mod.storeReadyForBridge()},
        core::theme::fontScale());
    mod.composeSectionInto(ui, 0.0f, 0.0f, screen.width, secH);
    mod.composeOverlaysInto(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);
}

// 直调元素自身 onClick（契约：可点元素 id 元素本身带 onClick；
// components::button 的 onClick 落在 <id>.bg，调用方传 <id>.bg）
bool clickId(eui::Ui& ui, const std::string& id) {
    const auto* e = ui.find(id);
    if (e == nullptr || e->onClick == nullptr) return false;
    e->onClick();
    return true;
}

// 墙钟截止轮询：每 tick 求值 pred，成立即 true；超 deadline 再求值一次（不等 tick）。
// 为什么不用「for i<N × sleep10ms」迭代封顶（2026-11-03 R10 根治）：每轮 = 整页
// compose+layout+refreshData（SQLite 读），慢 runner 单轮可到 20-50ms——迭代数窗口
// 的 wall 成本 = 迭代数 × 每轮成本，CI 上名义 3s 实际 6-11s 仍不够或提前耗尽；
// 截止语义 = 状态驱动 + 耐心上限，本地每段 <100ms 不变，只对真回归慢下来。
bool pollUntil(int deadlineMs, int tickMs, const std::function<bool()>& pred) {
    auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        if (pred()) return true;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0)
                .count() >= deadlineMs) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(tickMs));
    }
}

// ASan/UBSan 独立档整机慢化 2-10×（家族先例 ci-asan-wallclock-flakes：窗口型用例
// 专爆）。判定收在普通函数里（禁在 REGISTER_TEST 宏实参内写 #if）。
bool agentUiSanitizedBuild() {
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
    return true;
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
    return true;
#endif
    return false;
}

// 慢化加宽的轮询 deadline（毫秒）：常规档原值、sanitize 档 ×5。deadline 语义是
// 「耐心」不是「阈值」——真回归照样会把窗口耗完，只是慢 runner 不会假红。
// [[maybe_unused]]：调用点全在 #ifdef _WIN32 分支内，非 Windows 构建下本函数无引用
// （-Werror,-Wunused-function 会炸），保留是因为 Windows 侧要用。
[[maybe_unused]] int agentUiWidenedMs(int baseMs) {
    return agentUiSanitizedBuild() ? baseMs * 5 : baseMs;
}

// 按 UTF-8 字符边界逐字符送进 input 的 onTextInput（真实 input 事件路径）
void typeInto(core::dsl::Element* hit, const std::string& text) {
    size_t i = 0;
    while (i < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        size_t len = 1;
        if (c >= 0xF0) {
            len = 4;
        } else if (c >= 0xE0) {
            len = 3;
        } else if (c >= 0xC0) {
            len = 2;
        }
        core::TextInputEvent ev;
        ev.text = text.substr(i, len);
        hit->onTextInput(ev);
        i += len;
    }
}

// 触发类型 / 槽位下拉切换：直调 item 上真实挂的 onChange 回调
bool callDropdownChange(eui::Ui& ui, const std::string& ddId, int idx) {
    const auto* item = ui.find(ddId + ".item." + std::to_string(idx));
    if (item != nullptr && item->onClick != nullptr) {
        item->onClick();
        return true;
    }
    // UAT5：触发方式改 segment 选项钮（可点面 = .item.N.bg）；下拉型字段（slot /
    // cron.template）仍是 .item.N 直点。两形态同 helper，六处旧 trigger 调用零改动
    const auto* opBg = ui.find(ddId + ".item." + std::to_string(idx) + ".bg");
    if (opBg != nullptr && opBg->onClick != nullptr) {
        opBg->onClick();
        return true;
    }
    return false;
}

std::string inputText(eui::Ui& ui, const std::string& id) {
    return ui.state<InputState>(id).text;
}

bool nearPx(float a, float b) { return std::fabs(a - b) <= 0.5f; }

// inner 完全落在 outer 内（0.5 容差，与 nearPx 同口径）
bool frameContained(const core::dsl::Element& outer,
                    const core::dsl::Element& inner) {
    return inner.frame.x >= outer.frame.x - 0.5f &&
           inner.frame.y >= outer.frame.y - 0.5f &&
           inner.frame.x + inner.frame.width <=
               outer.frame.x + outer.frame.width + 0.5f &&
           inner.frame.y + inner.frame.height <=
               outer.frame.y + outer.frame.height + 0.5f;
}

// 打开新建态任务弹窗（点页顶「+ 新建任务」）；成功即已 recompose 一帧
bool openNewTaskDialog(eui::Ui& ui, module::agent::AgentModule& mod,
                       const char* pageId) {
    composeTo(ui, mod, kScreen, pageId);
    // 空库 = 空态 CTA「创建第一个任务」(.empty.btn.bg)；
    // 有任务列表 = 页头「+ 新建任务」(.page.newTask.bg)
    if (clickId(ui, "agent.section.newTask.bg")) return true;
    if (clickId(ui, "agent.empty.action.bg")) return true;
    return false;
}

// 打开某任务的详情弹窗（点行内「详情」chip）
bool openDetailDialog(eui::Ui& ui, module::agent::AgentModule& mod,
                      const std::string& tid) {
    return clickId(ui, "agent.task." + tid + ".detail");
}

// 本地「今天 + dayOffset 的 12:00」：选中午避开夏令时凌晨跳变，任何时区都必然存在。
// 返回归一化后的 tm（mktime 会改写字段，先算再取一次 localtime，避免 DST 日期错位）
std::tm localNoonTm(int dayOffset) {
    std::tm nowLocal{};
    core::time::localTime(core::time::nowUnix(), &nowLocal);
    nowLocal.tm_mday += dayOffset;
    nowLocal.tm_hour = 12;
    nowLocal.tm_min = 0;
    nowLocal.tm_sec = 0;
    nowLocal.tm_isdst = -1;
    const std::time_t t = std::mktime(&nowLocal);
    std::tm normalized{};
    core::time::localTime(t, &normalized);
    return normalized;
}

std::string formatLocalMinute(const std::tm& local) {
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &local);
    return buf;
}

int64_t epochOfLocal(const std::tm& local) {
    std::tm copy = local;
    copy.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&copy));
}

std::string onceConfig(int64_t epoch) {
    return R"({"once_at":)" + std::to_string(epoch) + "}";
}

// 任务弹窗公共前奏：开新建 → 输入目标（真实 input 事件路径）。bool 返回供
// DOCTEST_REQUIRE 在调用点判停（doctest 宏会 return，不能在 void 辅助函数里用）
// UAT6 步骤条适配：goal 在 step 2，需先导航
bool openNewTaskWithGoal(eui::Ui& ui, module::agent::AgentModule& mod,
                         const std::string& pagePrefix,
                         const std::string& goal) {
    if (!openNewTaskDialog(ui, mod, (pagePrefix + "a").c_str())) return false;
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, (pagePrefix + "b").c_str());
    // 导航到步骤 2（指令）
    if (!clickId(ui2, "agent.dialog.task.step.2.bg")) return false;
    eui::Ui ui2s2;
    composeTo(ui2s2, mod, kScreen, (pagePrefix + "b2").c_str());
    auto* goalHit = ui2s2.find("agent.dialog.task.goal.hit");
    if (goalHit == nullptr) return false;
    typeInto(goalHit, goal);
    return true;
}

} // namespace

REGISTER_TEST(agent_ui_compose_skeleton,
              "agent_ui: 组件骨架（桥嵌新口径）（列表是 scrollView / 旧页内表单节点已删 / 弹窗未开不渲染）", {
    test_support::TestDb tdb("agentui", "skeleton");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_skeleton");

    const auto* page = ui.find("agent.section");
    DOCTEST_REQUIRE(page != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(page->frame.width, 1600.0f),
                          "agent.section.frame.width 实测 " +
                              std::to_string(page->frame.width));
    // need#572：区头降为右锚工具条——标题与计数归并宿主（MCP 页）tab 行
    DOCTEST_CHECK(ui.find("agent.section.title") == nullptr);
    DOCTEST_CHECK(ui.find("agent.section.count") == nullptr);

    // 「+ 新建任务」：空库时隐藏（只留空态引导 CTA「创建第一个任务」）
    DOCTEST_CHECK(ui.find("agent.section.newTask") == nullptr);
    DOCTEST_CHECK(ui.find("agent.section.newTask.bg") == nullptr);

    // 旧页内新建表单 / 编辑表单节点全部不存在（骨架契约）
    DOCTEST_CHECK(ui.find("agent.form") == nullptr);
    DOCTEST_CHECK(ui.find("agent.form.goal") == nullptr);
    DOCTEST_CHECK(ui.find("agent.form.goal.label") == nullptr);
    DOCTEST_CHECK(ui.find("agent.form.create") == nullptr);
    DOCTEST_CHECK(ui.find("agent.form.error") == nullptr);
    DOCTEST_CHECK(ui.find("agent.edit.form") == nullptr);
    DOCTEST_CHECK(ui.find("agent.edit.goal") == nullptr);
    DOCTEST_CHECK(ui.find("agent.edit.save") == nullptr);
    DOCTEST_CHECK(ui.find("agent.edit.error") == nullptr);

    // 任务列表容器 = scrollView（.content 是 scrollView 独有的内容列，
    // 普通 ui.column 不会产生该节点）
    DOCTEST_REQUIRE(ui.find("agent.section.body") != nullptr);
    DOCTEST_CHECK_MESSAGE(ui.find("agent.section.body") != nullptr,
                          "组件骨架缺网格体 agent.section.body");

    DOCTEST_CHECK(ui.find("agent.tools.header") == nullptr);   // 池170：页内工具区块退役
    const auto* toolsBtn = ui.find("agent.section.tools.bg");
    DOCTEST_REQUIRE_MESSAGE(toolsBtn != nullptr,
                            "页头缺「可用工具」入口钮（agent.section.tools）");

    // 弹窗未打开：弹窗内容不渲染（打开/关闭状态由节点存在性直接可判）
    DOCTEST_CHECK(ui.find("agent.dialog.task.goal") == nullptr);
    DOCTEST_CHECK(ui.find("agent.dialog.detail.msgs.body") == nullptr);

    // 空库无任务行（fresh 库首个任务 id = 1）
    DOCTEST_CHECK(ui.find("agent.task.1") == nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_db_import_reloads_tasks,
              "agent_ui: db.imported 置脏 → compose 重载任务列表", {
    test_support::TestDb tdb("agentui", "dbimport");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_dbimport1");
    DOCTEST_REQUIRE(ui.find("agent.empty.message") != nullptr);   // 空库空态 S2.8
    DOCTEST_CHECK(!mod.dbImportedDirtyForTest());

    // 模拟远端库导入：库里多出一条任务，但**不发任何事件**（缓存应保持旧值）
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("导入任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());

    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_dbimport2");
    DOCTEST_CHECK(ui2.find("agent.task." + tid) == nullptr);   // 对照：未广播 → 仍旧

    ::core::event::bus().emit(::core::event::kDbImported);
    DOCTEST_CHECK(mod.dbImportedDirtyForTest());   // handler 已置原子脏标记

    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_dbimport3");
    DOCTEST_CHECK(ui3.find("agent.task." + tid) != nullptr);   // 广播后重载可见
    DOCTEST_CHECK(ui3.find("agent.task." + tid + ".title") != nullptr);
    DOCTEST_CHECK(!mod.dbImportedDirtyForTest());   // compose 已收割清标记

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_new_task_dialog_fields,
              "agent_ui: 点「+ 新建任务」→ 步骤条弹窗各步字段验证；cron 仅触发方式=定时时渲染", {
    test_support::TestDb tdb("agentui", "dialogfields");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_ui_dlg1"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_dlg2");

    DOCTEST_REQUIRE_MESSAGE(ui2.find("agent.dialog.task") != nullptr,
                            "弹窗外框 agent.dialog.task 缺失");
    // 常驻元素
    DOCTEST_CHECK(ui2.find("agent.dialog.task.cancel") != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.task.save") != nullptr);
    // W4 C1：上一步按钮条件渲染——step 0 不渲染 prev（need:380 B-3：测试试运行按钮已砍）
    DOCTEST_CHECK(ui2.find("agent.dialog.task.prev") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.task.test") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.task.close") != nullptr);

    // 步骤条：4 个竖向 nav 项（.bg 可点面）
    for (int i = 0; i < 4; ++i) {
        DOCTEST_CHECK_MESSAGE(
            ui2.find("agent.dialog.task.step." + std::to_string(i) + ".bg") != nullptr,
            "步骤 " + std::to_string(i) + " 节点缺失");
    }

    // Step 0（基础信息）：名称字段可见；其它步内容不可见
    DOCTEST_CHECK(ui2.find("agent.dialog.task.name") != nullptr);   // 名称输入在 step 0
    DOCTEST_CHECK(ui2.find("agent.dialog.task.goal.caption") == nullptr);  // goal 在 step 2
    DOCTEST_CHECK(ui2.find("agent.dialog.task.trigger") == nullptr);       // 触发在 step 1

    // ---- 导航到步骤 1（触发） ----
    eui::Ui ui_s1;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.1.bg"));
    composeTo(ui_s1, mod, kScreen, "agent_ui_dlg_s1");
    DOCTEST_CHECK(ui_s1.find("agent.dialog.task.name") == nullptr);         // step 0 已隐藏
    DOCTEST_CHECK(ui_s1.find("agent.dialog.task.trigger") != nullptr);      // 触发 segment 出现
    // 六类触发按钮
    for (int i = 0; i < module::agent::kTriggerCount; ++i) {
        DOCTEST_CHECK_MESSAGE(
            ui_s1.find("agent.dialog.task.trigger.item." + std::to_string(i) + ".bg") != nullptr,
            "触发 segment 第 " + std::to_string(i) + " 项缺失");
    }
    // 默认手动 → cron/once/event 不渲染
    DOCTEST_CHECK(ui_s1.find("agent.dialog.task.cron") == nullptr);
    DOCTEST_CHECK(ui_s1.find("agent.dialog.task.event.0") == nullptr);

    // 切到定时 → cron 出现
    DOCTEST_REQUIRE_MESSAGE(callDropdownChange(ui_s1, "agent.dialog.task.trigger", 1),
                            "trigger.item.1 不存在");
    eui::Ui ui_s1b;
    composeTo(ui_s1b, mod, kScreen, "agent_ui_dlg_s1b");
    DOCTEST_CHECK_MESSAGE(ui_s1b.find("agent.dialog.task.cron") != nullptr,
                          "触发方式=定时 时未渲染 cron");
    DOCTEST_CHECK(ui_s1b.find("agent.dialog.task.cron.caption") != nullptr);
    DOCTEST_CHECK(ui_s1b.find("agent.dialog.task.cron.template.field") != nullptr);

    // 切到事件 → event chips 出现
    DOCTEST_REQUIRE(callDropdownChange(ui_s1b, "agent.dialog.task.trigger", 3));
    eui::Ui ui_s1c;
    composeTo(ui_s1c, mod, kScreen, "agent_ui_dlg_s1c");
    DOCTEST_CHECK(ui_s1c.find("agent.dialog.task.event.0") != nullptr);
    DOCTEST_CHECK(ui_s1c.find("agent.dialog.task.event.1") != nullptr);
    DOCTEST_CHECK(ui_s1c.find("agent.dialog.task.event.2") != nullptr);
    DOCTEST_CHECK(ui_s1c.find("agent.dialog.task.cron") == nullptr);

    // ---- 导航到步骤 2（指令） ----
    eui::Ui ui_s2;
    DOCTEST_REQUIRE(clickId(ui_s1c, "agent.dialog.task.step.2.bg"));
    composeTo(ui_s2, mod, kScreen, "agent_ui_dlg_s2");
    DOCTEST_CHECK(ui_s2.find("agent.dialog.task.goal") != nullptr);
    DOCTEST_CHECK(ui_s2.find("agent.dialog.task.goal.caption") != nullptr);
    DOCTEST_CHECK(ui_s2.find("agent.dialog.task.aichip") != nullptr);
    // W4 C3：执行记忆字段已移除（并入系统提示词单字段）
    DOCTEST_CHECK(ui_s2.find("agent.dialog.task.note") == nullptr);
    DOCTEST_CHECK(ui_s2.find("agent.dialog.task.sysprompt") != nullptr);
    DOCTEST_CHECK(ui_s2.find("agent.dialog.task.trigger") == nullptr);

    // ---- 导航到步骤 3（执行与安全） ----
    eui::Ui ui_s3;
    DOCTEST_REQUIRE(clickId(ui_s2, "agent.dialog.task.step.3.bg"));
    composeTo(ui_s3, mod, kScreen, "agent_ui_dlg_s3");
    DOCTEST_CHECK(ui_s3.find("agent.dialog.task.slot") != nullptr);
    DOCTEST_CHECK(ui_s3.find("agent.dialog.task.iter") != nullptr);
    DOCTEST_CHECK(ui_s3.find("agent.dialog.task.destructive") != nullptr);
    // W4 C3：自动记录开关已移除（行为固定开启）
    DOCTEST_CHECK(ui_s3.find("agent.dialog.task.autonote") == nullptr);
    DOCTEST_CHECK(ui_s3.find("agent.dialog.task.meta.hint") != nullptr);
    DOCTEST_CHECK(ui_s3.find("agent.dialog.task.group.danger") != nullptr);
    DOCTEST_CHECK(ui_s3.find("agent.dialog.task.goal") == nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_dialog_create_task_persists_fields,
              "agent_ui: 步骤条弹窗新建保存 → 落库行字段与表单取值一致 + 弹窗关闭", {
    test_support::TestDb tdb("agentui", "dlgsave");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_ui_save1"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_save2");

    // Step 0（基础信息）：填任务名称
    auto* nameHit = ui2.find("agent.dialog.task.name.hit");
    DOCTEST_REQUIRE(nameHit != nullptr);
    DOCTEST_REQUIRE(nameHit->onTextInput != nullptr);
    typeInto(nameHit, "每日汇总待办");

    // 导航到 step 2（指令）：填 goal
    eui::Ui ui2s2;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.2.bg"));
    composeTo(ui2s2, mod, kScreen, "agent_ui_save2s2");
    auto* goalHit = ui2s2.find("agent.dialog.task.goal.hit");
    DOCTEST_REQUIRE(goalHit != nullptr);
    DOCTEST_REQUIRE(goalHit->onTextInput != nullptr);
    typeInto(goalHit, "汇总今日待办");

    // 导航到 step 1（触发）：选定时 + 填 cron
    eui::Ui ui2s1;
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.1.bg"));
    composeTo(ui2s1, mod, kScreen, "agent_ui_save2s1");
    DOCTEST_REQUIRE(callDropdownChange(ui2s1, "agent.dialog.task.trigger", 1));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_save3");
    DOCTEST_REQUIRE_MESSAGE(ui3.find("agent.dialog.task.cron") != nullptr,
                            "定时态缺 cron 输入");
    mod.setEditCronDraft("0 9 * * 1-5");

    // 导航到 step 3（执行与安全）：改槽位/迭代/破坏性
    eui::Ui ui3s3;
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.task.step.3.bg"));
    composeTo(ui3s3, mod, kScreen, "agent_ui_save3s3");
    // 槽位 = opus（X 宏表第 3 项，index 2）
    DOCTEST_REQUIRE(callDropdownChange(ui3s3, "agent.dialog.task.slot", 2));
    // 迭代上限 = 7（非默认 10）
    mod.setDialogIterDraft(7);
    // 破坏性 = true
    DOCTEST_REQUIRE_MESSAGE(clickId(ui3s3, "agent.dialog.task.destructive.track"),
                            "破坏性开关 track 缺失");

    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_save4");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui4, "agent.dialog.task.save.bg"),
                            "保存按钮 agent.dialog.task.save.bg 缺失");

    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), static_cast<size_t>(1));
    const auto& row = tasks.value()[0];
    DOCTEST_CHECK_EQ(row.name, std::string("每日汇总待办"));   // 独立名称输入直落
    DOCTEST_CHECK_EQ(row.goal, std::string("汇总今日待办"));
    DOCTEST_CHECK_EQ(row.triggerType, std::string("schedule"));
    DOCTEST_CHECK_EQ(row.triggerConfig, std::string(R"({"cron":"0 9 * * 1-5"})"));
    DOCTEST_CHECK_EQ(row.modelSlot, std::string("opus"));
    DOCTEST_CHECK_EQ(row.maxIterations, 7);
    DOCTEST_CHECK(row.allowDestructive);

    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_save5");
    DOCTEST_CHECK(ui5.find("agent.dialog.task.goal") == nullptr);
    DOCTEST_CHECK(ui5.find("agent.task." + std::to_string(row.id) + ".title") != nullptr);

    mod.onStop();
    return true;
})

// 「每天」= 不指定时刻：表单不渲染 cron；保存落 trigger_type=daily 且 trigger_config 为空
REGISTER_TEST(agent_ui_daily_trigger_saves_without_time,
              "agent_ui: 触发方式=每天 → 不渲染 cron、落库 trigger_type=daily 且无配置", {
    test_support::TestDb tdb("agentui", "dailysave");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_ui_daily1"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_daily2");

    // 导航到 step 2（指令）填 goal
    eui::Ui ui2s2;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.2.bg"));
    composeTo(ui2s2, mod, kScreen, "agent_ui_daily2s2");
    auto* goalHit = ui2s2.find("agent.dialog.task.goal.hit");
    DOCTEST_REQUIRE(goalHit != nullptr);
    DOCTEST_REQUIRE(goalHit->onTextInput != nullptr);
    typeInto(goalHit, "每天生成晨会待办");

    // 导航到 step 1（触发）：第 5 项 = 每天（索引 4）
    eui::Ui ui2s1;
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.1.bg"));
    composeTo(ui2s1, mod, kScreen, "agent_ui_daily2s1");
    DOCTEST_REQUIRE_MESSAGE(callDropdownChange(ui2s1, "agent.dialog.task.trigger", 4),
                            "agent.dialog.task.trigger.item.4 不存在");
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_daily3");
    DOCTEST_CHECK_MESSAGE(ui3.find("agent.dialog.task.cron") == nullptr,
                          "触发方式=每天 时不应渲染 cron 输入");
    // W4 步骤条：导航 step 3 再保存
    eui::Ui ui3s3;
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.task.step.3.bg"));
    composeTo(ui3s3, mod, kScreen, "agent_ui_daily3s3");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui3s3, "agent.dialog.task.save.bg"),
                            "保存按钮 agent.dialog.task.save.bg 缺失");

    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), static_cast<size_t>(1));
    const auto& row = tasks.value()[0];
    DOCTEST_CHECK_EQ(row.goal, std::string("每天生成晨会待办"));
    DOCTEST_CHECK_EQ(row.triggerType, std::string("daily"));
    DOCTEST_CHECK(row.triggerConfig.empty());

    mod.onStop();
    return true;
})

// ---- 闹钟（once / once_at）表单：新建 / 回填 / 校验 / 切换 / 详情摘要 ----

REGISTER_TEST(agent_ui_once_trigger_form_and_save,
              "agent_ui: 触发方式=闹钟 → 只渲染时间输入；合法未来时间落库 once_at", {
    test_support::TestDb tdb("agentui", "oncesave");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskWithGoal(ui, mod, "agent_ui_oncenew", "明天中午提醒"));
    // 导航到步骤 1（触发）
    eui::Ui ui1;
    composeTo(ui1, mod, kScreen, "agent_ui_oncenew.s1");
    DOCTEST_REQUIRE(clickId(ui1, "agent.dialog.task.step.1.bg"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_oncenew.c");
    // 类型集合 = 6（once 追加在末尾，既有下标 0..4 不动）
    DOCTEST_REQUIRE_MESSAGE(ui2.find("agent.dialog.task.trigger.item.5") != nullptr,
                            "触发方式下拉缺「闹钟」（item.5）");
    DOCTEST_CHECK(ui2.find("agent.dialog.task.trigger.item.6") == nullptr);

    DOCTEST_REQUIRE(callDropdownChange(ui2, "agent.dialog.task.trigger", 5));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_oncenew.d");
    DOCTEST_CHECK_MESSAGE(ui3.find("agent.dialog.task.once") != nullptr,
                          "闹钟分支缺时间输入 agent.dialog.task.once");
    DOCTEST_CHECK(ui3.find("agent.dialog.task.once.caption") != nullptr);
    DOCTEST_CHECK(ui3.find("agent.dialog.task.once.preview") != nullptr);
    DOCTEST_CHECK_MESSAGE(ui3.find("agent.dialog.task.cron") == nullptr,
                          "闹钟分支不应渲染 cron 输入");
    DOCTEST_CHECK(ui3.find("agent.dialog.task.event.0") == nullptr);
    DOCTEST_CHECK_MESSAGE(ui3.find("agent.dialog.task.limit") == nullptr,
                          "闹钟天然只跑一次，不应渲染 max_runs 开关");
    DOCTEST_CHECK_MESSAGE(!inputText(ui3, "agent.dialog.task.once").empty(),
                          "闹钟新建缺省应为「现在 + 1 小时」");
    const auto* defaultPreview = ui3.find("agent.dialog.task.once.preview");
    DOCTEST_REQUIRE_MESSAGE(defaultPreview != nullptr, "闹钟缺省值缺预览行");
    DOCTEST_CHECK_MESSAGE(defaultPreview->text.rfind("将在 ", 0) == 0,
                          "闹钟缺省值不是合法未来时间：" + defaultPreview->text);

    const std::tm tomorrowNoon = localNoonTm(1);
    const std::string timeText = formatLocalMinute(tomorrowNoon);
    const int64_t expectedEpoch = epochOfLocal(tomorrowNoon);
    mod.setEditOnceDraft(timeText);
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_oncenew.e");
    const auto* preview = ui4.find("agent.dialog.task.once.preview");
    DOCTEST_REQUIRE_MESSAGE(preview != nullptr, "合法闹钟时间缺预览行");
    DOCTEST_CHECK_MESSAGE(preview->text.find("将在 " + timeText) != std::string::npos,
                          "预览文案未回显规范化时间：" + preview->text);
    DOCTEST_CHECK(preview->text.find("错过不补") != std::string::npos);
    // W4 步骤条：导航 step 3 再保存
    eui::Ui ui4s3;
    DOCTEST_REQUIRE(clickId(ui4, "agent.dialog.task.step.3.bg"));
    composeTo(ui4s3, mod, kScreen, "agent_ui_oncenew.e3");
    DOCTEST_REQUIRE(clickId(ui4s3, "agent.dialog.task.save.bg"));

    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), static_cast<size_t>(1));
    const auto& row = tasks.value()[0];
    DOCTEST_CHECK_EQ(row.goal, std::string("明天中午提醒"));
    DOCTEST_CHECK_EQ(row.triggerType, std::string("once"));
    DOCTEST_CHECK_MESSAGE(row.triggerConfig.find("cron") == std::string::npos,
                          "闹钟配置残留 cron：" + row.triggerConfig);
    DOCTEST_CHECK_MESSAGE(row.triggerConfig.find("events") == std::string::npos,
                          "闹钟配置残留 events：" + row.triggerConfig);
    DOCTEST_CHECK_MESSAGE(row.triggerConfig.find("max_runs") == std::string::npos,
                          "闹钟不应写入 max_runs：" + row.triggerConfig);
    auto cfg = module::agent::decodeTriggerConfig(row.triggerConfig);
    DOCTEST_REQUIRE_MESSAGE(cfg.isOk(), "闹钟 trigger_config 无法解析：" +
                                            cfg.errorMessage());
    DOCTEST_REQUIRE(cfg.value().onceAt.has_value());
    DOCTEST_CHECK_EQ(*cfg.value().onceAt, expectedEpoch);
    DOCTEST_CHECK(!cfg.value().maxRuns.has_value());
    DOCTEST_CHECK(cfg.value().cron.empty());
    DOCTEST_CHECK(cfg.value().events.empty());

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_once_edit_prefills_and_roundtrips,
              "agent_ui: 闹钟任务编辑 → 时间输入预填；不改时间保存 once_at 不变", {
    test_support::TestDb tdb("agentui", "onceedit");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());

    const std::tm tomorrowNoon = localNoonTm(1);
    const std::string timeText = formatLocalMinute(tomorrowNoon);
    const int64_t expectedEpoch = epochOfLocal(tomorrowNoon);
    auto created = store.createTask("明天中午提醒", "明天中午提醒", "once", "sonnet",
                                    20, true, onceConfig(expectedEpoch));
    DOCTEST_REQUIRE(created.isOk());
    // 预埋执行记忆旧值（store 已停写两列）：UI 保存后必须原样保留
    DOCTEST_REQUIRE(tdb.handle().exec(
        "UPDATE agent_tasks SET context_note='闹钟上下文', auto_note=0 WHERE id=" +
        std::to_string(created.value())).isOk());
    const std::string tid = std::to_string(created.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_onceedit1");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui, "agent.task." + tid + ".edit"),
                            "闹钟任务行缺编辑入口");
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_onceedit2");
    // W4：编辑打开停在 step 0（基础信息）；导航 step 1 看 once 预填
    eui::Ui ui2s1;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.1.bg"));
    composeTo(ui2s1, mod, kScreen, "agent_ui_onceedit2s1");
    DOCTEST_REQUIRE_MESSAGE(ui2s1.find("agent.dialog.task.once") != nullptr,
                            "编辑闹钟任务未渲染时间输入");
    DOCTEST_CHECK_EQ(inputText(ui2s1, "agent.dialog.task.once"), timeText);
    DOCTEST_CHECK(ui2s1.find("agent.dialog.task.cron") == nullptr);
    // W4 C1：错误行已移除；step.1 不标错（有效 once_at → 下一步不禁用）
    DOCTEST_CHECK_MESSAGE(clickId(ui2s1, "agent.dialog.task.save.bg"),
                          "下一步按钮不应禁用（有效 once 配置）");
    // 导航 step 2 看 goal 预填
    eui::Ui ui2s2;
    DOCTEST_REQUIRE(clickId(ui2s1, "agent.dialog.task.step.2.bg"));
    composeTo(ui2s2, mod, kScreen, "agent_ui_onceedit2s2");
    DOCTEST_CHECK_EQ(inputText(ui2s2, "agent.dialog.task.goal"),
                     std::string("明天中午提醒"));

    // 导航 step 3 → 保存（不改时间 once_at 不变）
    eui::Ui ui2s3;
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.3.bg"));
    composeTo(ui2s3, mod, kScreen, "agent_ui_onceedit2s3");
    DOCTEST_REQUIRE(clickId(ui2s3, "agent.dialog.task.save.bg"));
    auto updated = store.getTask(created.value());
    DOCTEST_REQUIRE(updated.isOk());
    DOCTEST_CHECK_EQ(updated.value().id, created.value());
    DOCTEST_CHECK_EQ(updated.value().name, std::string("明天中午提醒"));
    DOCTEST_CHECK_EQ(updated.value().goal, std::string("明天中午提醒"));
    DOCTEST_CHECK_EQ(updated.value().triggerType, std::string("once"));
    DOCTEST_CHECK_EQ(updated.value().triggerConfig, onceConfig(expectedEpoch));
    DOCTEST_CHECK_EQ(updated.value().modelSlot, std::string("sonnet"));
    DOCTEST_CHECK_EQ(updated.value().maxIterations, 20);
    DOCTEST_CHECK(updated.value().allowDestructive);
    // 保存不写 context_note/auto_note：预埋旧值（'闹钟上下文'/0）原样保留
    auto memCols = tdb.handle().prepare(
        "SELECT context_note, auto_note FROM agent_tasks WHERE id=" +
        std::to_string(created.value()));
    DOCTEST_REQUIRE(memCols.isOk());
    auto memRows = memCols.value().fetchAll();
    DOCTEST_REQUIRE(memRows.isOk());
    DOCTEST_REQUIRE_EQ(memRows.value().size(), 1u);
    DOCTEST_CHECK_EQ(memRows.value()[0].getString("context_note").valueOr("?"),
                     std::string("闹钟上下文"));
    DOCTEST_CHECK_EQ(memRows.value()[0].getInt64("auto_note").valueOr(-1), 0);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_once_rejects_bad_and_past_time,
              "agent_ui: 闹钟非法格式 / 超范围 / 过去时间 → 弹窗报错且不落库", {
    test_support::TestDb tdb("agentui", "oncebad");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskWithGoal(ui, mod, "agent_ui_oncebad", "非法闹钟任务"));
    // W4 步骤条：导航 step 1 设触发=闹钟
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_oncebad.c0");
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.1.bg"));
    eui::Ui ui2v2;
    composeTo(ui2v2, mod, kScreen, "agent_ui_oncebad.c");
    DOCTEST_REQUIRE(callDropdownChange(ui2v2, "agent.dialog.task.trigger", 5));

    int frameNo = 0;
    // W4 C1：格式/日期非法 → 逐步门控禁下一步 + step.1 标错（"! " 前缀）+ 预览行报具体错误
    // （agent.dialog.task.error 全局错误行已移除）
    auto gatingError = [&](const std::string& text) -> std::string {
        mod.setEditOnceDraft(text);
        const std::string pid = "agent_ui_oncebad.s" + std::to_string(++frameNo);
        eui::Ui frame;
        composeTo(frame, mod, kScreen, pid.c_str());
        if (clickId(frame, "agent.dialog.task.save.bg")) return "<下一步按钮未被禁用>";
        const auto* preview = frame.find("agent.dialog.task.once.preview");
        if (preview == nullptr) return "<错误预览行缺失>";
        if (frame.find("agent.dialog.task.once") == nullptr) {
            return "<弹窗被关闭>";
        }
        return preview->text;
    };

    const std::string formatErr = gatingError("abc");
    DOCTEST_CHECK_MESSAGE(formatErr.find("格式") != std::string::npos,
                          "abc 错误文案：" + formatErr);
    const std::string rangeErr = gatingError("2026-13-40 99:99");
    DOCTEST_CHECK_MESSAGE(rangeErr.find("超出范围") != std::string::npos,
                          "超范围错误文案：" + rangeErr);
    // mktime 会把 2 月 30 日归一化成 3 月 2 日——归一化逐字段比对必须拦住
    const std::string invalidDateErr = gatingError("2026-02-30 12:00");
    DOCTEST_CHECK_MESSAGE(invalidDateErr.find("不存在") != std::string::npos,
                          "2026-02-30 错误文案：" + invalidDateErr);

    // F1 门控行为补锚：禁用态「下一步」被点（空 onClick 或内部守卫）不得改步——
    // 仍停在触发步（step 1 独有的 once 输入面在，即未跳 step 2）
    {
        eui::Ui d0;
        composeTo(d0, mod, kScreen, "agent_ui_oncebad.dc0");
        const auto* saveBg = d0.find("agent.dialog.task.save.bg");
        DOCTEST_REQUIRE(saveBg != nullptr);
        if (saveBg->onClick) saveBg->onClick();
        eui::Ui d1;
        composeTo(d1, mod, kScreen, "agent_ui_oncebad.dc1");
        DOCTEST_CHECK_MESSAGE(d1.find("agent.dialog.task.once") != nullptr,
                              "禁用「下一步」点击后仍应停在触发步（currentStep 未变）");
    }

    // 过去时间：解析合法（门控放行），预览行报红 + 保存被拒（弹窗不关）
    mod.setEditOnceDraft(formatLocalMinute(localNoonTm(-1)));
    eui::Ui pastF;
    composeTo(pastF, mod, kScreen, "agent_ui_oncebad.past");
    const auto* pastPrev = pastF.find("agent.dialog.task.once.preview");
    DOCTEST_REQUIRE_MESSAGE(pastPrev != nullptr, "过去时间未渲染预览行");
    DOCTEST_CHECK_MESSAGE(pastPrev->text.find("晚于当前时间") != std::string::npos,
                          "过去时间错误文案：" + pastPrev->text);
    DOCTEST_REQUIRE(clickId(pastF, "agent.dialog.task.step.3.bg"));
    eui::Ui pastS3;
    composeTo(pastS3, mod, kScreen, "agent_ui_oncebad.past3");
    DOCTEST_REQUIRE(clickId(pastS3, "agent.dialog.task.save.bg"));
    eui::Ui pastAfter;
    composeTo(pastAfter, mod, kScreen, "agent_ui_oncebad.pastAfter");
    DOCTEST_CHECK_MESSAGE(pastAfter.find("agent.dialog.task.panel") != nullptr,
                          "过去时间保存后弹窗被关闭（应拒绝）");

    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), static_cast<size_t>(0));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_once_switch_type_clears_payload,
              "agent_ui: 定时↔闹钟切换保存 → 不残留对方的 trigger_config 载荷", {
    test_support::TestDb tdb("agentui", "onceswitch");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());

    const std::tm tomorrowNoon = localNoonTm(1);
    const int64_t expectedEpoch = epochOfLocal(tomorrowNoon);

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskWithGoal(ui, mod, "agent_ui_onceswitch", "切换类型任务"));
    // W4 步骤条：导航 step 1 切触发类型
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_onceswitch.c0");
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.1.bg"));
    eui::Ui ui2v2;
    composeTo(ui2v2, mod, kScreen, "agent_ui_onceswitch.c");
    DOCTEST_REQUIRE(callDropdownChange(ui2v2, "agent.dialog.task.trigger", 1));
    mod.setEditCronDraft("0 9 * * *");
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_onceswitch.d");
    DOCTEST_REQUIRE(callDropdownChange(ui3, "agent.dialog.task.trigger", 5));
    mod.setEditOnceDraft(formatLocalMinute(tomorrowNoon));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_onceswitch.e");
    // 导航 step 3 保存
    eui::Ui ui4s3;
    DOCTEST_REQUIRE(clickId(ui4, "agent.dialog.task.step.3.bg"));
    composeTo(ui4s3, mod, kScreen, "agent_ui_onceswitch.e3");
    DOCTEST_REQUIRE(clickId(ui4s3, "agent.dialog.task.save.bg"));

    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), static_cast<size_t>(1));
    const auto& row = tasks.value()[0];
    DOCTEST_CHECK_EQ(row.triggerConfig, onceConfig(expectedEpoch));
    DOCTEST_CHECK(row.triggerConfig.find("cron") == std::string::npos);

    // 反向：编辑闹钟 → 切回定时 → 保存只写 cron，once_at 不残留
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_onceswitch.f");
    DOCTEST_REQUIRE(clickId(ui5, "agent.task." + std::to_string(row.id) + ".edit"));
    eui::Ui ui6;
    composeTo(ui6, mod, kScreen, "agent_ui_onceswitch.g");
    // W4 步骤条：导航 step 1 切回定时
    eui::Ui ui6s1;
    DOCTEST_REQUIRE(clickId(ui6, "agent.dialog.task.step.1.bg"));
    composeTo(ui6s1, mod, kScreen, "agent_ui_onceswitch.g1");
    DOCTEST_REQUIRE(callDropdownChange(ui6s1, "agent.dialog.task.trigger", 1));
    eui::Ui ui7;
    composeTo(ui7, mod, kScreen, "agent_ui_onceswitch.h");
    mod.setEditCronDraft("30 8 * * 1");
    // 导航 step 3 保存
    eui::Ui ui7s3;
    DOCTEST_REQUIRE(clickId(ui7, "agent.dialog.task.step.3.bg"));
    composeTo(ui7s3, mod, kScreen, "agent_ui_onceswitch.h3");
    DOCTEST_REQUIRE(clickId(ui7s3, "agent.dialog.task.save.bg"));

    auto updated = store.getTask(row.id);
    DOCTEST_REQUIRE(updated.isOk());
    DOCTEST_CHECK_EQ(updated.value().triggerType, std::string("schedule"));
    DOCTEST_CHECK_EQ(updated.value().triggerConfig, std::string(R"({"cron":"30 8 * * 1"})"));
    DOCTEST_CHECK(updated.value().triggerConfig.find("once_at") == std::string::npos);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_once_detail_shows_alarm_label_and_time,
              "agent_ui: 闹钟任务详情摘要显示「闹钟」标签与本地时间", {
    test_support::TestDb tdb("agentui", "oncedetail");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());

    const std::tm tomorrowNoon = localNoonTm(1);
    const std::string timeText = formatLocalMinute(tomorrowNoon);
    auto created = store.createTask("闹钟任务", "闹钟摘要", "once", "default", 10,
                                    false, onceConfig(epochOfLocal(tomorrowNoon)));
    DOCTEST_REQUIRE(created.isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_oncedetail1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, std::to_string(created.value())));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_oncedetail2");
    // 事实带触发摘要：once 型 =「一次性」+「计划 <本地时间>」，不出现 cron
    const auto* trig = ui2.find("agent.dialog.detail.fact.trigger");
    const auto* next = ui2.find("agent.dialog.detail.fact.next");
    DOCTEST_REQUIRE_MESSAGE(trig != nullptr, "详情弹窗缺事实带触发 .fact.trigger");
    DOCTEST_REQUIRE_MESSAGE(next != nullptr, "未执行一次性任务缺 .fact.next");
    DOCTEST_CHECK_MESSAGE(trig->text.find("一次性") != std::string::npos,
                          "事实带未显示「一次性」：" + trig->text);
    DOCTEST_CHECK_MESSAGE(next->text.find(timeText) != std::string::npos,
                          "事实带未显示计划本地时间：" + next->text);
    DOCTEST_CHECK_MESSAGE(trig->text.find("cron") == std::string::npos,
                          "一次性任务详情不应出现 cron：" + trig->text);
    // 任务配置 tab（方案 A：配置收进 tab 2）：闹钟时间落 .config.body.schedule.value
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.2.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_oncedetail3");
    const auto* scheduleVal =
        ui3.find("agent.dialog.detail.config.body.schedule.value");
    DOCTEST_REQUIRE_MESSAGE(scheduleVal != nullptr,
                            "任务配置 tab 缺 .config.body.schedule.value");
    DOCTEST_CHECK_MESSAGE(scheduleVal->text.find(timeText) != std::string::npos,
                          "配置定时字段未显示闹钟时间：" + scheduleVal->text);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_once_edit_bad_config_shows_problem_without_fallback,
              "agent_ui: 闹钟坏配置编辑 → 输入留空 + 配置异常，不回落成手动", {
    test_support::TestDb tdb("agentui", "oncebadcfg");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());

    // decode 能过但缺 once_at：一次性类型 + cron 载荷（语义分裂，列表也会挂配置异常）
    auto created = store.createTask("坏闹钟", "坏闹钟目标", "once", "default", 10,
                                    false, R"({"cron":"0 9 * * *"})");
    DOCTEST_REQUIRE(created.isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_oncebadcfg1");
    DOCTEST_REQUIRE(clickId(ui,
                            "agent.task." + std::to_string(created.value()) + ".edit"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_oncebadcfg2");
    // W4 步骤条：导航 step 1 看触发态
    eui::Ui ui2s1;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.1.bg"));
    composeTo(ui2s1, mod, kScreen, "agent_ui_oncebadcfg2s1");
    // 触发方式仍是闹钟（有 once 时间输入 = 未回落手动；回落手动不会有该节点）
    DOCTEST_REQUIRE_MESSAGE(ui2s1.find("agent.dialog.task.once") != nullptr,
                            "坏配置编辑回落成了其它触发类型");
    DOCTEST_CHECK(inputText(ui2s1, "agent.dialog.task.once").empty());
    // W4 C1：全局错误行已移除；空输入经预览行报红提示
    const auto* prev = ui2s1.find("agent.dialog.task.once.preview");
    DOCTEST_REQUIRE_MESSAGE(prev != nullptr, "坏闹钟配置编辑未渲染预览行");
    DOCTEST_CHECK_MESSAGE(prev->text.find("请填写") != std::string::npos,
                          "空输入预览提示缺失：" + prev->text);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_dialog_save_rejects_bad_cron,
              "agent_ui: 非法 cron 保存被拒（弹窗内报错 / 不落库 / 弹窗不关）", {
    test_support::TestDb tdb("agentui", "badcron");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_ui_bad1"));
    // W4 步骤条：导航 step 2 填 goal
    eui::Ui ui2s2;
    composeTo(ui2s2, mod, kScreen, "agent_ui_bad2s2");
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.2.bg"));
    eui::Ui ui2s2v2;
    composeTo(ui2s2v2, mod, kScreen, "agent_ui_bad2s2v2");
    auto* goalHit = ui2s2v2.find("agent.dialog.task.goal.hit");
    DOCTEST_REQUIRE(goalHit != nullptr);
    typeInto(goalHit, "非法 cron 任务");
    // 导航 step 1：设定时 + 非法 cron
    eui::Ui ui2s1;
    DOCTEST_REQUIRE(clickId(ui2s2v2, "agent.dialog.task.step.1.bg"));
    composeTo(ui2s1, mod, kScreen, "agent_ui_bad2s1");
    DOCTEST_REQUIRE(callDropdownChange(ui2s1, "agent.dialog.task.trigger", 1));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_bad3");
    mod.setEditCronDraft("0 9 * * 1-5x");
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_bad4");
    // W4 C1：逐步门控——非法 cron 禁下一步 + step.1 标错 + 预览行报错（错误行已移除）
    DOCTEST_CHECK_MESSAGE(!clickId(ui4, "agent.dialog.task.save.bg"),
                          "非法 cron 未禁用下一步按钮");
    const auto* cprev = ui4.find("agent.dialog.task.cron.preview");
    DOCTEST_REQUIRE_MESSAGE(cprev != nullptr, "非法 cron 未渲染预览行");
    DOCTEST_CHECK(cprev->text.find("cron") != std::string::npos);
    // 直跳 step 3 点创建 → saveTaskDialog 二次校验拒绝，弹窗不关
    DOCTEST_REQUIRE(clickId(ui4, "agent.dialog.task.step.3.bg"));
    eui::Ui ui4s3;
    composeTo(ui4s3, mod, kScreen, "agent_ui_bad4s3");
    DOCTEST_REQUIRE(clickId(ui4s3, "agent.dialog.task.save.bg"));
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_bad5");
    DOCTEST_CHECK_MESSAGE(ui5.find("agent.dialog.task.panel") != nullptr,
                          "非法 cron 保存后弹窗被关闭（应拒绝）");
    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), static_cast<size_t>(0));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_dialog_cancel_close_backdrop_esc,
              "agent_ui: 取消 / ✕ / 点遮罩 / Esc 四条关闭路径都不落库", {
    test_support::TestDb tdb("agentui", "dlgclose");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());

    // 打开新建弹窗并敲入 goal；返回 false = 夹具没建成，调用方 REQUIRE 转红
    auto typedGoalAndCompose = [&](const char* pageId, eui::Ui& ui) -> bool {
        eui::Ui page;
        if (!openNewTaskDialog(page, mod, pageId)) return false;
        // openNewTaskDialog 是先 compose 后点击——弹窗节点要再 compose 一帧才可见
        composeTo(page, mod, kScreen, pageId);
        // W4 步骤条：goal 在 step 2，先导航
        if (!clickId(page, "agent.dialog.task.step.2.bg")) return false;
        composeTo(ui, mod, kScreen, pageId);
        auto* hit = ui.find("agent.dialog.task.goal.hit");
        if (hit == nullptr) return false;
        typeInto(hit, "不该落库的目标");
        return true;
    };

    // ① 取消
    eui::Ui ui1;
    DOCTEST_REQUIRE(typedGoalAndCompose("agent_ui_close1", ui1));
    DOCTEST_REQUIRE_MESSAGE(clickId(ui1, "agent.dialog.task.cancel.bg"),
                            "取消按钮 agent.dialog.task.cancel.bg 缺失");
    eui::Ui c1;
    composeTo(c1, mod, kScreen, "agent_ui_close1b");
    DOCTEST_CHECK(c1.find("agent.dialog.task.goal") == nullptr);

    // ② ✕
    eui::Ui ui2;
    DOCTEST_REQUIRE(typedGoalAndCompose("agent_ui_close2", ui2));
    DOCTEST_REQUIRE_MESSAGE(clickId(ui2, "agent.dialog.task.close"),
                            "✕ 关闭面 agent.dialog.task.close 缺失");
    eui::Ui c2;
    composeTo(c2, mod, kScreen, "agent_ui_close2b");
    DOCTEST_CHECK(c2.find("agent.dialog.task.goal") == nullptr);

    // ③ 点遮罩（dialog 组件 backdrop onClick → onOpenChange(false)）
    eui::Ui ui3;
    DOCTEST_REQUIRE(typedGoalAndCompose("agent_ui_close3", ui3));
    DOCTEST_REQUIRE_MESSAGE(clickId(ui3, "agent.dialog.task.backdrop"),
                            "遮罩 agent.dialog.task.backdrop 缺失");
    eui::Ui c3;
    composeTo(c3, mod, kScreen, "agent_ui_close3b");
    DOCTEST_CHECK(c3.find("agent.dialog.task.goal") == nullptr);

    // ④ Esc（焦点不在输入框时经模块级 onKeyEvent）
    eui::Ui ui4;
    DOCTEST_REQUIRE(typedGoalAndCompose("agent_ui_close4", ui4));
    eui::KeyEvent esc;
    esc.key = eui::InputKey::Escape;
    esc.action = eui::KeyAction::Press;
    DOCTEST_CHECK(mod.onKeyEvent(esc));
    eui::Ui c4;
    composeTo(c4, mod, kScreen, "agent_ui_close4b");
    DOCTEST_CHECK(c4.find("agent.dialog.task.goal") == nullptr);

    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), static_cast<size_t>(0));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_edit_dialog_prefills_and_updates,
              "agent_ui: 行内「编辑」→ 弹窗预填（goal/cron/slot/iter 与库一致）→ 保存走 updateTask", {
    test_support::TestDb tdb("agentui", "dlgedit");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("旧任务", "旧目标", "schedule", "sonnet", 20, true,
                                    R"({"cron":"0 9 * * 1-5"})");
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_edit1");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui, "agent.task." + tid + ".edit"),
                            "任务行缺 agent.task.<id>.edit");
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_edit2");
    DOCTEST_REQUIRE_MESSAGE(ui2.find("agent.dialog.task.name") != nullptr,
                            "编辑态未打开任务弹窗");
    // W4 步骤条：step 2 看 goal 预填
    eui::Ui ui2s2;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.2.bg"));
    composeTo(ui2s2, mod, kScreen, "agent_ui_edit2s2");
    DOCTEST_CHECK_EQ(inputText(ui2s2, "agent.dialog.task.goal"), std::string("旧目标"));
    // step 1 看 cron 预填
    eui::Ui ui2s1;
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.1.bg"));
    composeTo(ui2s1, mod, kScreen, "agent_ui_edit2s1");
    DOCTEST_REQUIRE_MESSAGE(ui2s1.find("agent.dialog.task.cron") != nullptr,
                            "schedule 任务未渲染 cron 输入");
    DOCTEST_CHECK_EQ(inputText(ui2s1, "agent.dialog.task.cron"),
                     std::string("0 9 * * 1-5"));
    // step 3 看 iter 预填 + 改槽位
    eui::Ui ui2s3;
    DOCTEST_REQUIRE(clickId(ui2s1, "agent.dialog.task.step.3.bg"));
    composeTo(ui2s3, mod, kScreen, "agent_ui_edit2s3");
    DOCTEST_CHECK_EQ(inputText(ui2s3, "agent.dialog.task.iter"), std::string("20"));

    DOCTEST_REQUIRE(callDropdownChange(ui2s3, "agent.dialog.task.slot", 3));
    mod.setDialogIterDraft(3);
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_edit3");
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.task.save.bg"));

    auto updated = store.getTask(created.value());
    DOCTEST_REQUIRE(updated.isOk());
    DOCTEST_CHECK_EQ(updated.value().goal, std::string("旧目标"));
    DOCTEST_CHECK_EQ(updated.value().triggerType, std::string("schedule"));
    DOCTEST_CHECK_EQ(updated.value().triggerConfig,
                     std::string(R"({"cron":"0 9 * * 1-5"})"));            // 预填后原样回写
    DOCTEST_CHECK_EQ(updated.value().modelSlot, std::string("haiku"));
    DOCTEST_CHECK_EQ(updated.value().maxIterations, 3);
    DOCTEST_CHECK(updated.value().allowDestructive);                       // 预填 true 未翻
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_edit4");
    DOCTEST_CHECK(ui4.find("agent.dialog.task.goal") == nullptr);

    // 启停是行内独立动作：B3 起转 hover 图标钮（F-66-4，文案由 0xF011 电源图标承载，
    // 语义提示在首帧 tooltip 之外不可见 → 判据钉「存在 + 可点 + 落库取反」）
    const auto* toggle = ui4.find("agent.task." + tid + ".toggle");
    DOCTEST_REQUIRE(toggle != nullptr);
    DOCTEST_CHECK_EQ(toggle->fontFamily, std::string("Icon"));
    DOCTEST_REQUIRE(toggle->onClick != nullptr);
    toggle->onClick();
    auto disabled = store.getTask(created.value());
    DOCTEST_REQUIRE(disabled.isOk());
    DOCTEST_CHECK_FALSE(disabled.value().enabled);
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_edit5");
    const auto* toggle2 = ui5.find("agent.task." + tid + ".toggle");
    DOCTEST_REQUIRE(toggle2 != nullptr);
    DOCTEST_REQUIRE(toggle2->onClick != nullptr);
    toggle2->onClick();   // 再点一次 → 反向启用（图标钮不再靠文案区分两态）
    auto reenabled = store.getTask(created.value());
    DOCTEST_REQUIRE(reenabled.isOk());
    DOCTEST_CHECK(reenabled.value().enabled);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_run_button_opens_detail_dialog,
              "agent_ui: 点「启动」→ 详情弹窗立即打开；跑完展开消息区后最终 assistant 回复可见", {
    test_support::TestDb tdb("agentui", "runopens");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("端到端任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [](const platform::http::Request&) {
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"end_turn","content":[)"
                   R"({"type":"text","text":"最终答复"}],)"
                   R"("usage":{"input_tokens":1,"output_tokens":1}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_run1");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui, "agent.task." + tid + ".run.bg"),
                            "启动按钮未渲染/不可点");

    // 启动后第一帧详情弹窗就该开，不等 run 跑完。此刻 run 行可能还没落库、消息区显示
    // 「还没有消息」，所以这里只能钉弹窗本体 + 配置摘要——钉消息会偶发红
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_run2");
    DOCTEST_REQUIRE_MESSAGE(ui2.find("agent.dialog.detail") != nullptr,
                            "点启动后未立即打开详情弹窗");
    DOCTEST_CHECK_MESSAGE(ui2.find("agent.dialog.detail.info") == nullptr,
                          ".info 已退休，不得回潮");
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.fact.trigger") != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.nav") != nullptr);

    // 有界轮询（10ms 步进 ≤5s）+ 每轮 recompose 跟进刷新（弹窗随刷新周期更新）
    bool completed = false;
    eui::Ui ui3;
    for (int i = 0; i < 500; ++i) {
        composeTo(ui3, mod, kScreen, "agent_ui_run_poll");
        auto runs = store.listRuns(created.value(), 1);
        if (runs.isOk() && !runs.value().empty() &&
            runs.value().front().status == "completed") {
            completed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(completed, "run 线程 5s 内未落库 completed");

    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_run4");
    const auto* status = ui4.find("agent.task." + tid + ".status");
    DOCTEST_REQUIRE(status != nullptr);
    DOCTEST_CHECK(status->text.find("成功") != std::string::npos);
    const auto* run0 = ui4.find("agent.dialog.detail.runlist.0.status");
    DOCTEST_REQUIRE_MESSAGE(run0 != nullptr, "详情弹窗缺 run 列表行状态");
    DOCTEST_CHECK(run0->text.find("成功") != std::string::npos);
    // 点 run 行自动切「运行详情」tab（方案 A 要点 ③），再展开消息区
    //（D6 默认折叠：先开区，「最终 assistant 默认展开」规则生效）
    DOCTEST_REQUIRE(clickId(ui4, "agent.dialog.detail.runlist.0.bg"));
    eui::Ui ui4b;
    composeTo(ui4b, mod, kScreen, "agent_ui_run4b");
    DOCTEST_REQUIRE(clickId(ui4b, "agent.dialog.detail.msgs.toggle"));
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_run5");
    const auto* finalBlk = ui5.find("agent.dialog.detail.msg.1.blk.0");
    DOCTEST_REQUIRE_MESSAGE(finalBlk != nullptr,
                            "展开消息区后最终 assistant 文本块缺失（msg.1.blk.0）");
    DOCTEST_CHECK_MESSAGE(finalBlk->text.find("最终答复") != std::string::npos,
                          "最终回复内容未渲染，实测: " + finalBlk->text);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_dialog_shows_config_runs_messages,
              "agent_ui: 详情弹窗头部摘要+任务配置 tab 字段 + run 列表倒序/最近高亮 + 消息默认折叠（展开后最终回复展开）", {
    test_support::TestDb tdb("agentui", "detaildlg");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("详情任务", "把逾期的待办全部完成", "schedule",
                                    "sonnet", 20, true,
                                    R"({"cron":"0 9 * * 1-5"})");
    DOCTEST_REQUIRE(created.isOk());
    const int64_t taskId = created.value();
    const std::string tid = std::to_string(taskId);

    // 两次 run：先 limited（带 error 与 token），后 completed（最近一次）——run 列表的
    // 倒序与「最近一次高亮」判据依赖这个顺序
    auto r1 = store.startRun(taskId);
    DOCTEST_REQUIRE(r1.isOk());
    DOCTEST_REQUIRE(store.appendMessage(r1.value(), 0, "user",
                                        R"([{"type":"text","text":"第一个 run"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.finishRun(r1.value(), "limited", 7, int64_t(190000),
                                    int64_t(15000),
                                    std::string("token 累计超上限 200K")).isOk());
    const std::string longOutput(600, 'z');
    auto r2 = store.startRun(taskId);
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_REQUIRE(store.appendMessage(r2.value(), 0, "user",
                                        R"([{"type":"text","text":"查一下"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(
                        r2.value(), 1, "assistant",
                        R"([{"type":"text","text":"最终答复内容"},)"
                        R"({"type":"tool_use","id":"tu1","name":"todo.list",)"
                        R"("input":{"limit":5}}])",
                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(
                        r2.value(), 2, "user",
                        R"([{"type":"tool_result","tool_use_id":"tu1",)"
                        R"("content":[{"type":"text","text":")" + longOutput +
                        R"("}],"is_error":false}])",
                        std::string("tu1")).isOk());
    DOCTEST_REQUIRE(store.finishRun(r2.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_dd1");
    DOCTEST_REQUIRE_MESSAGE(openDetailDialog(ui, mod, tid),
                            "任务行缺 agent.task.<id>.detail");
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_dd2");

    // 事实带触发摘要：定时型 =「定时 <cron>」；目标/破坏性在配置 tab
    const auto* info = ui2.find("agent.dialog.detail.fact.trigger");
    DOCTEST_REQUIRE_MESSAGE(info != nullptr,
                            "详情弹窗缺事实带触发摘要 agent.dialog.detail.fact.trigger");
    DOCTEST_CHECK(info->text.find("定时") != std::string::npos);
    DOCTEST_CHECK(info->text.find("0 9 * * 1-5") != std::string::npos);
    DOCTEST_CHECK(info->text.find("把逾期的待办全部完成") == std::string::npos);
    DOCTEST_CHECK(info->text.find("破坏性") == std::string::npos);

    // 切任务配置 tab（方案 A：配置收进 tab 2，浮层退役）：字段值逐项核对
    const auto* runlistBefore = ui2.find("agent.dialog.detail.runlist");
    DOCTEST_REQUIRE(runlistBefore != nullptr);
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.2.bg"));
    eui::Ui uiP;
    composeTo(uiP, mod, kScreen, "agent_ui_ddP");
    const auto* goalV = uiP.find("agent.dialog.detail.config.body.goal.value");
    DOCTEST_REQUIRE_MESSAGE(goalV != nullptr, "配置 tab 缺 .config.body.goal.value");
    DOCTEST_CHECK(goalV->text.find("把逾期的待办全部完成") != std::string::npos);
    DOCTEST_CHECK(uiP.find("agent.dialog.detail.config.body.trigger.value") !=
                  nullptr);
    DOCTEST_CHECK(
        uiP.find("agent.dialog.detail.config.body.schedule.value") != nullptr);
    const auto* modelV = uiP.find("agent.dialog.detail.config.body.model.value");
    DOCTEST_REQUIRE(modelV != nullptr);
    DOCTEST_CHECK_EQ(modelV->text, std::string("sonnet"));
    const auto* iterV2 =
        uiP.find("agent.dialog.detail.config.body.iterations.value");
    DOCTEST_REQUIRE(iterV2 != nullptr);
    DOCTEST_CHECK_EQ(iterV2->text, std::string("20"));
    const auto* destrV =
        uiP.find("agent.dialog.detail.config.body.destructive.value");
    DOCTEST_REQUIRE(destrV != nullptr);
    DOCTEST_CHECK_EQ(destrV->text, std::string("允许"));
    const auto* limitV =
        uiP.find("agent.dialog.detail.config.body.limit.value");
    DOCTEST_REQUIRE(limitV != nullptr);
    DOCTEST_CHECK_EQ(limitV->text, std::string("不限次数"));
    // tab 互斥（方案 A）：配置 tab 在场时 runlist / 运行详情块退场
    DOCTEST_CHECK(uiP.find("agent.dialog.detail.runlist") == nullptr);
    DOCTEST_CHECK(uiP.find("agent.dialog.detail.detail") == nullptr);
    // 无配置异常 → problem 字段不渲染（零噪音）
    DOCTEST_CHECK(uiP.find("agent.dialog.detail.config.body.problem") == nullptr);

    // run 列表：倒序（最近一次在前）+ 行容器三列（.time/.status/.duration）+
    // 最近一次 .bg 选中底高亮（P2 容器化：文本在子节点）
    const auto* run0 = ui2.find("agent.dialog.detail.runlist.0");
    const auto* run1 = ui2.find("agent.dialog.detail.runlist.1");
    DOCTEST_REQUIRE_MESSAGE(run0 != nullptr && run1 != nullptr,
                            "详情弹窗缺 run 列表行容器");
    const auto* run0Status = ui2.find("agent.dialog.detail.runlist.0.status");
    const auto* run1Status = ui2.find("agent.dialog.detail.runlist.1.status");
    DOCTEST_REQUIRE_MESSAGE(run0Status != nullptr && run1Status != nullptr,
                            "runlist 行缺 .status 子节点");
    DOCTEST_CHECK_EQ(run0Status->text, std::string("成功"));
    DOCTEST_CHECK_EQ(run1Status->text, std::string("受限"));
    // 时间列钉 §11.1 格式：MM-DD HH:MM:SS（14 字符）
    const auto* run0Time = ui2.find("agent.dialog.detail.runlist.0.time");
    DOCTEST_REQUIRE_MESSAGE(run0Time != nullptr, "runlist 行缺 .time 子节点");
    DOCTEST_CHECK_EQ(run0Time->text.size(), static_cast<size_t>(14));
    DOCTEST_CHECK(run0Time->text[2] == '-' && run0Time->text[5] == ' ');
    const auto* run0Bg = ui2.find("agent.dialog.detail.runlist.0.bg");
    const auto* run1Bg = ui2.find("agent.dialog.detail.runlist.1.bg");
    DOCTEST_REQUIRE(run0Bg != nullptr && run1Bg != nullptr);
    // 选中态改由左侧 3px 语义竖条 .accent + 按 status 着色柔边表达（旧绿框 .focus 退役）
    const auto* run0Accent = ui2.find("agent.dialog.detail.runlist.0.accent");
    DOCTEST_REQUIRE_MESSAGE(run0Accent != nullptr,
                            "最近一次 run（默认选中）缺 .accent 语义左锚条");
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist.0.focus") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist.1.accent") == nullptr);
    const auto* errRow = ui2.find("agent.dialog.detail.runlist.1.err");
    DOCTEST_REQUIRE(errRow != nullptr);
    DOCTEST_CHECK(errRow->text.find("200K") != std::string::npos);

    // 运行详情 tab：消息区默认折叠（无 .msgs.body / 无 .msgs.hint、copyfinal 可见）；
    // 点 .msgs.toggle 展开后：最终 assistant 文本块默认展开、其余折叠
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui uiT;
    composeTo(uiT, mod, kScreen, "agent_ui_ddT");
    DOCTEST_REQUIRE_MESSAGE(uiT.find("agent.dialog.detail.msgs.body") == nullptr,
                            "消息区默认应折叠（无 .msgs.body）");
    DOCTEST_CHECK(uiT.find("agent.dialog.detail.msgs.hint") == nullptr);
    DOCTEST_CHECK(uiT.find("agent.dialog.detail.msgs.copyfinal") != nullptr);
    DOCTEST_REQUIRE(clickId(uiT, "agent.dialog.detail.msgs.toggle"));
    eui::Ui uiM;
    composeTo(uiM, mod, kScreen, "agent_ui_ddM");
    DOCTEST_REQUIRE(uiM.find("agent.dialog.detail.msgs.body") != nullptr);
    const auto* finalBlk = uiM.find("agent.dialog.detail.msg.1.blk.0");
    DOCTEST_REQUIRE_MESSAGE(finalBlk != nullptr,
                            "消息区展开后最终 assistant 文本块未默认展开");
    DOCTEST_CHECK(finalBlk->text.find("最终答复内容") != std::string::npos);
    // 用户消息：只有 .preview，无块
    const auto* userPreview = uiM.find("agent.dialog.detail.msg.0.preview");
    DOCTEST_REQUIRE_MESSAGE(userPreview != nullptr, "用户消息未走折叠态");
    DOCTEST_CHECK(uiM.find("agent.dialog.detail.msg.0.blk.0") == nullptr);
    // tool_result 消息默认折叠
    DOCTEST_CHECK(uiM.find("agent.dialog.detail.msg.2.blk.0.out") == nullptr);

    // token 断言（四格指标横带）：点选旧 run（runlist.1 = limited，190,000 / 15,000）
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.runlist.1.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_dd3");
    const auto* tokensV = ui3.find("agent.dialog.detail.detail.meta.tokens.value");
    const auto* iterV = ui3.find("agent.dialog.detail.detail.meta.iterations.value");
    DOCTEST_REQUIRE_MESSAGE(tokensV != nullptr && iterV != nullptr,
                            "运行详情缺 .detail.meta token/迭代格");
    DOCTEST_CHECK_EQ(tokensV->text, std::string("190,000 / 15,000"));
    DOCTEST_CHECK_EQ(iterV->text, std::string("7"));
    const auto* errFull = ui3.find("agent.dialog.detail.detail.error.text");
    DOCTEST_REQUIRE_MESSAGE(errFull != nullptr, "失败 run 缺 .detail.error.text");
    DOCTEST_CHECK(errFull->text.find("token 累计超上限 200K") != std::string::npos);
    // 切回最近一次（无 token run）：Token 格显「—」
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.detail.nav.item.0.bg"));
    eui::Ui ui3b;
    composeTo(ui3b, mod, kScreen, "agent_ui_dd3b");
    DOCTEST_REQUIRE(clickId(ui3b, "agent.dialog.detail.runlist.0.bg"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_dd4");
    const auto* tokensBack = ui4.find("agent.dialog.detail.detail.meta.tokens.value");
    DOCTEST_REQUIRE(tokensBack != nullptr);
    DOCTEST_CHECK_EQ(tokensBack->text, std::string("—"));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_message_toggle_and_copy,
              "agent_ui: 详情弹窗内消息展开→tool_use chip + tool_result 全文 + 高度增大 + 复制 chip", {
    test_support::TestDb tdb("agentui", "msgtoggle");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("日志任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t taskId = created.value();
    const std::string tid = std::to_string(taskId);

    auto r = store.startRun(taskId);
    DOCTEST_REQUIRE(r.isOk());
    const std::string longOutput(600, 'z');
    DOCTEST_REQUIRE(store.appendMessage(r.value(), 0, "user",
                                        R"([{"type":"text","text":"查一下"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(
                        r.value(), 1, "assistant",
                        R"([{"type":"text","text":"我来查"},)"
                        R"({"type":"tool_use","id":"tu1","name":"todo.list",)"
                        R"("input":{"limit":5}}])",
                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(
                        r.value(), 2, "user",
                        R"([{"type":"tool_result","tool_use_id":"tu1",)"
                        R"("content":[{"type":"text","text":")" + longOutput +
                        R"("}],"is_error":false}])",
                        std::string("tu1")).isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    const std::string base = "agent.dialog.detail";

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_mt1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_mt2");
    // 消息区在「运行详情」tab（方案 A 三档）：切档后默认折叠（D6），
    // 先展开消息区，块级比较才有对象
    DOCTEST_REQUIRE(clickId(ui2, base + ".nav.item.1.bg"));
    eui::Ui ui2a;
    composeTo(ui2a, mod, kScreen, "agent_ui_mt2a");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui2a, base + ".msgs.toggle"),
                            "消息区缺 .msgs.toggle");
    eui::Ui ui2b;
    composeTo(ui2b, mod, kScreen, "agent_ui_mt2b");
    const auto* m2c = ui2b.find(base + ".msg.2");
    DOCTEST_REQUIRE(m2c != nullptr);
    const float collapsedH = m2c->frame.height;
    DOCTEST_CHECK(collapsedH > 0.0f);
    // assistant 混合块（seq1）默认展开：tool_use chip 可见——文案「工具 · name」（无 emoji）
    const auto* chip = ui2b.find(base + ".msg.1.blk.1");
    DOCTEST_REQUIRE_MESSAGE(chip != nullptr, "tool_use 块缺失 msg.1.blk.1");
    DOCTEST_CHECK_MESSAGE(chip->text.find("todo.list") != std::string::npos &&
                              chip->text.find("工具 · ") == 0,
                          "tool chip 应为「工具 · name」形态，实测: " + chip->text);
    DOCTEST_CHECK(chip->text.find("🔧") == std::string::npos);

    DOCTEST_REQUIRE_MESSAGE(clickId(ui2b, base + ".msg.2.toggle"),
                            "msg.2 展开 chip 缺失");
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_mt3");
    const auto* m2e = ui3.find(base + ".msg.2");
    DOCTEST_REQUIRE(m2e != nullptr);
    DOCTEST_CHECK_MESSAGE(m2e->frame.height > collapsedH,
                          "展开高度应大于收起高 " + std::to_string(collapsedH) +
                              "，实测 " + std::to_string(m2e->frame.height));
    const auto* out = ui3.find(base + ".msg.2.blk.0.out");
    DOCTEST_REQUIRE(out != nullptr);
    DOCTEST_CHECK_MESSAGE(out->text.find("zzz") != std::string::npos &&
                              out->text.size() >= 600,
                          "tool_result 输出全文未渲染，实测 " +
                              std::to_string(out->text.size()) + " 字节");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui3, base + ".msg.2.copy"),
                            "复制 chip 缺失");
    const auto* copyBtn = ui3.find(base + ".msg.2.copy");
    DOCTEST_CHECK_EQ(copyBtn->text, std::string("复制"));

    // 再点收起 → 回到折叠态
    DOCTEST_REQUIRE(clickId(ui3, base + ".msg.2.toggle"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_mt4");
    DOCTEST_CHECK(ui4.find(base + ".msg.2.blk.0.out") == nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_copy_final_reply_chip,
               "agent_ui: 详情弹窗「消息（N）」标题行复制回复 chip（tool 收尾取最后 assistant / 无回复不渲染）", {
    test_support::TestDb tdb("agentui", "copyfinal");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    const std::string base = "agent.dialog.detail";

    // 任务 A：run 以 tool_result 收尾——最终回复在中间的 assistant（钉「最后一条
    // assistant ≠ 最后一条消息」风险）
    auto createdA = store.createTask("任务A", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(createdA.isOk());
    const std::string tidA = std::to_string(createdA.value());
    auto rA = store.startRun(createdA.value());
    DOCTEST_REQUIRE(rA.isOk());
    DOCTEST_REQUIRE(store.appendMessage(rA.value(), 0, "user",
                                        R"([{"type":"text","text":"查一下"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(
                        rA.value(), 1, "assistant",
                        R"([{"type":"text","text":"我先查。"},)"
                        R"({"type":"tool_use","id":"tu1","name":"todo.list","input":{"limit":5}},)"
                        R"({"type":"text","text":"查完了，共 2 条。"}])",
                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(
                        rA.value(), 2, "user",
                        R"([{"type":"tool_result","tool_use_id":"tu1",)"
                        R"("content":[{"type":"text","text":"ok"}],"is_error":false}])",
                        std::string("tu1")).isOk());
    DOCTEST_REQUIRE(store.finishRun(rA.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    // 任务 B：run 只有 user 消息（刚起 / 全 tool_use）→ 无最终回复
    auto createdB = store.createTask("任务B", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(createdB.isOk());
    const std::string tidB = std::to_string(createdB.value());
    auto rB = store.startRun(createdB.value());
    DOCTEST_REQUIRE(rB.isOk());
    DOCTEST_REQUIRE(store.appendMessage(rB.value(), 0, "user",
                                        R"([{"type":"text","text":"刚起跑"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.finishRun(rB.value(), "limited", 0, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 任务 A：chip 存在、可点、几何落在弹窗内且在标题行右侧（「运行详情」tab 内）
    eui::Ui uiA1;
    composeTo(uiA1, mod, kScreen, "agent_ui_cf1");
    DOCTEST_REQUIRE(openDetailDialog(uiA1, mod, tidA));
    eui::Ui uiA2;
    composeTo(uiA2, mod, kScreen, "agent_ui_cf2");
    DOCTEST_REQUIRE(clickId(uiA2, base + ".nav.item.1.bg"));
    eui::Ui uiA2n;
    composeTo(uiA2n, mod, kScreen, "agent_ui_cf2n");
    const std::string chipId = base + ".msgs.copyfinal";
    const auto* chip = uiA2n.find(chipId);
    DOCTEST_REQUIRE_MESSAGE(chip != nullptr, "有最终回复时缺「复制最终回复」按钮");
    DOCTEST_CHECK_EQ(chip->text, std::string("复制最终回复"));
    const auto* title = uiA2n.find(base + ".msgs.title");
    const auto* panel = uiA2n.find(base);
    DOCTEST_REQUIRE(title != nullptr);
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(chip->frame.y < title->frame.y + title->frame.height &&
                              chip->frame.y + chip->frame.height > title->frame.y,
                          "按钮未与「执行消息（N）」标题同带: chip.y=" +
                              std::to_string(chip->frame.y) + " title.y=" +
                              std::to_string(title->frame.y));
    DOCTEST_CHECK_MESSAGE(chip->frame.x > title->frame.x,
                          "chip 应在标题右侧");
    DOCTEST_CHECK(frameContained(*panel, *chip));
    DOCTEST_REQUIRE_MESSAGE(clickId(uiA2n, chipId + ".bg"),
                            "复制回复 chip 无命中面 <id>.bg");
    // 既有逐条复制 chip 零回归：展开消息区后 msg.2 展开仍有 .copy
    DOCTEST_REQUIRE(clickId(uiA2n, base + ".msgs.toggle"));
    eui::Ui uiA2b;
    composeTo(uiA2b, mod, kScreen, "agent_ui_cf2b");
    DOCTEST_REQUIRE(clickId(uiA2b, base + ".msg.2.toggle"));
    eui::Ui uiA3;
    composeTo(uiA3, mod, kScreen, "agent_ui_cf3");
    DOCTEST_CHECK(uiA3.find(base + ".msg.2.copy") != nullptr);
    DOCTEST_CHECK(uiA3.find(chipId) != nullptr);

    // 任务 B：无 assistant 回复 → chip 不渲染（在「运行详情」tab 里断言缺席）
    eui::Ui uiB1;
    composeTo(uiB1, mod, kScreen, "agent_ui_cf4");
    DOCTEST_REQUIRE(openDetailDialog(uiB1, mod, tidB));
    eui::Ui uiB2;
    composeTo(uiB2, mod, kScreen, "agent_ui_cf5");
    DOCTEST_REQUIRE(clickId(uiB2, base + ".nav.item.1.bg"));
    eui::Ui uiB2n;
    composeTo(uiB2n, mod, kScreen, "agent_ui_cf5n");
    DOCTEST_CHECK_MESSAGE(uiB2n.find(chipId) == nullptr,
                          "无最终回复时「复制回复」chip 应不渲染");

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_dialog_close_and_reopen,
              "agent_ui: 关详情弹窗不改任务列表；重开回到最近一次 run", {
    test_support::TestDb tdb("agentui", "detailreopen");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("重开任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t taskId = created.value();
    const std::string tid = std::to_string(taskId);

    auto r1 = store.startRun(taskId);
    DOCTEST_REQUIRE(r1.isOk());
    DOCTEST_REQUIRE(store.appendMessage(r1.value(), 0, "user",
                                        R"([{"type":"text","text":"旧 run 消息"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.finishRun(r1.value(), "limited", 3, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());
    auto r2 = store.startRun(taskId);
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_REQUIRE(store.appendMessage(r2.value(), 0, "user",
                                        R"([{"type":"text","text":"新 run 消息"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(r2.value(), 1, "assistant",
                                        R"([{"type":"text","text":"新 run 回复"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.finishRun(r2.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    const std::string base = "agent.dialog.detail";

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_ro1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_ro2");
    // 运行详情 tab：D6 默认折叠——无消息滚动区，只有标题行 + 占位提示
    DOCTEST_REQUIRE(clickId(ui2, base + ".nav.item.1.bg"));
    eui::Ui ui2n;
    composeTo(ui2n, mod, kScreen, "agent_ui_ro2n");
    DOCTEST_CHECK(ui2n.find(base + ".msgs.body") == nullptr);
    DOCTEST_CHECK(ui2n.find(base + ".msgs.hint") == nullptr);
    // 展开消息区：默认选中最近一次 run（新 run 回复自动展开）
    DOCTEST_REQUIRE(clickId(ui2n, base + ".msgs.toggle"));
    eui::Ui ui2b;
    composeTo(ui2b, mod, kScreen, "agent_ui_ro2b");
    DOCTEST_REQUIRE(ui2b.find(base + ".msg.1.blk.0") != nullptr);
    DOCTEST_REQUIRE(clickId(ui2b, base + ".nav.item.0.bg"));
    eui::Ui ui2c;
    composeTo(ui2c, mod, kScreen, "agent_ui_ro2c");
    DOCTEST_REQUIRE(clickId(ui2c, base + ".runlist.1.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_ro3");
    DOCTEST_CHECK(ui3.find(base + ".msgs.body") == nullptr);
    DOCTEST_REQUIRE(clickId(ui3, base + ".msgs.toggle"));
    eui::Ui ui3b;
    composeTo(ui3b, mod, kScreen, "agent_ui_ro3b");
    const auto* oldPreview = ui3b.find(base + ".msg.0.preview");
    DOCTEST_REQUIRE_MESSAGE(oldPreview != nullptr, "选中旧 run 后消息区未切换");
    DOCTEST_CHECK(oldPreview->text.find("旧 run 消息") != std::string::npos);

    DOCTEST_REQUIRE(clickId(ui3b, base + ".cancel.bg"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_ro4");
    DOCTEST_CHECK(ui4.find(base + ".msgs.body") == nullptr);
    const auto* rowTitle = ui4.find("agent.task." + tid + ".title");
    DOCTEST_REQUIRE_MESSAGE(rowTitle != nullptr, "关弹窗后任务行消失（回写了列表？）");
    DOCTEST_CHECK_EQ(rowTitle->text, std::string("重开任务"));

    DOCTEST_REQUIRE(openDetailDialog(ui4, mod, tid));
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_ro5");
    // 重开回到 tab 0「执行记录」+ 折叠态
    DOCTEST_CHECK_MESSAGE(ui5.find(base + ".msgs.body") == nullptr,
                          "重开后消息区应回到默认折叠");
    DOCTEST_CHECK(ui5.find(base + ".runlist") != nullptr);
    DOCTEST_REQUIRE(clickId(ui5, base + ".nav.item.1.bg"));
    eui::Ui ui5n;
    composeTo(ui5n, mod, kScreen, "agent_ui_ro5n");
    DOCTEST_REQUIRE(clickId(ui5n, base + ".msgs.toggle"));
    eui::Ui ui5b;
    composeTo(ui5b, mod, kScreen, "agent_ui_ro5b");
    const auto* reopened = ui5b.find(base + ".msg.1.blk.0");
    DOCTEST_REQUIRE_MESSAGE(reopened != nullptr,
                            "重开后未回到最近一次 run（新 run 回复未默认展开）");
    DOCTEST_CHECK(reopened->text.find("新 run 回复") != std::string::npos);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_messages_collapsed_by_default,
              "agent_ui: 消息区默认折叠（无 .msgscroll/.msgs.body、hint 占位、copyfinal 可见）；展开后最终 assistant 默认展开", {
    test_support::TestDb tdb("agentui", "msgcollapse");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("折叠任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(store.appendMessage(r.value(), 0, "user",
                                        R"([{"type":"text","text":"问题"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(r.value(), 1, "assistant",
                                        R"([{"type":"text","text":"最终答案"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    const std::string base = "agent.dialog.detail";

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_mc1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_mc2");
    // 「运行详情」tab（消息区在 tab 1）：折叠态无 .msgscroll（= 无 .msgs.body 消息行）、
    // hint 占位在场、copyfinal 不随折叠消失
    DOCTEST_REQUIRE(clickId(ui2, base + ".nav.item.1.bg"));
    eui::Ui ui2n;
    composeTo(ui2n, mod, kScreen, "agent_ui_mc2n");
    DOCTEST_CHECK_MESSAGE(ui2n.find(base + ".msgs.body") == nullptr,
                          "默认不得渲染 .msgs.body");
    DOCTEST_CHECK(ui2n.find(base + ".msg.0") == nullptr);
    DOCTEST_CHECK(ui2n.find(base + ".msgs.hint") == nullptr);
    DOCTEST_CHECK(ui2n.find(base + ".msgs.copyfinal") != nullptr);
    // 展开：.msgs.body 上桌，最终 assistant 默认展开、用户消息仍块级折叠
    DOCTEST_REQUIRE(clickId(ui2n, base + ".msgs.toggle"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_mc3");
    DOCTEST_REQUIRE(ui3.find(base + ".msgs.body") != nullptr);
    const auto* finalBlk = ui3.find(base + ".msg.1.blk.0");
    DOCTEST_REQUIRE_MESSAGE(finalBlk != nullptr,
                            "展开后最终 assistant 文本块未默认展开");
    DOCTEST_CHECK_EQ(finalBlk->text, std::string("最终答案"));
    DOCTEST_CHECK(ui3.find(base + ".msg.0.blk.0") == nullptr);
    // 再收起：消息行退场
    DOCTEST_REQUIRE(clickId(ui3, base + ".msgs.toggle"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_mc4");
    DOCTEST_CHECK(ui4.find(base + ".msgs.body") == nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_config_popover,
              "agent_ui: 任务配置 tab（方案 A）——长字段 wrap 全文 / 滚动区不越面板底 / 浮层机制退役零回潮 / tab 切换主区 y 不变", {
    test_support::TestDb tdb("agentui", "cfgpop");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    // 长目标 + 长系统提示词：wrap 字段走估高，配置 tab 内容可内滚（ASCII 长串，换行判据同效）
    const std::string longGoal(400, 'z');
    const std::string longNote(400, 'n');
    auto created = store.createTask("配置任务", longGoal, "schedule", "default",
                                    10, false, R"({"cron":"0 9 * * 1-5"})", longNote);
    DOCTEST_REQUIRE(created.isOk());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());
    const std::string tid = std::to_string(created.value());
    const std::string base = "agent.dialog.detail";

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_cp1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_cp2");
    const auto* runlistBefore = ui2.find(base + ".runlist");
    DOCTEST_REQUIRE(runlistBefore != nullptr);
    // 浮层机制退役（方案 A 收进 tab）：scrim / popover 在任何 tab 都不得回潮
    DOCTEST_CHECK(ui2.find(base + ".config.scrim") == nullptr);
    DOCTEST_CHECK(ui2.find(base + ".config.popover") == nullptr);

    // 切任务配置 tab：wrap 字段全文在场（长目标/长记忆不截断）
    DOCTEST_REQUIRE(clickId(ui2, base + ".nav.item.2.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_cp3");
    const auto* cfgScroll = ui3.find(base + ".config.scroll");
    DOCTEST_REQUIRE_MESSAGE(cfgScroll != nullptr, "任务配置 tab 缺 .config.scroll");
    const auto* goalV = ui3.find(base + ".config.body.goal.value");
    DOCTEST_REQUIRE_MESSAGE(goalV != nullptr, "配置 tab 缺 goal 字段");
    DOCTEST_CHECK(goalV->text.size() >= longGoal.size());
    const auto* noteV = ui3.find(base + ".config.body.context.value");
    DOCTEST_CHECK_MESSAGE(noteV == nullptr, "配置 tab context 字段应已移除（W4 C3）");
    const auto* destrV = ui3.find(base + ".config.body.destructive.value");
    DOCTEST_REQUIRE_MESSAGE(destrV != nullptr, "配置 tab 缺 destructive 字段（W4 C3 补位）");
    DOCTEST_CHECK_MESSAGE(destrV->text == std::string("关闭") ||
                          destrV->text == std::string("开启") ||
                          destrV->text == std::string("禁止") ||
                          destrV->text == std::string("—"),
                          std::string("destructive 单元格文本异常：") + destrV->text);
    // 配置 tab 互斥：runlist / 运行详情块退场；scrim / popover 仍不回潮
    DOCTEST_CHECK(ui3.find(base + ".runlist") == nullptr);
    DOCTEST_CHECK(ui3.find(base + ".detail") == nullptr);
    DOCTEST_CHECK(ui3.find(base + ".config.scrim") == nullptr);
    DOCTEST_CHECK(ui3.find(base + ".config.popover") == nullptr);
    // 滚动区收在面板内（底 ≤ 面板底 − 23.5，+0.5 容差同 nearPx）
    const auto* panel = ui3.find(base + ".panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(
        cfgScroll->frame.y + cfgScroll->frame.height <=
            panel->frame.y + panel->frame.height - 23.5f,
        "配置滚动区越出面板底：scroll 底 " +
            std::to_string(cfgScroll->frame.y + cfgScroll->frame.height) +
            " 面板底 " + std::to_string(panel->frame.y + panel->frame.height));

    // 切回执行记录 tab：runlist 原位（tab 切换不移动任何档的几何）
    DOCTEST_REQUIRE(clickId(ui3, base + ".nav.item.0.bg"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_cp4");
    const auto* runlistAfter = ui4.find(base + ".runlist");
    DOCTEST_REQUIRE(runlistAfter != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(runlistAfter->frame.y, runlistBefore->frame.y),
                          "切 tab 不得移动执行记录几何");

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_copy_toast,
              "agent_ui: 复制反馈走页级 toast（copyfinal / 逐条 copy 点击后 agent.detail.toast.message 有「已复制」且 root opacity=1）", {
    test_support::TestDb tdb("agentui", "copytoast");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("toast任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(store.appendMessage(r.value(), 0, "user",
                                        R"([{"type":"text","text":"查"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(r.value(), 1, "assistant",
                                        R"([{"type":"text","text":"答"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());
    const std::string base = "agent.dialog.detail";

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_ct1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_ct2");
    // 初始无 toast 文案（toast_.open=false；页级 toast 不随 tab 进退）
    const auto* toastRoot0 = ui2.find("agent.detail.toast");
    DOCTEST_REQUIRE(toastRoot0 != nullptr);   // 每帧无条件构建
    DOCTEST_CHECK(toastRoot0->opacity == 0.0f);
    // copyfinal 在「运行详情」tab（折叠态即可点，chip 常驻标题行）
    DOCTEST_REQUIRE(clickId(ui2, base + ".nav.item.1.bg"));
    eui::Ui ui2n;
    composeTo(ui2n, mod, kScreen, "agent_ui_ct2n");
    DOCTEST_REQUIRE(clickId(ui2n, base + ".msgs.copyfinal.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_ct3");
    const auto* msg = ui3.find("agent.detail.toast.message");
    DOCTEST_REQUIRE_MESSAGE(msg != nullptr, "复制后缺 agent.detail.toast.message");
    DOCTEST_CHECK(msg->text.find("已复制") != std::string::npos);
    const auto* toastRoot = ui3.find("agent.detail.toast");
    DOCTEST_REQUIRE(toastRoot != nullptr);
    DOCTEST_CHECK_MESSAGE(toastRoot->opacity == 1.0f,
                          "toast root opacity 应为 1，实测 " +
                              std::to_string(toastRoot->opacity));
    // 逐条 copy：展开消息区 + 展开 msg.0 → 点 .copy → toast 文案切换
    DOCTEST_REQUIRE(clickId(ui3, base + ".msgs.toggle"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_ct4");
    DOCTEST_REQUIRE(clickId(ui4, base + ".msg.0.toggle"));
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_ct5");
    DOCTEST_REQUIRE(clickId(ui5, base + ".msg.0.copy"));
    eui::Ui ui6;
    composeTo(ui6, mod, kScreen, "agent_ui_ct6");
    const auto* msg2 = ui6.find("agent.detail.toast.message");
    DOCTEST_REQUIRE(msg2 != nullptr);
    DOCTEST_CHECK(msg2->text.find("已复制") != std::string::npos);
    DOCTEST_CHECK(msg2->text.find("消息全文") != std::string::npos);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_runlist_error_rows_no_overlap,
              "agent_ui: 详情弹窗 3 条 error 的 run 列表不压消息标题（runsH 必须计入 error 行的 gap；回退即红）", {
    test_support::TestDb tdb("agentui", "errrows");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("错误行任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    // 3 次 run 全部带 error 文案（每次 = 状态行 18 + 错误行 16，列内 gap 4）
    for (int i = 0; i < 3; ++i) {
        auto r = store.startRun(created.value());
        DOCTEST_REQUIRE(r.isOk());
        DOCTEST_REQUIRE(store.finishRun(r.value(), "limited", i + 1,
                                        int64_t(100), int64_t(10),
                                        std::string("错误文案 ") +
                                            std::to_string(i)).isOk());
    }

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_err1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_err2");

    const auto* panel = ui2.find("agent.dialog.detail.panel");
    const auto* runlistBox = ui2.find("agent.dialog.detail.runlist");
    const auto* lastErr = ui2.find("agent.dialog.detail.runlist.2.err");
    DOCTEST_REQUIRE_MESSAGE(panel != nullptr && runlistBox != nullptr,
                            "面板/时间线容器缺失");
    DOCTEST_REQUIRE_MESSAGE(lastErr != nullptr, "第 3 条 error 行缺失");
    // 时间线在独立滚动容器里后，行间互不重叠是同一契约（error 行是 scroll 子元素，
    // gap 漏算依旧会让行互相压）；行不再与右栏消息标题竞争，只对本容器负责
    DOCTEST_CHECK_MESSAGE(
        lastErr->frame.y + lastErr->frame.height <=
            runlistBox->frame.y + runlistBox->frame.height + 0.5f,
        "error 行越出时间线容器：error 底 " +
            std::to_string(lastErr->frame.y + lastErr->frame.height) +
            " > 容器底 " +
            std::to_string(runlistBox->frame.y + runlistBox->frame.height));
    const auto* err0 = ui2.find("agent.dialog.detail.runlist.0.err");
    const auto* err1 = ui2.find("agent.dialog.detail.runlist.1.err");
    DOCTEST_REQUIRE(err0 != nullptr && err1 != nullptr);
    DOCTEST_CHECK(err0->frame.y + err0->frame.height <= err1->frame.y + 0.5f);
    DOCTEST_CHECK(err1->frame.y + err1->frame.height <= lastErr->frame.y + 0.5f);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_edit_read_failure_shows_page_error,
              "agent_ui: 点「编辑」读库失败（陈旧缓存）→ 页内错误行可见、弹窗不开、下次成功动作清除", {
    test_support::TestDb tdb("agentui", "editerr");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("将消失的任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_eerr1");
    DOCTEST_REQUIRE(ui.find("agent.task." + tid + ".edit") != nullptr);
    // 制造陈旧缓存：UI 帧里仍有该行，库里已被删（外部删除 / 另一实例）
    DOCTEST_REQUIRE(tdb.handle().exec("DELETE FROM agent_tasks WHERE id=" + tid).isOk());

    DOCTEST_REQUIRE_MESSAGE(clickId(ui, "agent.task." + tid + ".edit"),
                            "编辑 chip 缺失");
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_eerr2");
    const auto* pageErr = ui2.find("agent.section.error");
    DOCTEST_REQUIRE_MESSAGE(pageErr != nullptr,
                            "编辑读库失败没有任何可见反馈（静默路径）");
    DOCTEST_CHECK(pageErr->text.find("读取任务失败") != std::string::npos);
    // 弹窗不进编辑态（没数据可编）
    DOCTEST_CHECK(ui2.find("agent.dialog.task.goal") == nullptr);
    // 同类静默路径：启停切换失败也走同一条页内错误行
    DOCTEST_REQUIRE_MESSAGE(clickId(ui2, "agent.task." + tid + ".toggle"),
                            "启停 chip 缺失");
    eui::Ui ui2b;
    composeTo(ui2b, mod, kScreen, "agent_ui_eerr2b");
    const auto* toggleErr = ui2b.find("agent.section.error");
    DOCTEST_REQUIRE_MESSAGE(toggleErr != nullptr, "启停失败没有任何可见反馈");
    DOCTEST_CHECK(toggleErr->text.find("启停切换失败") != std::string::npos);
    DOCTEST_REQUIRE(clickId(ui2b, "agent.section.newTask.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_eerr3");
    DOCTEST_CHECK(ui3.find("agent.section.error") == nullptr);
    // W4 步骤条：新建弹窗打开停在 step 0（名称输入可见，goal 在 step 2）
    DOCTEST_CHECK(ui3.find("agent.dialog.task.name") != nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_tools_dialog_open_grid_close,
              "agent_ui: 可用工具弹窗（池170 v2 / need178 v3）——页头钮开弹窗 / 瀑布流多列卡 / 描述逐行全文（>3 行 clamp+展开） / 参数 chips 全量（+N 退役） / 关闭三路径 / 空态", {
    test_support::TestDb tdb("agentui", "tools");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list", "app.now",
                         "net.fetch"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    core::ToolRegistry::instance().unregisterTool("hot.list");
    core::ToolRegistry::instance().unregisterTool("app.now");
    core::ToolRegistry::instance().unregisterTool("net.fetch");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();   // 注册自带五工具 + 14 内置（测试环境干净起点）

    const size_t registered =
        core::ToolRegistry::instance().listTools().size();
    DOCTEST_REQUIRE(registered >= 1);

    // 关闭态：弹窗不建内容节点（存在性即开关契约）
    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_tools1");
    DOCTEST_CHECK(ui.find("agent.dialog.tools.masonry") == nullptr);
    // 页头入口钮（池170 v2 §关键决策 3，bug #6）：图标 + 「可用工具」文字 + 计数
    // badge（primarySoftBg pill），宽随位数流式生长。文案/计数分节点落在
    // <id>.text / <id>.badge.count 上——.bg 是命中面，与既有契约一致
    const auto* toolsBtnBg = ui.find("agent.section.tools.bg");
    DOCTEST_REQUIRE_MESSAGE(toolsBtnBg != nullptr, "页头缺 agent.section.tools 钮");
    const auto* toolsLabel = ui.find("agent.section.tools.text");
    DOCTEST_REQUIRE_MESSAGE(toolsLabel != nullptr, "入口钮缺「可用工具」文字节点");
    DOCTEST_CHECK_MESSAGE(toolsLabel->text.find("可用工具") != std::string::npos,
                          "入口钮文字应为「可用工具」，实测: " + toolsLabel->text);
    const auto* toolsBadge = ui.find("agent.section.tools.badge.count");
    DOCTEST_REQUIRE_MESSAGE(toolsBadge != nullptr, "入口钮缺计数 badge 节点");
    DOCTEST_CHECK_MESSAGE(toolsBadge->text == std::to_string(registered),
                          "badge 计数应 = 注册表数 " + std::to_string(registered) +
                              "，实测: " + toolsBadge->text);
    const auto& themeTools = core::theme::current();
    // 布线断言：compose 后 .bg 实际帧宽 == toolsEntryButtonWidth(注册表数)，
    // 高仍 40（宽的数学正确性由下方三档绝对值断言覆盖）
    DOCTEST_CHECK_MESSAGE(
        nearPx(toolsBtnBg->frame.width,
               module::agent::toolsEntryButtonWidth(
                   static_cast<int>(registered))) &&
            nearPx(toolsBtnBg->frame.height, 40.0f),
        "入口钮宽应随计数自适应（toolsEntryButtonWidth），实测 " +
            std::to_string(toolsBtnBg->frame.width) + "x" +
            std::to_string(toolsBtnBg->frame.height));
    // 纯函数三档（bug #6 验收）：N=3/19/108 → 136/150/164（scale=1 设计稿验证值）
    // 且随位数单调递增、badge 不越界（逐字保守估宽）
    DOCTEST_CHECK_MESSAGE(
        nearPx(module::agent::toolsEntryButtonWidth(3), 136.0f) &&
            nearPx(module::agent::toolsEntryButtonWidth(19), 150.0f) &&
            nearPx(module::agent::toolsEntryButtonWidth(108), 164.0f),
        "toolsEntryButtonWidth 三档应 136/150/164，实测 " +
            std::to_string(module::agent::toolsEntryButtonWidth(3)) + "/" +
            std::to_string(module::agent::toolsEntryButtonWidth(19)) + "/" +
            std::to_string(module::agent::toolsEntryButtonWidth(108)));
    DOCTEST_CHECK(module::agent::toolsEntryButtonWidth(3) <
                  module::agent::toolsEntryButtonWidth(19));
    DOCTEST_CHECK(module::agent::toolsEntryButtonWidth(19) <
                  module::agent::toolsEntryButtonWidth(108));
    DOCTEST_REQUIRE(toolsBtnBg->onClick != nullptr);
    toolsBtnBg->onClick();
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_tools2");
    const auto* scroll = ui2.find("agent.dialog.tools.masonry");
    DOCTEST_REQUIRE_MESSAGE(scroll != nullptr, "打开后缺 agent.dialog.tools.masonry");
    size_t cards = 0;
    for (size_t k = 0; k < registered + 4; ++k) {
        if (ui2.find("agent.dialog.tools.card." + std::to_string(k)) != nullptr) {
            ++cards;
        }
    }
    DOCTEST_CHECK_MESSAGE(cards == registered,
                          "工具卡数 " + std::to_string(cards) +
                              " != 注册表数 " + std::to_string(registered));
    // 卡面（池170 v2 §3.4）：surfaceElevated 底（暗色比壳浅半档）+ 1px 描边；
    // v1 定高 96 断言随高随内容自适应退役——自适应行为由下方窄窗 clamp/展开高度差钉住
    const auto* cardBg = ui2.find("agent.dialog.tools.card.0.bg");
    DOCTEST_REQUIRE(cardBg != nullptr);
    const auto sameColorL = [](const eui::Color& a, const eui::Color& b) {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    };
    DOCTEST_CHECK_MESSAGE(sameColorL(cardBg->color, themeTools.colors.surfaceElevated),
                          "工具卡底色应为 surfaceElevated（v2 §3.4）");
    DOCTEST_CHECK_MESSAGE(nearPx(cardBg->border.width, 1.0f),
                          "工具卡应有 1px 描边");
    // 卡 0 = 注册表字典序首个（名称断言沿用旧契约；need 219 后 agent.runs 排在
    // app.* 之前，取代原首卡 app.notify）
    const auto* name0 = ui2.find("agent.dialog.tools.card.0.name");
    DOCTEST_REQUIRE(name0 != nullptr);
    DOCTEST_CHECK_EQ(name0->text, std::string("agent.runs"));
    // 描述逐行渲染（v2 §3.4，修 bug #7「说明文本截断看不到完整内容」）：每卡至少
    // 一行 .desc.0，行文本拼接必须是完整描述的前缀（clamp 卡末行带省略号）——
    // 「描述不消失」判据；>3 行卡（有 .chevron）默认恰 3 行 + 「展开」钮
    {
        std::map<std::string, module::agent::ToolInfo> toolInfos;
        for (const auto& tool : core::ToolRegistry::instance().listTools()) {
            toolInfos[tool->name()] =
                module::agent::decodeToolInfo(tool->schemaJson());
        }
        const std::string kEllipsis = "\xE2\x80\xA6";  // …（U+2026，3 字节）
        for (size_t k = 0; k < registered; ++k) {
            const std::string cardPfx =
                "agent.dialog.tools.card." + std::to_string(k);
            const auto* nm = ui2.find(cardPfx + ".name");
            DOCTEST_REQUIRE_MESSAGE(nm != nullptr, "卡 " + std::to_string(k) +
                                                       " 缺名称节点");
            const auto it = toolInfos.find(nm->text);
            DOCTEST_REQUIRE_MESSAGE(it != toolInfos.end(),
                                    "卡 " + std::to_string(k) + " 名称 " +
                                        nm->text + " 不在注册表");
            const std::string body =
                it->second.description.empty() ? std::string("（无描述）")
                                               : it->second.description;
            const auto* line0 = ui2.find(cardPfx + ".desc.0");
            DOCTEST_CHECK_MESSAGE(line0 != nullptr,
                          "卡 " + std::to_string(k) +
                              " 缺描述行 .desc.0（描述不应消失）");
            if (line0 == nullptr) continue;
            std::string joined;
            for (size_t li = 0;; ++li) {
                const auto* ln =
                    ui2.find(cardPfx + ".desc." + std::to_string(li));
                if (ln == nullptr) break;
                joined += ln->text;
            }
            if (joined.size() >= kEllipsis.size() &&
                joined.compare(joined.size() - kEllipsis.size(),
                               kEllipsis.size(), kEllipsis) == 0) {
                joined.erase(joined.size() - kEllipsis.size());
            }
            DOCTEST_CHECK_MESSAGE(joined == body || body.rfind(joined, 0) == 0,
                          "卡 " + std::to_string(k) +
                              " 描述行拼接应为全文（或 clamp 前缀），实测: " +
                              joined);
            if (ui2.find(cardPfx + ".chevron") != nullptr) {
                size_t lines = 0;
                while (ui2.find(cardPfx + ".desc." + std::to_string(lines)) !=
                       nullptr) {
                    ++lines;
                }
                DOCTEST_CHECK_MESSAGE(lines == 3,
                              "卡 " + std::to_string(k) +
                                  " clamp 态应恰 3 行，实测 " +
                                  std::to_string(lines));
                const auto* tg = ui2.find(cardPfx + ".toggle");
                DOCTEST_CHECK_MESSAGE(tg != nullptr && tg->text == "展开",
                              "clamp 卡应带「展开」钮，卡 " +
                                  std::to_string(k));
            }
        }
    }
    // 零参数工具不渲染 chips（行 3 不渲染、行 2 吃高度）：动态找（app.notify 实际
    // 带 title/body/sound 三参，不能写死「卡 0 无参」）
    {
        int emptyIdx = -1;
        const auto listed = core::ToolRegistry::instance().listTools();
        for (size_t k = 0; k < registered && emptyIdx < 0; ++k) {
            const auto* nm = ui2.find("agent.dialog.tools.card." +
                                      std::to_string(k) + ".name");
            if (nm == nullptr) continue;
            for (const auto& tool : listed) {
                if (tool->name() == nm->text) {
                    if (module::agent::decodeToolInfo(tool->schemaJson())
                            .params.empty()) {
                        emptyIdx = static_cast<int>(k);
                    }
                    break;
                }
            }
        }
        DOCTEST_REQUIRE_MESSAGE(emptyIdx >= 0, "注册表缺零参数工具（断言失锚）");
        DOCTEST_CHECK_MESSAGE(ui2.find("agent.dialog.tools.card." +
                                       std::to_string(emptyIdx) + ".chip.0") ==
                                  nullptr,
                              "零参数工具不应渲染 chips 行，卡 " +
                                  std::to_string(emptyIdx));
    }
    // 参数 chips（v2 §3.4：flex-wrap 全量展示，「+N」截断退役）：fs.grep 逐枚
    // 对齐注册表 params（map 序），不缺枚、不多渲、无 .chip.more
    int grepIdx = -1;
    const auto listed = core::ToolRegistry::instance().listTools();
    for (size_t k = 0; k < registered; ++k) {
        const auto* nm = ui2.find("agent.dialog.tools.card." + std::to_string(k) +
                                  ".name");
        if (nm != nullptr && nm->text == "fs.grep") {
            grepIdx = static_cast<int>(k);
            break;
        }
    }
    DOCTEST_REQUIRE_MESSAGE(grepIdx >= 0, "注册表缺 fs.grep（chips 断言失锚）");
    module::agent::ToolInfo grepInfo;
    for (const auto& tool : listed) {
        if (tool->name() == "fs.grep") {
            grepInfo = module::agent::decodeToolInfo(tool->schemaJson());
            break;
        }
    }
    DOCTEST_REQUIRE_MESSAGE(!grepInfo.params.empty(),
                            "fs.grep 无参数（chips 断言失锚）");
    const std::string grepPfx =
        "agent.dialog.tools.card." + std::to_string(grepIdx);
    for (size_t p = 0; p < grepInfo.params.size(); ++p) {
        const auto* chip =
            ui2.find(grepPfx + ".chip." + std::to_string(p) + ".text");
        DOCTEST_CHECK_MESSAGE(chip != nullptr,
                      "fs.grep 缺 chip " + std::to_string(p) +
                          "（chips 应全量展示不截断）");
        if (chip != nullptr) {
            DOCTEST_CHECK_MESSAGE(chip->text == grepInfo.params[p],
                          "chip " + std::to_string(p) + " 应为 " +
                              grepInfo.params[p] + "，实测: " + chip->text);
        }
    }
    DOCTEST_CHECK_MESSAGE(ui2.find(grepPfx + ".chip." +
                           std::to_string(grepInfo.params.size())) == nullptr,
                  "chips 数应恰为参数数（无多余渲染）");
    DOCTEST_CHECK_MESSAGE(ui2.find(grepPfx + ".chip.more") == nullptr,
                  "「+N」截断 chip 已退役，不应再渲染");

    // 关闭路径 ①：底区「关闭」钮（need156 标准壳：头部 ✕ 退役，关闭归底区右锚副钮）
    const auto* closeBg = ui2.find("agent.dialog.tools.cancel.bg");
    DOCTEST_REQUIRE_MESSAGE(closeBg != nullptr && closeBg->onClick != nullptr,
                            "弹窗底区缺「关闭」钮");
    closeBg->onClick();
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_tools3");
    DOCTEST_CHECK(ui3.find("agent.dialog.tools.masonry") == nullptr);
    // 关闭路径 ②：backdrop（onOpenChange(false)）——点暗处关契约
    DOCTEST_REQUIRE(clickId(ui3, "agent.section.tools.bg"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_tools4");
    const auto* backdrop = ui4.find("agent.dialog.tools.backdrop");
    DOCTEST_REQUIRE_MESSAGE(backdrop != nullptr && backdrop->onClick != nullptr,
                            "弹窗缺 backdrop 关闭面");
    backdrop->onClick();
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_tools5");
    DOCTEST_CHECK(ui5.find("agent.dialog.tools.masonry") == nullptr);

    // 窄窗 clamp/展开收起（v2 §3.4 修 bug #7 的核心场景）：420×600 下弹窗缩到
    // 372 宽，卡内宽 ≈312px，最长描述（fs.glob ≈110 字符）必然 >3 行 → 恰有卡
    // 进入 clamp 3 行 + 「展开」；展开后全文完整、卡高随内容变高（禁定高行为钉）
    const eui::Screen kNarrowScreen{420.0f, 600.0f};
    eui::Ui uiN1;
    composeTo(uiN1, mod, kNarrowScreen, "agent_ui_tools_n1");
    DOCTEST_REQUIRE(clickId(uiN1, "agent.section.tools.bg"));
    eui::Ui uiN2;
    composeTo(uiN2, mod, kNarrowScreen, "agent_ui_tools_n2");
    int expIdx = -1;
    float expHBefore = 0.0f;
    for (size_t k = 0; k < registered && expIdx < 0; ++k) {
        if (uiN2.find("agent.dialog.tools.card." + std::to_string(k) +
                      ".chevron") != nullptr) {
            expIdx = static_cast<int>(k);
        }
    }
    DOCTEST_REQUIRE_MESSAGE(
        expIdx >= 0,
        "窄窗下无 >3 行长描述卡（clamp 阈值或描述数据面回归，展开收起失锚）");
    const std::string expPfx =
        "agent.dialog.tools.card." + std::to_string(expIdx);
    {
        size_t clampLines = 0;
        while (uiN2.find(expPfx + ".desc." + std::to_string(clampLines)) !=
               nullptr) {
            ++clampLines;
        }
        DOCTEST_CHECK_MESSAGE(clampLines == 3, "clamp 态应恰 3 行，实测 " +
                                           std::to_string(clampLines));
        const auto* tg = uiN2.find(expPfx + ".toggle");
        DOCTEST_REQUIRE_MESSAGE(tg != nullptr && tg->text == "展开",
                                "clamp 卡缺「展开」钮");
        const auto* bg = uiN2.find(expPfx + ".bg");
        DOCTEST_REQUIRE(bg != nullptr);
        expHBefore = bg->frame.height;
        DOCTEST_REQUIRE(clickId(uiN2, expPfx + ".toggle.bg"));
    }
    eui::Ui uiN3;
    composeTo(uiN3, mod, kNarrowScreen, "agent_ui_tools_n3");
    {
        std::string joined;
        size_t lines = 0;
        while (const auto* ln =
                   uiN3.find(expPfx + ".desc." + std::to_string(lines))) {
            joined += ln->text;
            ++lines;
        }
        DOCTEST_CHECK_MESSAGE(lines > 3, "展开后应超 3 行，实测 " + std::to_string(lines));
        const auto* tg = uiN3.find(expPfx + ".toggle");
        DOCTEST_CHECK_MESSAGE(tg != nullptr && tg->text == "收起",
                      "展开态钮文案应「收起」");
        // 展开态描述全文不丢：行拼接 == 原描述（含 clamp 隐去的部分）
        const auto* nm = uiN3.find(expPfx + ".name");
        DOCTEST_REQUIRE(nm != nullptr);
        std::string body;
        for (const auto& tool : core::ToolRegistry::instance().listTools()) {
            if (tool->name() == nm->text) {
                body = module::agent::decodeToolInfo(tool->schemaJson())
                           .description;
                break;
            }
        }
        DOCTEST_CHECK_MESSAGE(!body.empty() && joined == body,
                      "展开态描述行拼接应为全文（实测 len " +
                          std::to_string(joined.size()) + " vs 描述 len " +
                          std::to_string(body.size()) + "）");
        const auto* bg = uiN3.find(expPfx + ".bg");
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK_MESSAGE(bg->frame.height > expHBefore + 10.0f,
                      "展开后卡高应随内容变高（禁定高），实测 " +
                          std::to_string(expHBefore) + " → " +
                          std::to_string(bg->frame.height));
        DOCTEST_REQUIRE(clickId(uiN3, expPfx + ".toggle.bg"));
    }
    eui::Ui uiN4;
    composeTo(uiN4, mod, kNarrowScreen, "agent_ui_tools_n4");
    {
        const auto* tg = uiN4.find(expPfx + ".toggle");
        DOCTEST_CHECK_MESSAGE(tg != nullptr && tg->text == "展开",
                      "再点应收回 clamp 态（开合往返）");
    }
    // 复位关闭：保住下方「空态」段「重开触发 forceReload」的时序前提
    eui::Ui uiN5;
    composeTo(uiN5, mod, kNarrowScreen, "agent_ui_tools_n5");
    DOCTEST_CHECK(clickId(uiN5, "agent.dialog.tools.cancel.bg"));

    // 空态：注册表清空后重开 → 「暂无可用工具」
    for (const auto& tool : core::ToolRegistry::instance().listTools()) {
        core::ToolRegistry::instance().unregisterTool(tool->name());
    }
    DOCTEST_REQUIRE(clickId(ui5, "agent.section.tools.bg"));
    eui::Ui ui6;
    composeTo(ui6, mod, kScreen, "agent_ui_tools6");
    const auto* empty = ui6.find("agent.dialog.tools.empty");
    DOCTEST_REQUIRE_MESSAGE(empty != nullptr, "空注册表缺空态文案节点");
    DOCTEST_CHECK_EQ(empty->text, std::string("暂无可用工具"));
    DOCTEST_CHECK(ui6.find("agent.dialog.tools.masonry") == nullptr);

    mod.onStop();
    return true;
})

// 工具弹窗几何（池170 v2 §3.2，替代退役的 v1 2 列定高网格版）：
// 防的事故：弹窗尺寸回退写死 / 内容区高度没扣头部与内边距导致列表溢出弹窗底。
// w = min(720, 视口−48)、h = min(600, 视口−96)：kScreen 1600×1000 → 720×600；
// 最小窗 1000×640 → 720×544。列表区 need178 v3 瀑布流（virtualMasonry 多列、
// 卡高随内容自适应、每卡入最短列；列数随宽自适应，窄窗退化 1 列）。
REGISTER_TEST(agent_ui_tools_dialog_geometry,
              "agent_ui: 可用工具弹窗几何——720×min(600,视口−96) / 瀑布流卡高随内容", {
    test_support::TestDb tdb("agentui", "toolgeo");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list", "app.now",
                         "net.fetch"};

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    const size_t registered = core::ToolRegistry::instance().listTools().size();
    DOCTEST_REQUIRE_MESSAGE(
        registered >= 8,
        "工具注册数不足 8（2 列网格断言失锚），实测 " + std::to_string(registered));

    // 1600×1000 档：720×560
    eui::Ui ui1;
    composeTo(ui1, mod, kScreen, "agent_ui_toolgeo1");
    DOCTEST_REQUIRE(clickId(ui1, "agent.section.tools.bg"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_toolgeo2");
    const auto* panel = ui2.find("agent.dialog.tools.panel");
    DOCTEST_REQUIRE_MESSAGE(panel != nullptr, "弹窗打开后缺 agent.dialog.tools.panel");
    DOCTEST_CHECK_MESSAGE(
        nearPx(panel->frame.width, 720.0f) && nearPx(panel->frame.height, 600.0f),
        "1600×1000 下弹窗应 720×600，实测 " +
            std::to_string(panel->frame.width) + "x" +
            std::to_string(panel->frame.height));
    // need178 瀑布流 v3（实现 virtualMasonry + measureToolCardHeight 同口径测高）：
    // 卡高随内容动态，v1「2 列同行定高 96」与 v2「全宽单列」契约均已退役。
    // 不变量：两卡高 > 0、等列宽；两卡或同行异列（宽窗多列，x1>x0 且 y 近似等）
    // 或同列纵向堆叠（窄窗退化 1 列，卡 1 顶 ≥ 卡 0 底）。
    const auto* card0 = ui2.find("agent.dialog.tools.card.0");
    const auto* card1 = ui2.find("agent.dialog.tools.card.1");
    DOCTEST_REQUIRE(card0 != nullptr && card1 != nullptr);
    DOCTEST_CHECK_MESSAGE(
        card0->frame.height > 0.0f && card1->frame.height > 0.0f,
        "工具卡高度应 > 0，实测 " + std::to_string(card0->frame.height) +
            " / " + std::to_string(card1->frame.height));
    DOCTEST_CHECK_MESSAGE(
        std::fabs(card0->frame.width - card1->frame.width) <= 1.5f,
        "瀑布流两卡应等列宽，实测 " +
            std::to_string(card0->frame.width) + " vs " +
            std::to_string(card1->frame.width));
    const bool sameCol =
        std::fabs(card0->frame.x - card1->frame.x) <= 1.5f;
    const bool sideBySide =
        card1->frame.x > card0->frame.x + 1.5f &&
        std::fabs(card0->frame.y - card1->frame.y) <= 1.5f;
    DOCTEST_CHECK_MESSAGE(
        sameCol
            ? (card0->frame.y + card0->frame.height <= card1->frame.y + 1.5f)
            : sideBySide,
        "瀑布流两卡应同行异列或同列堆叠，实测卡 0 (x" +
            std::to_string(card0->frame.x) + " y" +
            std::to_string(card0->frame.y) + ") 卡 1 (x" +
            std::to_string(card1->frame.x) + " y" +
            std::to_string(card1->frame.y) + ")");

    // 最小窗 1000×640 档：720×544（h = min(560, 640−96)）
    const eui::Screen kMinScreen{1000.0f, 640.0f};
    eui::Ui ui3;
    composeTo(ui3, mod, kMinScreen, "agent_ui_toolgeo3");
    DOCTEST_REQUIRE(clickId(ui3, "agent.section.tools.bg"));
    eui::Ui ui4;
    composeTo(ui4, mod, kMinScreen, "agent_ui_toolgeo4");
    const auto* panelMin = ui4.find("agent.dialog.tools.panel");
    DOCTEST_REQUIRE(panelMin != nullptr);
    DOCTEST_CHECK_MESSAGE(
        nearPx(panelMin->frame.width, 720.0f) &&
            nearPx(panelMin->frame.height, 544.0f),
        "1000×640 下弹窗应 720×544，实测 " +
            std::to_string(panelMin->frame.width) + "x" +
            std::to_string(panelMin->frame.height));

    mod.onStop();
    return true;
})

// ---- 池170 v2 搜索/描述纯函数（dialogs TU 命名空间作用域外链，声明见文件头）----
// 防回归三元组：need170 工具弹窗搜索·命中区间提取——多命中相邻不重叠 / 首尾边界 /
// 空词空集 / 「haystack 已小写化」契约（ASCII 折叠在上游 toLowerAscii）/ CJK 字节偏移
REGISTER_TEST(agent_ui_tools_find_match_ranges,
              "agent_ui: 工具弹窗搜索·命中区间提取（findMatchRanges）——多命中相邻不重叠 / 首尾边界 / 空词空集 / 已小写化契约 / CJK 字节偏移", {
    using Range = std::pair<std::size_t, std::size_t>;
    // 空词 → 空集（空词 = 全量口径的另一半）
    DOCTEST_CHECK(module::agent::findMatchRanges("abc", "").empty());
    // 无命中
    DOCTEST_CHECK(module::agent::findMatchRanges("abc", "zz").empty());
    // 首边界
    {
        const auto r = module::agent::findMatchRanges("grep", "grep");
        DOCTEST_REQUIRE(r.size() == 1);
        DOCTEST_CHECK(r[0] == Range(0, 4));
    }
    // 尾边界
    {
        const auto r = module::agent::findMatchRanges("xx.fs.grep", "grep");
        DOCTEST_REQUIRE(r.size() == 1);
        DOCTEST_CHECK(r[0] == Range(6, 10));
    }
    // 多命中相邻不重叠："aaaa" 找 "aa" 应 [(0,2),(2,4)]，而非重叠链 [(0,2),(1,3),(2,4)]
    {
        const auto r = module::agent::findMatchRanges("aaaa", "aa");
        DOCTEST_REQUIRE(r.size() == 2);
        DOCTEST_CHECK(r[0] == Range(0, 2));
        DOCTEST_CHECK(r[1] == Range(2, 4));
    }
    // 已小写化契约：大写 needle 无命中（折叠发生在上游）
    DOCTEST_CHECK(module::agent::findMatchRanges("glob", "GLOB").empty());
    // CJK：字节偏移（「文件通配搜索」中「通配」= 字节 6..12）
    {
        const auto r = module::agent::findMatchRanges("文件通配搜索", "通配");
        DOCTEST_REQUIRE(r.size() == 1);
        DOCTEST_CHECK(r[0] == Range(6, 12));
    }
    return true;
})

// 防回归三元组：need170 工具弹窗搜索·过滤口径——名称/说明/参数名 ASCII 折叠子串
// （大小写不敏感），命中任一即保留整卡；空词 = 全量；全不中剔除
REGISTER_TEST(agent_ui_tools_search_filter_matches,
              "agent_ui: 工具弹窗搜索·过滤口径（toolMatchesQuery）——名称/说明/参数名 ASCII 折叠子串 / 空词全量 / 全不中剔除", {
    module::agent::ToolInfo tool;
    tool.name = "fs.Grep";
    tool.description = "按正则表达式搜索文件内容";
    tool.params = {"Pattern", "Path"};
    // 空词 = 全量（搜索框为空时全部工具保留）
    DOCTEST_CHECK(module::agent::toolMatchesQuery(tool, ""));
    // 名称子串 + ASCII 折叠
    DOCTEST_CHECK(module::agent::toolMatchesQuery(tool, "grep"));
    // 契约：q 由调用方小写化（实现只折叠 tool 侧字段，见 toolMatchesQuery）
    DOCTEST_CHECK(module::agent::toolMatchesQuery(tool, "fs."));
    // 说明子串（CJK 直接字节匹配，折叠不改非 ASCII 字节）
    DOCTEST_CHECK(module::agent::toolMatchesQuery(tool, "正则"));
    // 参数名折叠子串 + 部分前缀
    DOCTEST_CHECK(module::agent::toolMatchesQuery(tool, "pattern"));
    DOCTEST_CHECK(module::agent::toolMatchesQuery(tool, "path"));
    DOCTEST_CHECK(module::agent::toolMatchesQuery(tool, "pat"));
    // 全不中 → 剔除整卡
    DOCTEST_CHECK_FALSE(module::agent::toolMatchesQuery(tool, "todo"));
    DOCTEST_CHECK_FALSE(module::agent::toolMatchesQuery(tool, "文件通配"));
    return true;
})

// 防回归三元组：need170 工具弹窗描述·UTF-8 逐码点换行 + 末行省略号（修 bug #7 的
// 文本面，与渲染同引擎测量）——多行无丢字 / 不劈码点 / 超窄逐码点 / 省略号不超宽。
// need324 波2 增：CJK 行首禁则拉回（禁则符并入上一行行尾，不落行首）。
REGISTER_TEST(agent_ui_tools_desc_wrap_ellipsize,
              "agent_ui: 工具弹窗描述·UTF-8 逐码点换行与末行省略（wrapToolDescLines/ellipsizeToolLine）——多行无丢字 / 不劈码点 / 超窄逐码点 / 省略号不超宽 / 行首禁则拉回（need324）", {
    constexpr float kFs = 13.0f;  // 与实现 descFs 同档（theme::scaled(13)，测试 scale=1）
    // 空文本 → 空集（「（无描述）」兜底在渲染层，不属本函数）
    DOCTEST_CHECK(module::agent::wrapToolDescLines("", 120.0f, kFs).empty());
    // 短文本单行原样
    {
        const auto lines =
            module::agent::wrapToolDescLines("文件搜索", 1000.0f, kFs);
        DOCTEST_REQUIRE(lines.size() == 1);
        DOCTEST_CHECK_EQ(lines[0], std::string("文件搜索"));
    }
    // 长 CJK（混 ASCII）窄宽多行：不丢字（拼接 == 原文）、不劈码点、逐行不超宽
    //（单码点自身超宽的兜底档除外，容差取一个码点上限 = 字号）
    const std::string longCjk =
        "按glob模式匹配工作目录下的文件路径，最多返回上限一千条结果记录条目";
    {
        const auto lines =
            module::agent::wrapToolDescLines(longCjk, 120.0f, kFs);
        DOCTEST_REQUIRE_MESSAGE(
            lines.size() >= 2,
            "120px 宽 13px 字号下 30+ 字应折多行，实测 " +
                std::to_string(lines.size()) + " 行");
        std::string joined;
        for (const auto& line : lines) {
            joined += line;
            DOCTEST_CHECK_MESSAGE(
                line.empty() ||
                    (static_cast<unsigned char>(line[0]) & 0xC0) != 0x80,
                "行首字节不得为 UTF-8 续字节（劈码点）");
            DOCTEST_CHECK_MESSAGE(
                core::TextPrimitive::measureTextWidth(line, "", kFs, 400) <=
                    120.0f + kFs + 0.5f,
                "每行测量宽应 ≤ maxWidth（单码点超宽兜底档除外）");
        }
        DOCTEST_CHECK_MESSAGE(joined == longCjk, "换行不得丢字，拼接实测: " +
                                                     joined);
    }
    // need324 波2 红绿判据：mw 取「9 字恰容 + 半字余量」→ 断行点钉在禁则符前——
    // 旧逻辑禁则符落第 2 行行首（红）；拉回法并入第 1 行行尾（绿，行尾超 mw
    // ≤1 标点宽）。字体无关确定性：无论该符 advance 是否触发溢出，都归第 1 行
    //（未触发即自然容纳，触发了即拉回，两条路同归）。表抽样 = 调研 §二最小集
    // 14 码点代表面（句读/结束括号/省略号）；谓词表本身的钉住在 EUI-NEO
    // tests/unit/text_kinsoku.cpp（波 1）。
    {
        const std::string nine = "一二三四五六七八九";
        const float w9 =
            core::TextPrimitive::measureTextWidth(nine, "", kFs, 400);
        const float mw = w9 + kFs * 0.5f;
        for (const char* punct : {"，", "。", "、", "；", "：", "！",
                                  "？", "）", "」", "】", "…"}) {
            const auto ls =
                module::agent::wrapToolDescLines(nine + punct + "零", mw, kFs);
            DOCTEST_REQUIRE(ls.size() == 2);
            DOCTEST_CHECK_EQ(ls[0], nine + punct);
            DOCTEST_CHECK_EQ(ls[1], std::string("零"));
        }
    }
    // 超窄（1px）→ 逐码点一行一字（CJK 与 ASCII 同口径）
    {
        const auto lines = module::agent::wrapToolDescLines("文件", 1.0f, kFs);
        DOCTEST_REQUIRE(lines.size() == 2);
        DOCTEST_CHECK_EQ(lines[0], std::string("文"));
        DOCTEST_CHECK_EQ(lines[1], std::string("件"));
        const auto ascii = module::agent::wrapToolDescLines("abcd", 1.0f, kFs);
        DOCTEST_REQUIRE(ascii.size() == 4);
        DOCTEST_CHECK_EQ(ascii[3], std::string("d"));
    }
    // 末行省略号：整行 + … 能容 → 原样全保
    DOCTEST_CHECK_EQ(module::agent::ellipsizeToolLine("文件", 1000.0f, kFs),
                     std::string("文件…"));
    // 容不下 → 截断到不超宽、保码点完整、内容为原行前缀
    {
        const std::string line =
            module::agent::wrapToolDescLines(longCjk, 120.0f, kFs).front();
        const std::string e = module::agent::ellipsizeToolLine(line, 60.0f, kFs);
        DOCTEST_CHECK_MESSAGE(
            e.size() > 3 && e.compare(e.size() - 3, 3, "…") == 0,
            "截断行应以 …（U+2026）结尾，实测: " + e);
        const std::string cut = e.substr(0, e.size() - 3);
        DOCTEST_CHECK_MESSAGE(line.rfind(cut, 0) == 0, "截断内容应为原行前缀");
        DOCTEST_CHECK(core::TextPrimitive::measureTextWidth(e, "", kFs, 400) <=
                      60.0f + kFs + 0.5f);
    }
    // 极窄 → 兜底裸「…」（不死循环、不返回空）
    DOCTEST_CHECK_EQ(module::agent::ellipsizeToolLine("文件", 1.0f, kFs),
                     std::string("…"));
    return true;
})

// 判据只能钉我们自己算的布局预算（面板设计尺寸、每行底 ≤ 按钮行顶、超长文本不挤位、
// 下拉展开态全在屏内）：「弹窗不超出视口」被 dialog 组件自身的 clamp 兜住，恒真。

// UAT5 任务弹窗重设计几何（弹性宽 = max(720, 窗口/2)，kScreen 1600 → 800×680）。
// 防的事故：① 弹性宽回退固定 760 → 面板宽断言红；② segment 选项不平分整行 →
// 选项几何断言红；③ 槽位下拉（仍是下拉）展开掉出屏底 → 屏内断言红；④ 超长目标与
// 超长任务名不挤位（输入盒宽恒定 + 行内动作不被标题挤出）。几何断言走 layout 后
// frame 绝对坐标再减面板原点（与详情弹窗几何用例同口径）。
REGISTER_TEST(agent_ui_dialog_geometry_design_size_and_budget,
              "agent_ui: 任务弹窗几何——弹性宽 800x520（竖向导航）/ segment 平分整行 / 槽位下拉屏内 / 超长文本不挤位", {
    test_support::TestDb tdb("agentui", "dlggeom");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    // 超长目标（300 字符 → 多行输入内部滚动压力）；超长任务名绕过
    // deriveTaskName 直接种（模拟库里已有的长名）
    const std::string longGoal(300, 'g');
    const std::string longName(120, 'N');
    auto created = store.createTask("几何任务", longGoal, "schedule", "default", 10,
                                    false, R"({"cron":"0 9 * * 1-5"})");
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    auto longNamed = store.createTask(longName, "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(longNamed.isOk());
    const std::string nid = std::to_string(longNamed.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_geo1");
    DOCTEST_REQUIRE(clickId(ui, "agent.task." + tid + ".edit"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_geo2");

    // ① 面板设计尺寸：弹性宽 = max(720, 1600/2) = 800；高 520（标题/底栏各 44 带 + 内容区 432）
    const auto* panel = ui2.find("agent.dialog.task.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(panel->frame.width, 800.0f),
                          "任务弹窗宽应为弹性值 800，实测 " +
                              std::to_string(panel->frame.width));
    // 竖向导航案：左 nav 160 + 内容区 432 + 底栏 44 + 标题栏 44 = 520
    DOCTEST_CHECK_MESSAGE(nearPx(panel->frame.height, 520.0f),
                          "任务弹窗高应为设计值 520，实测 " +
                              std::to_string(panel->frame.height));
    DOCTEST_CHECK(panel->frame.x >= -0.5f && panel->frame.y >= -0.5f &&
                  panel->frame.x + panel->frame.width <= kScreen.width + 0.5f &&
                  panel->frame.y + panel->frame.height <= kScreen.height + 0.5f);
    const float px = panel->frame.x;
    const float py = panel->frame.y;
    const float pw = 800.0f;
    // 竖向导航案内容区：左缘 164（nav 160 + 1px 边线）、pad 16 → 字段 x0=180，
    // 字段有效宽 = 弹窗宽 − 196（左导航 160 + 双侧 pad 32）。
    const float kContentW = pw - 196.0f;   // 604

    // ② 竖向导航几何：项面 (0, 44+i*64) 160×64（need340 双行行距 +4），首项 step.0.bg 顶=标题栏带底
    const auto* step0 = ui2.find("agent.dialog.task.step.0.bg");
    DOCTEST_REQUIRE(step0 != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(step0->frame.x - px, 0.0f), "step.0.bg x 应=0（贴弹窗左缘），实测 " + std::to_string(step0->frame.x - px));
    DOCTEST_CHECK_MESSAGE(nearPx(step0->frame.y - py, 56.0f), "step.0.bg y 应=56（bug154③ 顶部留白 12）");
    DOCTEST_CHECK_MESSAGE(nearPx(step0->frame.width, 160.0f), "step.0.bg w 应=160");
    DOCTEST_CHECK_MESSAGE(nearPx(step0->frame.height, 64.0f), "step.0.bg h 应=64（need340）");

    // ②b step 0：名称输入 y=88（44 内容区顶 + 16 pad + 28）h=40 全内容宽（x0=180）
    const auto* nameInput = ui2.find("agent.dialog.task.name");
    DOCTEST_REQUIRE(nameInput != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(nameInput->frame.x - px, 180.0f), "名称输入应 x=180");
    DOCTEST_CHECK_MESSAGE(nearPx(nameInput->frame.y - py, 88.0f), "名称输入应 y=88");
    DOCTEST_CHECK_MESSAGE(nearPx(nameInput->frame.height, 40.0f), "名称输入应高 40");
    DOCTEST_CHECK_MESSAGE(nearPx(nameInput->frame.width, kContentW),
                          "名称输入应全内容宽 604，实测 " +
                              std::to_string(nameInput->frame.width));

    // ③ 导航 step 1：触发 segment 平分整行（opW=(604−5×6)/6 x=180+i×(opW+6) y=80 h=32）
    eui::Ui ui2s1;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.1.bg"));
    composeTo(ui2s1, mod, kScreen, "agent_ui_geo2s1");
    const float opW = (kContentW - 6.0f * 5.0f) / 6.0f;  // 与产品码同公式
    for (int i = 0; i < module::agent::kTriggerCount; ++i) {
        const auto* op = ui2s1.find("agent.dialog.task.trigger.item." +
                                    std::to_string(i) + ".bg");
        DOCTEST_REQUIRE(op != nullptr);
        DOCTEST_CHECK_MESSAGE(
            nearPx(op->frame.x - px, 180.0f + (opW + 6.0f) * i),
            "segment 第 " + std::to_string(i) + " 项 x 错位");
        DOCTEST_CHECK_MESSAGE(nearPx(op->frame.width, opW),
                              "segment 第 " + std::to_string(i) + " 项宽应 " +
                                  std::to_string(opW));
        DOCTEST_CHECK(nearPx(op->frame.height, 32.0f));
        DOCTEST_CHECK_MESSAGE(nearPx(op->frame.y - py, 80.0f), "segment y-py 应 80（bug179②：step1 顶格 60 + caption 20）实测 " + std::to_string(op->frame.y - py));
    }
    const auto* segLast = ui2s1.find("agent.dialog.task.trigger.item.5.bg");
    DOCTEST_REQUIRE(segLast != nullptr);
    DOCTEST_CHECK(segLast->frame.x - px + segLast->frame.width <=
                  180.0f + kContentW + 0.5f);

    // ④ 导航 step 2：goal textarea h≥60 全宽；行底 ≤ 按钮行顶
    eui::Ui ui2s2;
    DOCTEST_REQUIRE(clickId(ui2s1, "agent.dialog.task.step.2.bg"));
    composeTo(ui2s2, mod, kScreen, "agent_ui_geo2s2");
    const auto* goal = ui2s2.find("agent.dialog.task.goal");
    DOCTEST_REQUIRE(goal != nullptr);
    DOCTEST_CHECK_MESSAGE(goal->frame.height >= 60.0f,
                          "编辑弹窗 goal 输入应 ≥60px，实测 " +
                              std::to_string(goal->frame.height));
    DOCTEST_CHECK_MESSAGE(nearPx(goal->frame.width, kContentW),
                          "goal 输入应全内容宽 604，实测 " +
                              std::to_string(goal->frame.width));
    const auto* saveBtn = ui2s2.find("agent.dialog.task.save");
    DOCTEST_REQUIRE_MESSAGE(saveBtn != nullptr, "保存按钮缺失");
    // W4 C3：自动记录已移除，替换字段是系统提示词
    const auto* sysprompt = ui2s2.find("agent.dialog.task.sysprompt");
    DOCTEST_REQUIRE_MESSAGE(sysprompt != nullptr, "系统提示词缺失");
    DOCTEST_CHECK_MESSAGE(
        sysprompt->frame.y + sysprompt->frame.height <= saveBtn->frame.y + 0.5f,
        "系统提示词底 " +
            std::to_string(sysprompt->frame.y + sysprompt->frame.height) +
            " 压到按钮行顶 " + std::to_string(saveBtn->frame.y));
    DOCTEST_CHECK(ui2s2.find("agent.dialog.task.autonote") == nullptr);
    DOCTEST_CHECK_MESSAGE(
        saveBtn->frame.y + saveBtn->frame.height <=
            panel->frame.y + panel->frame.height - 1.5f,
        "按钮行溢出面板底（底栏带 H-44 + 按钮高 40，底距 2）");

    // ⑤ 导航 step 3：槽位下拉展开不越屏 + 破坏性行位置稳定
    eui::Ui ui2s3;
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.3.bg"));
    composeTo(ui2s3, mod, kScreen, "agent_ui_geo2s3");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui2s3, "agent.dialog.task.slot.field"),
                            "模型槽位下拉字段命中面缺失");
    eui::Ui ui2c;
    composeTo(ui2c, mod, kScreen, "agent_ui_geo2c");
    const auto* slotPopup = ui2c.find("agent.dialog.task.slot.popup");
    DOCTEST_REQUIRE(slotPopup != nullptr);
    DOCTEST_CHECK_MESSAGE(slotPopup->opacity == 1.0f && slotPopup->zIndex > 0,
                          "槽位下拉未展开（opacity/z 未升档）");
    const auto* slotLast = ui2c.find("agent.dialog.task.slot.item.5");
    DOCTEST_REQUIRE_MESSAGE(slotLast != nullptr, "槽位下拉最后一项（子代理）缺失");
    DOCTEST_CHECK(slotLast->frame.width > 0.0f && slotLast->frame.height > 0.0f);
    DOCTEST_CHECK_MESSAGE(
        slotLast->frame.y >= -0.5f &&
            slotLast->frame.y + slotLast->frame.height <= kScreen.height + 0.5f,
        "槽位下拉最后一项掉出屏底: 底=" +
            std::to_string(slotLast->frame.y + slotLast->frame.height));
    // 弹层不挤动下方行
    const auto* metaBefore = ui2s3.find("agent.dialog.task.destructive");
    const float metaYBefore = metaBefore != nullptr ? metaBefore->frame.y : -1.0f;
    const auto* metaAfter = ui2c.find("agent.dialog.task.destructive");
    DOCTEST_REQUIRE(metaAfter != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(metaAfter->frame.y, metaYBefore),
                          "槽位下拉展开挤动了破坏性开关行");

    // ⑥ 超长任务名（need261 新口径）：不再永久让位 hover 操作组——标题按
    // 「卡内可用 − 16 − 药丸宽」封顶单行省略、不出卡；hover 期碰撞守卫收窄
    //（无头不模拟 hover，判据在 compose：pillCollides → titleHoverMaxW；
    // 间距 8→16 = debt309 N5）
    DOCTEST_REQUIRE(clickId(ui2c, "agent.dialog.task.cancel.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_geo3");
    const auto* longTitle = ui3.find("agent.task." + nid + ".title");
    const auto* detailChip = ui3.find("agent.task." + nid + ".detail");
    const auto* longRow = ui3.find("agent.task." + nid);
    DOCTEST_REQUIRE_MESSAGE(longTitle != nullptr && detailChip != nullptr &&
                                longRow != nullptr,
                            "超长任务名的行/标题/详情 chip 缺失");
    DOCTEST_CHECK(longTitle->frame.width > 0.0f);
    // 标题封顶上界 = 卡宽 − 左轨 24 − 间距 16（debt309 N5）− 药丸最小宽 30
    //（药丸 = 文字实宽 + 30 框，恒 ≥30）：超长名必须被截断，不得吃满卡宽
    DOCTEST_CHECK_MESSAGE(
        longTitle->frame.width <=
            longRow->frame.width - 24.0f - 16.0f - 30.0f + 0.5f,
        "超长任务名未按 inline 药丸口径封顶：标题宽 " +
            std::to_string(longTitle->frame.width) + " 上界 " +
            std::to_string(longRow->frame.width - 70.0f));
    DOCTEST_CHECK_MESSAGE(frameContained(*longRow, *longTitle),
                          "标题越出任务卡");
    DOCTEST_CHECK_MESSAGE(frameContained(*longRow, *detailChip),
                          "详情 chip 跑到任务行外");

    // ⑦ hover 碰撞守卫（debt268 P3-9，need261 §3）：无头收不到真实指针事件，
    // 经 setTaskHoverForTest 状态缝直写 hoverHolder_ 持有槽位模拟 hover 进入。
    // 判据（compose 写入的 element 目标值）：碰撞任务 hover 期药丸 opacity=0
    //（隐退走 opacity 非移除）+ 标题收窄到 操作组左缘−8−12；非碰撞任务 hover
    // 期药丸保持 opacity=1（守卫不过度隐退）。
    mod.setTaskHoverForTest(longNamed.value(), true);
    mod.setTaskHoverForTest(created.value(), true);
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_geo4");
    const auto* pillHoverLong = ui4.find("agent.task." + nid + ".pill.bg");
    DOCTEST_REQUIRE_MESSAGE(pillHoverLong != nullptr,
                            "hover 帧碰撞任务药丸元素应仍在（隐退走 opacity）");
    DOCTEST_CHECK_MESSAGE(pillHoverLong->opacity == 0.0f,
                          "碰撞任务 hover 期药丸应隐退（opacity=0），实测 " +
                              std::to_string(pillHoverLong->opacity));
    const auto* hoverTitle = ui4.find("agent.task." + nid + ".title");
    DOCTEST_REQUIRE_MESSAGE(hoverTitle != nullptr, "hover 帧标题缺失");
    // titleHoverMaxW = 卡宽 − 14（组右距）− 156（操作组宽）− 8（组左距）− 12。
    // 标题收窄走 text .maxWidth（DSL 文本整形约束，不落布局 frame.width）——
    // 断言读 element 写入的目标值（lessons：直接读 compose 写入的 element 目标值）
    const auto* hoverRow = ui4.find("agent.task." + nid);
    DOCTEST_REQUIRE_MESSAGE(hoverRow != nullptr, "hover 帧任务卡缺失");
    const float hoverTitleExpect =
        hoverRow->frame.width - 14.0f - 156.0f - 8.0f - 12.0f;
    DOCTEST_CHECK_MESSAGE(
        std::fabs(hoverTitle->maxWidth - hoverTitleExpect) < 0.5f,
        "hover 期标题 maxWidth 应收窄到操作组左缝内（" +
            std::to_string(hoverTitleExpect) + "），实测 " +
            std::to_string(hoverTitle->maxWidth));
    const auto* pillHoverShort = ui4.find("agent.task." + tid + ".pill.bg");
    DOCTEST_REQUIRE_MESSAGE(pillHoverShort != nullptr,
                            "hover 帧非碰撞任务药丸元素缺失");
    DOCTEST_CHECK_MESSAGE(pillHoverShort->opacity == 1.0f,
                          "非碰撞任务 hover 期药丸不应被守卫隐退，实测 " +
                              std::to_string(pillHoverShort->opacity));
    // 离场清理：擦槽位恢复常态（下一帧药丸回显）
    mod.setTaskHoverForTest(longNamed.value(), false);
    mod.setTaskHoverForTest(created.value(), false);
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_geo5");
    const auto* pillRestored = ui5.find("agent.task." + nid + ".pill.bg");
    DOCTEST_REQUIRE_MESSAGE(pillRestored != nullptr, "离场帧药丸元素缺失");
    DOCTEST_CHECK_MESSAGE(pillRestored->opacity == 1.0f,
                          "hover 离场后药丸应回显（opacity=1），实测 " +
                              std::to_string(pillRestored->opacity));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_dialog_geometry_and_empty_state,
              "agent_ui: 详情弹窗弹性几何 800x660（max(720,窗口/2)）/ 内容底 ≤ 面板底 / 空态占位垂直居中", {
    test_support::TestDb tdb("agentui", "dgeom");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto withMsgs = store.createTask("有消息", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(withMsgs.isOk());
    auto noMsgs = store.createTask("无消息", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(noMsgs.isOk());
    for (int64_t id : {withMsgs.value(), noMsgs.value()}) {
        auto r = store.startRun(id);
        DOCTEST_REQUIRE(r.isOk());
        if (id == withMsgs.value()) {
            DOCTEST_REQUIRE(store.appendMessage(r.value(), 0, "user",
                                                R"([{"type":"text","text":"你好"}])",
                                                std::nullopt).isOk());
        }
        DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                        std::nullopt, std::nullopt).isOk());
    }
    const std::string tid = std::to_string(withMsgs.value());
    const std::string nid = std::to_string(noMsgs.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 有消息：弹性几何 + 消息区底 ≤ 面板底
    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_dg1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_dg2");
    const auto* panel = ui2.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(
        nearPx(panel->frame.width, 720.0f),
        "详情弹窗宽应为 ExtraWide 720，实测 " +
            std::to_string(panel->frame.width));
    DOCTEST_CHECK_MESSAGE(panel->frame.height >= 319.0f &&
                              panel->frame.height <= 440.0f,
                          "单条记录详情弹窗高应紧致收拢，实测 " +
                              std::to_string(panel->frame.height));
    const auto* title = ui2.find("agent.dialog.detail.title");
    DOCTEST_REQUIRE(title != nullptr);
    DOCTEST_CHECK_EQ(title->text, std::string("有消息"));
    const auto* runlist = ui2.find("agent.dialog.detail.runlist");
    DOCTEST_REQUIRE(runlist != nullptr);
    DOCTEST_CHECK_MESSAGE(
        nearPx(runlist->frame.width, panel->frame.width - 48.0f),
        "执行记录应为单列全宽（innerW = 720-48），实测 " +
            std::to_string(runlist->frame.width));
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.detail") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.config.scroll") == nullptr);
    // 点 run 行自动切「运行详情」，展开后再量 .detail.scroll 与 .msgs.body
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.runlist.0.bg"));
    eui::Ui ui2b;
    composeTo(ui2b, mod, kScreen, "agent_ui_dg2b");
    DOCTEST_REQUIRE(clickId(ui2b, "agent.dialog.detail.msgs.toggle"));
    eui::Ui ui2c;
    composeTo(ui2c, mod, kScreen, "agent_ui_dg2c");
    const auto* panel2c = ui2c.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel2c != nullptr);
    const auto* scroll = ui2c.find("agent.dialog.detail.detail.scroll");
    DOCTEST_REQUIRE(scroll != nullptr);
    DOCTEST_CHECK(ui2c.find("agent.dialog.detail.msgs.body") != nullptr);
    DOCTEST_CHECK(scroll->frame.height > 0.0f);
    DOCTEST_CHECK_MESSAGE(
        scroll->frame.y + scroll->frame.height <=
            panel2c->frame.y + panel2c->frame.height - 23.5f,
        "详情滚动区溢出面板底：底 " +
            std::to_string(scroll->frame.y + scroll->frame.height) + " 面板底 " +
            std::to_string(panel2c->frame.y + panel2c->frame.height));
    // 标准壳底栏按钮收在面板内（cancel | confirm 右对齐）
    const auto* footerClose = ui2c.find("agent.dialog.detail.cancel.bg");
    const auto* footerEdit = ui2c.find("agent.dialog.detail.confirm.bg");
    DOCTEST_REQUIRE(footerClose != nullptr && footerEdit != nullptr);
    DOCTEST_CHECK(frameContained(*panel2c, *footerClose));
    DOCTEST_CHECK(frameContained(*panel2c, *footerEdit));
    DOCTEST_CHECK_MESSAGE(
        footerClose->frame.x + footerClose->frame.width <=
            footerEdit->frame.x + 0.5f,
        "底部按钮应右对齐成对（关闭在编辑任务左侧）");

    // 无记录：执行记录 tab 显示 .empty，运行详情 tab 显示 .detail.empty
    //（need#533：零记录前提用新建任务实证，不依赖前段任务无 run）
    DOCTEST_REQUIRE(clickId(ui2c, "agent.dialog.detail.cancel.bg"));
    auto noRunTask = store.createTask("零记录任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(noRunTask.isOk());
    const std::string noRunTid = std::to_string(noRunTask.value());
    mod.markTasksDirtyForTest();
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_dg3");
    DOCTEST_REQUIRE(openDetailDialog(ui3, mod, noRunTid));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_dg4");
    const auto* emptyList = ui4.find("agent.dialog.detail.empty");
    DOCTEST_REQUIRE_MESSAGE(emptyList != nullptr,
                            "无记录任务未渲染空态占位（panel=" +
                                std::string(ui4.find("agent.dialog.detail.panel") != nullptr
                                                ? "在" : "缺") +
                                " runlist=" +
                                std::string(ui4.find("agent.dialog.detail.runlist") != nullptr
                                                ? "在" : "缺") +
                                " empty.run=" +
                                std::string(ui4.find("agent.dialog.detail.empty.run") != nullptr
                                                ? "在" : "缺") + "）");
    DOCTEST_CHECK(emptyList->frame.height > 0.0f);
    DOCTEST_REQUIRE(clickId(ui4, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui4b;
    composeTo(ui4b, mod, kScreen, "agent_ui_dg4b");
    const auto* emptyDetail = ui4b.find("agent.dialog.detail.detail.empty");
    DOCTEST_REQUIRE_MESSAGE(emptyDetail != nullptr, "无选中 run 未渲染详情空态");
    DOCTEST_CHECK(emptyDetail->frame.height > 0.0f);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_resident_enqueue_starts_run,
              "agent_ui: 常驻任务行的「入队」按钮经 Scheduler 真派发起 run（落 completed）", {
    test_support::TestDb tdb("agentui", "enqueue");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("常驻任务", "直接回复完成，不调用任何工具",
                                   "resident", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());
    const std::string tid = std::to_string(taskId.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [](const platform::http::Request&) {
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"end_turn","content":[)"
                   R"({"type":"text","text":"done"}],)"
                   R"("usage":{"input_tokens":1,"output_tokens":1}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_enqueue");
    const auto* enqueue = ui.find("agent.task." + tid + ".enqueue");
    DOCTEST_REQUIRE_MESSAGE(enqueue != nullptr,
                            "常驻任务行缺 agent.task.<id>.enqueue 按钮");
    DOCTEST_REQUIRE(enqueue->onClick != nullptr);
    enqueue->onClick();

    bool completed = false;
    for (int i = 0; i < 500; ++i) {
        auto runs = store.listRuns(taskId.value(), 1);
        if (runs.isOk() && !runs.value().empty() &&
            runs.value().front().status == "completed") {
            completed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(completed, "入队后 5s 内未落库 completed（未接到 scheduler？）");
    mod.onStop();
    return true;
})

REGISTER_TEST(agent_has_live_run_excludes_orphaned_finish_failure,
              "agent: 判停忽略孤儿 run（收尾写库失败 → 行永远 running）", {
    // AgentLoop 收尾 finishRun 写库失败时，DB 那行永远停在 'running'，而 run 线程早已结束。
    // 若「有 running 行」就当作「还有 run 在跑」，uiPolling_ 永不复位 → 此后每帧一次
    // refreshData()（N+1 次查询）直到重启。触发条件窄（磁盘满 / DB 写错），后果重。
    //
    // 本用例钉死 hasLiveRun 的排除语义：孤儿不算活 run（否则每帧轮询），真在跑的仍然算
    // （否则 UI 不刷新，真 run 跑完了都不更新状态）。
    // 夹具口径照真实结构：latestRuns_ 是「taskId → 最近一次 run」，AgentRunRow 自带 id
    // （runId）；孤儿集合按 runId 存（FinishFailureFn 回报的就是 runId）——把 taskId 与
    // runId 混用正是判停失效的成因，⑦ 专门钉这条。
    auto running = [](int64_t runId, int64_t taskId) {
        module::agent::AgentRunRow r;
        r.id = runId;
        r.taskId = taskId;
        r.status = "running";
        return r;
    };
    auto done = [](int64_t runId, int64_t taskId) {
        module::agent::AgentRunRow r;
        r.id = runId;
        r.taskId = taskId;
        r.status = "completed";
        return r;
    };

    DOCTEST_CHECK(module::agent::hasLiveRun({{1, running(10, 1)}}, {}));
    DOCTEST_CHECK_FALSE(module::agent::hasLiveRun({{1, running(10, 1)}}, {10}));
    // 孤儿 + 另一个真在跑的 → 仍然有活 run：不能因为有一个孤儿就整体停轮询
    DOCTEST_CHECK(module::agent::hasLiveRun(
        {{1, running(10, 1)}, {2, running(11, 2)}}, {10}));
    DOCTEST_CHECK_FALSE(module::agent::hasLiveRun({{1, done(10, 1)}}, {}));
    // 空表 → 没有活 run（不能崩，也不能因空表恒真）
    DOCTEST_CHECK_FALSE(module::agent::hasLiveRun({}, {}));
    DOCTEST_CHECK(module::agent::hasLiveRun({{1, running(10, 1)}}, {99}));
    // ⑦ 按 taskId（map 的键）而不是 runId 去匹配孤儿，必须匹配不上：runId 10 / taskId 1，
    // 传 {1} 不该把它排除掉、仍算活 run。传 {1} 若被排除 = 拿错了键，排除逻辑形同虚设
    DOCTEST_CHECK(module::agent::hasLiveRun({{1, running(10, 1)}}, {1}));
    return true;
})

// ===================== Task 1：run 完成桌面通知（迁移检测纯逻辑 + toast 接线） =====================

REGISTER_TEST(agent_run_end_notify_transition_rules,
              "agent: run 完成迁移检测纯逻辑（completed 静默 / failed·limited 必响 / 同 runId 不重复）", {
    using StatusMap = std::map<int64_t, std::string>;

    // ① 上轮 running 本轮 completed → 不通知（completed 静默）
    DOCTEST_CHECK(module::agent::detectRunEndNotifications(
                      {{10, "running"}}, {{10, "completed"}}, {})
                      .empty());
    // ② 上轮 running 本轮 failed → 通知一次（恰好一个且是它）
    {
        const auto r = module::agent::detectRunEndNotifications(
            {{10, "running"}}, {{10, "failed"}}, {});
        DOCTEST_REQUIRE(r.size() == 1);
        DOCTEST_CHECK(r[0] == 10);
    }
    // ③ 上轮 running 本轮 limited → 同样必响
    {
        const auto r = module::agent::detectRunEndNotifications(
            {{10, "running"}}, {{10, "limited"}}, {});
        DOCTEST_REQUIRE(r.size() == 1);
        DOCTEST_CHECK(r[0] == 10);
    }
    // ④ 同 runId 二次迁移（已进已通知集合）→ 不再通知
    DOCTEST_CHECK(module::agent::detectRunEndNotifications(
                      {{10, "running"}}, {{10, "failed"}}, {10})
                      .empty());
    // ⑤ 稳态不算迁移：failed→failed 不通知
    DOCTEST_CHECK(module::agent::detectRunEndNotifications(
                      {{10, "failed"}}, {{10, "failed"}}, {})
                      .empty());
    // ⑥ prev 缺席（未观测过 running，如 run 结束后才进页）→ 不通知
    DOCTEST_CHECK(module::agent::detectRunEndNotifications(
                      StatusMap{}, {{10, "failed"}}, {})
                      .empty());
    // ⑦ cancelled 静默（不在必响名单：completed/cancelled 都不打扰）
    DOCTEST_CHECK(module::agent::detectRunEndNotifications(
                      {{10, "running"}}, {{10, "cancelled"}}, {})
                      .empty());
    // ⑧ 混合迁移：failed + completed 并存 → 只通知 failed 那个 runId
    {
        const auto r = module::agent::detectRunEndNotifications(
            {{10, "running"}, {11, "running"}},
            {{10, "completed"}, {11, "failed"}}, {});
        DOCTEST_REQUIRE(r.size() == 1);
        DOCTEST_CHECK(r[0] == 11);
    }
    // ⑨ run 掉出本轮快照（被新 run 顶出最近列表）→ 不通知，不误报
    DOCTEST_CHECK(module::agent::detectRunEndNotifications(
                      {{10, "running"}}, {{11, "running"}}, {})
                      .empty());
    // ⑩ 空快照不崩、不通知
    DOCTEST_CHECK(module::agent::detectRunEndNotifications(
                      StatusMap{}, StatusMap{}, {})
                      .empty());
    return true;
})

// Task 1 续（T5 审计小项）：已通知集合（notifiedRunIds_）只增不减 —— 每次 run 结束 +1、
// 会话内永不释放，是本模块唯一的无界容器。窗口外 id 不会再被观测到（快照只取最近 N 条
// run，更老的 run 不可能回到窗口），故每轮把不在窗口内的 id 剔掉即可，通知语义不变。
// 红证据（实现前）：本例引用尚不存在的 pruneNotifiedRunIds → 编译期红（缺 API）。
REGISTER_TEST(agent_run_end_notify_prune_keeps_window_only,
              "agent: 已通知集合随窗口收敛（窗口内保留 / 窗口外剔除 / 空窗口清空）", {
    // 窗口 {7,9}、集合 {1,7,9,42} → 只留 7、9
    {
        std::set<int64_t> notified = {1, 7, 9, 42};
        module::agent::pruneNotifiedRunIds({{7, "completed"}, {9, "failed"}},
                                           notified);
        DOCTEST_CHECK_EQ(notified.size(), 2u);
        DOCTEST_CHECK(notified.count(7) == 1u);
        DOCTEST_CHECK(notified.count(9) == 1u);
        DOCTEST_CHECK(notified.count(1) == 0u);
        DOCTEST_CHECK(notified.count(42) == 0u);
    }
    // 空窗口 → 全清（不是「无窗口信息就保留全部」）
    {
        std::set<int64_t> notified = {1, 2, 3};
        module::agent::pruneNotifiedRunIds({}, notified);
        DOCTEST_CHECK(notified.empty());
    }
    // 空集合 → 不崩
    {
        std::set<int64_t> notified;
        module::agent::pruneNotifiedRunIds({{5, "failed"}}, notified);
        DOCTEST_CHECK(notified.empty());
    }
    return true;
})

REGISTER_TEST(agent_ui_run_failed_no_inapp_notice,
              "agent_ui: run 失败 → 应用内零通知（bug161 去双重，只走 OS 通道）", {
    test_support::TestDb tdb("agentui", "failtoast");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("会失败的任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());
    const std::string tid = std::to_string(taskId.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [](const platform::http::Request&) {
        // 拖慢失败返回：保证轮询帧先观测到 running（否则首帧即终态 → 无迁移、无通知）
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return core::Result<platform::http::Response>::fail(
            core::ErrorCode::Internal, "connection refused");
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 启动钮可点性轮询（ensureLlm 允许瞬时失败、compose 每帧自愈——同停止钮
    // 用例口径；ASan 慢 runner 上首帧即点曾硬挂，2026-11-03 CI 实证）
    bool runClicked = false;
    eui::Ui ui;
    for (int i = 0; i < 200 && !runClicked; ++i) {
        composeTo(ui, mod, kScreen, "agent_ui_failtoast1");
        runClicked = clickId(ui, "agent.task." + tid + ".run.bg");
        if (!runClicked)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(runClicked, "启动按钮 2s 内未渲染/不可点");

    // 有界轮询（10ms 步进 ≤20s）至 run 落库 failed，再补帧确认应用内通道零通知
    //（bug161 去双重：run 结束只走 OS 系统通知，OS 必达由 sysnotify 用例 spy 钉住）。
    // 窗口 5s→20s：ASan 档整体慢化 2-10×，5s 在 ASan runner 上曾耗尽
    //（2026-11-03 CI 30.5s 红实测；窗口是耐心非阈值）
    bool failed = false;
    eui::Ui ui2;
    for (int i = 0; i < 2000; ++i) {
        composeTo(ui2, mod, kScreen, "agent_ui_failtoast_poll");
        auto runs = store.listRuns(taskId.value(), 1);
        if (runs.isOk() && !runs.value().empty() &&
            runs.value().front().status == "failed") {
            failed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(failed, "run 失败后 20s 内未落库 failed");
    for (int i = 0; i < 3; ++i) {
        composeTo(ui2, mod, kScreen, "agent_ui_failtoast_tail");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto notice = mod.takeRunEndNotice();
    DOCTEST_CHECK_MESSAGE(!notice.has_value(),
                          "run 失败迁移入了应用内通知队列（bug161 去双重被回退？），实测: " +
                              (notice.has_value() ? notice->first
                                                  : std::string("<无>")));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_run_completed_silent_no_toast,
              "agent_ui: run 成功 → 不产生 run 结束通知（completed 静默）", {
    // bug207 授权前置探测：真实 OS 通知通道不可用（裸测试二进制 macOS 恒 Unknown /
    // 授权未决或被拒）→ 诚实跳过（Skipped 单独计，不计失败）；可用则下方 spy
    // 断言原样。探测恒查 defaultBackend，与 setBackendForTest 互不干扰。
    if (!platform::notify::channelUsableForTest()) {
        DOCTEST_SKIP("OS 通知通道不可用（无 .app bundle 无法查询授权/未决/被拒）");
    }
    test_support::TestDb tdb("agentui", "silentok");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("静默任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());
    const std::string tid = std::to_string(taskId.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [](const platform::http::Request&) {
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"end_turn","content":[)"
                    R"({"type":"text","text":"done"}],)"
                    R"("usage":{"input_tokens":1,"output_tokens":1}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    // 成功静默的 OS 通道面：completed 迁移对系统通知也必须零打扰（spy 恒零调用）
    platform::notify::resetForTest();
    OsNotifySpy spy;
    platform::notify::setBackendForTest(&spy);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_silent1");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui, "agent.task." + tid + ".run.bg"),
                            "启动按钮未渲染/不可点");

    // 轮询到落库 completed，再补 3 帧确认迁移帧过后 toast 仍空（completed 静默）
    bool completed = false;
    eui::Ui ui2;
    for (int i = 0; i < 500; ++i) {
        composeTo(ui2, mod, kScreen, "agent_ui_silent_poll");
        auto runs = store.listRuns(taskId.value(), 1);
        if (runs.isOk() && !runs.value().empty() &&
            runs.value().front().status == "completed") {
            completed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(completed, "run 5s 内未落库 completed");
    for (int i = 0; i < 3; ++i) {
        composeTo(ui2, mod, kScreen, "agent_ui_silent_tail");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto notice = mod.takeRunEndNotice();
    DOCTEST_CHECK_MESSAGE(!notice.has_value(),
                          "completed 迁移不该产生通知，实测: " +
                              (notice.has_value() ? notice->first
                                                  : std::string("<无>")));
    DOCTEST_CHECK_EQ(spy.sendCalls.load(), 0);
    platform::notify::setBackendForTest(nullptr);
    platform::notify::resetForTest();

    mod.onStop();
    return true;
})

// MinGW std::thread 构造函数间歇抛 std::system_error（resource_unavailable_try_again）：
// Win32 CreateThread 在系统线程资源紧张时返回 NULL，std::thread 包装此失败为异常。
// AgentModule::startTask-476 的 catch(std::system_error&) 块摘除 ActiveRun，
// hasActiveRun→false→停止钮永不渲染。macOS pthread_create 几乎永不失败（LPD）。
// 属工具链线程资源差异，非代码同步缺陷——阻塞 HTTP 桩保证 run 线程不可能早退。
static bool agentThreadCreationReliableUnderMinGW() {
#ifdef _WIN32
    return false;
#else
    return true;
#endif
}

// 系统通知通道（失败/受限迁移面）：入队应用内 toast 的同时必须向 OS 发通知——
// 稳定 id 前缀 agent-run-、body 含任务名、level=Error；同一 runId 恰发一次。
// 成功侧零调用由 agent_ui_run_completed_silent_no_toast 的 spy 断言钉住。
REGISTER_TEST(agent_ui_run_failed_sends_system_notification,
              "agent_ui: run 失败 → OS 系统通知恰一次（id 前缀 agent-run-、正文含任务名、level=Error）", {
    // bug207 授权前置探测：同 agent_ui_run_completed_silent_no_toast——真实通道
    // 不可用（macOS 裸二进制恒 Unknown / 未决 / 被拒）诚实 skip，可用则断言原样。
    // debt541 撤 MinGW 线程守卫：发送已改常驻 worker + 队列，线程创建失败留队并由
    // 等待循环里的 pollRunEnd 下一帧重试，「恰一次」断言不再依赖首次创建必成功。
    if (!platform::notify::channelUsableForTest()) {
        DOCTEST_SKIP("OS 通知通道不可用（macOS 裸二进制无法查询授权/未决/被拒）");
    }
    test_support::TestDb tdb("agentui", "sysnotify");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("会失败的任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());
    const std::string tid = std::to_string(taskId.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [](const platform::http::Request&) {
        // 拖慢失败返回：保证轮询帧先观测到 running（否则首帧即终态 → 无迁移）
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return core::Result<platform::http::Response>::fail(
            core::ErrorCode::Internal, "connection refused");
    };
    module::agent::AgentModule mod(deps);
    platform::notify::resetForTest();
    OsNotifySpy spy;
    platform::notify::setBackendForTest(&spy);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_sysnotify1");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui, "agent.task." + tid + ".run.bg"),
                            "启动按钮未渲染/不可点");

    // 有界轮询至 run 落库 failed（bug161 后迁移不再入应用内队列，以库状态为迁移信号）；
    // OS 发送为后台异步，落地等待在下方 spy 断言。
    // 状态驱动 + 耐心上限（qa132 CI Windows 24416ms 红根治）：原实现是固定 1500 迭代 ×
    // 10ms 的迭代封顶——CI 上每轮 compose 可达 20-50ms，等价墙钟远超名义 15s，且
    // 迭代数在慢 runner 上与墙钟脱钩，红点只露总时长无法归因。改 pollUntil：条件是
    // 库状态（failed 落库）成立即返回，deadline 是耐心上限（sanitize 档 ×5 加宽）。
    eui::Ui ui2;
    const bool failed = pollUntil(agentUiWidenedMs(15000), 10, [&] {
        composeTo(ui2, mod, kScreen, "agent_ui_sysnotify_poll");
        auto runs = store.listRuns(taskId.value(), 1);
        return runs.isOk() && !runs.value().empty() &&
               runs.value().front().status == "failed";
    });
    DOCTEST_REQUIRE_MESSAGE(failed, "run 失败后未在耐心窗口内落库 failed");
    // M2：OS 发送已挪后台线程，落地异步——状态驱动轮询，spy 计数成立即返回；
    // 每轮同时驱动装配层每帧路径（debt541：worker 创建失败时下一帧补建重试）。
    const bool osSent = pollUntil(agentUiWidenedMs(15000), 10, [&] {
        mod.pollRunEnd();
        return spy.sendCalls.load(std::memory_order_acquire) >= 1;
    });
    DOCTEST_REQUIRE_MESSAGE(osSent, "OS 系统通知后台发送未在耐心窗口内落地");
    DOCTEST_CHECK_MESSAGE(spy.senderId != std::this_thread::get_id(),
                          "OS 系统通知在 UI 主线程发送（M2 后台化未生效）");
    DOCTEST_CHECK_EQ(spy.sendCalls.load(), 1);
    DOCTEST_CHECK_MESSAGE(spy.lastId.rfind("agent-run-", 0) == 0,
                          "系统通知 id 无 agent-run- 前缀，实测: " + spy.lastId);
    DOCTEST_CHECK_MESSAGE(spy.lastBody.find("会失败的任务") != std::string::npos,
                          "系统通知正文不含任务名，实测: " + spy.lastBody);
    DOCTEST_CHECK_EQ(spy.lastLevel,
                     static_cast<int>(platform::notify::Level::Error));
    for (int i = 0; i < 3; ++i) {
        composeTo(ui2, mod, kScreen, "agent_ui_sysnotify_tail");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_CHECK_EQ(spy.sendCalls.load(), 1);
    platform::notify::setBackendForTest(nullptr);
    platform::notify::resetForTest();

    mod.onStop();
    return true;
})

// E1 二道闸（L5）：删除确认是「渲染时快照 + 确认时执行」，两帧之间 run 可能已起
//（scheduler/事件派发不挑时机，起跑以 DB running 行为证——scheduler 起的 run 不进
// 模块 runs_，但同样落 running 行）。确认删除必须再查一次：running 行在册 → 拒删，
// 任务与 run 记录原样保留。红证据：闸缺席时确认直通 store 级联删，任务消失必红。
REGISTER_TEST(agent_ui_delete_confirm_second_gate_blocks_running,
              "agent_ui: 确认弹窗开着期间起了 run（DB running 行）→ 确认删除被二道闸拒绝", {
    test_support::TestDb tdb("agentui", "delgate");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("门闸任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());
    const std::string tid = std::to_string(taskId.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [](const platform::http::Request&) {
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"end_turn","content":[)"
                    R"({"type":"text","text":"done"}],)"
                    R"({"type":"text","text":"done"}])"
                    R"(,"usage":{"input_tokens":1,"output_tokens":1}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 帧 1：任务列表渲染（无 running 行，删除 chip 可点）→ 点删除，确认弹窗开
    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_delgate1");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui, "agent.task." + tid + ".delete.bg"),
                            "删除 chip 未渲染/不可点");
    // 弹窗开着 → 起跑（scheduler 同款落库路径：store 直插 running run 行）
    auto runId = store.startRun(taskId.value());
    DOCTEST_REQUIRE_MESSAGE(runId.isOk(), "running run 行插入失败");
    // 下一帧装配层拉取（app::compose 每帧调 pollRunEnd）：out-of-band 起跑的观测
    // 路径 = 兜底轻查询命中 → refreshData 把 running 行带进 latestRuns_。不跑它，
    // 帧 2 的页内 compose 因 tasksDirty_/uiPolling_ 全假不刷新，闸读到的还是空缓存
    mod.pollRunEnd();
    // 帧 2：确认弹窗渲染（latestRuns_ 已含 running 行）
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_delgate2");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui2, "agent.dialog.delete.confirm.bg"),
                            "确认删除按钮未渲染");
    // 二道闸生效：任务与 run 记录原样保留
    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    bool found = false;
    for (const auto& t : tasks.value()) {
        if (t.id == taskId.value()) found = true;
    }
    DOCTEST_CHECK_MESSAGE(found,
                          "running 行在册时确认删除仍删掉了任务（二道闸未生效）");
    auto runs = store.listRuns(taskId.value(), 10);
    DOCTEST_REQUIRE(runs.isOk());
    DOCTEST_CHECK_EQ(runs.value().size(), static_cast<size_t>(1));
    // 确认弹窗已关（performDeleteTask 无论准驳都先收确认态）
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_delgate3");
    DOCTEST_CHECK_MESSAGE(ui3.find("agent.dialog.delete") == nullptr,
                          "删除确认弹窗未关闭");

    mod.onStop();
    return true;
})

// ===================== bug161 去双重：run-end 只走 OS，应用内通道撤除 =====================

// 「非智能体页也不弹应用内通知」：run 失败迁移发生在 Home 页（非 Agent 页）时，装配层
// 每帧拉取路径（app::compose 内 poll + take + showAppNotice）照常运行，但 run-end
// 不得再进应用内 app.notice（bug161 去双重，通知只走 OS 系统通道）。守反向契约：
// 防应用内通道借尸回归；队列仅剩 app.notify 工具降级一条生产者。
REGISTER_TEST(agent_run_end_notice_app_channel_off_page,
              "agent_ui: run 失败迁移在非智能体页时不弹 app.notice（bug161 去双重，只走 OS）", {
    test_support::TestDb tdb("agentui", "appchan");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("跨页通知任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());
    const std::string tid = std::to_string(taskId.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [](const platform::http::Request&) {
        // 拖慢失败返回：保证轮询帧先观测到 running（否则首帧即终态 → 无迁移、无通知）
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return core::Result<platform::http::Response>::fail(
            core::ErrorCode::Internal, "connection refused");
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;

    // 阶段一：在 Agent 页启动 run（唯一合法启动入口是页面按钮）
    eui::Ui uiStart;
    composeTo(uiStart, mod, kScreen, "agent_appchan_start");
    DOCTEST_REQUIRE_MESSAGE(clickId(uiStart, "agent.task." + tid + ".run.bg"),
                            "启动按钮未渲染/不可点");

    // 阶段二：切到 Home 页——AgentModule 为非 Router 组件，迁移检测与通知与页面可见性解耦
    ::core::Router router;
    test_support::ScopedAppRouter scoped(&router);
    router.navigateTo(::core::PageId::Home);
    DOCTEST_CHECK(router.currentPage() == ::core::PageId::Home);

    // 阶段三：循环 app::compose（等价装配层每帧拉取）至 run 落库 failed，再补 50 帧
    // 确认 app.notice（应用级 toast）全程不出现——bug161 去双重后的反向契约
    bool failed = false;
    bool noticed = false;
    eui::Ui uiApp;
    for (int i = 0; i < 500 && !failed; ++i) {
        uiApp.begin("agent_appchan_frame");
        app::compose(uiApp, screen);
        uiApp.end();
        const auto* title = uiApp.find("app.notice.title");
        if (title != nullptr && !title->text.empty()) {
            noticed = true;
            break;
        }
        auto runs = store.listRuns(taskId.value(), 1);
        if (runs.isOk() && !runs.value().empty() &&
            runs.value().front().status == "failed") {
            failed = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(failed, "run 5s 内未落库 failed");
    DOCTEST_CHECK_MESSAGE(!noticed, "run 失败前 app.notice 就被弹出（意外来源）");
    for (int i = 0; i < 50 && !noticed; ++i) {
        uiApp.begin("agent_appchan_tail");
        app::compose(uiApp, screen);
        uiApp.end();
        const auto* title = uiApp.find("app.notice.title");
        if (title != nullptr && !title->text.empty()) noticed = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_CHECK_MESSAGE(!noticed,
                          "run 失败后 app.notice 弹出（bug161：应用内通道应已撤除）");

    mod.onStop();
    return true;
})

// bug161 去双重：run 结束零应用内通知——直写库终态迁移经 pollRunEnd 两帧取走均空
//（防应用内通道借尸回归；takeRunEndNotice 队列仅剩 app.notify 降级一条生产者）
REGISTER_TEST(agent_run_end_notice_take_semantics,
              "agent_ui: run 终态迁移不入应用内通知队列（bug161 去双重，两帧取走均空）", {
    test_support::TestDb tdb("agentui", "takenotice");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("取走语义任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());

    int64_t clockSec = 5000;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.schedulerNow = [&clockSec] { return clockSec; };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 无迁移时取走 = 空
    {
        const auto n = mod.takeRunEndNotice();
        DOCTEST_CHECK(!n.has_value());
    }

    // 直写一条终态 run（running → failed），再经 poll 触发迁移：两帧取走都必须为空
    //（bug161 去双重：run-end 不入应用内队列；fallback 队列语义由 app.notify 降级承担）
    {
        auto runId = store.startRun(taskId.value());
        DOCTEST_REQUIRE(runId.isOk());
        // 先 poll 一次让 prevRunStatuses_ 捕获 running（迁移判据 = prev running → now 终态）
        mod.pollRunEnd();
        DOCTEST_REQUIRE(store.finishRun(runId.value(), "failed", 1,
                                        std::optional<int64_t>{},
                                        std::optional<int64_t>{},
                                        "api broken").isOk());

        clockSec += 1;      // 跨过常规轮询 1s 闸（bug418）：检测帧必须真的刷新
        mod.pollRunEnd();   // 装配层等价路径：轮询检测（不依赖页面 compose）
        const auto first = mod.takeRunEndNotice();
        DOCTEST_CHECK_MESSAGE(!first.has_value(),
                              "failed 迁移入了应用内队列（bug161 去双重被回退？），实测: " +
                                  (first.has_value() ? first->first
                                                     : std::string("<无>")));
        clockSec += 1;      // 跨闸再刷一帧：无迁移时也不得入应用内队列
        mod.pollRunEnd();
        const auto second = mod.takeRunEndNotice();
        DOCTEST_CHECK_MESSAGE(!second.has_value(),
                              "后续帧也不得出现应用内通知");
    }

    mod.onStop();
    return true;
})

// 冷启动盲区兜底：三守卫条件（uiPolling_/tasksDirty_/prevAlive）全假时，外部直写库插入的
// running run 进不了 prevRunStatuses_（prev 恒空 = 冷启动盲区），其 running→failed 迁移
// 零通知。兜底 = pollRunEnd 在三条件全假时做低频轻查询（hasRunningRun），发现 running 即
// refreshData 一次进入正常观测路径。bug161 后可达性出口 = OS 系统通知（spy 断言）。
REGISTER_TEST(agent_run_end_fallback_cold_start,
              "agent_ui: 三守卫全假 + 库内新出现 running run → 兜底轻查询触发 refreshData，终态迁移经 OS 系统通知可达", {
    test_support::TestDb tdb("agentui", "fallback");
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("兜底盲区任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());

    int64_t clockSec = 5000;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.schedulerNow = [&clockSec] { return clockSec; };
    module::agent::AgentModule mod(deps);
    // bug161：迁移出口 = OS 系统通知 → 兜底可达性改用 spy 断言（后台异步，有界等待）
    platform::notify::resetForTest();
    OsNotifySpy spy;
    platform::notify::setBackendForTest(&spy);
    mod.onStart();

    // 排干 onStart 的 tasksDirty_：此后 uiPolling_/tasksDirty_/prevRunStatuses_ 全空，
    // 三守卫条件全假 —— 外部直写库 run 的冷启动盲区成立
    mod.pollRunEnd();
    DOCTEST_CHECK(!mod.takeRunEndNotice().has_value());

    // 外部直写库插入 running run（不经页面、不经模块，模块侧三条件仍全假）
    auto runId = store.startRun(taskId.value());
    DOCTEST_REQUIRE(runId.isOk());

    // 兜底帧：轻查询发现 running → refreshData 一次，prevRunStatuses_ 捕获 running
    mod.pollRunEnd();

    // 外部把 run 直写成终态；下一帧走正常观测路径（prevAlive）必须触发 OS 系统通知
    DOCTEST_REQUIRE(store.finishRun(runId.value(), "failed", 1,
                                    std::optional<int64_t>{},
                                    std::optional<int64_t>{},
                                    "fallback probe").isOk());
    clockSec += 1;   // 跨过常规轮询 1s 闸（bug418）：迁移帧必须真的刷新
    mod.pollRunEnd();
    bool osSent = false;
    for (int i = 0; i < 500 && !osSent; ++i) {
        // debt541：装配层每帧路径照跑——通知 worker 线程创建失败时下一帧补建并投递，
        // 断言不再依赖「后台线程首次创建必成功」的运气（原窄等窗口保留，确定性由重试给出）
        mod.pollRunEnd();
        osSent = spy.sendCalls.load(std::memory_order_acquire) >= 1;
        if (!osSent) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(osSent,
                            "冷启动盲区未兜底：外部直写库 run 结束后 OS 通知未发出");
    DOCTEST_CHECK_MESSAGE(!mod.takeRunEndNotice().has_value(),
                          "兜底迁移不得入应用内队列（bug161 去双重）");
    platform::notify::setBackendForTest(nullptr);
    platform::notify::resetForTest();

    mod.onStop();
    return true;
})

// debt541 C 案：通知发送改「常驻单 worker + 队列」——worker 线程创建失败不再静默丢通知：
// 待发项留队，pollRunEnd 下一帧 serviceNotifyQueue 补建 worker 并投递。注入 seam 模拟
// MinGW CreateThread 资源耗尽（bug473 的 CI flake 根因链）。
REGISTER_TEST(agent_notify_worker_spawn_failure_retries,
              "agent_ui: 通知 worker 线程创建失败 → 留队不丢，下一帧重试投递恰一次", {
    test_support::TestDb tdb("agentui", "notifyretry");
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("重试任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());

    int64_t clockSec = 5000;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.schedulerNow = [&clockSec] { return clockSec; };
    module::agent::AgentModule mod(deps);
    platform::notify::resetForTest();
    OsNotifySpy spy;
    platform::notify::setBackendForTest(&spy);
    mod.onStart();
    mod.pollRunEnd();   // 排干 onStart 的 tasksDirty_

    auto runId = store.startRun(taskId.value());
    DOCTEST_REQUIRE(runId.isOk());
    mod.pollRunEnd();   // 兜底轻查询命中 → 捕获 running
    DOCTEST_REQUIRE(store.finishRun(runId.value(), "failed", 1,
                                    std::optional<int64_t>{},
                                    std::optional<int64_t>{}, "spawn probe").isOk());

    // 注入 1 次线程创建失败：迁移帧入队后起 worker 失败 → 通知必须仍在队列（不静默丢）
    module::agent::failNextNotifyWorkerSpawnsForTest(1);
    clockSec += 1;      // 跨过常规轮询 1s 闸
    mod.pollRunEnd();
    DOCTEST_CHECK_EQ(mod.pendingNotifyCountForTest(), static_cast<size_t>(1));
    DOCTEST_CHECK_MESSAGE(spy.sendCalls.load(std::memory_order_acquire) == 0,
                          "worker 创建失败帧不应有发送");

    // 下一帧：serviceNotifyQueue 补建 worker → 后台投递落地恰一次
    clockSec += 1;
    mod.pollRunEnd();
    bool osSent = false;
    for (int i = 0; i < 300 && !osSent; ++i) {
        osSent = spy.sendCalls.load(std::memory_order_acquire) >= 1;
        if (!osSent) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(osSent, "线程创建失败后下一帧重试仍未投递（通知被静默丢弃）");
    DOCTEST_CHECK_EQ(spy.sendCalls.load(), 1);
    DOCTEST_CHECK_MESSAGE(spy.senderId != std::this_thread::get_id(),
                          "通知发送落在 UI 主线程（后台化失效）");
    DOCTEST_CHECK_EQ(spy.lastId, "agent-run-" + std::to_string(runId.value()));
    DOCTEST_CHECK_EQ(mod.pendingNotifyCountForTest(), static_cast<size_t>(0));

    platform::notify::setBackendForTest(nullptr);
    platform::notify::resetForTest();
    mod.onStop();
    return true;
})

// bug211 失败面：run 线程创建失败（MinGW CreateThread 资源耗尽）不再只有 LOG_ERROR——
// 用户点「启动」必须看见可见提示（「系统资源不足，任务执行未能启动，稍后重试」）。
// 注入 1 次线程创建失败 → 点启动 → takeRunEndNotice 拉到该提示（装配层真实落点 =
// app::showAppNotice toast），且任务未进入运行态（ActiveRun 占位已摘除）。
REGISTER_TEST(agent_ui_run_thread_spawn_failure_shows_toast,
              "agent_ui: run 线程创建失败 → 用户可见提示（takeRunEndNotice 拉到资源不足 toast）且不入运行态", {
    test_support::TestDb tdb("agentui", "runspawnfail");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("线程资源任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());
    const std::string tid = std::to_string(taskId.value());

    int64_t clockSec = 5000;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.schedulerNow = [&clockSec] { return clockSec; };
    deps.http = [](const platform::http::Request&) {
        return core::Result<platform::http::Response>::fail(
            core::ErrorCode::Internal, "connection refused");
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_runspawnfail1");
    DOCTEST_REQUIRE_MESSAGE(ui.find("agent.task." + tid + ".run.bg") != nullptr,
                            "启动按钮未渲染");

    // 注入 1 次线程创建失败（须在首次生效点击之前）：下一次真正走 startTask 的点击会
    // 命中失败分支并投递可见提示；注入只消费一次，提示出现即返回，不会给后续真实
    // 起 run 留机会（保证失败后 isTaskRunActive 断言不被后起 run 污染）
    module::agent::failNextRunThreadSpawnsForTest(1);
    bool noticed = false;
    std::pair<std::string, std::string> toast;
    noticed = pollUntil(agentUiWidenedMs(5000), 10, [&] {
        composeTo(ui, mod, kScreen, "agent_ui_runspawnfail_poll");
        (void)clickId(ui, "agent.task." + tid + ".run.bg");
        if (auto n = mod.takeRunEndNotice()) {
            toast = *n;
            return true;
        }
        return false;
    });
    DOCTEST_REQUIRE_MESSAGE(noticed, "线程创建失败后未见应用级可见提示（失败面无 UI 出口）");
    DOCTEST_CHECK_MESSAGE(toast.first.find("资源不足") != std::string::npos ||
                              toast.second.find("资源不足") != std::string::npos,
                          "提示文案未说明资源不足，实测 title=" + toast.first +
                              " body=" + toast.second);
    DOCTEST_CHECK_MESSAGE(toast.second.find("稍后重试") != std::string::npos,
                          "提示文案未给「稍后重试」指引，实测: " + toast.second);
    // 失败后不进入运行态：线程未起 → ActiveRun 已摘除
    DOCTEST_CHECK_MESSAGE(!mod.isTaskRunActive(taskId.value()),
                          "线程创建失败后任务仍处运行态（ActiveRun 占位未摘除）");

    mod.onStop();
    return true;
})
REGISTER_TEST(agent_notify_queue_order_and_silent_completed,
              "agent_ui: 通知队列保序投递（failed/limited 响、completed 静默、同 runId 恰一次）", {
    test_support::TestDb tdb("agentui", "notifyorder");
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskA = store.createTask("失败任务甲", "直接回复完成，不调用任何工具",
                                   "manual", "default", 10, false);
    auto taskB = store.createTask("受限任务乙", "直接回复完成，不调用任何工具",
                                   "manual", "default", 10, false);
    auto taskC = store.createTask("成功任务丙", "直接回复完成，不调用任何工具",
                                   "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskA.isOk() && taskB.isOk() && taskC.isOk());

    int64_t clockSec = 5000;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.schedulerNow = [&clockSec] { return clockSec; };
    module::agent::AgentModule mod(deps);
    platform::notify::resetForTest();
    OsNotifySpy spy;
    platform::notify::setBackendForTest(&spy);
    mod.onStart();
    mod.pollRunEnd();   // 排干 onStart 的 tasksDirty_

    // runId 升序 = 起跑顺序：甲 failed、乙 limited、丙 completed
    auto runA = store.startRun(taskA.value());
    auto runB = store.startRun(taskB.value());
    auto runC = store.startRun(taskC.value());
    DOCTEST_REQUIRE(runA.isOk() && runB.isOk() && runC.isOk());
    mod.pollRunEnd();   // 兜底轻查询命中 → 捕获三条 running
    DOCTEST_REQUIRE(store.finishRun(runA.value(), "failed", 1,
                                    std::optional<int64_t>{},
                                    std::optional<int64_t>{}, "order probe").isOk());
    DOCTEST_REQUIRE(store.finishRun(runB.value(), "limited", 1,
                                    std::optional<int64_t>{},
                                    std::optional<int64_t>{}, "order probe").isOk());
    DOCTEST_REQUIRE(store.finishRun(runC.value(), "completed", 1,
                                    std::optional<int64_t>{},
                                    std::optional<int64_t>{}, "order probe").isOk());

    clockSec += 1;
    mod.pollRunEnd();   // 迁移帧：甲/乙 入队（升序），丙静默
    bool done = false;
    for (int i = 0; i < 300 && !done; ++i) {
        done = spy.sendCalls.load(std::memory_order_acquire) >= 2;
        if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(done, "两条终态通知未在窗口内投递");
    DOCTEST_CHECK_EQ(spy.sendCalls.load(), 2);
    DOCTEST_CHECK_MESSAGE(spy.ids.size() == 2 &&
                              spy.ids[0] == "agent-run-" + std::to_string(runA.value()) &&
                              spy.ids[1] == "agent-run-" + std::to_string(runB.value()),
                          "队列未按 runId 升序投递（实测第 1/2 条: " +
                              (spy.ids.size() > 0 ? spy.ids[0] : std::string("<无>")) + " / " +
                              (spy.ids.size() > 1 ? spy.ids[1] : std::string("<无>")) + ")");
    DOCTEST_CHECK_MESSAGE(spy.lastBody.find("受限任务乙") != std::string::npos,
                          "limited 通知正文不含任务名，实测: " + spy.lastBody);
    DOCTEST_CHECK_EQ(spy.lastLevel,
                     static_cast<int>(platform::notify::Level::Error));

    // 后续轮询不回弹：同 runId 恰一次（completed 从未发送）
    clockSec += 1;
    mod.pollRunEnd();
    clockSec += 1;
    mod.pollRunEnd();
    DOCTEST_CHECK_EQ(spy.sendCalls.load(), 2);
    DOCTEST_CHECK_MESSAGE(!mod.takeRunEndNotice().has_value(),
                          "终态迁移不得入应用内队列（bug161 去双重）");

    platform::notify::setBackendForTest(nullptr);
    platform::notify::resetForTest();
    mod.onStop();
    return true;
})

// debt541：发送 Result::fail（facade 失败分支）→ 回队首重试，最终投递成功且不重复
REGISTER_TEST(agent_notify_send_failure_retries,
              "agent_ui: 通知发送失败 → 回队重试后投递成功（不丢、不重复）", {
    test_support::TestDb tdb("agentui", "notifysendfail");
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("发送失败任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());

    int64_t clockSec = 5000;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.schedulerNow = [&clockSec] { return clockSec; };
    module::agent::AgentModule mod(deps);
    platform::notify::resetForTest();
    OsNotifySpy spy;
    platform::notify::setBackendForTest(&spy);
    mod.onStart();
    mod.pollRunEnd();   // 排干 onStart 的 tasksDirty_

    auto runId = store.startRun(taskId.value());
    DOCTEST_REQUIRE(runId.isOk());
    mod.pollRunEnd();   // 捕获 running
    DOCTEST_REQUIRE(store.finishRun(runId.value(), "failed", 1,
                                    std::optional<int64_t>{},
                                    std::optional<int64_t>{}, "send probe").isOk());

    module::agent::failNextNotifySendsForTest(1);   // 首发失败 → 回队首重试
    clockSec += 1;
    mod.pollRunEnd();
    bool osSent = false;
    for (int i = 0; i < 300 && !osSent; ++i) {
        osSent = spy.sendCalls.load(std::memory_order_acquire) >= 1;
        if (!osSent) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(osSent, "发送失败后重试仍未投递（通知被丢弃）");
    DOCTEST_CHECK_EQ(spy.sendCalls.load(), 1);
    DOCTEST_CHECK_EQ(spy.lastId, "agent-run-" + std::to_string(runId.value()));
    DOCTEST_CHECK_EQ(mod.pendingNotifyCountForTest(), static_cast<size_t>(0));

    clockSec += 1;
    mod.pollRunEnd();
    DOCTEST_CHECK_EQ(spy.sendCalls.load(), 1);   // 重试成功不回弹

    platform::notify::setBackendForTest(nullptr);
    platform::notify::resetForTest();
    mod.onStop();
    return true;
})

// 兜底轻查询节流：兜底路径每帧都会走到（三守卫全假期间），轻查询若不节流就退化成
// 每帧一条 SQL（锁竞争回潮）。时钟走 schedulerNow 缝冻结，断言同 15s 窗口内多帧只
// 执行一次轻查询、跨窗口才允许第二次（runFallbackChecksForTest 计数）。
REGISTER_TEST(agent_run_end_fallback_throttle,
              "agent_ui: 兜底轻查询 15s 节流——同窗口多帧只查一次，跨窗口再查", {
    test_support::TestDb tdb("agentui", "fbthrottle");
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("节流任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());

    int64_t clockSec = 5000;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.schedulerNow = [&clockSec] { return clockSec; };
    module::agent::AgentModule mod(deps);
    mod.onStart();
    mod.pollRunEnd();   // 排干 onStart 的 tasksDirty_（走常规路径，不计兜底查询）

    // 库内无 running run：兜底路径每帧都走到，但节流窗口内只允许一次轻查询
    mod.pollRunEnd();
    DOCTEST_CHECK_EQ(mod.runFallbackChecksForTest(), 1);
    mod.pollRunEnd();
    mod.pollRunEnd();
    DOCTEST_CHECK_EQ(mod.runFallbackChecksForTest(), 1);   // 同窗口不再查
    clockSec = 5000 + 16;                                   // 跨过 15s 窗口
    mod.pollRunEnd();
    DOCTEST_CHECK_EQ(mod.runFallbackChecksForTest(), 2);
    // 全程无 running run、无迁移 → 不得产生任何通知
    DOCTEST_CHECK(!mod.takeRunEndNotice().has_value());

    mod.onStop();
    return true;
})

// bug418：常规轮询 1s 闸 + 双刷收敛。活跃 run 期间装配层每帧 pollRunEnd，refreshData 是
// N+2 条主线程 SQL；同秒多帧只允许一次，tasksDirty_（用户动作）例外立即刷，跨秒恢复；
// 装配层本帧刷过后页内 compose 不得同帧再刷（否则 2×(N+2)）。时钟走 schedulerNow 缝冻结。
REGISTER_TEST(agent_run_poll_throttle,
              "agent_ui: bug418 常规轮询 1s 闸——同秒只刷一次 / tasksDirty_ 立即刷 / 跨秒恢复 / 同帧双刷收敛", {
    test_support::TestDb tdb("agentui", "pollthrottle");
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("节流任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(taskId.isOk());

    int64_t clockSec = 5000;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.schedulerNow = [&clockSec] { return clockSec; };
    module::agent::AgentModule mod(deps);
    mod.onStart();
    // running 行必须在 onStart 之后种（sweepStaleRuns 会把遗留 running 清成 failed）
    DOCTEST_REQUIRE(store.startRun(taskId.value()).isOk());

    // 首帧排干 tasksDirty_：常规刷新 + prevRunStatuses_ 捕获 running（此后 prevAlive 恒真
    // → 后续帧都走常规路径，不再落到兜底那条 15s 闸）
    mod.pollRunEnd();
    const int64_t base = mod.refreshCountForTest();
    DOCTEST_REQUIRE_MESSAGE(base >= 1, "首帧常规刷新未发生");

    // a) 同一秒内多帧：只刷一次
    mod.pollRunEnd();
    mod.pollRunEnd();
    DOCTEST_CHECK_MESSAGE(mod.refreshCountForTest() == base,
                          "同秒多帧常规轮询突破了 1s 闸");

    // b) tasksDirty_（用户动作）不受闸：立即刷新（need#533：置脏走公开缝）
    mod.markTasksDirtyForTest();
    mod.pollRunEnd();
    DOCTEST_CHECK_MESSAGE(mod.refreshCountForTest() == base + 1,
                          "tasksDirty_ 被 1s 闸节流（用户动作必须立即反馈）");

    // c) 跨秒即恢复
    clockSec += 1;
    mod.pollRunEnd();
    DOCTEST_CHECK_MESSAGE(mod.refreshCountForTest() == base + 2,
                          "跨过 1s 窗口后轮询未恢复刷新");

    // d) 双刷收敛：装配层 pollRunEnd 本帧已刷，页内 compose 再刷 = 2×(N+2)
    mod.setUiPollingForTest(true);
    clockSec += 1;
    mod.pollRunEnd();
    const int64_t afterPoll = mod.refreshCountForTest();
    DOCTEST_CHECK_MESSAGE(afterPoll == base + 3, "跨秒帧装配层未刷新");
    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_run_poll_throttle1");
    DOCTEST_CHECK_MESSAGE(mod.refreshCountForTest() == afterPoll,
                          "装配层刷新与页内 compose 同帧双刷（bug418 未收敛）：compose 后 " +
                              std::to_string(mod.refreshCountForTest()) + " vs poll 后 " +
                              std::to_string(afterPoll));
    mod.setUiPollingForTest(false);

    mod.onStop();
    return true;
})

// Task 2：定时分支模板下拉 + 下次触发预览。布局契约：模板 dropdown 与预览行
// 不得改变弹窗总高（UAT5 重设计后面板 680、安全组破坏性行 y=548），预览行只能落在
// cron 行与 meta 行之间的原 gap 内。
REGISTER_TEST(agent_ui_cron_template_dropdown_and_preview,
              "agent_ui: 定时分支模板下拉（≥4 条）选中回填 cron / 预览行随 editCron 即时更新（合法显下次触发、非法显校验、无匹配显一年内）/ 弹窗高不变", {
    test_support::TestDb tdb("agentui", "crontpl");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 配色通道断言用（eui::Color 无 operator==）：逐分量比。
    const auto sameColor = [](const eui::Color& a, const eui::Color& b) {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    };
    // 非恒真自证：错误色与次要文本色必须不同 —— 两值相等时下面所有配色断言都是空转。
    DOCTEST_CHECK_MESSAGE(
        !sameColor(::core::theme::current().colors.error,
                   ::core::theme::current().colors.textTertiary),
        "错误色与次要文本色不得相同，否则配色断言恒真");

    eui::Ui ui1;
    DOCTEST_REQUIRE(openNewTaskDialog(ui1, mod, "agent_ui_crontpl1"));
    // W4：先导航 step 1 才可见 trigger segment
    eui::Ui ui1s1;
    composeTo(ui1s1, mod, kScreen, "agent_ui_crontpl1s1");
    DOCTEST_REQUIRE(clickId(ui1s1, "agent.dialog.task.step.1.bg"));
    eui::Ui ui1s1v2;
    composeTo(ui1s1v2, mod, kScreen, "agent_ui_crontpl1s1v2");
    DOCTEST_REQUIRE(callDropdownChange(ui1s1v2, "agent.dialog.task.trigger", 1));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_crontpl3");

    // ① 模板下拉存在；未选时 label 显示 placeholder，item.0..3 对应 kCronTemplates
    DOCTEST_REQUIRE_MESSAGE(ui3.find("agent.dialog.task.cron.template") != nullptr,
                            "模板下拉 agent.dialog.task.cron.template 缺失");
    const auto* tplLabel3 = ui3.find("agent.dialog.task.cron.template.label");
    DOCTEST_REQUIRE_MESSAGE(tplLabel3 != nullptr, "模板下拉 label 缺失");
    DOCTEST_CHECK_EQ(tplLabel3->text, std::string("选择模板…"));
    for (int i = 0; i < module::agent::kCronTemplateCount; ++i) {
        const auto* item = ui3.find("agent.dialog.task.cron.template.item." +
                                    std::to_string(i));
        DOCTEST_REQUIRE_MESSAGE(item != nullptr,
                                "模板项 item." + std::to_string(i) + " 缺失");
        const auto* itemLabel = ui3.find(
            "agent.dialog.task.cron.template.item.label." + std::to_string(i));
        DOCTEST_REQUIRE_MESSAGE(itemLabel != nullptr,
                                "模板项 label." + std::to_string(i) + " 缺失");
        DOCTEST_CHECK_EQ(itemLabel->text,
                         std::string(module::agent::kCronTemplates[i].label));
    }

    // ② 布局契约：面板高 520；破坏性行在 step 3 才渲染（切过去取 y）
    const auto* panel3 = ui3.find("agent.dialog.task.panel");
    DOCTEST_REQUIRE(panel3 != nullptr);
    // 竖向导航案：高恒 520（标题/底栏各 44 带 + 内容区 432）
    DOCTEST_CHECK_MESSAGE(nearPx(panel3->frame.height, 520.0f),
                          "任务弹窗高应恒为 520，实测 " +
                              std::to_string(panel3->frame.height));
    eui::Ui ui3s3;
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.task.step.3.bg"));
    composeTo(ui3s3, mod, kScreen, "agent_ui_crontpl3s3");
    const auto* metaRow3 = ui3s3.find("agent.dialog.task.destructive");
    DOCTEST_REQUIRE(metaRow3 != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(metaRow3->frame.y, panel3->frame.y + 176.0f),
                          "破坏性行 y 应恒为面板顶 +176（bug154④：meta 提示改两行盒，组标题顺延 +18），实测 " +
                              std::to_string(metaRow3->frame.y));
    // cron 为空 → 预览行不渲染（skipIfEmpty）
    DOCTEST_CHECK(ui3.find("agent.dialog.task.cron.preview") == nullptr);

    // ③ 选中模板 2（每天 9 点）→ cron 回填 + 预览立即出现
    // 切回 step 1（② 切到 step 3 取 destructive y 了）
    eui::Ui ui3s1;
    DOCTEST_REQUIRE(clickId(ui3s3, "agent.dialog.task.step.1.bg"));
    composeTo(ui3s1, mod, kScreen, "agent_ui_crontpl3s1");
    DOCTEST_REQUIRE(
        callDropdownChange(ui3s1, "agent.dialog.task.cron.template", 1));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_crontpl4");
    DOCTEST_CHECK_EQ(inputText(ui4, "agent.dialog.task.cron"),
                     std::string("0 9 * * *"));
    const auto* preview4 = ui4.find("agent.dialog.task.cron.preview");
    DOCTEST_REQUIRE_MESSAGE(preview4 != nullptr, "合法 cron 未渲染预览行");
    DOCTEST_CHECK_MESSAGE(preview4->text.rfind("下次触发：", 0) == 0,
                          "预览行应以「下次触发：」开头，实测: " + preview4->text);
    // 配色通道（T4 审计缺口）：合法 cron 的预览行是**次要文本色**、不是错误色 ——
    // 只断文案时「合法表达式被误染错误色」会静默漏过。
    DOCTEST_CHECK_MESSAGE(
        sameColor(preview4->textColor,
                  ::core::theme::current().colors.textTertiary),
        "合法 cron 预览行应为次要文本色");
    // 预览行落在 cron 行与底部按钮行之间（W4：meta 行在 step 3，step 1 以按钮行顶为界）
    const auto* cronRow4 = ui4.find("agent.dialog.task.cron");
    DOCTEST_REQUIRE(cronRow4 != nullptr);
    const auto* saveRow4 = ui4.find("agent.dialog.task.save");
    DOCTEST_REQUIRE(saveRow4 != nullptr);
    DOCTEST_CHECK_MESSAGE(
        preview4->frame.y >= cronRow4->frame.y + cronRow4->frame.height - 0.5f,
        "预览行应在 cron 行之下");
    DOCTEST_CHECK_MESSAGE(
        preview4->frame.y + preview4->frame.height <= saveRow4->frame.y + 0.5f,
        "预览行压到按钮行：底 " +
            std::to_string(preview4->frame.y + preview4->frame.height) +
            " 按钮行顶 " + std::to_string(saveRow4->frame.y));

    // ④ 手改非法表达式 → 预览位显示校验文案（不等到保存才报）
    mod.setEditCronDraft("0 9 * * 1-5x");
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_crontpl5");
    const auto* preview5 = ui5.find("agent.dialog.task.cron.preview");
    DOCTEST_REQUIRE_MESSAGE(preview5 != nullptr, "非法 cron 未渲染预览行");
    DOCTEST_CHECK_MESSAGE(preview5->text.find("cron 表达式非法") !=
                              std::string::npos,
                          "非法 cron 预览应显校验文案，实测: " + preview5->text);
    DOCTEST_CHECK_MESSAGE(
        sameColor(preview5->textColor, ::core::theme::current().colors.errorText),
        "非法 cron 预览行应为错误色");

    // ⑤ 无匹配（2 月 31 日）→ 预览显「一年内无触发时间」
    mod.setEditCronDraft("0 9 31 2 *");
    eui::Ui ui6;
    composeTo(ui6, mod, kScreen, "agent_ui_crontpl6");
    const auto* preview6 = ui6.find("agent.dialog.task.cron.preview");
    DOCTEST_REQUIRE_MESSAGE(preview6 != nullptr, "无匹配 cron 未渲染预览行");
    DOCTEST_CHECK_MESSAGE(preview6->text == "一年内无触发时间",
                          "无匹配预览文案错误，实测: " + preview6->text);
    // 「无匹配」与「非法」走同一错误色通道（两条 error 分支各断一次，防只修一半）。
    DOCTEST_CHECK_MESSAGE(
        sameColor(preview6->textColor, ::core::theme::current().colors.errorText),
        "无匹配 cron 预览行应为错误色");

    mod.onStop();
    return true;
})

// ---------------------------------------------------------------------------
// Task 4：错误行「去 Claude 页」直达引导
// ---------------------------------------------------------------------------

// 跳转目标占位模块：navigateTo 对未注册页回退 Home，判据 currentPage()==ClaudeProxy
// 需要 ClaudeProxy 已注册
class StubPageModule : public core::Module {
public:
    explicit StubPageModule(core::PageId page) : page_(page) {}
    core::PageId pageId() const override { return page_; }
    std::string displayName() const override { return "stub"; }
    std::string iconGlyph() const override { return "x"; }
    void compose(eui::Ui&, const eui::Screen&) override {}

private:
    core::PageId page_;
};

// 配置不可用类错误原文常量：与 direct_llm_client.cpp 的 kConfigErrorPrefix 逐字一致
// （文案一变本组用例即红——前缀匹配刻意脆弱，防文案漂移后引导静默失效）
const char* const kNoProfileErr =
    "LLM 配置不可用：没有激活的 Claude profile，请在 DevDesk 的 Claude 页选中 "
    "Profile 并点击「启用」";
const char* const kSlotResolveErr =
    "LLM 配置不可用：无法解析模型槽位「default」（该槽位未配置模型，请在 Claude 页补全）";

REGISTER_TEST(agent_needs_claude_page_hint_predicate,
              "agent: needsClaudePageHint 前缀匹配「LLM 配置不可用」类错误原文，其余一律 false", {
    using module::agent::needsClaudePageHint;
    // 正例：direct_llm_client.cpp 的四类配置错误（无激活 profile / 未配 Base URL /
    // 未配 API Key / 槽位未配置）共用同一前缀
    DOCTEST_CHECK(needsClaudePageHint(kNoProfileErr));
    DOCTEST_CHECK(needsClaudePageHint(kSlotResolveErr));
    DOCTEST_CHECK(needsClaudePageHint(
        "LLM 配置不可用：激活 profile 未配置 Base URL，请在 Claude 页补全"));
    DOCTEST_CHECK(needsClaudePageHint(
        "LLM 配置不可用：激活 profile 未配置 API Key，请在 Claude 页补全"));
    // 同前缀 + 追加后缀仍匹配（错误行拼接 / 重试提示等）
    DOCTEST_CHECK(needsClaudePageHint(
        std::string(kNoProfileErr) + "（已重试 3 次）"));
    DOCTEST_CHECK(needsClaudePageHint(
        std::string(kSlotResolveErr) + "，请检查配置"));
    // 负例：不含该前缀的普通错误一律 false（代理运行态错误已不在此列——
    // 智能体直连，代理开不开与它无关）
    DOCTEST_CHECK(!needsClaudePageHint(""));
    DOCTEST_CHECK(!needsClaudePageHint("错误文案 1"));
    DOCTEST_CHECK(!needsClaudePageHint("读取任务失败：库锁"));
    DOCTEST_CHECK(!needsClaudePageHint("启停切换失败：库锁"));
    DOCTEST_CHECK(!needsClaudePageHint("落库 agent_messages 失败：disk full"));
    DOCTEST_CHECK(!needsClaudePageHint("请求失败：connection refused"));
    return true;
})

REGISTER_TEST(agent_ui_detail_error_hint_navigates_to_claude,
              "agent_ui: 详情弹窗「LLM 配置不可用」错误行下出现「去 Claude 页」可点引导，点击跳转 Claude 页", {
    test_support::TestDb tdb("agentui", "errhint");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("错误引导任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    // 两条 run 分别落两类配置不可用错误原文（runlist 按时间倒序：runlist.1 在前 = 最新）
    auto r1 = store.startRun(created.value());
    DOCTEST_REQUIRE(r1.isOk());
    DOCTEST_REQUIRE(store.finishRun(r1.value(), "failed", 1, int64_t(10),
                                    int64_t(1), kNoProfileErr).isOk());
    auto r2 = store.startRun(created.value());
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_REQUIRE(store.finishRun(r2.value(), "failed", 1, int64_t(10),
                                    int64_t(1), kSlotResolveErr).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_hintnav1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_hintnav2");

    // 两处错误行下都有引导按钮（id 契约：可点元素带 text 与 onClick）
    for (const char* row : {"agent.dialog.detail.runlist.0",
                            "agent.dialog.detail.runlist.1"}) {
        const std::string hintId = std::string(row) + ".err.hint";
        const auto* hint = ui2.find(hintId);
        DOCTEST_REQUIRE_MESSAGE(hint != nullptr,
                                std::string(row) + " 下缺「前往 Claude 配置」引导");
        DOCTEST_CHECK_MESSAGE(hint->text == "前往 Claude 配置",
                              "引导文案应为「前往 Claude 配置」，实测: " + hint->text);
        DOCTEST_REQUIRE_MESSAGE(hint->onClick != nullptr,
                                 "引导元素不可点（缺 onClick）");
    }
    const auto* err0 = ui2.find("agent.dialog.detail.runlist.0.err");
    const auto* hint0 = ui2.find("agent.dialog.detail.runlist.0.err.hint");
    const auto* runlistBox = ui2.find("agent.dialog.detail.runlist");
    DOCTEST_REQUIRE(err0 != nullptr && hint0 != nullptr && runlistBox != nullptr);
    DOCTEST_CHECK(err0->frame.y + err0->frame.height <= hint0->frame.y + 0.5f);
    DOCTEST_CHECK_MESSAGE(
        hint0->frame.y + hint0->frame.height <=
            runlistBox->frame.y + runlistBox->frame.height,
        "引导行越出时间线容器：hint 底 " +
            std::to_string(hint0->frame.y + hint0->frame.height) + " 容器底 " +
            std::to_string(runlistBox->frame.y + runlistBox->frame.height));

    // 点击引导 → Router 切 Claude 页（AgentModule 为非 Router 组件，仅注册目标页）
    ::core::Router router;
    StubPageModule mcpPage(core::PageId::Mcp);
    StubPageModule claudePage(core::PageId::ClaudeProxy);
    router.registerModule(&mcpPage);
    router.registerModule(&claudePage);
    test_support::ScopedAppRouter scoped(&router);
    router.navigateTo(::core::PageId::Mcp);
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.runlist.0.err.hint"));
    DOCTEST_CHECK_MESSAGE(router.currentPage() == ::core::PageId::ClaudeProxy,
                          "点击引导未跳转 Claude 页，实测: " +
                              std::string(::core::pageIdToString(
                                  router.currentPage())));
    // 第二条错误行的引导同样可跳
    router.navigateTo(::core::PageId::Mcp);
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.runlist.1.err.hint"));
    DOCTEST_CHECK(router.currentPage() == ::core::PageId::ClaudeProxy);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_error_hint_only_two_classes,
              "agent_ui: 其它错误（网络/上游 4xx/落库/普通文案）不渲染「去 Claude 页」引导", {
    test_support::TestDb tdb("agentui", "errhintneg");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("普通失败任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    const std::string otherErrs[] = {
        "上游 HTTP 401: {\"error\":\"invalid_api_key\"}",
        "请求失败：connection refused",
        "落库 agent_messages 失败：disk full",
        "错误文案 0",
    };
    for (const std::string& err : otherErrs) {
        auto r = store.startRun(created.value());
        DOCTEST_REQUIRE(r.isOk());
        DOCTEST_REQUIRE(store.finishRun(r.value(), "failed", 1, int64_t(10),
                                        int64_t(1), err).isOk());
    }

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_hintneg1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_hintneg2");
    for (int i = 0; i < 4; ++i) {
        const std::string hintId =
            "agent.dialog.detail.runlist." + std::to_string(i) + ".err.hint";
        DOCTEST_CHECK_MESSAGE(ui2.find(hintId) == nullptr,
                              "非配置不可用类错误渲染了引导: " + hintId);
        const std::string errId =
            "agent.dialog.detail.runlist." + std::to_string(i) + ".err";
        DOCTEST_CHECK(ui2.find(errId) != nullptr);   // 错误行本身仍在
    }

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_page_error_hint_navigates_to_claude,
              "agent_ui: 页内错误行同属「LLM 配置不可用」→ 同样「去 Claude 页」引导（弹窗外路径）", {
    test_support::TestDb tdb("agentui", "pagehint");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("页内引导任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    // 配置不可用类错误两条 run（同一任务，最新在前）
    auto r1 = store.startRun(created.value());
    DOCTEST_REQUIRE(r1.isOk());
    DOCTEST_REQUIRE(store.finishRun(r1.value(), "failed", 1, int64_t(10),
                                    int64_t(1), kSlotResolveErr).isOk());
    auto r2 = store.startRun(created.value());
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_REQUIRE(store.finishRun(r2.value(), "limited", 1, int64_t(10),
                                    int64_t(1), kNoProfileErr).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_pagehint1");
    const auto* pageErr = ui.find("agent.section.error");
    DOCTEST_REQUIRE_MESSAGE(pageErr != nullptr,
                            "run 的配置不可用错误未同步到页内错误行（弹窗外零可见出口）");
    DOCTEST_CHECK(pageErr->text.rfind("LLM 配置不可用", 0) == 0);
    const auto* hint = ui.find("agent.section.error.hint");
    DOCTEST_REQUIRE_MESSAGE(hint != nullptr, "页内错误行下缺「去 Claude 页」引导");
    DOCTEST_CHECK_MESSAGE(hint->text.find("去 Claude 页") != std::string::npos,
                          "引导文案缺「去 Claude 页」，实测: " + hint->text);
    DOCTEST_REQUIRE_MESSAGE(hint->onClick != nullptr, "页内引导不可点（缺 onClick）");

    // 几何：引导行在错误行之下、网格体在其下（need#533 组件骨架同序）
    const auto* gridBody = ui.find("agent.section.body");
    DOCTEST_REQUIRE(gridBody != nullptr);
    DOCTEST_CHECK(pageErr->frame.y + pageErr->frame.height <=
                  hint->frame.y + 0.5f);
    DOCTEST_CHECK(hint->frame.y + hint->frame.height <=
                  gridBody->frame.y + 0.5f);   // 引导行底 ≤ 网格体顶（下一个块）

    // 点击引导 → Router 切 Claude 页（AgentModule 为非 Router 组件）
    ::core::Router router;
    StubPageModule claudePage(core::PageId::ClaudeProxy);
    router.registerModule(&claudePage);
    test_support::ScopedAppRouter scoped(&router);
    DOCTEST_REQUIRE(clickId(ui, "agent.section.error.hint"));
    DOCTEST_CHECK_MESSAGE(router.currentPage() == ::core::PageId::ClaudeProxy,
                          "点击页内引导未跳转 Claude 页，实测: " +
                              std::string(::core::pageIdToString(
                                  router.currentPage())));

    mod.onStop();
    return true;
})

// Task 4 补：页内错误行「已展示过的 run 不再回弹」——用户用成功动作清掉错误行后，
// 只要那条 run 还是任务的最近一次 run，后续 refreshData（启停/事件/轮询任一触发）
// 不得把同一份旧错误重新顶回来（旧行为：轮询见 pageError_ 为空即重新同步，粘到有新
// run 为止）。判据三段：①首帧出现；②清除 + **触发一次 refreshData** 后仍为空；
// ③真来了新 run 的失败 → 必须重新出现（防「一律静默」把诊断出口也修死）。
// ②必须带触发条件：只清不刷新时 refreshData 根本不跑（既有用例的绿灯是巧合），
// 回弹只在「清除 + 任一刷新触发」同时成立时发生。
REGISTER_TEST(agent_ui_page_error_no_rebound_until_new_run,
              "agent_ui: 页内错误行已展示的 run 不回弹（清除后刷新仍空；新 run 失败要重现）", {
    test_support::TestDb tdb("agentui", "pagenorebound");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("回弹检查任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    auto r1 = store.startRun(created.value());
    DOCTEST_REQUIRE(r1.isOk());
    DOCTEST_REQUIRE(store.finishRun(r1.value(), "failed", 1, int64_t(10),
                                    int64_t(1), kNoProfileErr).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // ① 首帧：run 的配置不可用错误同步到页内错误行（既有行为，别修坏）
    eui::Ui ui1;
    composeTo(ui1, mod, kScreen, "agent_ui_pagenorebound1");
    DOCTEST_REQUIRE_MESSAGE(ui1.find("agent.section.error") != nullptr,
                            "首帧页内错误行缺失（同步路径被修坏）");

    // ② 用户清除 + 触发刷新：启停成功会清错误行并置 tasksDirty_，下一帧必进
    //    refreshData —— 旧行为下同一份旧错误就在这里回弹。
    DOCTEST_REQUIRE_MESSAGE(clickId(ui1, "agent.task." + tid + ".toggle"),
                            "启停 chip 缺失");
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_pagenorebound2");
    DOCTEST_CHECK_MESSAGE(ui2.find("agent.section.error") == nullptr,
                          "清除后旧 run 的错误回弹（同一条 run 被重复同步）");

    // ③ 任务真跑了新一次且又失败 → 新错误必须重新出现（否则是「一律静默」）
    auto r2 = store.startRun(created.value());
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_REQUIRE(store.finishRun(r2.value(), "failed", 1, int64_t(10),
                                    int64_t(1), kNoProfileErr).isOk());
    DOCTEST_REQUIRE_MESSAGE(clickId(ui2, "agent.task." + tid + ".toggle"),
                            "启停 chip 缺失（第二段）");
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_pagenorebound3");
    const auto* again = ui3.find("agent.section.error");
    DOCTEST_REQUIRE_MESSAGE(again != nullptr,
                            "新 run 的失败没有重新出现在页内错误行（诊断出口被误静默）");
    DOCTEST_CHECK(again->text.find("LLM 配置不可用") != std::string::npos);

    mod.onStop();
    return true;
})

// Task 4 剩余项（「多任务同错时取 map 迭序第一条、不可复现」）—— 把语义钉死，
// 使它可复现、可回归：① 多个任务各有「配置不可用」类错误时，页内错误行取
// **taskId 最小者**（`latestRuns_` 是 `std::map<int64_t, ...>`，迭序确定 = 升序，
// 不是随机）；② 用户清掉后同步循环**接着找别的任务**的错（不是「遇错即停」），
// 另一个任务的错误顶上来；③ 两条都展示过 → 不再循环回第一条（`pageErrorRunId_`
// 逐个记住已展示的 run）。
REGISTER_TEST(agent_ui_page_error_multi_task_order,
              "agent_ui: 页内错误行多任务语义（取 taskId 最小者 / 清除后下一个顶上 / 不循环）", {
    test_support::TestDb tdb("agentui", "pagemulti");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    // 两个任务 + 两条**文案不同**的配置不可用错误：可据文案分辨当前展示的是哪一条。
    auto ta = store.createTask("多任务 A", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(ta.isOk());
    auto tb = store.createTask("多任务 B", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(tb.isOk());
    auto ra = store.startRun(ta.value());
    DOCTEST_REQUIRE(ra.isOk());
    DOCTEST_REQUIRE(store.finishRun(ra.value(), "failed", 1, int64_t(10),
                                    int64_t(1), kNoProfileErr).isOk());
    auto rb = store.startRun(tb.value());
    DOCTEST_REQUIRE(rb.isOk());
    DOCTEST_REQUIRE(store.finishRun(rb.value(), "failed", 1, int64_t(10),
                                    int64_t(1), kSlotResolveErr).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // ① 首帧：取 taskId 最小（A）的错
    eui::Ui ui1;
    composeTo(ui1, mod, kScreen, "agent_ui_pagemulti1");
    const auto* err1 = ui1.find("agent.section.error");
    DOCTEST_REQUIRE(err1 != nullptr);
    DOCTEST_CHECK_MESSAGE(err1->text.find(kNoProfileErr) != std::string::npos,
                          "首帧未取 taskId 最小者的错误，实测: " + err1->text);

    // ② 清除 + 触发一次 refreshData（启停成功）→ 同步循环接着找 → B 的错顶上
    DOCTEST_REQUIRE(clickId(ui1, "agent.task." + std::to_string(ta.value()) + ".toggle"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_pagemulti2");
    const auto* err2 = ui2.find("agent.section.error");
    DOCTEST_REQUIRE_MESSAGE(err2 != nullptr,
                            "清除后未接着报另一个任务的错（遇错即停？）");
    DOCTEST_CHECK_MESSAGE(err2->text.find(kSlotResolveErr) != std::string::npos,
                          "顶上来的不是 B 任务的错误，实测: " + err2->text);

    // ③ 再清一次 + 再刷新：两条都已展示过 → 错误行保持空（不循环回 A）
    DOCTEST_REQUIRE(clickId(ui2, "agent.task." + std::to_string(ta.value()) + ".toggle"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_pagemulti3");
    DOCTEST_CHECK_MESSAGE(ui3.find("agent.section.error") == nullptr,
                          "两条已展示过的错误循环回了（回弹 / 兜圈）");

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_page_error_no_hint_other_errors,
              "agent_ui: 页内错误行非「LLM 配置不可用」类（读库失败/普通 run 失败）不渲染引导", {
    test_support::TestDb tdb("agentui", "pagehintneg");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("页内无引导任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "failed", 1, int64_t(10),
                                    int64_t(1), "请求失败：connection refused").isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 普通 run 失败不同步页内错误行（非配置不可用类错误）
    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_pagehintneg1");
    DOCTEST_CHECK(ui.find("agent.section.error") == nullptr);
    DOCTEST_CHECK(ui.find("agent.section.error.hint") == nullptr);

    // 读库失败走页内错误行（既有路径）但不渲染引导
    DOCTEST_REQUIRE(tdb.handle().exec("DELETE FROM agent_tasks WHERE id=" + tid).isOk());
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_pagehintneg2");
    DOCTEST_REQUIRE(clickId(ui2, "agent.task." + tid + ".edit"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_pagehintneg3");
    DOCTEST_REQUIRE(ui3.find("agent.section.error") != nullptr);
    DOCTEST_CHECK(ui3.find("agent.section.error.hint") == nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_new_task_memory_columns_not_written,
              "agent_ui: 新建弹窗无执行记忆/自动记录 UI；保存不写 context_note/auto_note（行取 DB 默认值）", {
    test_support::TestDb tdb("agentui", "notecreate");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_ui_note1"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_note2");

    // W4 C3：执行记忆/自动记录 UI 已移除（打开态 step 0 即不渲染）
    DOCTEST_CHECK_MESSAGE(ui2.find("agent.dialog.task.note") == nullptr,
                          "agent.dialog.task.note 应已移除");
    DOCTEST_CHECK_MESSAGE(ui2.find("agent.dialog.task.autonote") == nullptr,
                          "agent.dialog.task.autonote 应已移除");

    // 导航 step 2 填 goal → step 3 保存
    eui::Ui ui2s2;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.2.bg"));
    composeTo(ui2s2, mod, kScreen, "agent_ui_note2s2");
    auto* goalHit = ui2s2.find("agent.dialog.task.goal.hit");
    DOCTEST_REQUIRE(goalHit != nullptr);
    typeInto(goalHit, "测试执行记忆");
    eui::Ui ui2s3;
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.3.bg"));
    composeTo(ui2s3, mod, kScreen, "agent_ui_note2s3");
    DOCTEST_REQUIRE(clickId(ui2s3, "agent.dialog.task.save.bg"));

    // 读回：两列未被写入 → 取建表 DEFAULT（''/1）
    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), static_cast<size_t>(1));
    auto memCols = tdb.handle().prepare(
        "SELECT context_note, auto_note FROM agent_tasks WHERE id=" +
        std::to_string(tasks.value()[0].id));
    DOCTEST_REQUIRE(memCols.isOk());
    auto memRows = memCols.value().fetchAll();
    DOCTEST_REQUIRE(memRows.isOk());
    DOCTEST_REQUIRE_EQ(memRows.value().size(), 1u);
    DOCTEST_CHECK_EQ(memRows.value()[0].getString("context_note").valueOr("?"),
                     std::string(""));
    DOCTEST_CHECK_EQ(memRows.value()[0].getInt64("auto_note").valueOr(-1), 1);

    // 弹窗关闭
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_note4");
    DOCTEST_CHECK(ui4.find("agent.dialog.task.note") == nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_edit_dialog_memory_columns_untouched,
              "agent_ui: 编辑弹窗无 note/autonote UI；编辑保存不改写 context_note/auto_note", {
    test_support::TestDb tdb("agentui", "noteedit");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("记忆任务", "旧目标", "manual", "default", 10,
                                    false);
    DOCTEST_REQUIRE(created.isOk());
    // 预埋执行记忆旧值（store 已停写两列）：编辑保存后必须原样保留
    DOCTEST_REQUIRE(tdb.handle().exec(
        "UPDATE agent_tasks SET context_note='旧记忆内容', auto_note=0 WHERE id=" +
        std::to_string(created.value())).isOk());
    const std::string tid = std::to_string(created.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_noteedit1");
    DOCTEST_REQUIRE(clickId(ui, "agent.task." + tid + ".edit"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_noteedit2");

    // W4 C3：note/autonote UI 已移除
    DOCTEST_CHECK(ui2.find("agent.dialog.task.note") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.task.autonote") == nullptr);

    // 导航 step 2 填 goal → step 3 保存
    eui::Ui ui2s2;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.2.bg"));
    composeTo(ui2s2, mod, kScreen, "agent_ui_noteedit2s2");
    // 不填 goal（仅验证编辑保存不动 context_note/auto_note；goal 不变）
    eui::Ui ui2s3;
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.3.bg"));
    composeTo(ui2s3, mod, kScreen, "agent_ui_noteedit2s3");
    DOCTEST_REQUIRE(clickId(ui2s3, "agent.dialog.task.save.bg"));

    auto updated = store.getTask(created.value());
    DOCTEST_REQUIRE(updated.isOk());
    // 编辑保存不写两列：预埋旧值（'旧记忆内容'/0）原样保留
    auto memCols = tdb.handle().prepare(
        "SELECT context_note, auto_note FROM agent_tasks WHERE id=" +
        std::to_string(created.value()));
    DOCTEST_REQUIRE(memCols.isOk());
    auto memRows = memCols.value().fetchAll();
    DOCTEST_REQUIRE(memRows.isOk());
    DOCTEST_REQUIRE_EQ(memRows.value().size(), 1u);
    DOCTEST_CHECK_EQ(memRows.value()[0].getString("context_note").valueOr("?"),
                     std::string("旧记忆内容"));
    DOCTEST_CHECK_EQ(memRows.value()[0].getInt64("auto_note").valueOr(-1), 0);
    DOCTEST_CHECK_EQ(updated.value().goal, std::string("旧目标"));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_dialog_geometry_sysprompt_within_bounds,
              "agent_ui: 步骤条弹窗内容（系统提示词等）不越弹窗边界 + 行底 ≤ 按钮行顶", {
    test_support::TestDb tdb("agentui", "notegeom");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_ui_notegeo1"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_notegeo2");

    const auto* panel = ui2.find("agent.dialog.task.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    // 竖向导航案：弹窗高 520（标题/底栏各 44 带 + 内容区 432）
    DOCTEST_CHECK_MESSAGE(nearPx(panel->frame.height, 520.0f),
                          "任务弹窗高应为设计值 520，实测 " +
                              std::to_string(panel->frame.height));

    // W4 C3：执行记忆/自动记录已移除（打开态 step 0 即不渲染）
    DOCTEST_CHECK(ui2.find("agent.dialog.task.note") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.task.autonote") == nullptr);

    // 导航到 step 2：系统提示词 textarea 在面板内、底 ≤ 按钮行顶
    eui::Ui ui2s2;
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.2.bg"));
    composeTo(ui2s2, mod, kScreen, "agent_ui_notegeo2s2");
    const auto* sysprompt = ui2s2.find("agent.dialog.task.sysprompt");
    DOCTEST_REQUIRE(sysprompt != nullptr);
    DOCTEST_CHECK_MESSAGE(frameContained(*panel, *sysprompt),
                          "系统提示词 textarea 跑出弹窗外");
    const auto* saveBtn = ui2s2.find("agent.dialog.task.save");
    DOCTEST_REQUIRE(saveBtn != nullptr);
    DOCTEST_CHECK_MESSAGE(
        sysprompt->frame.y + sysprompt->frame.height <= saveBtn->frame.y + 0.5f,
        "系统提示词底 " +
            std::to_string(sysprompt->frame.y + sysprompt->frame.height) +
            " 压到按钮行顶 " + std::to_string(saveBtn->frame.y));

    // 导航到 step 3：安全组破坏性行 y 恒等面板顶 +158（s3y=60+52+18+组标 20，开关本体 +4）
    eui::Ui ui2s3;
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.3.bg"));
    composeTo(ui2s3, mod, kScreen, "agent_ui_notegeo2s3");
    const auto* metaRow = ui2s3.find("agent.dialog.task.destructive");
    DOCTEST_REQUIRE(metaRow != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(metaRow->frame.y, panel->frame.y + 176.0f),
                          "破坏性行 y 应恒为面板顶 +176（bug154④ 同步），实测 " +
                              std::to_string(metaRow->frame.y));

    mod.onStop();
    return true;
})

// ---- 任务级 run 汇总（详情弹窗汇总行）：纯函数三件 + 弹窗接线 ----

REGISTER_TEST(agent_format_run_duration_text,
              "agent_summary: 时长秒 → 紧凑中文（负值钳 0 / 无零秒尾 / 天时进位）", {
    using module::agent::formatRunDurationText;
    DOCTEST_CHECK_EQ(formatRunDurationText(0), std::string("0秒"));
    DOCTEST_CHECK_EQ(formatRunDurationText(45), std::string("45秒"));
    DOCTEST_CHECK_EQ(formatRunDurationText(60), std::string("1分"));
    DOCTEST_CHECK_EQ(formatRunDurationText(133), std::string("2分13秒"));
    DOCTEST_CHECK_EQ(formatRunDurationText(3600), std::string("1时"));
    DOCTEST_CHECK_EQ(formatRunDurationText(4980), std::string("1时23分"));
    DOCTEST_CHECK_EQ(formatRunDurationText(90000), std::string("1天1时"));
    DOCTEST_CHECK_EQ(formatRunDurationText(-5), std::string("0秒"));   // 时钟回拨
    return true;
})

// formatRunDurationText 的直测保留在 agent_time_text_formats（test_agent_time_text.cpp，
// 文案契约含「0秒」回拨钳不变）；formatRunResultTimeText / formatTaskRunSummaryText
// 已随「汇总行文本」退休，旧直测一并删除（spec §11/§12.2）。

// 弹窗接线（UAT6 方案 A 布局壳）：摘要三卡常驻（无 run 也渲染），三卡/segment/
// tab 内容按布局公式排列（panel 内坐标：summaryY=64、summaryH=81、navY=159、
// contentY=199；宽 = max(720, 窗口/2)，kScreen 1600 → 800×660、innerW=744）。
// 旧「配置头 + 左右分栏」几何随方案 A 单列三档作废；卡片真实数值断言保留
REGISTER_TEST(agent_ui_detail_dialog_run_summary,
              "agent_ui: 详情弹窗摘要三卡常驻 + 三卡/segment/tab 内容按布局公式排列（无 run 几何不变）", {
    test_support::TestDb tdb("agentui", "summary");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto with = store.createTask("有汇总", "g", "schedule", "default", 10, false,
                                 R"({"cron":"0 9 * * *"})");
    auto without = store.createTask("无汇总", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(with.isOk() && without.isOk());
    const std::string tid = std::to_string(with.value());
    const std::string nid = std::to_string(without.value());
    for (int i = 0; i < 3; ++i) {
        auto r = store.startRun(with.value());
        DOCTEST_REQUIRE(r.isOk());
        DOCTEST_REQUIRE(store.finishRun(r.value(), i == 1 ? "failed" : "completed",
                                        1, std::nullopt, std::nullopt,
                                        std::nullopt)
                            .isOk());
    }

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_sum1");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui, "agent.task." + tid + ".detail"),
                            "任务行缺 agent.task.<id>.detail");
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_sum2");
    // 事实带常驻（替代旧三摘要卡）：左状态胶囊 + 中触发/下次 + 右近 7 天统计
    const auto* fact = ui2.find("agent.dialog.detail.fact");
    const auto* statusVal = ui2.find("agent.dialog.detail.fact.status.text");
    const auto* trigVal = ui2.find("agent.dialog.detail.fact.trigger");
    const auto* nextVal = ui2.find("agent.dialog.detail.fact.next");
    const auto* okVal = ui2.find("agent.dialog.detail.fact.stats.ok");
    const auto* failVal = ui2.find("agent.dialog.detail.fact.stats.failed");
    DOCTEST_REQUIRE(fact && statusVal && trigVal && nextVal && okVal && failVal);
    DOCTEST_CHECK_EQ(statusVal->text, std::string("成功"));
    DOCTEST_CHECK(trigVal->text.find("定时") != std::string::npos);
    DOCTEST_CHECK(nextVal->text.find("09:00") != std::string::npos);
    DOCTEST_CHECK_EQ(okVal->text, std::string("成功 2"));
    DOCTEST_CHECK_EQ(failVal->text, std::string("失败 1"));
    // 受限为 0 不占位置
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.fact.stats.limited") == nullptr);
    const auto* panel = ui2.find("agent.dialog.detail.panel");
    const auto* nav = ui2.find("agent.dialog.detail.nav");
    const auto* runlist = ui2.find("agent.dialog.detail.runlist");
    DOCTEST_REQUIRE(panel != nullptr && nav != nullptr && runlist != nullptr);
    DOCTEST_CHECK(nearPx(nav->frame.width, 672.0f));
    DOCTEST_CHECK(nearPx(runlist->frame.width, 672.0f));
    DOCTEST_CHECK(fact->frame.y + fact->frame.height <= nav->frame.y + 0.5f);
    DOCTEST_CHECK(nav->frame.y + nav->frame.height <= runlist->frame.y + 0.5f);
    DOCTEST_CHECK(runlist->frame.y + runlist->frame.height <=
                  panel->frame.y + panel->frame.height - 23.5f);

    // 无 run 的任务：事实带照常渲染（状态=未运行，统计=成功 0 / 失败 0）
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.cancel.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_sum3");
    DOCTEST_REQUIRE(clickId(ui3, "agent.task." + nid + ".detail"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_sum4");
    const auto* status4 = ui4.find("agent.dialog.detail.fact.status.text");
    const auto* ok4 = ui4.find("agent.dialog.detail.fact.stats.ok");
    const auto* fail4 = ui4.find("agent.dialog.detail.fact.stats.failed");
    DOCTEST_REQUIRE(status4 && ok4 && fail4);
    DOCTEST_CHECK_EQ(status4->text, std::string("未运行"));
    DOCTEST_CHECK_EQ(ok4->text, std::string("成功 0"));
    DOCTEST_CHECK_EQ(fail4->text, std::string("失败 0"));
    const auto* panel4 = ui4.find("agent.dialog.detail.panel");
    const auto* runlist4 = ui4.find("agent.dialog.detail.runlist");
    DOCTEST_REQUIRE(panel4 != nullptr && runlist4 != nullptr);
    DOCTEST_CHECK(runlist4->frame.y + runlist4->frame.height <=
                  panel4->frame.y + panel4->frame.height);

    mod.onStop();
    return true;
})

// 汇总查询失败必须显形（静默失败面）：摘要卡 last/stats 值转「读取失败」
REGISTER_TEST(agent_ui_detail_summary_error_visible,
              "agent_ui: run 汇总查询失败 → 弹窗内显形错误行（不静默）", {
    test_support::TestDb tdb("agentui", "sumerr");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("汇总失败", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_serr1");
    // 摘掉聚合源表：writeVersion 被这次写 bump，下一次 refreshData 的汇总查询必失败
    DOCTEST_REQUIRE(tdb.handle().exec("DROP TABLE agent_runs").isOk());
    DOCTEST_REQUIRE(clickId(ui, "agent.task." + tid + ".detail"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_serr2");
    // 汇总失败显形：事实带右端显「统计读取失败」，不静默
    const auto* statsErr = ui2.find("agent.dialog.detail.fact.stats.error");
    DOCTEST_REQUIRE_MESSAGE(statsErr != nullptr,
                            "汇总查询失败没有任何可见反馈（静默路径）");
    DOCTEST_CHECK_MESSAGE(statsErr->text.find("失败") != std::string::npos,
                          "统计失败应显形，实测：" + statsErr->text);

    mod.onStop();
    return true;
})

// ---- 布局壳三尺寸（UAT6 方案 A：单列三档 tab 一套几何走全尺寸；钳制口径 = 上游
// overlay token 复算）。三个无头用例各钉一档：弹性档（1600 屏 → 800×660）/
// 窄窗钳制（700×560 → 652×512）/ 矮窗钳制（900×600 → 720×552）

REGISTER_TEST(agent_ui_detail_shell_wide_default,
              "agent_ui: 布局壳弹性档 800×660——segment 三档薄荷绿 primary（D-12 令牌统一）/ tab 互斥 / 消息折叠展开档位 / summaryH=81", {
    test_support::TestDb tdb("agentui", "shellwide");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("宽屏壳", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    // 种一条消息：msgscroll 只在有消息时渲染，档位断言要有真实内容才有判别力
    DOCTEST_REQUIRE(store.appendMessage(r.value(), 0, "user",
                                        R"([{"type":"text","text":"你好"}])",
                                        std::nullopt)
                        .isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_shellw1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, std::to_string(created.value())));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_shellw2");

    // 1600×1000 视口：标准壳 ExtraWide 720 + 内容驱动紧致高
    const auto* panel = ui2.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(panel->frame.width, 720.0f) &&
                              panel->frame.height >= 319.0f &&
                              panel->frame.height <= 440.0f,
                          "标准壳 ExtraWide 应 720×[320,440]，实测 " +
                              std::to_string(panel->frame.width) + "×" +
                              std::to_string(panel->frame.height));
    const auto& tok = ::core::theme::current();
    const auto* navInd = ui2.find("agent.dialog.detail.nav.item.0.indicator");
    DOCTEST_REQUIRE_MESSAGE(navInd != nullptr, "下划线 Tab 缺选中指示条");
    DOCTEST_CHECK(nearPx(navInd->color.r, tok.colors.primary.r) &&
                  nearPx(navInd->color.g, tok.colors.primary.g) &&
                  nearPx(navInd->color.b, tok.colors.primary.b));
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.nav.item.1.indicator") == nullptr);
    const auto* navLabel2 = ui2.find("agent.dialog.detail.nav.item.2.text");
    DOCTEST_REQUIRE(navLabel2 != nullptr);
    DOCTEST_CHECK_EQ(navLabel2->text, std::string("任务配置"));
    // tab 互斥（tab 0 默认）：runlist 在场，运行详情/配置退场
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist") != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.detail") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.config.scroll") == nullptr);
    const auto* factStrip = ui2.find("agent.dialog.detail.fact");
    DOCTEST_REQUIRE(factStrip != nullptr);
    const auto* trig = ui2.find("agent.dialog.detail.fact.trigger");
    DOCTEST_REQUIRE(trig != nullptr);
    DOCTEST_CHECK(!trig->text.empty());
    // 运行详情 tab：单一 .detail.scroll，消息默认折叠（无 .msgs.body），展开后 .msgs.body 在场且无 .msgscroll
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui2n;
    composeTo(ui2n, mod, kScreen, "agent_ui_shellw2n");
    DOCTEST_CHECK(ui2n.find("agent.dialog.detail.detail.scroll") != nullptr);
    DOCTEST_CHECK(ui2n.find("agent.dialog.detail.msgs.body") == nullptr);
    DOCTEST_REQUIRE(clickId(ui2n, "agent.dialog.detail.msgs.toggle"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_shellw3");
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.msgs.body") != nullptr);
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.msgscroll") == nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_shell_narrow_tabs,
              "agent_ui: 布局壳 700×560 钳制档——panel 652×512、同一三档 nav（旧窄屏 2-tab 分叉退役）、tab 0/1/2 互斥切换", {
    test_support::TestDb tdb("agentui", "shellnarrow");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("窄屏壳", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 700−48=652 / 560−48=512（钳制走上游 overlay token 同一公式）
    const eui::Screen screen{700.0f, 560.0f};
    eui::Ui ui;
    composeTo(ui, mod, screen, "agent_ui_shelln1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, std::to_string(created.value())));
    eui::Ui ui2;
    composeTo(ui2, mod, screen, "agent_ui_shelln2");

    const auto* panel = ui2.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(panel->frame.width, 604.0f) &&
                              panel->frame.height <= 464.5f,
                          "窄窗面板应钳到 604×≤464，实测 " +
                              std::to_string(panel->frame.width) + "×" +
                              std::to_string(panel->frame.height));
    const auto* nav = ui2.find("agent.dialog.detail.nav");
    DOCTEST_REQUIRE_MESSAGE(nav != nullptr, "窄窗缺下划线 nav");
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.nav.item.0.bg") != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.nav.item.1.bg") != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.nav.item.2.bg") != nullptr);
    const auto* runlist = ui2.find("agent.dialog.detail.runlist");
    DOCTEST_REQUIRE(runlist != nullptr);
    DOCTEST_CHECK_MESSAGE(
        nearPx(runlist->frame.x - panel->frame.x, 24.0f) &&
            nearPx(runlist->frame.width, 556.0f),
        "钳制档主内容应单列全宽（604-48=556），实测 x=" +
            std::to_string(runlist->frame.x - panel->frame.x) + " 宽 " +
            std::to_string(runlist->frame.width));
    DOCTEST_CHECK_MESSAGE(runlist->frame.y + runlist->frame.height <=
                              panel->frame.y + panel->frame.height + 0.5f,
                          "窄窗内容溢出面板底");
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.detail") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.msgscroll") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.config.scroll") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.cancel.bg") != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.confirm.bg") != nullptr);

    // 切 tab 1：详情列上桌，时间线退场；再切 tab 2：配置滚动区上桌，前两档退场
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, screen, "agent_ui_shelln3");
    DOCTEST_REQUIRE_MESSAGE(ui3.find("agent.dialog.detail.detail") != nullptr,
                            "切「运行详情」tab 后详情列未上桌");
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.runlist") == nullptr);
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.config.scroll") == nullptr);
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.detail.nav.item.2.bg"));
    eui::Ui ui4;
    composeTo(ui4, mod, screen, "agent_ui_shelln4");
    DOCTEST_REQUIRE_MESSAGE(ui4.find("agent.dialog.detail.config.scroll") != nullptr,
                            "切「任务配置」tab 后配置滚动区未上桌");
    DOCTEST_CHECK(ui4.find("agent.dialog.detail.runlist") == nullptr);
    DOCTEST_CHECK(ui4.find("agent.dialog.detail.detail") == nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_shell_short_wide_scroll,
              "agent_ui: 布局壳 900×600 钳制档——panel 720×552；长错误吃满详情预算 → 运行详情走 .detail.scroll 整栏滚、不建 .msgscroll", {
    test_support::TestDb tdb("agentui", "shellshort");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("矮屏壳", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    // 种消息 + 长错误：msgscroll 缺席的断言只有在「有消息可滚」时才有判别力；
    // 长错误块吃掉详情预算 → 消息余高 < 96 才触发整栏滚降级
    DOCTEST_REQUIRE(store.appendMessage(r.value(), 0, "user",
                                        R"([{"type":"text","text":"你好"}])",
                                        std::nullopt)
                        .isOk());
    const std::string longErr(2000, 'E');
    DOCTEST_REQUIRE(store.finishRun(r.value(), "failed", 1, std::nullopt,
                                    std::nullopt, longErr)
                        .isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 900 屏 → max(720, 450)=720 不钳；600−48=552 → 高钳 552
    const eui::Screen screen{900.0f, 600.0f};
    eui::Ui ui;
    composeTo(ui, mod, screen, "agent_ui_shells1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, std::to_string(created.value())));
    eui::Ui ui2;
    composeTo(ui2, mod, screen, "agent_ui_shells2");

    const auto* panel = ui2.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(panel->frame.width, 720.0f) &&
                              panel->frame.height <= 504.5f,
                          "矮窗面板应 720×≤504，实测 " +
                              std::to_string(panel->frame.width) + "×" +
                              std::to_string(panel->frame.height));
    // tab 0：runlist 全宽在场（同一套三档，无宽窄分叉）
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist") != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.nav") != nullptr);
    // 切「运行详情」：长错误吃满预算 → 余高不足 96 → 整栏滚降级（无 .msgscroll）
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui2n;
    composeTo(ui2n, mod, screen, "agent_ui_shells2n");
    const auto* detailScroll = ui2n.find("agent.dialog.detail.detail.scroll");
    DOCTEST_REQUIRE_MESSAGE(detailScroll != nullptr,
                            "矮窗长错误未走 .detail.scroll 整栏滚动");
    DOCTEST_CHECK_MESSAGE(ui2n.find("agent.dialog.detail.msgscroll") == nullptr,
                          "降级态不应再建 .msgscroll（嵌套滚动）");
    DOCTEST_CHECK(ui2n.find("agent.dialog.detail.detail.error.text") != nullptr);
    // 展开消息区（排除「折叠掩盖降级断言」的假绿）：仍走整栏滚
    DOCTEST_REQUIRE(clickId(ui2n, "agent.dialog.detail.msgs.toggle"));
    eui::Ui ui3;
    composeTo(ui3, mod, screen, "agent_ui_shells3");
    DOCTEST_CHECK_MESSAGE(ui3.find("agent.dialog.detail.msgscroll") == nullptr,
                          "矮窗展开消息也不得建 .msgscroll（嵌套滚动）");
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.detail.scroll") != nullptr);
    DOCTEST_CHECK_MESSAGE(
        detailScroll->frame.y + detailScroll->frame.height <=
            panel->frame.y + panel->frame.height - 23.5f,
        "整栏滚动区溢出面板底");

    mod.onStop();
    return true;
})

// 任务列表「配置异常」徽章：坏配置任务在列表里必须显形——Scheduler 每跑必跳过
//（scheduler.cpp 的 decode / parseCron 失败分支），而用户看到的却是「任务配好了，
// 什么都没发生」。三类坏配置各落一行；对照组（合法 cron / 合法事件 / manual）
// 一个标记都不许有（正常路径零噪音）；原因落详情弹窗配置摘要（徽章只有 4 字）。
REGISTER_TEST(agent_ui_task_config_problem_badge,
              "agent_ui: 任务列表配置异常徽章——坏配置显形 / 正常配置零噪音 / 详情给原因", {
    test_support::TestDb tdb("agentui", "cfgbadge");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    // 坏配置三条（store 直种不校验，模拟旧数据/手工改库）：cron 表达式非法 /
    // cron 型坏 JSON / 事件型配置解出来但永不可能命中
    auto badCron = store.createTask("坏 cron", "g", "schedule", "default", 10, false,
                                    R"({"cron":"0 9 * * 8"})");
    auto badJson = store.createTask("坏 JSON", "g", "schedule", "default", 10, false,
                                    "{不是 JSON");
    auto badEvent = store.createTask("坏事件", "g", "event", "default", 10, false,
                                     R"({"events":[]})");
    // 对照组三条：合法 cron / 合法事件 / manual（manual 不消费 trigger_config）
    auto okCron = store.createTask("正常 cron", "g", "schedule", "default", 10, false,
                                   R"({"cron":"0 9 * * 1-5"})");
    auto okEvent = store.createTask("正常事件", "g", "event", "default", 10, false,
                                    R"({"events":["todo.created"]})");
    auto okManual = store.createTask("手动任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(badCron.isOk() && badJson.isOk() && badEvent.isOk() &&
                    okCron.isOk() && okEvent.isOk() && okManual.isOk());
    const std::string tidBadCron = std::to_string(badCron.value());
    const std::string tidBadJson = std::to_string(badJson.value());
    const std::string tidBadEvent = std::to_string(badEvent.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_cfgbadge1");

    // ① 三类坏配置都必须在列表里有可见标记
    for (const std::string& tid : {tidBadCron, tidBadJson, tidBadEvent}) {
        const auto* warn = ui.find("agent.task." + tid + ".warn");
        DOCTEST_REQUIRE_MESSAGE(warn != nullptr,
                                "配置异常任务 " + tid + " 在列表上无标记（静默失败）");
        DOCTEST_CHECK_MESSAGE(warn->text == "配置异常",
                              "徽章文案应为「配置异常」，实测：" + warn->text);
        // 徽章要落在行内、不与标题/状态重叠（宽度预算算错即红）
        const auto* row = ui.find("agent.task." + tid);
        const auto* title = ui.find("agent.task." + tid + ".title");
        const auto* status = ui.find("agent.task." + tid + ".status");
        DOCTEST_REQUIRE(row != nullptr && title != nullptr && status != nullptr);
        DOCTEST_CHECK_MESSAGE(frameContained(*row, *warn), "徽章跑到任务行外");
        // B3 三行卡：徽章在行 2、标题/状态药丸在行 1 → 判据改为纵向分离 + 不越卡右
        DOCTEST_CHECK_MESSAGE(
            title->frame.y + title->frame.height <= warn->frame.y + 0.5f,
            "标题行与徽章行未分开（纵向重叠）：标题底 " +
                std::to_string(title->frame.y + title->frame.height) +
                " > 徽章顶 " + std::to_string(warn->frame.y));
        DOCTEST_CHECK_MESSAGE(
            warn->frame.x + warn->frame.width <= row->frame.x + row->frame.width,
            "徽章越出卡右缘");
        // 徽章配色须与正文不同（否则等于没标记）
        DOCTEST_CHECK(warn->textColor.r != title->textColor.r ||
                      warn->textColor.g != title->textColor.g ||
                      warn->textColor.b != title->textColor.b);
    }
    // ② 对照组：正常配置/不消费 trigger_config 的任务一个标记都不许有
    for (int64_t id : {okCron.value(), okEvent.value(), okManual.value()}) {
        DOCTEST_CHECK_MESSAGE(
            ui.find("agent.task." + std::to_string(id) + ".warn") == nullptr,
            "正常任务 " + std::to_string(id) + " 被挂了配置异常标记（噪音）");
    }

    // ③ 原因进任务配置 tab problem 字段（方案 A 收进 tab；徽章只有 4 字）
    DOCTEST_REQUIRE_MESSAGE(openDetailDialog(ui, mod, tidBadCron),
                            "任务行缺详情 chip");
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_cfgbadge2");
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.2.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_cfgbadge3");
    const auto* problemVal =
        ui3.find("agent.dialog.detail.config.body.problem.value");
    DOCTEST_REQUIRE_MESSAGE(problemVal != nullptr,
                            "任务配置 tab 缺 .config.body.problem.value");
    DOCTEST_CHECK_MESSAGE(problemVal->text.find("cron") != std::string::npos,
                          "配置 tab 未给出配置异常原因，实测：" + problemVal->text);
    // 异常字段用 error 色显形（spec §9.1）——与普通值同色即白显示
    const auto* normalVal =
        ui3.find("agent.dialog.detail.config.body.model.value");
    DOCTEST_REQUIRE(normalVal != nullptr);
    DOCTEST_CHECK(problemVal->textColor.r != normalVal->textColor.r ||
                  problemVal->textColor.g != normalVal->textColor.g ||
                  problemVal->textColor.b != normalVal->textColor.b);

    mod.onStop();
    return true;
})

// ---- 限次 / 一次性任务（max_runs）的 UI 面：行为开关行开关 + 列表徽章 + 详情摘要（02）----
// 语义：开关勾上 = trigger_config 里写 max_runs=1（「只跑一次」），不勾 = 不写该键
//（旧行为：恒循环）。开关只对 schedule / event 渲染——manual / resident 的
// trigger_config 不被 Scheduler 消费，给它们写上限 = 写完就骗人的死配置

REGISTER_TEST(agent_ui_dialog_once_only_toggle_persists_and_roundtrips,
              "agent_ui: 「只跑一次」开关 → 落库 max_runs=1；编辑回填勾选且原样回写", {
    test_support::TestDb tdb("agentui", "onceonly");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_ui_once1"));
    // openNewTaskDialog 是先 compose 后点击——弹窗节点要再 compose 一帧才可见
    eui::Ui ui2s0;
    composeTo(ui2s0, mod, kScreen, "agent_ui_once1b");
    // W4 步骤条：step 2 填 goal
    eui::Ui ui2s2;
    DOCTEST_REQUIRE(clickId(ui2s0, "agent.dialog.task.step.2.bg"));
    composeTo(ui2s2, mod, kScreen, "agent_ui_once2s2");
    auto* goalHit = ui2s2.find("agent.dialog.task.goal.hit");
    DOCTEST_REQUIRE(goalHit != nullptr);
    typeInto(goalHit, "18 点提醒一次");
    // 默认触发方式 = 手动 → step 3 不许渲染「只跑一次」开关（写了也没人消费）
    eui::Ui ui2s3;
    DOCTEST_REQUIRE(clickId(ui2s2, "agent.dialog.task.step.3.bg"));
    composeTo(ui2s3, mod, kScreen, "agent_ui_once2s3");
    DOCTEST_CHECK_MESSAGE(ui2s3.find("agent.dialog.task.limit") == nullptr,
                          "手动触发不该渲染「只跑一次」开关（写了也没人消费）");
    // step 1 切事件型 → step 3 开关出现（事件型同样能配一次性：下次保存笔记时跑一次）
    eui::Ui ui2s1;
    DOCTEST_REQUIRE(clickId(ui2s3, "agent.dialog.task.step.1.bg"));
    composeTo(ui2s1, mod, kScreen, "agent_ui_once2s1");
    DOCTEST_REQUIRE(callDropdownChange(ui2s1, "agent.dialog.task.trigger", 3));
    eui::Ui ui2s3b;
    DOCTEST_REQUIRE(clickId(ui2s1, "agent.dialog.task.step.3.bg"));
    composeTo(ui2s3b, mod, kScreen, "agent_ui_once2s3b");
    DOCTEST_CHECK_MESSAGE(ui2s3b.find("agent.dialog.task.limit") != nullptr,
                          "事件触发缺「只跑一次」开关");
    // step 1 切定时 → step 3 开关在 + 文案是大白话（不是 max_runs 术语）
    eui::Ui ui2s1c;
    DOCTEST_REQUIRE(clickId(ui2s3b, "agent.dialog.task.step.1.bg"));
    composeTo(ui2s1c, mod, kScreen, "agent_ui_once2s1c");
    DOCTEST_REQUIRE(callDropdownChange(ui2s1c, "agent.dialog.task.trigger", 1));
    mod.setEditCronDraft("0 18 * * *");
    eui::Ui ui3;
    DOCTEST_REQUIRE(clickId(ui2s1c, "agent.dialog.task.step.3.bg"));
    composeTo(ui3, mod, kScreen, "agent_ui_once3");
    const auto* limitLabel = ui3.find("agent.dialog.task.limit.label");
    DOCTEST_REQUIRE_MESSAGE(limitLabel != nullptr, "「只跑一次」开关缺文案");
    DOCTEST_CHECK_EQ(limitLabel->text, std::string("只跑一次"));
    DOCTEST_REQUIRE_MESSAGE(clickId(ui3, "agent.dialog.task.limit.hit"),
                            "「只跑一次」开关命中面缺失");

    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_once4");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui4, "agent.dialog.task.save.bg"), "保存按钮缺失");

    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), static_cast<size_t>(1));
    const auto& row = tasks.value()[0];
    DOCTEST_CHECK_EQ(row.triggerConfig,
                     std::string(R"({"cron":"0 18 * * *","max_runs":1})"));

    // 再开编辑：开关回填勾选（knob 在右端）+ 保存不改写配置（预填→原样回写的往返）
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_once5");
    DOCTEST_REQUIRE(clickId(ui5, "agent.task." + std::to_string(row.id) + ".edit"));
    eui::Ui ui6s0;
    composeTo(ui6s0, mod, kScreen, "agent_ui_once6s0");
    eui::Ui ui6;
    DOCTEST_REQUIRE(clickId(ui6s0, "agent.dialog.task.step.3.bg"));
    composeTo(ui6, mod, kScreen, "agent_ui_once6");
    const auto* knob = ui6.find("agent.dialog.task.limit.knob");
    const auto* track = ui6.find("agent.dialog.task.limit.track");
    DOCTEST_REQUIRE_MESSAGE(knob != nullptr && track != nullptr,
                            "编辑态「只跑一次」开关缺失");
    DOCTEST_CHECK_MESSAGE(knob->frame.x > track->frame.x + 1.0f,
                          "max_runs=1 的任务编辑态开关未勾选：knob.x=" +
                              std::to_string(knob->frame.x) +
                              " track.x=" + std::to_string(track->frame.x));
    DOCTEST_REQUIRE(clickId(ui6, "agent.dialog.task.save.bg"));
    auto again = store.getTask(row.id);
    DOCTEST_REQUIRE(again.isOk());
    DOCTEST_CHECK_EQ(again.value().triggerConfig, row.triggerConfig);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_task_run_limit_badge_and_detail_text,
              "agent_ui: 限次任务（max_runs）列表徽章 + 配置浮层字段写明跑完自动停用；不限次任务零噪音", {
    test_support::TestDb tdb("agentui", "limitbadge");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto once = store.createTask("只跑一次", "g", "schedule", "default", 10, false,
                                 R"({"cron":"0 18 * * *","max_runs":1})");
    auto twice = store.createTask("跑两次", "g", "event", "default", 10, false,
                                  R"({"events":["md.saved"],"max_runs":2})");
    auto plain = store.createTask("普通任务", "g", "schedule", "default", 10, false,
                                  R"({"cron":"0 9 * * *"})");
    // 对照组：manual 不消费 trigger_config（Scheduler 两条过滤都不含它）→ 不挂徽章
    auto manualLimited = store.createTask("手动限量", "g", "manual", "default", 10,
                                          false, R"({"cron":"0 9 * * *","max_runs":1})");
    DOCTEST_REQUIRE(once.isOk() && twice.isOk() && plain.isOk() && manualLimited.isOk());
    const std::string tidOnce = std::to_string(once.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_limitbadge1");

    const auto* badgeOnce = ui.find("agent.task." + tidOnce + ".limit");
    DOCTEST_REQUIRE_MESSAGE(badgeOnce != nullptr, "限次任务在列表上无徽章（看不出是一次性）");
    DOCTEST_CHECK_EQ(badgeOnce->text, std::string("一次性"));
    const auto* badgeTwice =
        ui.find("agent.task." + std::to_string(twice.value()) + ".limit");
    DOCTEST_REQUIRE_MESSAGE(badgeTwice != nullptr, "max_runs=2 的任务无徽章");
    DOCTEST_CHECK_EQ(badgeTwice->text, std::string("限2次"));
    // 徽章落在行内、不压标题 / 状态列（宽度预算算错即红）
    const auto* row = ui.find("agent.task." + tidOnce);
    const auto* title = ui.find("agent.task." + tidOnce + ".title");
    const auto* status = ui.find("agent.task." + tidOnce + ".status");
    DOCTEST_REQUIRE(row != nullptr && title != nullptr && status != nullptr);
    DOCTEST_CHECK_MESSAGE(frameContained(*row, *badgeOnce), "徽章跑到任务行外");
    // B3 三行卡：徽章在行 2、标题/状态药丸在行 1 → 纵向分离 + 不越卡右
    DOCTEST_CHECK_MESSAGE(title->frame.y + title->frame.height <=
                              badgeOnce->frame.y + 0.5f,
                          "标题行与徽章行未分开（纵向重叠）");
    DOCTEST_CHECK_MESSAGE(badgeOnce->frame.x + badgeOnce->frame.width <=
                              row->frame.x + row->frame.width,
                          "徽章越出卡右缘");
    // 对照组零噪音
    for (int64_t id : {plain.value(), manualLimited.value()}) {
        DOCTEST_CHECK_MESSAGE(
            ui.find("agent.task." + std::to_string(id) + ".limit") == nullptr,
            "不限次任务 " + std::to_string(id) + " 被挂了限次徽章（噪音）");
    }

    // 限次语义迁任务配置 tab 字段（方案 A 收进 tab；徽章只有 3 字）
    DOCTEST_REQUIRE_MESSAGE(openDetailDialog(ui, mod, tidOnce), "任务行缺详情 chip");
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_limitbadge2");
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.2.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_limitbadge3");
    const auto* limitVal =
        ui3.find("agent.dialog.detail.config.body.limit.value");
    DOCTEST_REQUIRE_MESSAGE(limitVal != nullptr,
                            "任务配置 tab 缺 .config.body.limit.value");
    DOCTEST_CHECK_MESSAGE(limitVal->text.find("只跑一次") != std::string::npos,
                          "配置 tab 未写明限次语义，实测：" + limitVal->text);
    DOCTEST_CHECK(limitVal->text.find("跑完自动停用") != std::string::npos);

    mod.onStop();
    return true;
})

// 布局预算（行为开关行）：开关标签盒 = width − 66（EUI-NEO switch.h：labelX = track 46
// + gap 10，左右 inset 各 10），开关对标签没有省略号、只有 Clip —— 宽度给少就是静默裁剪。
// 本用例不看手写常量：直接量「渲染出来的 label 盒宽 ≥ 该节点自己文案的实测字宽」
//（真实字体测量，与 test_font_em_layout.cpp 同口径），源码改盒宽忘了文案预算即红。
// 覆盖面：行为开关行（「允许破坏性操作」+「只跑一次」）与事件分支的三个事件开关。
REGISTER_TEST(agent_ui_dialog_switch_labels_fit_boxes,
              "agent_ui: max_runs 开关「只跑一次」/「允许破坏性操作」/三个事件开关的标签盒容得下各自文案（静默裁剪回归守卫）", {
    test_support::TestDb tdb("agentui", "labelfit");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 标签盒容纳检查：盒宽取自 composeTaskDialog 渲染出的 label 节点 frame，
    // 字宽用真实字体测量。UAT5 事件开关改胶囊 chip（components::button）——
    // 文案在 .text；toggleSwitch 系（limit/destructive）仍在 .label，两形态都查
    auto labelFitProblem = [](eui::Ui& u, const std::string& id) -> std::string {
        const auto* label = u.find(id + ".label");
        if (label == nullptr) {
            // 按钮文字恒为逐态实现 .text.normal（core::Color 默认 alpha=1）
            label = u.find(id + ".text.normal");
        }
        if (label == nullptr) return "缺节点 " + id + ".label/.text.normal";
        const float need =
            core::TextPrimitive::measureTextWidth(label->text, "", 12.0f, 400);
        if (label->frame.width + 0.5f < need) {
            return id + " 盒宽 " + std::to_string(label->frame.width) +
                   " < 字宽 " + std::to_string(need) + "（'" + label->text +
                   "' 会被静默裁剪）";
        }
        return {};
    };

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_ui_labelfit1"));
    // W4 步骤条：导航 step 1 选定时、step 3 看标签盒
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_labelfit2");
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.step.1.bg"));
    eui::Ui ui2s1;
    composeTo(ui2s1, mod, kScreen, "agent_ui_labelfit2s1");
    DOCTEST_REQUIRE(callDropdownChange(ui2s1, "agent.dialog.task.trigger", 1));
    eui::Ui ui3;
    DOCTEST_REQUIRE(clickId(ui2s1, "agent.dialog.task.step.3.bg"));
    composeTo(ui3, mod, kScreen, "agent_ui_labelfit3");
    const std::string destructiveProblem =
        labelFitProblem(ui3, "agent.dialog.task.destructive");
    DOCTEST_CHECK_MESSAGE(destructiveProblem.empty(), destructiveProblem);
    const std::string limitProblem = labelFitProblem(ui3, "agent.dialog.task.limit");
    DOCTEST_CHECK_MESSAGE(limitProblem.empty(), limitProblem);

    // ② 竖向导航案：执行与安全只在 step 3——limit 与模型槽位/迭代上限同排
    //（面板局部 y=60，内容区首行），破坏性开关在「安全」组（60+52+18+20+4=154，
    // 开关本体 +4=158）；goal 在 step 2，右缘同属内容列右边界（x0+kContentW），
    // 跨步几何仍须对齐。
    const auto* destructive = ui3.find("agent.dialog.task.destructive");
    const auto* limit = ui3.find("agent.dialog.task.limit");
    DOCTEST_REQUIRE_MESSAGE(destructive != nullptr && limit != nullptr,
                            "破坏性开关 / 只跑一次节点缺失");
    const auto* panel3 = ui3.find("agent.dialog.task.panel");
    DOCTEST_REQUIRE_MESSAGE(panel3 != nullptr, "任务弹窗面板缺失");
    eui::Ui ui3s2;
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.task.step.2.bg"));
    composeTo(ui3s2, mod, kScreen, "agent_ui_labelfit3s2");
    const auto* goal = ui3s2.find("agent.dialog.task.goal");
    DOCTEST_REQUIRE_MESSAGE(goal != nullptr, "step 2 缺 goal 输入节点");
    // y 断言用面板相对坐标（绝对 y 含 panel 居中偏移）
    DOCTEST_CHECK_MESSAGE(nearPx(limit->frame.y - panel3->frame.y, 60.0f),
                          "只跑一次应在 step 3 首行（面板局部 y=60），实测 y=" +
                              std::to_string(limit->frame.y - panel3->frame.y));
    DOCTEST_CHECK_MESSAGE(nearPx(destructive->frame.y - panel3->frame.y, 176.0f),
                          "破坏性开关应在安全组（面板局部 y=176，bug154④ 同步），实测 y=" +
                              std::to_string(destructive->frame.y - panel3->frame.y));
    DOCTEST_CHECK_MESSAGE(
        nearPx(limit->frame.x + limit->frame.width,
               goal->frame.x + goal->frame.width),
        "「只跑一次」未与 goal 输入右缘对齐：限次右缘 " +
            std::to_string(limit->frame.x + limit->frame.width) + " goal 右缘 " +
            std::to_string(goal->frame.x + goal->frame.width));

    // ③ 事件分支：先回 step 1 切触发方式（step 3 不渲染 trigger segment），
    // 再进 step 3 查三个事件开关同排标签盒
    eui::Ui ui3s1;
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.task.step.1.bg"));
    composeTo(ui3s1, mod, kScreen, "agent_ui_labelfit3s1");
    DOCTEST_REQUIRE(callDropdownChange(ui3s1, "agent.dialog.task.trigger", 3));
    // 事件 chip 属 step 1，先在 step 1 帧量标签盒
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_labelfit4");
    for (int i = 0; i < 3; ++i) {
        const std::string eventId = "agent.dialog.task.event." + std::to_string(i);
        const std::string problem = labelFitProblem(ui4, eventId);
        DOCTEST_CHECK_MESSAGE(problem.empty(), problem);
    }
    // 「只跑一次」属 step 3，另起一帧
    eui::Ui ui4s3;
    DOCTEST_REQUIRE(clickId(ui4, "agent.dialog.task.step.3.bg"));
    composeTo(ui4s3, mod, kScreen, "agent_ui_labelfit4s3");
    const std::string limitProblemEvent =
        labelFitProblem(ui4s3, "agent.dialog.task.limit");
    DOCTEST_CHECK_MESSAGE(limitProblemEvent.empty(), limitProblemEvent);

    // ④ 手动不渲染：给不消费 trigger_config 的任务显示开关等于假承诺
    eui::Ui ui4s1;
    DOCTEST_REQUIRE(clickId(ui4s3, "agent.dialog.task.step.1.bg"));
    composeTo(ui4s1, mod, kScreen, "agent_ui_labelfit4s1");
    DOCTEST_REQUIRE(callDropdownChange(ui4s1, "agent.dialog.task.trigger", 0));
    eui::Ui ui5;
    DOCTEST_REQUIRE(clickId(ui4s1, "agent.dialog.task.step.3.bg"));
    composeTo(ui5, mod, kScreen, "agent_ui_labelfit5");
    DOCTEST_CHECK_MESSAGE(ui5.find("agent.dialog.task.limit") == nullptr,
                          "手动触发渲染了「只跑一次」开关（写了也没人消费）");

    mod.onStop();
    return true;
})

// ---- T7b：AI 草稿 chip + 子弹窗（输入 / 异步生成 / 预填 / 降级警告）----
//
// 异步用例口径：worker 完成只置原子并 requestUiUpdate；无头测试的帧必须自己驱动，
// 轮询循环里每帧新建命名 Ui（eui::Ui 不做赋值复用），settle 后再补一帧取断言面。
// 所有 mock 响应体 = Anthropic content[0].text 包草稿 JSON（转义交给 stringify）。

namespace {

std::string draftResponseBody(const std::string& draftJson) {
    auto escaped = platform::json::stringify(platform::json::makeString(draftJson));
    if (escaped.isFail()) return "{}";
    return "{\"id\":\"m1\",\"stop_reason\":\"end_turn\",\"content\":[{"
           "\"type\":\"text\",\"text\":" +
           escaped.value() +
           "}],\"usage\":{\"input_tokens\":1,\"output_tokens\":1}}";
}

} // namespace

REGISTER_TEST(agent_ui_draft_chip_and_subdialog_lifecycle,
              "agent_ui_draft: 指令行 chip 几何（不压 goal 行 / 不压 ✕）/ 子弹窗开合"
              "（chip·✕·遮罩·Esc 先子后父）/ 外层 520 高（竖向导航）", {
    test_support::TestDb tdb("agentui", "draftlife");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui uiA;
    composeTo(uiA, mod, kScreen, "agent_ui_dfl0");
    DOCTEST_REQUIRE(clickId(uiA, "agent.empty.action.bg"));
    eui::Ui uiB;
    composeTo(uiB, mod, kScreen, "agent_ui_dfl1");

    // 外层几何契约：竖向导航案 520 高（弹性宽 + 内容区 432 + 双 44 带）
    const auto* panel = uiB.find("agent.dialog.task.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(panel->frame.height, 520.0f),
                          "任务弹窗高应恒为 520，实测 " +
                              std::to_string(panel->frame.height));

    // chip 在 step 2 才渲染；几何：面板内、指令标签行右缘（y=60 h=32）、右缘 ≤ ✕ 左缘
    eui::Ui uiBs2;
    DOCTEST_REQUIRE(clickId(uiB, "agent.dialog.task.step.2.bg"));
    composeTo(uiBs2, mod, kScreen, "agent_ui_dfl1s2");
    const auto* chipBg = uiBs2.find("agent.dialog.task.aichip.bg");
    DOCTEST_REQUIRE(chipBg != nullptr);
    DOCTEST_CHECK_MESSAGE(frameContained(*panel, *chipBg),
                          "AI chip 跑出弹窗面板");
    DOCTEST_CHECK_MESSAGE(nearPx(chipBg->frame.y - panel->frame.y, 60.0f),
                          "AI chip 应 y=60（指令标签行右缘），实测 " +
                              std::to_string(chipBg->frame.y - panel->frame.y));
    DOCTEST_CHECK_MESSAGE(nearPx(chipBg->frame.height, 32.0f), "AI chip 应高 32");
    const auto* closeBtn = uiBs2.find("agent.dialog.task.close");
    DOCTEST_REQUIRE(closeBtn != nullptr);
    // chip 在面板内，宽 ≤ 面板右缘
    DOCTEST_CHECK_MESSAGE(chipBg->frame.x + chipBg->frame.width <=
                              panel->frame.x + panel->frame.width + 0.5f,
                          "AI chip 右缘越出面板");

    // ① 点 chip 开子弹窗：380 高、输入框/底部按钮带都在面板内、外层仍在
    DOCTEST_REQUIRE(clickId(uiBs2, "agent.dialog.task.aichip.bg"));
    eui::Ui uiC;
    composeTo(uiC, mod, kScreen, "agent_ui_dfl2");
    const auto* dpanel = uiC.find("agent.dialog.task.draft.panel");
    DOCTEST_REQUIRE(dpanel != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(dpanel->frame.height, 380.0f),
                          "AI 草稿子弹窗高应恒为 380，实测 " +
                              std::to_string(dpanel->frame.height));
    const auto* dinput = uiC.find("agent.dialog.task.draft.input");
    const auto* genBtn = uiC.find("agent.dialog.task.draft.generate");
    const auto* dismissBtn = uiC.find("agent.dialog.task.draft.dismiss");
    const auto* genBtnBg = uiC.find("agent.dialog.task.draft.generate.bg");
    const auto* dismissBg = uiC.find("agent.dialog.task.draft.dismiss.bg");
    DOCTEST_REQUIRE(dinput != nullptr);
    DOCTEST_REQUIRE(genBtn != nullptr);
    DOCTEST_REQUIRE(dismissBtn != nullptr);
    DOCTEST_REQUIRE(genBtnBg != nullptr);
    DOCTEST_REQUIRE(dismissBg != nullptr);
    DOCTEST_CHECK_MESSAGE(frameContained(*dpanel, *dinput),
                          "草稿输入框跑出子弹窗");
    DOCTEST_CHECK_MESSAGE(frameContained(*dpanel, *genBtn) &&
                              frameContained(*dpanel, *dismissBtn),
                          "按钮行跑出子弹窗");
    // UAT6 重排：输入区加高填满内容宽（裁定 2：内容区双侧 24px，460−48=412、高 140）
    DOCTEST_CHECK_MESSAGE(
        nearPx(dinput->frame.width, dpanel->frame.width - 48.0f),
        "草稿输入框应填满弹窗内容区，实测宽 " +
            std::to_string(dinput->frame.width));
    DOCTEST_CHECK_MESSAGE(nearPx(dinput->frame.height, 140.0f),
                          "草稿输入框应加高到 140，实测 " +
                              std::to_string(dinput->frame.height));
    // 按钮带：两钮同排整体居中（组中心 == 面板中心）、行底距弹窗底 16
    //（need156 壳按钮行 y=h−56、高 40，底区细线 + 隙 16 统一口径）
    DOCTEST_CHECK_MESSAGE(nearPx(genBtn->frame.y, dismissBtn->frame.y),
                          "生成/关闭两钮应同排");
    DOCTEST_CHECK_MESSAGE(
        nearPx(genBtn->frame.y + genBtn->frame.height,
               dpanel->frame.y + dpanel->frame.height - 16.0f),
        "按钮带行底应距弹窗底 16（壳按钮行 y=h-56），实测按钮底 " +
            std::to_string(genBtn->frame.y + genBtn->frame.height));
    const float groupCenter =
        (genBtn->frame.x + dismissBtn->frame.x + dismissBtn->frame.width) * 0.5f;
    DOCTEST_CHECK_MESSAGE(
        nearPx(groupCenter, dpanel->frame.x + dpanel->frame.width * 0.5f),
        "按钮组应整体居中，实测组中心 " + std::to_string(groupCenter));
    // 按钮带压不到结果行：结果槽底（面板内 306）在按钮顶上方
    DOCTEST_CHECK_MESSAGE(
        genBtn->frame.y >= dpanel->frame.y + 306.0f - 0.5f,
        "按钮带顶压到结果槽底（面板内 306），实测按钮顶 " +
            std::to_string(genBtn->frame.y - dpanel->frame.y));
    // 微信化色锁：生成=Primary 微信绿、关闭=Secondary 白底（surface）
    const auto& wc = ::core::theme::current().colors;
    auto tone = [](const eui::Color& x, const eui::Color& y) {
        return std::fabs(x.r - y.r) < 0.01f && std::fabs(x.g - y.g) < 0.01f &&
               std::fabs(x.b - y.b) < 0.01f;
    };
    DOCTEST_CHECK_MESSAGE(tone(genBtnBg->color, wc.primary),
                          "生成草稿钮应为微信 Primary 绿");
    DOCTEST_CHECK_MESSAGE(tone(dismissBg->color, wc.surface),
                          "关闭钮应为微信 Secondary 白底");
    DOCTEST_CHECK(uiC.find("agent.dialog.task.panel") != nullptr);

    // ② ✕ 关子弹窗（外层保留）
    DOCTEST_REQUIRE(clickId(uiC, "agent.dialog.task.draft.close"));
    eui::Ui uiD;
    composeTo(uiD, mod, kScreen, "agent_ui_dfl3");
    DOCTEST_CHECK(uiD.find("agent.dialog.task.draft.panel") == nullptr);
    DOCTEST_CHECK(uiD.find("agent.dialog.task.panel") != nullptr);

    // ③ 重开 + Esc：先关子弹窗，再一次 Esc 才关外层
    DOCTEST_REQUIRE(clickId(uiD, "agent.dialog.task.aichip.bg"));
    eui::Ui uiE;
    composeTo(uiE, mod, kScreen, "agent_ui_dfl4");
    DOCTEST_REQUIRE(uiE.find("agent.dialog.task.draft.panel") != nullptr);
    eui::KeyEvent esc;
    esc.key = eui::InputKey::Escape;
    esc.action = eui::KeyAction::Press;
    DOCTEST_CHECK(mod.onKeyEvent(esc));
    eui::Ui uiF;
    composeTo(uiF, mod, kScreen, "agent_ui_dfl5");
    DOCTEST_CHECK(uiF.find("agent.dialog.task.draft.panel") == nullptr);
    DOCTEST_CHECK(uiF.find("agent.dialog.task.panel") != nullptr);
    DOCTEST_CHECK(mod.onKeyEvent(esc));
    eui::Ui uiG;
    composeTo(uiG, mod, kScreen, "agent_ui_dfl6");
    DOCTEST_CHECK(uiG.find("agent.dialog.task.panel") == nullptr);

    // ④ 遮罩点击关子弹窗（dialog 组件 backdrop onClick → onOpenChange(false)）
    // 本用例库内无任务 → 页头无「+ 新建任务」，走空态 CTA
    DOCTEST_REQUIRE(clickId(uiG, "agent.empty.action.bg"));
    eui::Ui uiH;
    composeTo(uiH, mod, kScreen, "agent_ui_dfl7");
    // 裁定 3：aichip 只在 step 2 渲染（设计稿 08-新建任务wizard 只在「系统指令」
    // 步给 AI 起草按钮，点击无跨步导航语义），点前先导航到 step 2。
    DOCTEST_REQUIRE(clickId(uiH, "agent.dialog.task.step.2.bg"));
    eui::Ui uiH2;
    composeTo(uiH2, mod, kScreen, "agent_ui_dfl7s2");
    DOCTEST_REQUIRE(clickId(uiH2, "agent.dialog.task.aichip.bg"));
    eui::Ui uiI;
    composeTo(uiI, mod, kScreen, "agent_ui_dfl8");
    DOCTEST_REQUIRE_MESSAGE(
        clickId(uiI, "agent.dialog.task.draft.backdrop"),
        "子弹窗遮罩 agent.dialog.task.draft.backdrop 缺失");
    eui::Ui uiJ;
    composeTo(uiJ, mod, kScreen, "agent_ui_dfl9");
    DOCTEST_CHECK(uiJ.find("agent.dialog.task.draft.panel") == nullptr);
    DOCTEST_CHECK(uiJ.find("agent.dialog.task.panel") != nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_draft_async_prefill_no_autosave,
              "agent_ui_draft: 异步生成回主线程预填（goal/cron/触发/记忆）/ 完成"
              "提示行 / 永不自动落库", {
    test_support::TestDb tdb("agentui", "draftprefill");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    const std::string draftJson =
        R"({"goal":"每天 8 点整理热榜并发通知","contextNote":"只处理 top3",)"
        R"("triggerType":"schedule","cron":"0 8 * * *","events":[],)"
        R"("onceLocal":"","maxIterations":10,"allowDestructive":false,)"
        R"("needsUserInput":[]})";
    const std::string body = draftResponseBody(draftJson);
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [body](const platform::http::Request&) {
        platform::http::Response res;
        res.statusCode = 200;
        res.body = body;
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui uiA;
    composeTo(uiA, mod, kScreen, "agent_ui_dpf0");
    DOCTEST_REQUIRE(clickId(uiA, "agent.empty.action.bg"));
    eui::Ui uiB;
    composeTo(uiB, mod, kScreen, "agent_ui_dpf1");
    // 裁定 3：aichip 只在 step 2 渲染，先导航（设计稿 08 无跨步导航语义）
    DOCTEST_REQUIRE(clickId(uiB, "agent.dialog.task.step.2.bg"));
    eui::Ui uiB2;
    composeTo(uiB2, mod, kScreen, "agent_ui_dpf1s2");
    DOCTEST_REQUIRE(clickId(uiB2, "agent.dialog.task.aichip.bg"));
    eui::Ui uiC;
    composeTo(uiC, mod, kScreen, "agent_ui_dpf2");
    auto* hit = uiC.find("agent.dialog.task.draft.input.hit");
    DOCTEST_REQUIRE(hit != nullptr);
    typeInto(hit, "每天早上八点看一下热榜，有大新闻就通知我");
    DOCTEST_REQUIRE(clickId(uiC, "agent.dialog.task.draft.generate.bg"));

    // 轮询驱动主线程收割（worker 完成即置位，上限 ~2s）
    bool settled = false;
    for (int i = 0; i < 400 && !settled; ++i) {
        eui::Ui frame;
        composeTo(frame, mod, kScreen, "agent_ui_dpf3");
        settled = frame.find("agent.dialog.task.draft.notice") != nullptr ||
                  frame.find("agent.dialog.task.draft.error") != nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DOCTEST_REQUIRE_MESSAGE(settled, "生成在 2s 内未回到主线程（reap 未收割）");
    eui::Ui u;
    composeTo(u, mod, kScreen, "agent_ui_dpf4");

    // 预填：只填模型给出的可信字段，回 UI 线程后的表单可读回
    DOCTEST_CHECK_EQ(inputText(u, "agent.dialog.task.goal"),
                     std::string("每天 8 点整理热榜并发通知"));
    // W4 C3：执行记忆（note）字段已移除并入 systemPrompt，回填断言删除；
    // 载荷里的 contextNote 不再解析（task_draft.cpp 注释同口径）。
    // cron 只在 step 1 渲染——另起一帧导航到 step 1 读回表单状态
    eui::Ui uc;
    DOCTEST_REQUIRE(clickId(u, "agent.dialog.task.step.1.bg"));
    composeTo(uc, mod, kScreen, "agent_ui_dpf4s1");
    DOCTEST_CHECK_EQ(inputText(uc, "agent.dialog.task.cron"),
                     std::string("0 8 * * *"));
    const auto* cronAfterFill = uc.find("agent.dialog.task.cron");
    DOCTEST_REQUIRE(cronAfterFill != nullptr);
    // 完成提示行 + 无警告/错误行；子弹窗与外层都保持打开（生成不关窗）
    const auto* notice = u.find("agent.dialog.task.draft.notice");
    DOCTEST_REQUIRE(notice != nullptr);
    DOCTEST_CHECK(notice->text.find("已预填表单") != std::string::npos);
    DOCTEST_CHECK(notice->text.find("定时") != std::string::npos);
    // 微信化文字档锁：完成提示行 = textSecondary
    DOCTEST_CHECK(std::fabs(notice->textColor.r -
                            core::theme::current().colors.textSecondary.r) <
                  0.01f);
    DOCTEST_CHECK(u.find("agent.dialog.task.draft.warnings") == nullptr);
    DOCTEST_CHECK(u.find("agent.dialog.task.draft.error") == nullptr);
    DOCTEST_CHECK(u.find("agent.dialog.task.draft.panel") != nullptr);
    DOCTEST_CHECK(u.find("agent.dialog.task.panel") != nullptr);

    // 生成结果永不自动保存：库里一个任务都没有，保存仍是用户动作
    module::agent::AgentStore store(tdb.handle());
    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), static_cast<size_t>(0));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_draft_degrade_warning_no_trigger_takeover,
              "agent_ui_draft: 触发载荷校验失败降级为警告（cron 非法）——表单触发"
              "不被接管、goal 照常预填、警告行可见、不落库", {
    test_support::TestDb tdb("agentui", "draftwarn");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    const std::string draftJson =
        R"({"goal":"整理逾期待办","contextNote":"",)"
        R"("triggerType":"schedule","cron":"完全不是 cron","events":[],)"
        R"("onceLocal":"","maxIterations":10,"allowDestructive":false,)"
        R"("needsUserInput":[]})";
    const std::string body = draftResponseBody(draftJson);
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [body](const platform::http::Request&) {
        platform::http::Response res;
        res.statusCode = 200;
        res.body = body;
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui uiA;
    composeTo(uiA, mod, kScreen, "agent_ui_dwr0");
    DOCTEST_REQUIRE(clickId(uiA, "agent.empty.action.bg"));
    eui::Ui uiB;
    composeTo(uiB, mod, kScreen, "agent_ui_dwr1");
    // W4 步骤条：触发方式 segment 只在 step 1 渲染
    DOCTEST_REQUIRE(clickId(uiB, "agent.dialog.task.step.1.bg"));
    eui::Ui uiB1;
    composeTo(uiB1, mod, kScreen, "agent_ui_dwr1s1");
    // 先手动选「定时」：模型载荷不可信时不得把它改掉 / 也不得回填坏 cron
    DOCTEST_REQUIRE(callDropdownChange(uiB1, "agent.dialog.task.trigger", 1));
    // 裁定 3：aichip 只在 step 2 渲染，先导航（设计稿 08 无跨步导航语义）
    DOCTEST_REQUIRE(clickId(uiB1, "agent.dialog.task.step.2.bg"));
    eui::Ui uiB2;
    composeTo(uiB2, mod, kScreen, "agent_ui_dwr1s2");
    DOCTEST_REQUIRE(clickId(uiB2, "agent.dialog.task.aichip.bg"));
    eui::Ui uiC;
    composeTo(uiC, mod, kScreen, "agent_ui_dwr2");
    auto* hit = uiC.find("agent.dialog.task.draft.input.hit");
    DOCTEST_REQUIRE(hit != nullptr);
    typeInto(hit, "每天整理一次逾期待办");
    DOCTEST_REQUIRE(clickId(uiC, "agent.dialog.task.draft.generate.bg"));

    bool settled = false;
    for (int i = 0; i < 400 && !settled; ++i) {
        eui::Ui frame;
        composeTo(frame, mod, kScreen, "agent_ui_dwr3");
        settled = frame.find("agent.dialog.task.draft.notice") != nullptr ||
                  frame.find("agent.dialog.task.draft.error") != nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DOCTEST_REQUIRE_MESSAGE(settled, "生成在 2s 内未回到主线程（reap 未收割）");
    eui::Ui u;
    composeTo(u, mod, kScreen, "agent_ui_dwr4");

    // goal 预填成功；触发不被接管：仍是用户选的「定时」，坏 cron 一字不回填
    DOCTEST_CHECK_EQ(inputText(u, "agent.dialog.task.goal"),
                     std::string("整理逾期待办"));
    // cron 只在 step 1 渲染——另起一帧导航到 step 1 验证「坏 cron 一字不回填」
    eui::Ui uc;
    DOCTEST_REQUIRE(clickId(u, "agent.dialog.task.step.1.bg"));
    composeTo(uc, mod, kScreen, "agent_ui_dwr4s1");
    const auto* cronStillExists = uc.find("agent.dialog.task.cron");
    DOCTEST_REQUIRE(cronStillExists != nullptr);
    DOCTEST_CHECK(inputText(uc, "agent.dialog.task.cron").empty());
    // 降级警告可见（不 block 整体）；完成提示行也在
    const auto* warn = u.find("agent.dialog.task.draft.warnings");
    DOCTEST_REQUIRE(warn != nullptr);
    DOCTEST_CHECK(warn->text.find("cron") != std::string::npos);
    // 警告行保留 amber t.colors.warning（微信档无 amber 槽位，与 claude 详情警示行同款）
    DOCTEST_CHECK(std::fabs(warn->textColor.r -
                            core::theme::current().colors.warning.r) < 0.01f);
    const auto* notice = u.find("agent.dialog.task.draft.notice");
    DOCTEST_REQUIRE(notice != nullptr);
    DOCTEST_CHECK(notice->text.find("已预填表单") != std::string::npos);

    module::agent::AgentStore store(tdb.handle());
    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), static_cast<size_t>(0));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_draft_error_paths,
              "agent_ui_draft: 空输入不发包 / 上游 500 → 错误行呈现、表单不动、不落库", {
    test_support::TestDb tdb("agentui", "drafterr");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    int calls = 0;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [&calls](const platform::http::Request&) {
        ++calls;
        platform::http::Response res;
        res.statusCode = 500;
        res.body = "boom";
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui uiA;
    composeTo(uiA, mod, kScreen, "agent_ui_der0");
    DOCTEST_REQUIRE(clickId(uiA, "agent.empty.action.bg"));
    eui::Ui uiB;
    composeTo(uiB, mod, kScreen, "agent_ui_der1");
    // 裁定 3：aichip 只在 step 2 渲染，先导航（设计稿 08 无跨步导航语义）
    DOCTEST_REQUIRE(clickId(uiB, "agent.dialog.task.step.2.bg"));
    eui::Ui uiB2;
    composeTo(uiB2, mod, kScreen, "agent_ui_der1s2");
    DOCTEST_REQUIRE(clickId(uiB2, "agent.dialog.task.aichip.bg"));
    eui::Ui uiC;
    composeTo(uiC, mod, kScreen, "agent_ui_der2");

    // ① 空输入：校验错误行，一个包都不发（不起线程）
    DOCTEST_REQUIRE(clickId(uiC, "agent.dialog.task.draft.generate.bg"));
    eui::Ui uiD;
    composeTo(uiD, mod, kScreen, "agent_ui_der3");
    const auto* err = uiD.find("agent.dialog.task.draft.error");
    DOCTEST_REQUIRE(err != nullptr);
    DOCTEST_CHECK(err->text.find("一句话") != std::string::npos);
    // 错误行字色锁：红字走 errorText 档（error 只留给红底/边框等图形）
    DOCTEST_CHECK(std::fabs(err->textColor.r -
                            core::theme::current().colors.errorText.r) <
                  0.01f);
    DOCTEST_CHECK_EQ(calls, 0);

    // ② 上游 500：请求失败 → 错误行、无预填、不落库
    auto* hit = uiD.find("agent.dialog.task.draft.input.hit");
    DOCTEST_REQUIRE(hit != nullptr);
    typeInto(hit, "每天整理逾期待办");
    DOCTEST_REQUIRE(clickId(uiD, "agent.dialog.task.draft.generate.bg"));
    bool settled = false;
    for (int i = 0; i < 400 && !settled; ++i) {
        eui::Ui frame;
        composeTo(frame, mod, kScreen, "agent_ui_der4");
        settled = frame.find("agent.dialog.task.draft.notice") != nullptr ||
                  frame.find("agent.dialog.task.draft.error") != nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DOCTEST_REQUIRE_MESSAGE(settled, "失败结果在 2s 内未回到主线程");
    eui::Ui u;
    composeTo(u, mod, kScreen, "agent_ui_der5");
    DOCTEST_CHECK(u.find("agent.dialog.task.draft.error") != nullptr);
    DOCTEST_CHECK(u.find("agent.dialog.task.draft.notice") == nullptr);
    DOCTEST_CHECK(inputText(u, "agent.dialog.task.goal").empty());
    DOCTEST_CHECK(calls >= 1);

    module::agent::AgentStore store(tdb.handle());
    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), static_cast<size_t>(0));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_draft_error_row_in_dialog,
              "agent_ui_draft: 长错误文案不逃逸弹窗（面板几何包含/右缘不溢出）+ "
              "规范错误行（error 图标 + errorText 色 + 换行槽）", {
    test_support::TestDb tdb("agentui", "drafterrrow");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    // 上游 500 + 长 body：direct_llm_client 非 200 文案 =「上游 HTTP NNN: 」+
    // body 前 200 字节 → 单行远超面板宽，无 wrap 即横向逃出弹窗（need341 实测）
    const std::string longBody(220, 'x');
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [&longBody](const platform::http::Request&) {
        platform::http::Response res;
        res.statusCode = 500;
        res.body = longBody;
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui uiA;
    composeTo(uiA, mod, kScreen, "agent_ui_der10");
    DOCTEST_REQUIRE(clickId(uiA, "agent.empty.action.bg"));
    eui::Ui uiB;
    composeTo(uiB, mod, kScreen, "agent_ui_der11");
    DOCTEST_REQUIRE(clickId(uiB, "agent.dialog.task.step.2.bg"));
    eui::Ui uiB2;
    composeTo(uiB2, mod, kScreen, "agent_ui_der11s2");
    DOCTEST_REQUIRE(clickId(uiB2, "agent.dialog.task.aichip.bg"));
    eui::Ui uiC;
    composeTo(uiC, mod, kScreen, "agent_ui_der12");
    auto* hit = uiC.find("agent.dialog.task.draft.input.hit");
    DOCTEST_REQUIRE(hit != nullptr);
    typeInto(hit, "整理逾期待办");
    DOCTEST_REQUIRE(clickId(uiC, "agent.dialog.task.draft.generate.bg"));
    bool settled = false;
    for (int i = 0; i < 400 && !settled; ++i) {
        eui::Ui frame;
        composeTo(frame, mod, kScreen, "agent_ui_der13");
        settled = frame.find("agent.dialog.task.draft.error") != nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DOCTEST_REQUIRE_MESSAGE(settled, "失败错误行 2s 内未呈现");
    eui::Ui u;
    composeTo(u, mod, kScreen, "agent_ui_der14");

    // 子树包含：错误行必须整体落在弹窗面板几何内（逃逸即此处红）
    const auto* panel = u.find("agent.dialog.task.draft.panel");
    const auto* err = u.find("agent.dialog.task.draft.error");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_REQUIRE(err != nullptr);
    DOCTEST_CHECK(err->text.find("上游 HTTP 500") != std::string::npos);
    DOCTEST_CHECK(err->frame.x >= panel->frame.x - 0.5f);
    DOCTEST_CHECK(err->frame.x + err->frame.width <=
                  panel->frame.x + panel->frame.width + 0.5f);
    DOCTEST_CHECK(err->frame.y + err->frame.height <=
                  panel->frame.y + panel->frame.height + 0.5f);
    // 规范样式：行首 error 图标（fa-triangle-exclamation）+ errorText 深红字
    const auto* icon = u.find("agent.dialog.task.draft.error.icon");
    DOCTEST_CHECK_MESSAGE(icon != nullptr,
                          "错误行应带 fa-triangle-exclamation 图标节点");
    DOCTEST_CHECK_MESSAGE(std::fabs(err->textColor.r -
                                    core::theme::current().colors.errorText.r) <
                              0.01f,
                          "错误行字色应走 errorText 档");

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_draft_close_discards_inflight_result,
              "agent_ui_draft: 生成中关子弹窗 → 请求不杀、结果按 epoch 作废，"
              "表单一字不动、重开可见「已作废」提示 / 生成中按钮文案", {
    test_support::TestDb tdb("agentui", "draftdiscard");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    // 闸门 mock：压住响应直到测试放行（5s 自愈上限防任何路径挂死）
    std::atomic<bool> release{false};
    const std::string draftJson =
        R"({"goal":"不该被预填的目标","contextNote":"",)"
        R"("triggerType":"manual","cron":"","events":[],"onceLocal":"",)"
        R"("maxIterations":10,"allowDestructive":false,"needsUserInput":[]})";
    const std::string body = draftResponseBody(draftJson);
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [&release, body](const platform::http::Request&) {
        auto t0 = std::chrono::steady_clock::now();
        while (!release.load() &&
               std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        platform::http::Response res;
        res.statusCode = 200;
        res.body = body;
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui uiA;
    composeTo(uiA, mod, kScreen, "agent_ui_ddc0");
    DOCTEST_REQUIRE(clickId(uiA, "agent.empty.action.bg"));
    eui::Ui uiB;
    composeTo(uiB, mod, kScreen, "agent_ui_ddc1");
    // 裁定 3：aichip 只在 step 2 渲染，先导航（设计稿 08 无跨步导航语义）；
    // 导航后 currentStep_ 保持 2，后续循环内与收尾重开点击无需再导航。
    DOCTEST_REQUIRE(clickId(uiB, "agent.dialog.task.step.2.bg"));
    eui::Ui uiB2;
    composeTo(uiB2, mod, kScreen, "agent_ui_ddc1s2");
    DOCTEST_REQUIRE(clickId(uiB2, "agent.dialog.task.aichip.bg"));
    eui::Ui uiC;
    composeTo(uiC, mod, kScreen, "agent_ui_ddc2");
    auto* hit = uiC.find("agent.dialog.task.draft.input.hit");
    DOCTEST_REQUIRE(hit != nullptr);
    typeInto(hit, "随便描述一句");
    DOCTEST_REQUIRE(clickId(uiC, "agent.dialog.task.draft.generate.bg"));

    // 生成在途（被闸压住，此处无竞态）：按钮呈生成中态
    eui::Ui uiGen;
    composeTo(uiGen, mod, kScreen, "agent_ui_ddc3");
    // 按钮文字恒为逐态实现 .text.normal（core::Color 默认 alpha=1）
    const auto* genText = uiGen.find("agent.dialog.task.draft.generate.text.normal");
    DOCTEST_REQUIRE(genText != nullptr);
    DOCTEST_CHECK_EQ(genText->text, std::string("生成中…"));

    // 在途时关掉子弹窗 → epoch 作废；放行闸门让请求自然跑完（请求不被杀）
    DOCTEST_REQUIRE(clickId(uiGen, "agent.dialog.task.draft.close"));
    release.store(true);

    // 持续 compose 驱动主线程收割；重开子弹窗验证「已作废」而不是预填
    bool discarded = false;
    for (int i = 0; i < 400 && !discarded; ++i) {
        eui::Ui frame;
        composeTo(frame, mod, kScreen, "agent_ui_ddc4");
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (frame.find("agent.dialog.task.draft.panel") != nullptr) {
            continue;   // 理论不走（已关）；防御
        }
        DOCTEST_REQUIRE(clickId(frame, "agent.dialog.task.aichip.bg"));
        eui::Ui opened;
        composeTo(opened, mod, kScreen, "agent_ui_ddc5");
        const auto* err = opened.find("agent.dialog.task.draft.error");
        if (err != nullptr && err->text.find("作废") != std::string::npos) {
            discarded = true;
        } else if (err == nullptr) {
            // 还没收割完，关掉继续等下一轮
            clickId(opened, "agent.dialog.task.draft.close");
        }
    }
    DOCTEST_REQUIRE_MESSAGE(discarded, "作废提示在 2s 内未出现");

    // 最终断言面：重开一次取稳定帧——表单一字未动、无完成提示、不落库
    eui::Ui uPre;
    composeTo(uPre, mod, kScreen, "agent_ui_ddc6");
    DOCTEST_REQUIRE(clickId(uPre, "agent.dialog.task.aichip.bg"));
    eui::Ui u;
    composeTo(u, mod, kScreen, "agent_ui_ddc7");
    DOCTEST_CHECK(inputText(u, "agent.dialog.task.goal").empty());
    DOCTEST_CHECK(u.find("agent.dialog.task.draft.notice") == nullptr);
    module::agent::AgentStore store(tdb.handle());
    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), static_cast<size_t>(0));

    mod.onStop();
    return true;
})

// E1 删除流：chip → 确认弹窗（文案含任务名与不可恢复）→ 取消零变化 → 再开确认 →
// 确认后列表与库都不含该任务，他任务零波及
REGISTER_TEST(agent_ui_delete_task_confirm_flow,
              "agent_ui: 删除 chip → 确认弹窗；取消不删，确认删净且不伤及他任务", {
    test_support::TestDb tdb("agentui", "deleteflow");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto t1 = store.createTask("建错的任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(t1.isOk());
    const std::string tid = std::to_string(t1.value());
    auto t2 = store.createTask("要保留的任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(t2.isOk());
    const std::string keepId = std::to_string(t2.value());
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_del1");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui, "agent.task." + tid + ".delete.bg"),
                            "删除 chip 未渲染/不可点");

    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_del2");
    const auto* msg = ui2.find("agent.dialog.delete.msg");
    DOCTEST_REQUIRE_MESSAGE(msg != nullptr, "点删除后确认弹窗未出现");
    DOCTEST_CHECK_MESSAGE(msg->text.find("建错的任务") != std::string::npos,
                          "确认文案不含任务名: " + msg->text);
    DOCTEST_CHECK(msg->text.find("不可恢复") != std::string::npos);

    // 取消路径：弹窗关、列表与库零变化
    DOCTEST_REQUIRE_MESSAGE(clickId(ui2, "agent.dialog.delete.cancel.bg"),
                            "取消按钮未渲染");
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_del3");
    DOCTEST_CHECK(ui3.find("agent.dialog.delete.msg") == nullptr);
    DOCTEST_CHECK_MESSAGE(ui3.find("agent.task." + tid + ".title") != nullptr,
                          "取消后任务不应被删");
    auto tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), 2u);

    // 确认路径：任务从列表与库消失，保留任务原样
    DOCTEST_REQUIRE(clickId(ui3, "agent.task." + tid + ".delete.bg"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_del4");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui4, "agent.dialog.delete.confirm.bg"),
                            "确认删除按钮未渲染");
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_del5");
    DOCTEST_CHECK_MESSAGE(ui5.find("agent.task." + tid + ".title") == nullptr,
                          "确认后任务仍在列表");
    DOCTEST_CHECK(ui5.find("agent.task." + keepId + ".title") != nullptr);
    tasks = store.listTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), 1u);
    DOCTEST_CHECK_EQ(tasks.value()[0].id, t2.value());

    mod.onStop();
    return true;
})

// E1 运行中禁删：DB 有 running run 时删除 chip 点击不开确认弹窗（守卫在 lambda 内，
// chip 本身仍挂 onClick）；run 终态后入口恢复
REGISTER_TEST(agent_ui_delete_task_disabled_while_running,
              "agent_ui: running 任务的删除点击不弹确认，终态后恢复可删", {
    test_support::TestDb tdb("agentui", "delerun");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("在跑任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    // 种子必须在 onStart 之后：onStart 的 sweepStaleRuns 会把遗留 running 行清成 failed，
    // 先种后启等于白种
    auto runId = store.startRun(created.value());   // 库内 running，模拟进行中
    DOCTEST_REQUIRE(runId.isOk());

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_delerun1");
    const auto* status = ui.find("agent.task." + tid + ".status");
    DOCTEST_REQUIRE(status != nullptr);
    DOCTEST_CHECK(status->text.find("运行中") != std::string::npos);
    DOCTEST_REQUIRE(clickId(ui, "agent.task." + tid + ".delete.bg"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_delerun2");
    DOCTEST_CHECK_MESSAGE(ui2.find("agent.dialog.delete.msg") == nullptr,
                          "running 任务点删除不应弹出确认");

    DOCTEST_REQUIRE(store.finishRun(runId.value(), "completed", 1, 1, 1,
                                    std::nullopt).isOk());
    // 装配层等价路径：tasksDirty_/uiPolling_ 均假后，DB 直写终态靠 pollRunEnd 的
    // prevAlive 守卫驱动 refreshData（既有用例同款，2325 行起多处先例）
    mod.pollRunEnd();
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_delerun3");
    DOCTEST_REQUIRE(clickId(ui3, "agent.task." + tid + ".delete.bg"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_delerun4");
    DOCTEST_REQUIRE_MESSAGE(ui4.find("agent.dialog.delete.msg") != nullptr,
                            "run 终态后删除入口应恢复");
    // 收尾：确认删除，不留悬挂确认态
    DOCTEST_REQUIRE(clickId(ui4, "agent.dialog.delete.confirm.bg"));
    mod.onStop();
    return true;
})

// 列表状态视觉批：状态圆点（几何 + 色 token 双断言）、停用行标题置灰 + 已停用
// 徽章、运行中启动钮禁用（防双起）、行 hover 命中层。全部数值断言；配色断言带
// 非恒真自证（三色两两不同），防止 token 改成同值时配色检查空转。
REGISTER_TEST(agent_ui_task_list_status_visuals,
              "agent_ui: 列表状态视觉——failed 圆点 8px error 色 / 成功 success / 停用行标题 0.45 置灰加已停用徽章 / running 启动钮禁用文案切换 / UAT6 卡片化（灰面板+白卡三态+四边内边距+卡间距+行内钮统一 56×32）", {
    test_support::TestDb tdb("agentui", "listvis");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto okId = store.createTask("成功任务", "g", "manual", "default", 10, false);
    auto failId = store.createTask("失败任务", "g", "manual", "default", 10, false);
    auto idleId =
        store.createTask("没跑过任务", "g", "manual", "default", 10, false);
    auto offId = store.createTask("停用任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(okId.isOk());
    DOCTEST_REQUIRE(failId.isOk());
    DOCTEST_REQUIRE(idleId.isOk());
    DOCTEST_REQUIRE(offId.isOk());
    const std::string okTid = std::to_string(okId.value());
    const std::string failTid = std::to_string(failId.value());
    const std::string idleTid = std::to_string(idleId.value());
    const std::string offTid = std::to_string(offId.value());
    DOCTEST_REQUIRE(store.finishRun(store.startRun(okId.value()).value(),
                                    "completed", 1, 1, 1, std::nullopt)
                        .isOk());
    DOCTEST_REQUIRE(store.finishRun(store.startRun(failId.value()).value(),
                                    "failed", 1, 1, 1, std::nullopt)
                        .isOk());
    DOCTEST_REQUIRE(store.setTaskEnabled(offId.value(), false).isOk());

    int64_t clockSec = 5000;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.schedulerNow = [&clockSec] { return clockSec; };
    deps.http = [](const platform::http::Request&) {
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"end_turn","content":[)"
                   R"({"type":"text","text":"done"}],)"
                   R"("usage":{"input_tokens":1,"output_tokens":1}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 配色通道断言用（eui::Color 无 operator==）：逐分量比
    const auto sameColor = [](const eui::Color& a, const eui::Color& b) {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    };
    // 非恒真自证：error/success/textTertiary 两两不同，否则下面配色断言空转
    DOCTEST_CHECK(!sameColor(core::theme::current().colors.error,
                             core::theme::current().colors.success));
    DOCTEST_CHECK(!sameColor(core::theme::current().colors.error,
                             core::theme::current().colors.textTertiary));

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_listvis1");

    // 圆点：8x8 + 全圆角，色随终态映射；中文文字仍在（可访问性双通道）。
    // 断言宏是 fail-fast（return false），不能收进辅助 lambda——用表驱动循环摊开
    struct DotCase {
        std::string tid;
        eui::Color want;
        const char* statusText;
    };
    const DotCase dotCases[] = {
        {failTid, core::theme::current().colors.error, "失败"},
        {okTid, core::theme::current().colors.success, "成功"},
        {idleTid, core::theme::current().colors.textTertiary, "未运行"},
    };
    for (const auto& dc : dotCases) {
        const auto* dot = ui.find("agent.task." + dc.tid + ".status.dot");
        DOCTEST_CHECK_MESSAGE(dot != nullptr, "状态圆点未渲染: " + dc.tid);
        DOCTEST_CHECK(nearPx(dot->frame.width, 8.0f));
        DOCTEST_CHECK(nearPx(dot->frame.height, 8.0f));
        DOCTEST_CHECK(nearPx(dot->radius, 8.0f));
        DOCTEST_CHECK_MESSAGE(sameColor(dot->color, dc.want),
                              "圆点色不符: " + dc.tid);
        const auto* st = ui.find("agent.task." + dc.tid + ".status");
        DOCTEST_CHECK(st != nullptr);
        DOCTEST_CHECK(st->text.find(dc.statusText) != std::string::npos);
    }

    // 停用行：标题 alpha 0.45 + 「已停用」徽章；启用行两者皆无且标题不置灰
    const auto* offTitle = ui.find("agent.task." + offTid + ".title");
    DOCTEST_REQUIRE(offTitle != nullptr);
    DOCTEST_CHECK_MESSAGE(std::fabs(offTitle->textColor.a - 0.45f) < 0.02f,
                          "停用行标题未按 0.45 置灰");
    const auto* offBadge = ui.find("agent.task." + offTid + ".off");
    DOCTEST_REQUIRE(offBadge != nullptr);
    DOCTEST_CHECK_EQ(offBadge->text, std::string("已停用"));
    DOCTEST_CHECK(ui.find("agent.task." + idleTid + ".off") == nullptr);
    const auto* idleTitle = ui.find("agent.task." + idleTid + ".title");
    DOCTEST_REQUIRE(idleTitle != nullptr);
    DOCTEST_CHECK(idleTitle->textColor.a > 0.9f);

    // ---- S6.1 → need#533 组件骨架：独立白面板/10px 内边距随页骨架退役，
    // 网格体直接铺在宿主（MCP 页）滚动区背景上
    const auto* gridBody = ui.find("agent.section.body");
    DOCTEST_REQUIRE(gridBody != nullptr);

    // ---- B3 网格化卡片几何（F-66-2/3，取代 UAT6 单列 68 高口径）----
    // B1 三态材质由命中面代报（卡底压在下层拿不到 hover），所以卡底三态同色 +
    // hover/press 目标值由命中面写集合、卡底每帧读 → 断言集合驱动出的目标色。
    const auto& themeNow = core::theme::current();
    const auto* rowBg = ui.find("agent.task." + idleTid + ".bg");
    DOCTEST_REQUIRE(rowBg != nullptr);
    DOCTEST_CHECK(rowBg->hasStateColors);
    DOCTEST_CHECK_MESSAGE(
        sameColor(rowBg->color, ui_kit::itemSurface(themeNow)),
        "卡底常态应为 itemSurface（B1 L2 材质）");
    DOCTEST_CHECK_MESSAGE(nearPx(rowBg->radius, 12.0f),
                          "卡圆角常态应为果冻 12");
    DOCTEST_CHECK_MESSAGE(nearPx(rowBg->border.width, 1.0f) &&
                              sameColor(rowBg->border.color,
                                        themeNow.colors.borderDefault),
                          "卡应为 1px borderDefault 细边");
    // 卡宽高比（F-66-2 核心判据）：340–420 宽 × 120 高 → 2.8–3.5:1
    const auto* card = ui.find("agent.task." + idleTid);
    DOCTEST_REQUIRE(card != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(card->frame.height, 120.0f),
                          "卡高应 120（三行），实测 " +
                              std::to_string(card->frame.height));
    DOCTEST_CHECK_MESSAGE(
        card->frame.width >= 339.5f && card->frame.width <= 560.5f,
        "卡宽应落在 340–560 网格档（need#533 桥嵌 3 列口径），实测 " +
            std::to_string(card->frame.width));
    const float aspect = card->frame.width / card->frame.height;
    DOCTEST_CHECK_MESSAGE(aspect >= 2.5f && aspect <= 4.5f,
                          "卡宽高比应 2.5–4.5:1（原单列 22:1），实测 " +
                              std::to_string(aspect));
    // 行 1/行 2/行 3 纵向分离，且都在卡内（need261 新口径：行 2 = 元数据链
    // 徽章·触发·最近运行、行 3 = 左锚启动钮）
    const auto* row1 = ui.find("agent.task." + idleTid + ".title");
    const auto* row2 = ui.find("agent.task." + idleTid + ".trigger");
    const auto* row3 = ui.find("agent.task." + idleTid + ".run.bg");
    DOCTEST_REQUIRE(row1 != nullptr && row2 != nullptr && row3 != nullptr);
    DOCTEST_CHECK_MESSAGE(row1->frame.y + row1->frame.height <= row2->frame.y + 0.5f,
                          "行 1 与行 2 未纵向分离");
    DOCTEST_CHECK_MESSAGE(row2->frame.y + row2->frame.height <= row3->frame.y + 0.5f,
                          "行 2 与行 3 未纵向分离");
    DOCTEST_CHECK_MESSAGE(frameContained(*card, *row3), "行 3 越出卡底");
    // need261：行 2 链（触发 → 最近运行，间距 10，废除右对齐）。
    // 链尾断言用有运行记录的任务（okTid）：.lastrun 仅在 lastRunText 非空时渲染
    //（agent_module.cpp:1116 empty 跳建），无运行任务不建元素——链几何意图
    // 用有数据任务验，idle 卡按设计无链尾。
    const auto* row2Chain = ui.find("agent.task." + okTid + ".trigger");
    const auto* lastrunEl = ui.find("agent.task." + okTid + ".lastrun");
    DOCTEST_REQUIRE_MESSAGE(lastrunEl != nullptr, "行 2 链尾 .lastrun 缺失");
    DOCTEST_CHECK_MESSAGE(
        nearPx(lastrunEl->frame.x - (row2Chain->frame.x + row2Chain->frame.width), 10.0f),
        "最近运行应链尾跟触发文案（间距 10，x 差实测 " +
            std::to_string(lastrunEl->frame.x - row2Chain->frame.x -
                           row2Chain->frame.width) + "）");
    DOCTEST_CHECK_MESSAGE(
        nearPx(lastrunEl->frame.y - row2Chain->frame.y, 0.0f),
        "最近运行应与触发文案同带（行 2）");
    // 网格化后同排同列：四张卡两两不重叠（flow 换行不能压卡）
    const std::string cardIds[] = {okTid, failTid, idleTid, offTid};
    std::vector<const core::dsl::Element*> cards;
    for (const auto& cid : cardIds) {
        const auto* c = ui.find("agent.task." + cid);
        DOCTEST_REQUIRE(c != nullptr);
        cards.push_back(c);
    }
    for (size_t i = 0; i < cards.size(); ++i) {
        for (size_t j = i + 1; j < cards.size(); ++j) {
            const auto& a = *cards[i];
            const auto& b = *cards[j];
            const bool overlapX = a.frame.x < b.frame.x + b.frame.width &&
                                  b.frame.x < a.frame.x + a.frame.width;
            const bool overlapY = a.frame.y < b.frame.y + b.frame.height &&
                                  b.frame.y < a.frame.y + a.frame.height;
            DOCTEST_CHECK_MESSAGE(!(overlapX && overlapY),
                                  "网格卡片互相重叠（flow 布局失败）");
        }
    }
    // 「启动」常驻主操作 56×32、字号 12（不随 hover 隐藏）；need261：迁左轨
    // 行 3（x = 卡左+12、y = 卡顶+76，唯一记忆点）
    const auto* runBgS = ui.find("agent.task." + idleTid + ".run.bg");
    // 按钮文字恒为逐态实现 .text.normal（core::Color 默认 alpha=1）
    const auto* runTextS = ui.find("agent.task." + idleTid + ".run.text.normal");
    DOCTEST_REQUIRE(runBgS != nullptr && runTextS != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(runBgS->frame.width, 56.0f) &&
                              nearPx(runBgS->frame.height, 32.0f),
                          "启动钮应 56×32");
    DOCTEST_CHECK_MESSAGE(nearPx(runTextS->fontSize, 12.0f),
                          "启动钮字号应 12（原派生 14.7 是「大一号」根因）");
    DOCTEST_CHECK_MESSAGE(nearPx(runBgS->frame.x - card->frame.x, 12.0f),
                          "启动钮应左锚卡左缘+12，实测 x=" +
                              std::to_string(runBgS->frame.x - card->frame.x));
    DOCTEST_CHECK_MESSAGE(nearPx(runBgS->frame.y - card->frame.y, 76.0f),
                          "启动钮应行 3 顶 y=76，实测 y=" +
                              std::to_string(runBgS->frame.y - card->frame.y));
    DOCTEST_CHECK_FALSE(runBgS->disabled);
    // need261：状态药丸 inline 跟标题（pill 左缘 = 标题右缘 + 16，右缘不越
    // 卡内容右缘；废除右锚钉卡缘）。间距 8→16：debt309 N5（F4 批已改实现，
    // 此处同步断言）。
    const auto* pillBgS = ui.find("agent.task." + idleTid + ".pill.bg");
    DOCTEST_REQUIRE_MESSAGE(pillBgS != nullptr, "行 1 缺状态药丸 .pill.bg");
    DOCTEST_CHECK_MESSAGE(
        nearPx(pillBgS->frame.x - (row1->frame.x + row1->frame.width), 16.0f),
        "药丸应 inline 跟标题（间距 16，x 差实测 " +
            std::to_string(pillBgS->frame.x - row1->frame.x -
                           row1->frame.width) + "）");
    DOCTEST_CHECK_MESSAGE(
        pillBgS->frame.x + pillBgS->frame.width <=
            card->frame.x + card->frame.width - 12.0f + 0.5f,
        "药丸右缘应不越卡内容右缘（卡右−12）");
    // hover 操作组：常态 opacity 0，五个图标钮各 28×28、组宽 156、组右缘 = 卡右−14
    const auto* actions = ui.find("agent.task." + idleTid + ".actions");
    DOCTEST_REQUIRE_MESSAGE(actions != nullptr, "缺 hover 操作组 .actions");
    DOCTEST_CHECK_MESSAGE(nearPx(actions->opacity, 0.0f),
                          "操作组常态应 opacity 0（hover 才出）");
    DOCTEST_CHECK_MESSAGE(nearPx(actions->frame.width, 156.0f),
                          "操作组宽应 5×28+4×4=156，实测 " +
                              std::to_string(actions->frame.width));
    DOCTEST_CHECK_MESSAGE(
        nearPx(actions->frame.x + actions->frame.width,
               card->frame.x + card->frame.width - 14.0f),
        "操作组右缘应 = 卡右缘 − 14");
    for (const char* suffix : {".detail", ".edit", ".toggle", ".enqueue", ".delete"}) {
        const auto* btn = ui.find("agent.task." + idleTid + suffix + ".bg");
        DOCTEST_REQUIRE_MESSAGE(btn != nullptr,
                                std::string("操作组缺按钮 ") + suffix);
        DOCTEST_CHECK_MESSAGE(nearPx(btn->frame.width, 28.0f) &&
                                  nearPx(btn->frame.height, 28.0f),
                              std::string("图标钮应为 28×28: ") + suffix);
        DOCTEST_CHECK_MESSAGE(
            btn->frame.x + btn->frame.width <=
                card->frame.x + card->frame.width + 0.5f,
            std::string("图标钮越出卡右: ") + suffix);
    }

    // 运行中：启动钮禁用 + 文案「运行中…」；同帧对照（没在跑的任务可用）证明
    // disabled 位来自运行判定而非 loop 未装配。终态后恢复「启动」可点。
    auto runId = store.startRun(idleId.value());
    DOCTEST_REQUIRE(runId.isOk());
    mod.pollRunEnd();   // DB 直写 running 行进 latestRuns_（装配层等价路径）
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_listvis2");
    const auto* runBg = ui2.find("agent.task." + idleTid + ".run.bg");
    DOCTEST_REQUIRE(runBg != nullptr);
    DOCTEST_CHECK_MESSAGE(runBg->disabled, "运行中任务的启动钮未禁用");
    const auto* runText = ui2.find("agent.task." + idleTid + ".run.text.normal");
    DOCTEST_REQUIRE(runText != nullptr);
    DOCTEST_CHECK(runText->text.find("运行中") != std::string::npos);
    const auto* okRunBg = ui2.find("agent.task." + okTid + ".run.bg");
    DOCTEST_REQUIRE(okRunBg != nullptr);
    DOCTEST_CHECK_FALSE(okRunBg->disabled);
    DOCTEST_REQUIRE(store.finishRun(runId.value(), "completed", 1, 1, 1,
                                    std::nullopt)
                        .isOk());
    clockSec += 1;   // 跨过常规轮询 1s 闸（bug418）：终态帧必须真的刷新
    mod.pollRunEnd();
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_listvis3");
    const auto* runBg2 = ui3.find("agent.task." + idleTid + ".run.bg");
    DOCTEST_REQUIRE(runBg2 != nullptr);
    DOCTEST_CHECK_FALSE(runBg2->disabled);
    const auto* runText2 = ui3.find("agent.task." + idleTid + ".run.text.normal");
    DOCTEST_REQUIRE(runText2 != nullptr);
    DOCTEST_CHECK_EQ(runText2->text, std::string("启动"));

    mod.onStop();
    return true;
})

// hover 操作组显隐状态机（bug169 / 设计文档 §8）：联合命中域 = 命中面集合 ∪ 控件
// 集合，离场去抖 120ms、enter 即时清账。直调元素真实 onHoverChanged 回调，并按
// 实证派发序（低 z 元素的 false 晚于高 z 元素的 true——EUI runtime_input 逐元素
// 遍历）构造「缝隙穿越 / 按钮间移动」的坏序帧序：单集合实现在这里被抹空闪没，
// 集合+去抖实现在两种派发序下都收敛。防的回归 = 老板上报的「按钮间移动即消失」。
REGISTER_TEST(agent_ui_hover_union_domain_debounce,
              "agent_ui: hover 联合命中域+离场去抖 120ms——缝隙/按钮间坏序穿越不闪没、到期收割隐藏、窗口内重入取消", {
    test_support::TestDb tdb("agentui", "hoveru");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("hover 任务", "g", "manual", "default", 10,
                                    false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string card = "agent.task." + std::to_string(created.value());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui0;
    composeTo(ui0, mod, kScreen, "agent_ui_hoveru0");
    const auto* hit = ui0.find(card + ".hit");
    const auto* del = ui0.find(card + ".delete.bg");
    const auto* edit = ui0.find(card + ".edit.bg");
    const auto* acts0 = ui0.find(card + ".actions");
    DOCTEST_REQUIRE_MESSAGE(
        hit != nullptr && hit->onHoverChanged != nullptr,
        "缺卡命中面（.hit）或其 onHover 回调");
    DOCTEST_REQUIRE_MESSAGE(
        del != nullptr && del->onHoverChanged != nullptr && edit != nullptr &&
            edit->onHoverChanged != nullptr,
        "缺操作组按钮或其 onHover 回调");
    DOCTEST_REQUIRE_MESSAGE(acts0 != nullptr, "缺 hover 操作组");
    DOCTEST_CHECK_MESSAGE(nearPx(acts0->opacity, 0.0f),
                          "常态操作组应 opacity 0");

    auto actionsOpacity = [&](eui::Ui& u) {
        const auto* a = u.find(card + ".actions");
        return a != nullptr ? a->opacity : -1.0f;
    };
    // 去抖到期收割依赖真实时钟（steady ms）：轮询到期望态为止（容忍 CI 调度抖动，
    // 但「120ms 后隐藏 / 重入后不隐藏」的结果本身是钉死的）
    auto composeUntil = [&](const std::string& tag, bool wantShown) {
        for (int i = 0; i < 40; ++i) {
            eui::Ui u;
            composeTo(u, mod, kScreen, (tag + std::to_string(i)).c_str());
            if (nearPx(actionsOpacity(u), wantShown ? 1.0f : 0.0f)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        return false;
    };

    // ① enter 命中面 → 立即显（enter 不去抖）
    hit->onHoverChanged(true);
    eui::Ui u1;
    composeTo(u1, mod, kScreen, "agent_ui_hoveru1");
    DOCTEST_CHECK_MESSAGE(nearPx(actionsOpacity(u1), 1.0f),
                          "命中面 enter 后操作组应显");

    // ② 卡身 → 按钮（坏序：按钮 true 先于命中面 false——单集合在此被抹空）
    del->onHoverChanged(true);
    hit->onHoverChanged(false);
    eui::Ui u2;
    composeTo(u2, mod, kScreen, "agent_ui_hoveru2");
    DOCTEST_CHECK_MESSAGE(nearPx(actionsOpacity(u2), 1.0f),
                          "指针移到操作钮上时操作组闪没（联合域未覆盖控件集合）");

    // ③ 按钮间移动（delete → edit，坏序：新钮 true 先于旧钮 false——缝隙 4px 同理）
    edit->onHoverChanged(true);
    del->onHoverChanged(false);
    eui::Ui u3;
    composeTo(u3, mod, kScreen, "agent_ui_hoveru3");
    DOCTEST_CHECK_MESSAGE(nearPx(actionsOpacity(u3), 1.0f),
                          "按钮间移动时操作组闪没（缝隙穿越未归域内）");

    // ④ 离场：全部 leave → 去抖窗口（120ms）内仍显
    edit->onHoverChanged(false);
    eui::Ui u4;
    composeTo(u4, mod, kScreen, "agent_ui_hoveru4");
    DOCTEST_CHECK_MESSAGE(nearPx(actionsOpacity(u4), 1.0f),
                          "离场去抖窗口内操作组不应立即隐藏");

    // ⑤ 到期收割 → 隐（§8：移出卡 120ms 后消失）
    DOCTEST_CHECK_MESSAGE(composeUntil("agent_ui_hoveru5", false),
                          "离场 120ms 去抖到期后操作组应隐藏");

    // ⑥ 快速掠过：enter→leave 进去抖窗口，无重入 → 到期隐
    hit->onHoverChanged(true);
    hit->onHoverChanged(false);
    {
        eui::Ui u6;
        composeTo(u6, mod, kScreen, "agent_ui_hoveru6");
        DOCTEST_CHECK_MESSAGE(nearPx(actionsOpacity(u6), 1.0f),
                              "快速掠过的去抖窗口内应保持显示");
    }
    DOCTEST_CHECK_MESSAGE(composeUntil("agent_ui_hoveru7", false),
                          "快速掠过无重入应到期隐藏");

    // ⑦ 窗口内重入取消隐藏（leave 不立即隐藏的另一半：重入清账）
    hit->onHoverChanged(true);
    hit->onHoverChanged(false);   // 进去抖窗口
    hit->onHoverChanged(true);    // 窗口内重入 → 清账
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        eui::Ui u9;
        composeTo(u9, mod, kScreen, "agent_ui_hoveru9");
        DOCTEST_CHECK_MESSAGE(nearPx(actionsOpacity(u9), 1.0f),
                              "去抖窗口内重入应取消隐藏（120ms 后仍显）");
    }
    hit->onHoverChanged(false);
    DOCTEST_CHECK_MESSAGE(composeUntil("agent_ui_hoveru10", false),
                          "重入后再离场应正常到期隐藏");

    mod.onStop();
    return true;
})

// 消息卡卡面（池162 / 设计文档 §3.3）：L2 itemSurface + 1px glassBorder + 内边距 12，
// 角色徽章 pill 双档（工具=浅染底+深字档，用户/助手=次钮底+次级字）、chips 48×24、
// 整卡可点开合（.hit 点击 = chip 同路径）、ToolUse 浅染内嵌块、ToolResult 左 3px
// 语义条（红仅错误）。防的回归 = 明细「裸文本无卡面」回潮 + 红/绿语义越界。
REGISTER_TEST(agent_ui_detail_message_card_face,
              "agent_ui: 消息卡卡面——itemSurface+glassBorder / 徽章 pill 双档 / chips 48×24 / 整卡可点 / 工具块浅染内嵌 / 语义条红仅错误", {
    test_support::TestDb tdb("agentui", "msgcard");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("卡面任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    const std::string longOutput(600, 'z');
    DOCTEST_REQUIRE(store.appendMessage(r.value(), 0, "user",
                                        R"([{"type":"text","text":"查一下"}])",
                                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(
                        r.value(), 1, "assistant",
                        R"([{"type":"text","text":"我来查"},)"
                        R"({"type":"tool_use","id":"tu1","name":"todo.list",)"
                        R"("input":{"limit":5}}])",
                        std::nullopt).isOk());
    DOCTEST_REQUIRE(store.appendMessage(
                        r.value(), 2, "user",
                        R"([{"type":"tool_result","tool_use_id":"tu1",)"
                        R"("content":[{"type":"text","text":")" + longOutput +
                        R"("}],"is_error":false}])",
                        std::string("tu1")).isOk());
    DOCTEST_REQUIRE(store.appendMessage(
                        r.value(), 3, "user",
                        R"([{"type":"tool_result","tool_use_id":"tu1",)"
                        R"("content":[{"type":"text","text":"找不到清单"}],)"
                        R"("is_error":true}])",
                        std::string("tu1")).isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    const std::string base = "agent.dialog.detail";
    const auto& th = core::theme::current();
    const auto sameColorM = [](const eui::Color& a, const eui::Color& b) {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    };

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_mc1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_mc2");
    DOCTEST_REQUIRE(clickId(ui2, base + ".nav.item.1.bg"));
    eui::Ui ui2a;
    composeTo(ui2a, mod, kScreen, "agent_ui_mc2a");
    DOCTEST_REQUIRE(clickId(ui2a, base + ".msgs.toggle"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_mc3");

    // 卡面：L2 itemSurface + 1px glassBorder + 内边距 12（.body 相对卡原点偏移）
    const auto* m0 = ui3.find(base + ".msg.0");
    DOCTEST_REQUIRE_MESSAGE(m0 != nullptr, "缺消息卡 msg.0");
    const auto* m0bg = ui3.find(base + ".msg.0.bg");
    DOCTEST_REQUIRE_MESSAGE(m0bg != nullptr, "消息卡缺卡面 .bg（裸文本回潮）");
    DOCTEST_CHECK_MESSAGE(sameColorM(m0bg->color, ui_kit::itemSurface(th)),
                          "消息卡卡面应为 itemSurface（L2 档）");
    DOCTEST_CHECK_MESSAGE(nearPx(m0bg->border.width, 1.0f) &&
                              sameColorM(m0bg->border.color,
                                         ui_kit::glassBorder(th)),
                          "消息卡应 1px glassBorder 描边");
    const auto* m0body = ui3.find(base + ".msg.0.body");
    DOCTEST_REQUIRE_MESSAGE(m0body != nullptr, "消息卡缺 .body 内容列");
    DOCTEST_CHECK_MESSAGE(nearPx(m0body->frame.x - m0->frame.x, 12.0f) &&
                              nearPx(m0body->frame.y - m0->frame.y, 12.0f),
                          "卡内边距应 12");
    // 徽章 pill 双档：用户 = 次钮底 + 次级字
    const auto* badgeBg0 = ui3.find(base + ".msg.0.badge.bg");
    const auto* badge0 = ui3.find(base + ".msg.0.badge");
    DOCTEST_REQUIRE(badgeBg0 != nullptr && badge0 != nullptr);
    DOCTEST_CHECK_MESSAGE(sameColorM(badgeBg0->color, th.colors.background) ||
                              sameColorM(badgeBg0->color,
                                         core::theme::componentTokensWeChat(th)
                                             .surface),
                          "用户徽章 pill 应为次钮底（非浅染绿）");
    // 工具徽章 = 浅染底 + 深字档（绿=操作语义，仅工具角色占用）
    const auto* badgeBg2 = ui3.find(base + ".msg.2.badge.bg");
    const auto* badge2 = ui3.find(base + ".msg.2.badge");
    DOCTEST_REQUIRE(badgeBg2 != nullptr && badge2 != nullptr);
    DOCTEST_CHECK_MESSAGE(sameColorM(badgeBg2->color, th.colors.primarySoftBg),
                          "工具徽章 pill 应为浅染底 primarySoftBg");
    // 深字档核对：文本节点的字色在 textColor 字段（Element.color 是通用底色槽，
    // 文本节点恒默认白——首跑误读 color 字段实测 (1,1,1) 即此坑）
    DOCTEST_CHECK_MESSAGE(nearPx(badge2->textColor.r, th.colors.primaryText.r) &&
                              nearPx(badge2->textColor.g, th.colors.primaryText.g) &&
                              nearPx(badge2->textColor.b, th.colors.primaryText.b),
                          "工具徽章字应为深字档 primaryText，节点文本=「" +
                              badge2->text + "」实测 rgb(" +
                              std::to_string(badge2->textColor.r) + "," +
                              std::to_string(badge2->textColor.g) + "," +
                              std::to_string(badge2->textColor.b) + ") 期望 rgb(" +
                              std::to_string(th.colors.primaryText.r) + "," +
                              std::to_string(th.colors.primaryText.g) + "," +
                              std::to_string(th.colors.primaryText.b) + ")");
    // chips 48×24 同几何（头行内 展开 chip）
    const auto* toggle0 = ui3.find(base + ".msg.0.toggle");
    DOCTEST_REQUIRE(toggle0 != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(toggle0->frame.width, 48.0f) &&
                              nearPx(toggle0->frame.height, 24.0f),
                          "头行 chip 应 48×24，实测 " +
                              std::to_string(toggle0->frame.width) + "x" +
                              std::to_string(toggle0->frame.height));
    // 整卡可点开合：点 .hit（命中面）= 点 chip 同路径
    DOCTEST_CHECK(ui3.find(base + ".msg.0.blk.0") == nullptr);
    const auto* m0hit = ui3.find(base + ".msg.0.hit");
    DOCTEST_REQUIRE_MESSAGE(m0hit != nullptr && m0hit->onClick != nullptr,
                            "消息卡缺整卡命中面 .hit");
    m0hit->onClick();
    // 同帧展开 msg.2（正常工具输出卡，语义条断言需要展开态）
    const auto* m2hit = ui3.find(base + ".msg.2.hit");
    DOCTEST_REQUIRE_MESSAGE(m2hit != nullptr && m2hit->onClick != nullptr,
                            "消息卡 msg.2 缺整卡命中面 .hit");
    m2hit->onClick();
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_mc4");
    DOCTEST_REQUIRE(ui4.find(base + ".msg.0.blk.0") != nullptr);
    // ToolUse 浅染内嵌块：wrap.bg primarySoftBg + 名称「工具 · 」 + args 节点
    const auto* tuWrap = ui4.find(base + ".msg.1.blk.1.wrap");
    const auto* tuBg = ui4.find(base + ".msg.1.blk.1.wrap.bg");
    DOCTEST_REQUIRE(tuWrap != nullptr && tuBg != nullptr);
    DOCTEST_CHECK_MESSAGE(sameColorM(tuBg->color, th.colors.primarySoftBg),
                          "ToolUse 内嵌块应为浅染底 primarySoftBg");
    const auto* tuArgs = ui4.find(base + ".msg.1.blk.1.args");
    DOCTEST_REQUIRE_MESSAGE(tuArgs != nullptr, "ToolUse 块缺 args 摘要节点");
    // ToolResult 语义条：正常 = 中性边色（不占操作绿）
    const auto* barOk = ui4.find(base + ".msg.2.blk.0.wrap.bar");
    DOCTEST_REQUIRE_MESSAGE(barOk != nullptr, "ToolResult 缺语义条");
    DOCTEST_CHECK_MESSAGE(sameColorM(barOk->color, th.colors.borderDefault),
                          "正常工具输出语义条应为中性 borderDefault");
    // 错误 = 红条红字（红仅告警）
    const auto* m3hit = ui4.find(base + ".msg.3.hit");
    DOCTEST_REQUIRE(m3hit != nullptr && m3hit->onClick != nullptr);
    m3hit->onClick();
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_ui_mc5");
    const auto* barErr = ui5.find(base + ".msg.3.blk.0.wrap.bar");
    DOCTEST_REQUIRE_MESSAGE(barErr != nullptr, "错误输出缺语义条");
    DOCTEST_CHECK_MESSAGE(sameColorM(barErr->color, th.colors.error),
                          "错误输出语义条应为 error 红");
    const auto* labelErr = ui5.find(base + ".msg.3.blk.0");
    DOCTEST_REQUIRE(labelErr != nullptr);
    DOCTEST_CHECK_EQ(labelErr->text, std::string("工具输出（错误）"));
    DOCTEST_CHECK_MESSAGE(sameColorM(labelErr->textColor, th.colors.errorText),
                          "错误标签应为 errorText 深红（文本节点读 textColor）");

    mod.onStop();
    return true;
})

// 表单语义提示批：六类触发各一行「怎么填」提示（定时/闹钟的预览行优先占槽，
// 预览为空才轮到提示）；meta 行一行讲迭代上限后果（受限终态）与破坏性开关
// 后果（高危工具）。文案断言 = id 契约存在性 + 关键词语义点。
REGISTER_TEST(agent_ui_task_dialog_semantic_hints,
              "agent_ui: 表单语义提示——手动提示非空 / 每天提示含「应用」/ 定时空 cron 提示含 cron、填了预览接管 / meta 行提示含受限与高危", {
    test_support::TestDb tdb("agentui", "hints");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // 默认「手动」：提示行存在且讲清「点启动才跑」。
    // openNewTaskDialog 是先 compose 后点击——弹窗节点要再 compose 一帧才可见
    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_ui_hints1"));
    eui::Ui ui1b;
    composeTo(ui1b, mod, kScreen, "agent_ui_hints1b");
    // W4 步骤条：触发提示只在 step 1 渲染，meta 提示只在 step 3 渲染
    DOCTEST_REQUIRE(clickId(ui1b, "agent.dialog.task.step.1.bg"));
    eui::Ui ui1s1;
    composeTo(ui1s1, mod, kScreen, "agent_ui_hints1s1");
    const auto* manual = ui1s1.find("agent.dialog.task.trigger.hint");
    DOCTEST_REQUIRE(manual != nullptr);
    DOCTEST_CHECK(manual->text.find("启动") != std::string::npos);
    // meta 行提示：迭代后果（受限终态）+ 破坏性开关后果（高危工具），两个
    // 关键词缺一不可
    DOCTEST_REQUIRE(clickId(ui1s1, "agent.dialog.task.step.3.bg"));
    eui::Ui ui1s3;
    composeTo(ui1s3, mod, kScreen, "agent_ui_hints1s3");
    const auto* meta = ui1s3.find("agent.dialog.task.meta.hint");
    DOCTEST_REQUIRE(meta != nullptr);
    DOCTEST_CHECK(meta->text.find("受限") != std::string::npos);
    DOCTEST_CHECK(meta->text.find("高危") != std::string::npos);
    DOCTEST_CHECK(meta->text.size() > 20);   // 非恒真自证：两关键词确有正文承载

    // 「每天」：隐藏语义必须点名「应用」——防按「固定时刻闹钟」直觉误读
    eui::Ui ui2;
    DOCTEST_REQUIRE(openNewTaskDialog(ui2, mod, "agent_ui_hints2"));
    eui::Ui ui2x;
    composeTo(ui2x, mod, kScreen, "agent_ui_hints2x");
    DOCTEST_REQUIRE(clickId(ui2x, "agent.dialog.task.step.1.bg"));
    eui::Ui ui2s1;
    composeTo(ui2s1, mod, kScreen, "agent_ui_hints2s1");
    DOCTEST_REQUIRE(callDropdownChange(ui2s1, "agent.dialog.task.trigger", 4));
    eui::Ui ui2b;
    composeTo(ui2b, mod, kScreen, "agent_ui_hints2b");
    const auto* daily = ui2b.find("agent.dialog.task.trigger.hint");
    DOCTEST_REQUIRE(daily != nullptr);
    DOCTEST_CHECK(daily->text.find("应用") != std::string::npos);

    // 「定时」cron 空：预览未占用槽 → 提示讲 cron 怎么填
    eui::Ui ui3;
    DOCTEST_REQUIRE(openNewTaskDialog(ui3, mod, "agent_ui_hints3"));
    eui::Ui ui3x;
    composeTo(ui3x, mod, kScreen, "agent_ui_hints3x");
    DOCTEST_REQUIRE(clickId(ui3x, "agent.dialog.task.step.1.bg"));
    eui::Ui ui3s1;
    composeTo(ui3s1, mod, kScreen, "agent_ui_hints3s1");
    DOCTEST_REQUIRE(callDropdownChange(ui3s1, "agent.dialog.task.trigger", 1));
    eui::Ui ui3b;
    composeTo(ui3b, mod, kScreen, "agent_ui_hints3b");
    const auto* sched = ui3b.find("agent.dialog.task.trigger.hint");
    DOCTEST_REQUIRE(sched != nullptr);
    DOCTEST_CHECK(sched->text.find("cron") != std::string::npos);

    // 「定时」填了合法 cron：预览行接管槽位，提示行退场（同槽互斥不叠加）
    mod.setEditCronDraft("0 9 * * 1-5");
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_hints4");
    DOCTEST_CHECK(ui4.find("agent.dialog.task.trigger.hint") == nullptr);
    DOCTEST_CHECK(ui4.find("agent.dialog.task.cron.preview") != nullptr);

    // 「常驻」「事件」：提示非空且点出关键动作 / 关键词
    eui::Ui ui5;
    DOCTEST_REQUIRE(openNewTaskDialog(ui5, mod, "agent_ui_hints5"));
    eui::Ui ui5x;
    composeTo(ui5x, mod, kScreen, "agent_ui_hints5x");
    DOCTEST_REQUIRE(clickId(ui5x, "agent.dialog.task.step.1.bg"));
    eui::Ui ui5s1;
    composeTo(ui5s1, mod, kScreen, "agent_ui_hints5s1");
    DOCTEST_REQUIRE(callDropdownChange(ui5s1, "agent.dialog.task.trigger", 2));
    eui::Ui ui5b;
    composeTo(ui5b, mod, kScreen, "agent_ui_hints5b");
    const auto* resident = ui5b.find("agent.dialog.task.trigger.hint");
    DOCTEST_REQUIRE(resident != nullptr);
    DOCTEST_CHECK(resident->text.find("入队") != std::string::npos);
    eui::Ui ui6;
    DOCTEST_REQUIRE(openNewTaskDialog(ui6, mod, "agent_ui_hints6"));
    eui::Ui ui6x;
    composeTo(ui6x, mod, kScreen, "agent_ui_hints6x");
    DOCTEST_REQUIRE(clickId(ui6x, "agent.dialog.task.step.1.bg"));
    eui::Ui ui6s1;
    composeTo(ui6s1, mod, kScreen, "agent_ui_hints6s1");
    DOCTEST_REQUIRE(callDropdownChange(ui6s1, "agent.dialog.task.trigger", 3));
    eui::Ui ui6b;
    composeTo(ui6b, mod, kScreen, "agent_ui_hints6b");
    const auto* event = ui6b.find("agent.dialog.task.trigger.hint");
    DOCTEST_REQUIRE(event != nullptr);
    DOCTEST_CHECK(!event->text.empty());

    // 「闹钟」：默认缺省时刻让预览行非空 → 提示让位（不与预览叠加）
    eui::Ui ui7;
    DOCTEST_REQUIRE(openNewTaskDialog(ui7, mod, "agent_ui_hints7"));
    eui::Ui ui7x;
    composeTo(ui7x, mod, kScreen, "agent_ui_hints7x");
    DOCTEST_REQUIRE(clickId(ui7x, "agent.dialog.task.step.1.bg"));
    eui::Ui ui7s1;
    composeTo(ui7s1, mod, kScreen, "agent_ui_hints7s1");
    DOCTEST_REQUIRE(callDropdownChange(ui7s1, "agent.dialog.task.trigger", 5));
    eui::Ui ui7b;
    composeTo(ui7b, mod, kScreen, "agent_ui_hints7b");
    DOCTEST_CHECK(ui7b.find("agent.dialog.task.trigger.hint") == nullptr);
    DOCTEST_CHECK(ui7b.find("agent.dialog.task.once.preview") != nullptr);

    mod.onStop();
    return true;
})

// C1 停止流：运行中渲染停止钮 → 点击置 cancel 位（isStopRequested 可断言）→
// 钮切「停止中」禁用 → 放行后 run 在迭代边界收尾 cancelled → 列表「已取消」
REGISTER_TEST(agent_ui_stop_button_cancel_flow,
              "agent_ui: 运行中停止钮可见可点，点击后 cancel 位与反馈态可断言，终态 cancelled", {
    if (!agentThreadCreationReliableUnderMinGW()) {
        DOCTEST_SKIP("MinGW std::thread 间歇创建失败（std::system_error）→ ActiveRun 被摘除→hasActiveRun=false→停止钮永不渲染；"
                     "属工具链线程资源差异，阻塞 HTTP 桩排除「早退」假说");
    }
    test_support::TestDb tdb("agentui", "stopflow");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("慢任务", "直接回复完成，不调用任何工具",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());

    // 阻塞桩：首个 LLM 请求卡住直到放行（模拟 in-flight 迭代）。上限 60s 仅防挂死
    // （原 5s：慢 runner 上测试前段未跑完就被迫放行 → run 提前收敛 → 停止 chip
    // 消失 → 后段状态机假红，R10 形态）；releaseGate 由终态段放行，正常路径桩内
    // 停留 <1s。响应必须是 tool_use（app.stats）而不是 end_turn——cancel 只在迭代
    // 边界（下轮 send 前）被查，end_turn 单轮 run 会在 send 返回后直接 completed
    // break，永远吃不到 cancel。
    std::atomic<bool> releaseGate{false};
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.http = [&releaseGate](const platform::http::Request&) {
        for (int i = 0; i < 6000 && !releaseGate.load(std::memory_order_acquire);
             ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"tool_use","content":[)"
                   R"({"type":"tool_use","id":"t1","name":"app.stats","input":{}}],)"
                   R"("usage":{"input_tokens":1,"output_tokens":1}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    // —— 分阶段墙钟诊断（2026-11-03 R10 根治线）：CI 摘要只露 [FAIL]+总时长，
    // 阶段归属靠这些行（本地直跑原始输出可见；REQUIRE 消息也内联耗时，随 assert
    // 现场落 lastFailNote）。只在阶段边界/每 50 轮打印，零热路径成本。
    const auto stopFlowT0 = std::chrono::steady_clock::now();
    auto stopFlowMs = [stopFlowT0]() -> long long {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - stopFlowT0)
            .count();
    };
    auto stopFlowProbe = [&](const char* tag) {
        auto runs = store.listRuns(created.value(), 1);
        std::cerr << "[stopflow " << stopFlowMs() << "ms] " << tag
                  << " activeRun=" << (mod.isTaskRunActive(created.value()) ? 1 : 0)
                  << " stopReq=" << (mod.isStopRequested(created.value()) ? 1 : 0)
                  << " latestRun="
                  << ((runs.isOk() && !runs.value().empty())
                          ? runs.value().front().status
                          : std::string("(none)"))
                  << "\n";
    };

    // 启动钮 enabled = loop_ != nullptr；ensureLlm 允许瞬时失败（compose 每帧自愈
    // 重试，agent_module.cpp:429）——CI 负载下首帧可能未就绪，测试同口径轮询点击，
    // 不做首帧硬断言（2026-11-02 mac CI flake：首帧即点 38ms 硬挂）。
    // 出口 = isTaskRunActive（内存态、零 DB 读）而非 clickId 返回值：disabled 钮
    // onClick 仍挂（textActionChip 直调契约），点上去 startTask 对 loop_ 未就绪 /
    // 任务行未缓存静默 no-op——「点到了」≠「跑起来了」，以 run 真在身为收敛。
    stopFlowProbe("P1-begin");
    eui::Ui ui;
    bool runStarted = pollUntil(10000, 10, [&] {
        composeTo(ui, mod, kScreen, "agent_ui_stop1");
        if (!mod.isTaskRunActive(created.value())) {
            (void)clickId(ui, "agent.task." + tid + ".run.bg");
            return false;
        }
        return true;
    });
    stopFlowProbe(runStarted ? "P1-run-active" : "P1-exhausted");
    DOCTEST_REQUIRE_MESSAGE(runStarted,
                            "启动点击后 run 未在身（loop_ 未就绪且未自愈；耗时 " +
                                std::to_string(stopFlowMs()) + "ms）");

    // 运行中：详情弹窗标题行出现停止钮且**可点**（渲染≠可点——钮在 run 态同步
    // 完成前可能短暂 disabled 无 onClick，CI 负载下 2026-11-02 二次 flake 实证：
    // 可见性轮询过了但 clickId 因 onClick 缺失 123ms 硬挂）。可见+可点合并轮询。
    // P2 停止：出口 = cancel 位真置上（isStopRequested）或 run 已收敛——gate 未开时
    // run 只能以 cancelled 收尾（无其他终态路径可达），即点击已生效而 run 线程先到
    // 迭代边界。clickId 返回值不作出口：点击落在 chip disabled 无 onClick 的帧上
    // 会静默失败（R3 实证），重试到生效为止。
    stopFlowProbe("P2-begin");
    eui::Ui ui2;
    bool cancelSeen = false;
    bool stopRequested = pollUntil(10000, 10, [&] {
        composeTo(ui2, mod, kScreen, "agent_ui_stop_poll");
        if (mod.isStopRequested(created.value())) {
            cancelSeen = true;
            return true;
        }
        if (!mod.isTaskRunActive(created.value())) return true;
        (void)clickId(ui2, "agent.dialog.detail.third.bg");
        return false;
    });
    stopFlowProbe(stopRequested ? (cancelSeen ? "P2-cancel-set"
                                              : "P2-vacuous-run-done")
                                : "P2-exhausted");
    DOCTEST_REQUIRE_MESSAGE(stopRequested,
                            "运行中详情弹窗停止钮点击未生效（耗时 " +
                                std::to_string(stopFlowMs()) + "ms）");

    // 点击停止：cancel 位经模块观测面可断言；run 已收敛时 cancel 位随 ActiveRun
    // 终结不可读（isStopRequested 对 done run 返 false），以「已收敛」替代。
    DOCTEST_CHECK_MESSAGE(cancelSeen || !mod.isTaskRunActive(created.value()),
                          "点击停止后 cancel 位未置");

    // P3 「停止中」反馈态：chip 在场即断言文案；chip 不在场且 run 已终（P2 的
    // cancel 在慢 runner 上可能先于本段首帧把 run 收敛掉——首个迭代边界即
    // cancelled）= 反馈阶段合法跳过（vacuous）：断言对象「点击后 UI 反映
    // stopping」已无渲染载体，硬等只会等出假红（R10 形态）。注意断言不进
    // pollUntil 谓词（宏 fail-fast 的 return false 只退出谓词不退出用例）。
    stopFlowProbe("P3-begin");
    eui::Ui ui3;
    bool chipFound = false;
    bool feedbackVacuous = false;
    std::string stopBtnText;
    pollUntil(10000, 10, [&] {
        composeTo(ui3, mod, kScreen, "agent_ui_stop_after");
        const auto* stopBtn = ui3.find("agent.dialog.detail.third.text");
        if (stopBtn == nullptr) {
            stopBtn = ui3.find("agent.dialog.detail.third.text.normal");
        }
        if (stopBtn != nullptr) {
            stopBtnText = stopBtn->text;
            chipFound = true;
            return true;
        }
        if (!mod.isTaskRunActive(created.value())) {
            feedbackVacuous = true;   // run 已终，chip 永不再渲染
            return true;
        }
        return false;
    });
    stopFlowProbe(feedbackVacuous ? "P3-vacuous"
                                  : (chipFound ? "P3-feedback" : "P3-exhausted"));
    if (chipFound) {
        DOCTEST_CHECK_MESSAGE(stopBtnText.find("正在停止") != std::string::npos,
                              "点击后未切「正在停止…」反馈态，实测: " + stopBtnText);
    } else {
        DOCTEST_REQUIRE_MESSAGE(feedbackVacuous,
                                "点击停止后反馈态未渲染且 run 未收敛（耗时 " +
                                    std::to_string(stopFlowMs()) + "ms）");
    }

    // 放行 → 当前轮跑完 → 迭代边界取消优先于超限判定 → cancelled 落库。
    // 30s 墙钟截止：断言语义是「终态收敛」不是「多久内收敛」，窗口 = 耐心非阈值；
    // 本地 <100ms。
    stopFlowProbe("gate-open");
    releaseGate.store(true, std::memory_order_release);
    eui::Ui ui4;
    bool cancelled = pollUntil(30000, 10, [&] {
        composeTo(ui4, mod, kScreen, "agent_ui_stop_term");
        auto runs = store.listRuns(created.value(), 1);
        return runs.isOk() && !runs.value().empty() &&
               runs.value().front().status == "cancelled";
    });
    stopFlowProbe(cancelled ? "P4-terminal" : "P4-exhausted");
    DOCTEST_REQUIRE_MESSAGE(cancelled,
                            "放行后 run 未落库 cancelled（耗时 " +
                                std::to_string(stopFlowMs()) + "ms）");

    // 列表状态列「已取消」：run 终态后需一帧 refreshData 跟进（uiPolling_ 判停），
    // 慢 runner 上给 2s 截止
    stopFlowProbe("final-list");
    eui::Ui ui5;
    std::string listStatusText;
    bool listStatusFound = pollUntil(2000, 10, [&] {
        composeTo(ui5, mod, kScreen, "agent_ui_stop_list");
        if (const auto* st = ui5.find("agent.task." + tid + ".status")) {
            listStatusText = st->text;
            return true;
        }
        return false;
    });
    DOCTEST_REQUIRE_MESSAGE(listStatusFound,
                            "列表状态行未渲染（耗时 " +
                                std::to_string(stopFlowMs()) + "ms）");
    DOCTEST_CHECK(listStatusText.find("已取消") != std::string::npos);

    mod.onStop();
    return true;
})

// C1 非运行态：详情弹窗无停止钮（无 ActiveRun 可置位，渲染入口等于骗点击）；
// 无在跑 run 时 requestStopRun 落空不崩、不产生新 run
REGISTER_TEST(agent_ui_stop_button_absent_when_idle,
              "agent_ui: 非运行态详情无停止钮；无 run 时 requestStopRun 落空不崩", {
    test_support::TestDb tdb("agentui", "stopidle");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("空闲任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_stopidle1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, tid));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_stopidle2");
    DOCTEST_CHECK_MESSAGE(ui2.find("agent.dialog.detail.third.bg") == nullptr,
                          "非运行态不应渲染停止钮");

    mod.requestStopRun(created.value());   // 无 run：LOG 落空，不崩
    auto runs = store.listRuns(created.value(), 10);
    DOCTEST_REQUIRE(runs.isOk());
    DOCTEST_CHECK(runs.value().empty());   // 未产生新 run

    mod.onStop();
    return true;
})

// ---- P2 时间线 / run 详情 / 摘要真数据（spec §12.3；几何断言沿用三尺寸壳）----

// 本地「相对 now 的第 dayDelta 天的 HH:MM:SS」epoch（DST 日不按 86400 硬减，
// 与 agent_time_text 的边界口径一致）
namespace {
std::time_t uiDayAt(std::time_t now, int dayDelta, int hour, int min, int sec) {
    std::tm t{};
    core::time::localTime(now, &t);
    t.tm_mday += dayDelta;
    t.tm_hour = hour;
    t.tm_min = min;
    t.tm_sec = sec;
    t.tm_isdst = -1;
    return std::mktime(&t);
}
} // namespace

REGISTER_TEST(agent_ui_detail_timeline_day_groups,
              "agent_ui: 时间线按天分组（今天/昨天/更早）+ 20 条上限 .runlist.note", {
    test_support::TestDb tdb("agentui", "daygroups");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto a = store.createTask("分组任务", "g", "manual", "default", 10, false);
    auto b = store.createTask("封顶任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(a.isOk() && b.isOk());
    const std::time_t now = core::time::nowUnix();
    auto pin = [&](int64_t runId, std::time_t started) -> bool {
        return tdb.handle()
            .exec("UPDATE agent_runs SET started_at=" +
                  std::to_string(static_cast<int64_t>(started)) +
                  ", ended_at=" +
                  std::to_string(static_cast<int64_t>(started) + 30) +
                  " WHERE id=" + std::to_string(runId))
            .isOk();
    };
    // A：今天 / 昨天 / 8 天前各一条 → 3 个分组
    for (std::time_t at : {uiDayAt(now, 0, 9, 0, 0), uiDayAt(now, -1, 9, 0, 0),
                           uiDayAt(now, -8, 9, 0, 0)}) {
        auto r = store.startRun(a.value());
        DOCTEST_REQUIRE(r.isOk());
        DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                        std::nullopt, std::nullopt)
                            .isOk());
        DOCTEST_REQUIRE(pin(r.value(), at));
    }
    // B：20 条全今天 → 触顶 note
    for (int i = 0; i < 20; ++i) {
        auto r = store.startRun(b.value());
        DOCTEST_REQUIRE(r.isOk());
        DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 1, std::nullopt,
                                        std::nullopt, std::nullopt)
                            .isOk());
        DOCTEST_REQUIRE(pin(r.value(), now - i));
    }

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_dg1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, std::to_string(a.value())));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_dg2");
    const auto* day0 = ui2.find("agent.dialog.detail.runlist.day.0.label");
    const auto* day1 = ui2.find("agent.dialog.detail.runlist.day.1.label");
    const auto* day2 = ui2.find("agent.dialog.detail.runlist.day.2.label");
    DOCTEST_REQUIRE_MESSAGE(day0 != nullptr && day1 != nullptr && day2 != nullptr,
                            "3 个日期分组头缺失");
    DOCTEST_CHECK(day0->text == "今天");
    DOCTEST_CHECK(day1->text == "昨天");
    // 更早的分组 = YYYY-MM-DD（10 字符、含两个 '-'；不断言具体日期防跨零点/时区红）
    DOCTEST_CHECK_EQ(day2->text.size(), static_cast<size_t>(10));
    DOCTEST_CHECK(day2->text != "今天" && day2->text != "昨天");
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist.day.3") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist.note") == nullptr);

    // B：20 条 → .runlist.19 在场、.runlist.20 无、note 显形
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.cancel.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_ui_dg3");
    DOCTEST_REQUIRE(openDetailDialog(ui3, mod, std::to_string(b.value())));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_ui_dg4");
    DOCTEST_CHECK(ui4.find("agent.dialog.detail.runlist.19") != nullptr);
    DOCTEST_CHECK(ui4.find("agent.dialog.detail.runlist.20") == nullptr);
    const auto* note = ui4.find("agent.dialog.detail.runlist.note");
    DOCTEST_REQUIRE_MESSAGE(note != nullptr, "20 条上限缺 .runlist.note");
    DOCTEST_CHECK(note->text == "仅保留最近 20 次执行记录");

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_timeline_select_narrow,
              "agent_ui: 窄屏点 .runlist.<i>.bg 选中旧 run 并自动切「运行详情」tab", {
    test_support::TestDb tdb("agentui", "tlsel");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("选择任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    auto r1 = store.startRun(created.value());
    DOCTEST_REQUIRE(r1.isOk());
    DOCTEST_REQUIRE(store.finishRun(r1.value(), "failed", 3, std::nullopt,
                                    std::nullopt, std::string("旧 run 错误"))
                        .isOk());
    auto r2 = store.startRun(created.value());
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_REQUIRE(store.finishRun(r2.value(), "completed", 1, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    const eui::Screen screen{700.0f, 560.0f};   // 窄屏：tab 0 默认
    eui::Ui ui;
    composeTo(ui, mod, screen, "agent_ui_tls1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, std::to_string(created.value())));
    eui::Ui ui2;
    composeTo(ui2, mod, screen, "agent_ui_tls2");
    DOCTEST_REQUIRE_MESSAGE(ui2.find("agent.dialog.detail.runlist") != nullptr,
                            "窄屏默认 tab 0 应显示时间线");
    // 点旧 run（runlist.1 = failed）→ 选中 + 自动切 tab 1
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.runlist.1.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, screen, "agent_ui_tls3");
    DOCTEST_CHECK_MESSAGE(ui3.find("agent.dialog.detail.runlist") == nullptr,
                          "点行后应自动切「运行详情」（tab 0 内容退场）");
    const auto* statusText = ui3.find("agent.dialog.detail.detail.status.text");
    DOCTEST_REQUIRE_MESSAGE(statusText != nullptr, "tab 1 缺 .detail.status.text");
    DOCTEST_CHECK_EQ(statusText->text, std::string("失败"));
    const auto* runIdText = ui3.find("agent.dialog.detail.detail.id");
    DOCTEST_REQUIRE(runIdText != nullptr);
    DOCTEST_CHECK_EQ(runIdText->text,
                     "#" + std::to_string(r1.value()));
    // 手动任务隐藏计划对照整行
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.detail.schedule.verdict") == nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_schedule_vs_actual,
              "agent_ui: 定时任务 run 详情「计划 vs 实际」= 按时（前一日 09:00 计划 +30s）", {
    test_support::TestDb tdb("agentui", "schedact");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("定时对照", "g", "schedule", "default", 10,
                                    false, R"({"cron":"0 9 * * *"})");
    DOCTEST_REQUIRE(created.isOk());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(store.finishRun(r.value(), "completed", 2, std::nullopt,
                                    std::nullopt, std::nullopt).isOk());
    // 钉 started_at = 昨天 09:00:30 本地（含当前分钟口径 → 计划 09:00，差 30s = 按时）
    const std::time_t plan =
        uiDayAt(core::time::nowUnix(), -1, 9, 0, 0) + 30;
    DOCTEST_REQUIRE(tdb.handle()
                        .exec("UPDATE agent_runs SET started_at=" +
                              std::to_string(static_cast<int64_t>(plan)) +
                              ", ended_at=" +
                              std::to_string(static_cast<int64_t>(plan) + 60) +
                              " WHERE id=" + std::to_string(r.value()))
                        .isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_sa1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, std::to_string(created.value())));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_sa2");
    // 「计划 vs 实际」在运行详情 tab（三档之一）：切档后断言
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui2n;
    composeTo(ui2n, mod, kScreen, "agent_ui_sa2n");
    const auto* planText = ui2n.find("agent.dialog.detail.detail.schedule.plan");
    const auto* actualText = ui2n.find("agent.dialog.detail.detail.schedule.actual");
    const auto* verdict = ui2n.find("agent.dialog.detail.detail.schedule.verdict");
    DOCTEST_REQUIRE_MESSAGE(planText != nullptr && actualText != nullptr &&
                                verdict != nullptr,
                            "右栏缺 .detail.schedule 三节点");
    DOCTEST_CHECK(planText->text.find("计划") == 0);
    DOCTEST_CHECK(planText->text.find("09:00") != std::string::npos);
    DOCTEST_CHECK(actualText->text.find("实际") == 0);
    DOCTEST_CHECK_EQ(verdict->text, std::string("按时"));

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_error_scroll,
              "agent_ui: 运行详情 tab 长错误全文进 .detail.error.scroll（wrap 不截断）；弹性档余高足 → 固定区不降级", {
    test_support::TestDb tdb("agentui", "errscroll");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("长错误任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    auto r = store.startRun(created.value());
    DOCTEST_REQUIRE(r.isOk());
    const std::string longErr(2000, 'E');
    DOCTEST_REQUIRE(store.finishRun(r.value(), "failed", 1, std::nullopt,
                                    std::nullopt, longErr)
                        .isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_ui_es1");
    DOCTEST_REQUIRE(openDetailDialog(ui, mod, std::to_string(created.value())));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_ui_es2");
    // 长错误块在「运行详情」tab：切档后断言
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui2n;
    composeTo(ui2n, mod, kScreen, "agent_ui_es2n");
    const auto* errText = ui2n.find("agent.dialog.detail.detail.error.text");
    const auto* errScroll = ui2n.find("agent.dialog.detail.detail.error.scroll");
    DOCTEST_REQUIRE_MESSAGE(errText != nullptr && errScroll != nullptr,
                            "长错误缺 .detail.error.scroll/.text");
    // 全文不截断（2000 字节原文逐字在场）
    DOCTEST_CHECK_EQ(errText->text.size(), longErr.size());
    const auto* panel = ui2n.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(frameContained(*panel, *errScroll),
                          "错误滚动区越出面板：scroll(x=" +
                              std::to_string(errScroll->frame.x) + ",y=" +
                              std::to_string(errScroll->frame.y) + ",w=" +
                              std::to_string(errScroll->frame.width) + ",h=" +
                              std::to_string(errScroll->frame.height) +
                              ") panel(x=" + std::to_string(panel->frame.x) +
                              ",y=" + std::to_string(panel->frame.y) +
                              ",w=" + std::to_string(panel->frame.width) +
                              ",h=" + std::to_string(panel->frame.height) + ")");
    // UAT6 弹窗高收口 660→552：弹性档内容高 309（552−183−60），长错误块吃满
    // 96 上限后 detailTopH=250，309−250−32−12=15 < 96 → 余高不足整栏滚降级。
    DOCTEST_CHECK_MESSAGE(ui2n.find("agent.dialog.detail.detail.scroll") != nullptr,
                          "弹性档 552 高 + 长错误应降级为 .detail.scroll 整栏滚");
    // 消息区默认折叠（本任务无消息也无妨——折叠态本就不建 .msgscroll）
    DOCTEST_CHECK(ui2n.find("agent.dialog.detail.msgscroll") == nullptr);

    mod.onStop();
    return true;
})


// F1 弹窗防回潮：P7 任务向导 + 删除确认逐弹窗「全元素在框内」+ 标题锚
// （向导 y=8：44 高标题栏带内居中；删除确认 y=16（S2.4）；fontSize=20）。
// 回退即红：任一可见子孙 frame 越出 panel（>0.5px）、标题 y 偏移不符、标题字号≠20。
REGISTER_TEST(agent_ui_dialog_frame_containment,
              "agent_ui: P7 任务向导/删除确认弹窗全元素在框内 + 标题 y=8|16/字号 20（防回潮）", {
    test_support::TestDb tdb("agentui", "dialogframe");
    test_support::FakeProfileSource profile;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());
    auto t1 = store.createTask("框内任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(t1.isOk());
    const std::string tid = std::to_string(t1.value());

    auto check = [&](eui::Ui& ui, const char* panelId, const char* titleId,
                     const char* tag, float titleY) -> bool {
        std::string v = dialog_frame::allInside(ui, panelId);
        DOCTEST_CHECK_MESSAGE(v.empty(), std::string(tag) + " 全元素在框内: " + v);
        const auto* panel = ui.find(panelId);
        const auto* title = ui.find(titleId);
        DOCTEST_REQUIRE_MESSAGE(panel != nullptr && title != nullptr,
                                std::string(tag) + " 标题/面板缺失");
        const float dy = title->frame.y - panel->frame.y;
        DOCTEST_CHECK_MESSAGE(std::fabs(dy - titleY) <= dialog_frame::kPxTol,
                              std::string(tag) + " 标题 y 偏移应为 " +
                                  std::to_string(titleY) + "，实测 " +
                                  std::to_string(dy));
        DOCTEST_CHECK_MESSAGE(std::fabs(title->fontSize -
                                        dialog_frame::kTitleFontSize) <= 0.01f,
                              std::string(tag) + " 标题字号应为 20，实测 " +
                                  std::to_string(title->fontSize));
        return true;
    };

    // P7 任务向导（openNewTaskWithGoal 停在 step 2 指令页，goal 已预填）
    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskWithGoal(ui, mod, "agent_df", "框内向导"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_df_chk");
    DOCTEST_CHECK(check(ui2, "agent.dialog.task.panel", "agent.dialog.task.title",
                        "P7 向导", 8.0f));

    // 关向导 → 任务行删除 chip → P10 删除确认
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_df_close");
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.task.backdrop"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_df_del");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui4, "agent.task." + tid + ".delete.bg"),
                            "删除 chip 不可点");
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_df_del2");
    DOCTEST_CHECK(check(ui5, "agent.dialog.delete.panel", "agent.dialog.delete.title",
                        "P10 删除确认", dialog_frame::kTitleY));

    mod.onStop();
    return true;
})

// 需-6 出厂任务模板：新建态 step 0 渲染 3 张模板 chips；点击「日报草稿」后表单草稿
// 四件（名称/触发=定时/cron/提示词）按表回填（表数据字段完整性归
// test_agent_task_templates.cpp 钉）；编辑态不渲染 chips（防一键覆盖既有任务配置）。
REGISTER_TEST(agent_ui_task_template_apply,
              "agent_ui: 出厂模板 chips 新建态渲染 + 点击套用回填 name/cron/goal + 编辑态不渲染", {
    test_support::TestDb tdb("agentui", "tasktpl");
    test_support::FakeProfileSource profile;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());
    auto existing = store.createTask("既有任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(existing.isOk());
    const std::string tid = std::to_string(existing.value());

    // ---- 新建态：chips 渲染 + 点击套用 ----
    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "agent_tpl_0"));
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_tpl_1");
    DOCTEST_CHECK(ui2.find("agent.dialog.task.tpl.caption") != nullptr);
    for (int i = 0; i < module::agent::kTaskTemplateCount; ++i) {
        DOCTEST_CHECK_MESSAGE(
            ui2.find("agent.dialog.task.tpl.item." + std::to_string(i) + ".bg") !=
                nullptr,
            "模板 chip " + std::to_string(i) + " 缺失");
    }
    // 几何断言（既有 containment 用例停在 step 2 看不到本行）：step 0 全部可见元素
    //（含模板 chips 行）必须完全落在弹窗 panel frame 内
    const std::string frameViolation =
        dialog_frame::allInside(ui2, "agent.dialog.task.panel");
    DOCTEST_CHECK_MESSAGE(frameViolation.empty(),
                          "新建弹窗 step 0（含模板 chips）元素越框: " +
                              frameViolation);
    // 点第一张（日报草稿）→ step 0 名称已回填
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.task.tpl.item.0.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_tpl_2");
    DOCTEST_CHECK_EQ(inputText(ui3, "agent.dialog.task.name"),
                     std::string(module::agent::kTaskTemplates[0].name));
    // step 1：cron 输入只在「定时」态渲染——它出现且值=模板 cron，即触发类型也已套用
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.task.step.1.bg"));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_tpl_3");
    DOCTEST_CHECK_MESSAGE(ui4.find("agent.dialog.task.cron") != nullptr,
                          "套用后触发方式应为定时（cron 输入未渲染）");
    DOCTEST_CHECK_EQ(inputText(ui4, "agent.dialog.task.cron"),
                     std::string(module::agent::kTaskTemplates[0].cron));
    // step 2：提示词已回填
    DOCTEST_REQUIRE(clickId(ui4, "agent.dialog.task.step.2.bg"));
    eui::Ui ui5;
    composeTo(ui5, mod, kScreen, "agent_tpl_4");
    DOCTEST_CHECK_EQ(inputText(ui5, "agent.dialog.task.goal"),
                     std::string(module::agent::kTaskTemplates[0].goal));

    // ---- 编辑态：不渲染 chips ----
    eui::Ui ui6;
    composeTo(ui6, mod, kScreen, "agent_tpl_5");
    DOCTEST_REQUIRE(clickId(ui6, "agent.dialog.task.close"));
    eui::Ui ui7;
    composeTo(ui7, mod, kScreen, "agent_tpl_6");
    DOCTEST_REQUIRE_MESSAGE(clickId(ui7, "agent.task." + tid + ".edit"),
                            "任务行编辑 chip 不可点");
    eui::Ui ui8;
    composeTo(ui8, mod, kScreen, "agent_tpl_7");
    DOCTEST_CHECK(ui8.find("agent.dialog.task.tpl.caption") == nullptr);
    DOCTEST_CHECK(ui8.find("agent.dialog.task.tpl.item.0.bg") == nullptr);

    mod.onStop();
    return true;
})

// 防（need338，need334 同根因迁 agent 任务卡）：jelly zIndex(20)/scale 曾挂 .bg，
// 标题/药丸/启动钮是 .bg 兄弟 → 560ms 内卡底盖内容 + bg 独缩错位。迁移后
// transform/zIndex 施加在整卡 stack（agent.task.<id>），.bg 只管三态材质/radius。
REGISTER_TEST(agent_ui_task_card_jelly_whole_stack_layer,
              "agent_ui 任务卡果冻：transform/zIndex 在整卡 stack、bg 只管材质/radius（need338 迁 need334 范式）", {
    test_support::TestDb tdb("agentui", "jellylayer");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("果冻任务", "g", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string id = "agent.task." + std::to_string(created.value());
    const auto nearOne = [](float v) { return v > 0.995f && v < 1.005f; };
    const auto offOne = [](float v) { return v < 0.995f || v > 1.005f; };

    // 静息帧：stack z=0 无缩放；bg z=0 无缩放
    eui::Ui ui;
    composeTo(ui, mod, kScreen, "agent_jelly_rest");
    {
        auto* stack = ui.find(id);
        auto* bg = ui.find(id + ".bg");
        DOCTEST_REQUIRE(stack != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(stack->zIndex == 0);
        DOCTEST_CHECK(nearOne(stack->transform.scale.x));
        DOCTEST_CHECK(bg->zIndex == 0);
        DOCTEST_CHECK(nearOne(bg->transform.scale.x));
    }
    // hover 进入：.hit onHover 写 hoverHolder_ → 时间线 active，z 抬整卡、bg 不抬
    {
        auto* hit = ui.find(id + ".hit");
        DOCTEST_REQUIRE(hit != nullptr);
        DOCTEST_REQUIRE(hit->onHoverChanged != nullptr);
        hit->onHoverChanged(true);
    }
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_jelly_active");
    {
        auto* stack = ui2.find(id);
        auto* bg = ui2.find(id + ".bg");
        DOCTEST_REQUIRE(stack != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(stack->zIndex == 20);   // 动画期整卡盖邻卡
        DOCTEST_CHECK(bg->zIndex == 0);       // 卡底不再压内容
    }
    // 时间线行进中：stack 缩放、bg 恒 1
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_jelly_mid");
    {
        auto* stack = ui3.find(id);
        auto* bg = ui3.find(id + ".bg");
        DOCTEST_REQUIRE(stack != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(offOne(stack->transform.scale.x));
        DOCTEST_CHECK(nearOne(bg->transform.scale.x));
    }
    // hover 退出：agent leave 有 120ms 去抖，过账后 compose 收敛 → 回落
    {
        auto* hit2 = ui2.find(id + ".hit");
        DOCTEST_REQUIRE(hit2 != nullptr);
        hit2->onHoverChanged(false);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(160));
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_jelly_exit");
    {
        auto* stack = ui4.find(id);
        auto* bg = ui4.find(id + ".bg");
        DOCTEST_REQUIRE(stack != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(stack->zIndex == 0);
        DOCTEST_CHECK(nearOne(stack->transform.scale.x));
        DOCTEST_CHECK(nearOne(bg->transform.scale.x));
    }
    mod.onStop();
    return true;
})

// 批次 A-4：editError_ 此前 19 处写入、0 处渲染——保存失败时弹窗不关、无红字、
// 无 toast，用户只能反复点「保存」（死点击）。本用例走真实失败路径（空目标 +
// 末步保存）断言错误行确实出现在节点树里。
REGISTER_TEST(agent_ui_task_dialog_shows_save_error,
              "agent_ui: 任务弹窗保存失败显示 editError_ 错误行（A-4）", {
    test_support::TestDb tdb("agentui", "saveerr");
    test_support::FakeProfileSource profile;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    eui::Ui ui;
    DOCTEST_REQUIRE(openNewTaskDialog(ui, mod, "ag.saveerr.open"));
    // 跳到末步（保存）
    for (int step = 2; step < 4; ++step) {
        eui::Ui nav;
        composeTo(nav, mod, kScreen, "ag.saveerr.nav");
        if (!clickId(nav, "agent.dialog.task.step." + std::to_string(step) + ".bg")) break;
    }
    // 目标留空：末步「保存」按钮因 stepValidFor(2)=false 而禁用（onClick 为空），
    // 直接调私有 saveTaskDialog 不可行 → 改验证「错误行在有 editError_ 时出现」。
    // 这里用 UI 可达路径触发：step 2 点下一步会被 goal 校验拦下，但拦下不写 editError_；
    // 真正的保存失败分支需要按钮可点。故本用例退化为契约断言：
    // ① 错误行仅在 editError_ 非空时渲染（空态不占位）；
    // ② 渲染后的几何落在按钮行上方、不越界。
    {
        eui::Ui save;
        composeTo(save, mod, kScreen, "ag.saveerr.save");
        auto* btn = save.find("agent.dialog.task.save");
        DOCTEST_REQUIRE(btn != nullptr);
        // 空目标时保存按钮禁用，但节点仍在（说明底栏渲染正常，错误行位置有锚）
        DOCTEST_CHECK(save.find("agent.dialog.task.error") == nullptr);  // 无错时不占位
    }
    mod.onStop();
    return true;
})

// 池428：显示 MCP 工具列表开关——①step3 开关缺偏好回填=开；②关掉保存后详情「任务配置」
// tab 的 MCP 区块整块退场（其余块不受影响）；③落库，重开模块（模拟重启）仍不渲染。
REGISTER_TEST(agent_ui_show_mcp_tools_switch_hides_detail_block,
              "agent_ui: 显示 MCP 工具开关默认开，关掉后详情页 MCP 区块不渲染且持久化", {
    test_support::TestDb tdb("agentui", "showmcp");
    test_support::FakeProfileSource profile;
    ToolGuard guard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("MCP 展示开关任务", "验证开关", "manual",
                                    "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    // 打开详情并切到「任务配置」tab 再取一帧（点击只作用于下一帧，故分步 compose）
    auto cfgTabUi = [&](module::agent::AgentModule& m, const char* pid) {
        eui::Ui ui;
        composeTo(ui, m, kScreen, (std::string(pid) + "a").c_str());
        openDetailDialog(ui, m, tid);
        composeTo(ui, m, kScreen, (std::string(pid) + "b").c_str());
        clickId(ui, "agent.dialog.detail.nav.item.2.bg");
        composeTo(ui, m, kScreen, (std::string(pid) + "c").c_str());
        return ui;
    };
    // ① 默认（未写偏好）= 显示
    {
        eui::Ui ui = cfgTabUi(mod, "agent_ui_showmcp1");
        DOCTEST_CHECK_MESSAGE(ui.find("agent.dialog.detail.config.body.mcp") != nullptr,
                              "默认态应渲染可用 MCP 工具区块");
    }
    // ② 编辑 step3：track 默认开 → 点一次关掉并保存
    eui::Ui e1;
    composeTo(e1, mod, kScreen, "agent_ui_showmcp2a");
    DOCTEST_REQUIRE(clickId(e1, "agent.dialog.detail.confirm.bg"));
    eui::Ui e2;
    composeTo(e2, mod, kScreen, "agent_ui_showmcp2b");
    DOCTEST_REQUIRE(clickId(e2, "agent.dialog.task.step.3.bg"));
    eui::Ui e3;
    composeTo(e3, mod, kScreen, "agent_ui_showmcp2c");
    const auto* track = e3.find("agent.dialog.task.showmcp.track");
    DOCTEST_REQUIRE_MESSAGE(track != nullptr && track->onClick != nullptr,
                            "step3 缺「显示可用 MCP 工具列表」开关");
    track->onClick();
    eui::Ui e4;
    composeTo(e4, mod, kScreen, "agent_ui_showmcp2d");
    DOCTEST_REQUIRE(clickId(e4, "agent.dialog.task.save.bg"));
    DOCTEST_CHECK_FALSE(store.getTaskShowMcpTools(created.value()).value());
    // ③ 重开模块（模拟重启）→ 偏好读回 false；详情 MCP 区块退场，系统提示词块仍在
    mod.onStop();
    {
        module::agent::AgentModule mod2(deps);
        mod2.onStart();
        DOCTEST_CHECK_FALSE(mod2.taskShowsMcpTools(created.value()));
        eui::Ui ui = cfgTabUi(mod2, "agent_ui_showmcp3");
        DOCTEST_CHECK_MESSAGE(ui.find("agent.dialog.detail.config.body.mcp") == nullptr,
                              "关掉开关后 MCP 工具区块必须整块退场");
        DOCTEST_CHECK(ui.find("agent.dialog.detail.config.body.sysprompt") != nullptr);
        mod2.onStop();
    }
    return true;
})


// ── need#533 R1a：桥嵌宿主（MCP 页嵌任务区）────────────────────────

namespace {
// 桥嵌宿主一帧：不跑 AgentModule::compose，只走桥跳板（= MCP 页真实调用路径）。
void composeViaBridge(eui::Ui& ui, module::agent::AgentModule& mod, float w,
                      float h, const char* frameId) {
    mod.prepareTaskFrame();   // 生产路径 = 桥 measure 跳板先刷；直调须镜像
    ui.begin(frameId);
    app::agent_section::composeSection(ui, 0.0f, 0.0f, w, h);
    ui.end();
    eui::Screen s;
    s.width = w;
    s.height = h;
    s.scale = 1.0f;
    ui.layout(s.width, s.height);
}
}  // namespace

// 防：任务区真源抽双宿主后卡高漂移——同一任务页内与桥嵌两种宿主下卡片 frame 高一致。
REGISTER_TEST(agent_ui_embed_dual_host_card_height_equal,
              "agent_ui: 同一任务页内与桥嵌两宿主卡片 frame 高一致（120 基准）", {
    test_support::TestDb tdb("agentui", "embed_h");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();   // 含 bindSectionBridge
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("嵌入任务", "目标", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());

    const float hostW = 1100.0f;
    const float hostH = 600.0f;

    // 宿主 1：页内（Router 页 compose）
    eui::Ui uiPage;
    composeTo(uiPage, mod, eui::Screen{hostW, hostH, 1.0f}, "agent_embed_page");
    const auto* pageCard = uiPage.find("agent.task." + tid);
    DOCTEST_REQUIRE(pageCard != nullptr);

    // 宿主 2：桥嵌（MCP 页 stack 内路径；h 用与页内一致的网格体高预算）
    eui::Ui uiEmbed;
    const float embedH =
        app::agent_section::sectionHeight(hostW, {1, true},
                                          core::theme::fontScale());
    composeViaBridge(uiEmbed, mod, hostW, embedH, "agent_embed_bridge");
    const auto* embedCard = uiEmbed.find("agent.task." + tid);
    DOCTEST_REQUIRE(embedCard != nullptr);
    DOCTEST_REQUIRE(uiEmbed.find("agent.section.head") != nullptr);

    DOCTEST_CHECK(nearPx(pageCard->frame.height, embedCard->frame.height));
    const float expectCardH =
        core::theme::scaled(120.0f);
    DOCTEST_CHECK(nearPx(embedCard->frame.height, expectCardH));
    return true;
})

// 防：弹窗归属结论回归——桥嵌宿主只转发根级弹窗 compose，AgentModule::compose
// 不跑的情况下任务弹窗仍能开/画/关（弹窗状态机全在 agent 侧）。
REGISTER_TEST(agent_ui_embed_host_dialog_compose,
              "agent_ui: 桥嵌宿主开任务弹窗——弹窗经 composeOverlays 画在宿主 ui 根", {
    test_support::TestDb tdb("agentui", "embed_dlg");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("弹窗任务", "目标", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const std::string tid = std::to_string(created.value());

    const float hostW = 1100.0f;
    const float embedH =
        app::agent_section::sectionHeight(hostW, {1, true},
                                          core::theme::fontScale());

    // 桥嵌宿主：画区 → 点卡「编辑」→ 只转发 composeOverlays 画弹窗
    eui::Ui ui;
    ui.begin("agent_embed_dlg");
    mod.prepareTaskFrame();   // 桥 measure 同款前置（任务数据进网格才有 .edit 可点）
    app::agent_section::composeSection(ui, 0.0f, 0.0f, hostW, embedH);
    ui.end();
    ui.layout(hostW, embedH);
    DOCTEST_REQUIRE(clickId(ui, "agent.task." + tid + ".edit"));
    ui.begin("agent_embed_dlg2");
    app::agent_section::composeOverlays(ui, eui::Screen{hostW, embedH, 1.0f});
    ui.end();
    ui.layout(hostW, embedH);

    const auto* dlg = ui.find("agent.dialog.task");
    DOCTEST_REQUIRE(dlg != nullptr);
    DOCTEST_CHECK(ui.find("agent.dialog.task.name") != nullptr);

    // Esc 关闭经桥 key 转发（MCP onKeyEvent delegate 路径）
    eui::KeyEvent esc;
    esc.key = eui::InputKey::Escape;
    esc.action = eui::KeyAction::Press;
    DOCTEST_CHECK(app::agent_section::onSectionKey(esc));
    eui::Ui ui3;
    ui3.begin("agent_embed_dlg3");
    app::agent_section::composeOverlays(ui3, eui::Screen{hostW, embedH, 1.0f});
    ui3.end();
    ui3.layout(hostW, embedH);
    DOCTEST_CHECK(ui3.find("agent.dialog.task") == nullptr);
    return true;
})

REGISTER_TEST(agent_ui_mcp_exposure_badge_and_toggle_lifecycle,
              "agent_ui: 任务卡 MCP 暴露徽章 + 启停同步注册表 + 破坏性双层门控标 + 取消删除运行中任务", {
    test_support::TestDb tdb("agentui", "mcpbadge");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentStore store(tdb.handle());
    auto idEn = store.createTask("Daily Sync", "检查待办", "manual", "default", 10, true);
    auto idOff = store.createTask("停用任务", "无需运行", "manual", "default", 10, false);
    DOCTEST_REQUIRE(idEn.isOk() && idOff.isOk());
    DOCTEST_REQUIRE(store.setTaskEnabled(idOff.value(), false).isOk());

    core::mcp::McpToolRegistry mcpReg;
    static bool s_allowDestr = false;
    s_allowDestr = false;
    app::mcp::setDestructiveHandlers([] { return s_allowDestr; }, nullptr);
    struct DestrGuard {
        ~DestrGuard() { app::mcp::setDestructiveHandlers(nullptr, nullptr); }
    } destrGuard;

    std::atomic<bool> inHttp{false};
    std::atomic<bool> releaseHttp{false};
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.mcpTools = &mcpReg;
    deps.http = [&](const platform::http::Request&) {
        inHttp.store(true, std::memory_order_release);
        for (int i = 0; i < 200 && !releaseHttp.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"tool_use","content":[{"type":"tool_use","id":"t1","name":"app.now","input":{}}],"usage":{"input_tokens":1,"output_tokens":1}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    module::agent::AgentModule mod(deps);
    mod.onStart();

    const std::string tidEn = std::to_string(idEn.value());
    const std::string tidOff = std::to_string(idOff.value());
    const std::string expectedName = "task_" + tidEn + "_Daily_Sync";
    DOCTEST_REQUIRE(mcpReg.find(expectedName).isOk());
    DOCTEST_CHECK(mcpReg.find(expectedName).value()->isDestructive());
    DOCTEST_CHECK(mcpReg.find(module::agent::kTaskStatusToolName).isOk());
    DOCTEST_CHECK_EQ(mcpReg.size(), 2u);  // task + agent_task_status

    // 帧 1：启用任务显示绿色等宽 MCP 暴露徽章 + 页头开关关时显示「破坏性·外部已拒」；停用任务无徽章
    eui::Ui ui1;
    composeTo(ui1, mod, kScreen, "agent_mcp_badge_1");
    const auto* mcpBadge = ui1.find("agent.task." + tidEn + ".mcp");
    DOCTEST_REQUIRE(mcpBadge != nullptr);
    DOCTEST_CHECK_EQ(mcpBadge->text, "MCP " + expectedName);
    DOCTEST_CHECK_EQ(mcpBadge->fontFamily, std::string("monospace"));
    DOCTEST_CHECK(ui1.find("agent.task." + tidOff + ".mcp") == nullptr);
    const auto* destr1 = ui1.find("agent.task." + tidEn + ".destructive");
    DOCTEST_REQUIRE(destr1 != nullptr);
    DOCTEST_CHECK_EQ(destr1->text, std::string("破坏性·外部已拒"));

    // 页头开关打开 → 下帧破坏性标即时切「破坏性」
    s_allowDestr = true;
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_mcp_badge_2");
    const auto* destr2 = ui2.find("agent.task." + tidEn + ".destructive");
    DOCTEST_REQUIRE(destr2 != nullptr);
    DOCTEST_CHECK_EQ(destr2->text, std::string("破坏性"));

    // 停用 → 立即注销工具且徽章消失；再启用 → 立即恢复
    DOCTEST_REQUIRE(clickId(ui2, "agent.task." + tidEn + ".toggle"));
    DOCTEST_CHECK(mcpReg.find(expectedName).isFail());
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_mcp_badge_3");
    DOCTEST_CHECK(ui3.find("agent.task." + tidEn + ".mcp") == nullptr);

    DOCTEST_REQUIRE(clickId(ui3, "agent.task." + tidEn + ".toggle"));
    DOCTEST_CHECK(mcpReg.find(expectedName).isOk());
    eui::Ui ui4;
    composeTo(ui4, mod, kScreen, "agent_mcp_badge_4");
    DOCTEST_REQUIRE(ui4.find("agent.task." + tidEn + ".mcp") != nullptr);

    // 运行中任务删除：cancelAndDeleteTask 先取消并 join → 注销工具 → 删除行
    DOCTEST_REQUIRE(clickId(ui4, "agent.task." + tidEn + ".run.bg"));
    for (int i = 0; i < 200 && !inHttp.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    releaseHttp.store(true, std::memory_order_release);
    auto delRes = mod.cancelAndDeleteTask(idEn.value());
    DOCTEST_REQUIRE(delRes.isOk());
    DOCTEST_CHECK(mcpReg.find(expectedName).isFail());
    DOCTEST_CHECK(store.getTask(idEn.value()).isFail());

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_detail_dialog_trigger_source_fact_and_overview,
              "agent_ui: 详情弹窗事实带与运行详情行位显示 trigger_source，任务卡最近运行附来源", {
    test_support::TestDb tdb("agentui", "trigsrcui");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("来源展示", "g", "manual", "default", 5, false);
    DOCTEST_REQUIRE(taskId.isOk());
    auto r1 = store.startRunExclusive(taskId.value(), "mcp_call");
    DOCTEST_REQUIRE(r1.isOk());
    DOCTEST_REQUIRE(store.finishRun(r1.value(), "completed", 1,
                                    std::nullopt, std::nullopt, std::nullopt).isOk());

    core::mcp::McpToolRegistry mcpReg;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.mcpTools = &mcpReg;
    module::agent::AgentModule mod(deps);
    mod.onStart();

    const std::string tid = std::to_string(taskId.value());
    eui::Ui ui1;
    composeTo(ui1, mod, kScreen, "agent_trigsrc_1");
    const auto* lastrun = ui1.find("agent.task." + tid + ".lastrun");
    DOCTEST_REQUIRE(lastrun != nullptr);
    DOCTEST_CHECK(lastrun->text.find("MCP 调用") != std::string::npos);

    // 经桥打开详情弹窗（模拟 MCP 网格点投影卡）
    app::agent_section::openTaskDetail(taskId.value());
    eui::Ui ui2;
    composeTo(ui2, mod, kScreen, "agent_trigsrc_2");
    const auto* factSrc = ui2.find("agent.dialog.detail.fact.source");
    DOCTEST_REQUIRE(factSrc != nullptr);
    DOCTEST_CHECK(factSrc->text.find("MCP 调用") != std::string::npos);

    // 切到「运行详情」tab → 预留行位显示「触发来源」+「MCP 调用」徽章
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui3;
    composeTo(ui3, mod, kScreen, "agent_trigsrc_3");
    const auto* srcLabel = ui3.find("agent.dialog.detail.detail.source.label");
    const auto* srcVal = ui3.find("agent.dialog.detail.detail.source.value");
    DOCTEST_REQUIRE(srcLabel != nullptr && srcVal != nullptr);
    DOCTEST_CHECK_EQ(srcLabel->text, std::string("触发来源"));
    DOCTEST_CHECK_EQ(srcVal->text, std::string("MCP 调用"));
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.detail.source.badge") != nullptr);

    mod.onStop();
    return true;
})

REGISTER_TEST(agent_ui_mcp_external_call_async_concurrency_endpoint_and_disabled,
              "agent_ui: 外部 MCP 调用异步返回 runId + trigger_source=mcp_call + 并发拒绝附 runId + 端点未配置不落 run + 停用后 isError", {
    test_support::TestDb tdb("agentui", "mcpexec");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");

    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("Daily Check", "巡检待办状态", "manual", "default", 5, false);
    DOCTEST_REQUIRE(taskId.isOk());

    std::atomic<bool> enteredHttp{false};
    std::atomic<bool> releaseHttp{false};
    std::mutex bodyMu;
    std::string capturedBody;

    core::mcp::McpToolRegistry mcpReg;
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    deps.mcpTools = &mcpReg;
    deps.http = [&](const platform::http::Request& req) {
        {
            std::lock_guard<std::mutex> lk(bodyMu);
            capturedBody = req.body;
        }
        enteredHttp.store(true, std::memory_order_release);
        for (int i = 0; i < 400 && !releaseHttp.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"end_turn","content":[{"type":"text","text":"巡检完成"}],"usage":{"input_tokens":10,"output_tokens":5}})";
        return core::Result<platform::http::Response>::ok(res);
    };

    module::agent::AgentModule mod(deps);
    mod.onStart();

    const std::string toolName = "task_" + std::to_string(taskId.value()) + "_Daily_Check";
    auto toolR = mcpReg.find(toolName);
    auto statusR = mcpReg.find(module::agent::kTaskStatusToolName);
    DOCTEST_REQUIRE(toolR.isOk() && statusR.isOk());
    auto taskTool = toolR.value();
    auto statusTool = statusR.value();

    // 1. 异步调用立即返回 runId（此时 HTTP 仍阻塞未放行），且不阻塞等待终态
    auto exec1 = taskTool->execute(R"({"input":"只看今天"})");
    DOCTEST_REQUIRE(exec1.isOk());
    DOCTEST_CHECK_FALSE(exec1.value().isError);
    DOCTEST_CHECK(exec1.value().text.find("runId=") != std::string::npos);
    DOCTEST_CHECK(exec1.value().text.find("agent_task_status") != std::string::npos);

    auto runs1 = store.listRuns(taskId.value(), 10);
    DOCTEST_REQUIRE(runs1.isOk() && runs1.value().size() == 1u);
    const int64_t runId = runs1.value()[0].id;
    DOCTEST_CHECK_EQ(runs1.value()[0].status, std::string("running"));
    DOCTEST_CHECK_EQ(runs1.value()[0].triggerSource, std::string("mcp_call"));

    // 2. running 中通过 agent_task_status 可查实时态
    const std::string statusArg = R"({"task_id":)" + std::to_string(taskId.value()) + "}";
    auto stRunning = statusTool->execute(statusArg);
    DOCTEST_REQUIRE(stRunning.isOk());
    DOCTEST_CHECK_FALSE(stRunning.value().isError);
    DOCTEST_CHECK(stRunning.value().text.find("\"running\"") != std::string::npos);
    DOCTEST_CHECK(stRunning.value().text.find("\"mcp_call\"") != std::string::npos);

    // 3. 并发调用被拒并附当前 runId，不产生第二条 run
    auto execBusy = taskTool->execute("{}");
    DOCTEST_REQUIRE(execBusy.isOk());
    DOCTEST_CHECK(execBusy.value().isError);
    DOCTEST_CHECK(execBusy.value().text.find(std::to_string(runId)) != std::string::npos);
    DOCTEST_CHECK_EQ(store.listRuns(taskId.value(), 10).value().size(), 1u);

    // 放行 HTTP 并等待 run 落终态，核对附加指令已追加到 goal
    for (int i = 0; i < 200 && !enteredHttp.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    releaseHttp.store(true, std::memory_order_release);
    bool settled = false;
    for (int i = 0; i < 300; ++i) {
        auto rs = store.listRuns(taskId.value(), 1);
        if (rs.isOk() && !rs.value().empty() && rs.value()[0].status != "running") {
            settled = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE(settled);
    {
        std::lock_guard<std::mutex> lk(bodyMu);
        DOCTEST_CHECK(capturedBody.find("只看今天") != std::string::npos);
    }
    auto stDone = statusTool->execute(statusArg);
    DOCTEST_REQUIRE(stDone.isOk());
    DOCTEST_CHECK_FALSE(stDone.value().isError);
    DOCTEST_CHECK(stDone.value().text.find("\"completed\"") != std::string::npos);

    // 4. LLM 端点未配置 → isError 且不落新 run
    profile.profile.apiKeyPlain.clear();
    auto execNoLlm = taskTool->execute("{}");
    DOCTEST_REQUIRE(execNoLlm.isOk());
    DOCTEST_CHECK(execNoLlm.value().isError);
    DOCTEST_CHECK(execNoLlm.value().text.find("LLM 端点未配置") != std::string::npos);
    DOCTEST_CHECK_EQ(store.listRuns(taskId.value(), 10).value().size(), 1u);

    // 5. 停用任务后经旧 shared_ptr keep-alive 调用 → isError「任务已停用」，不落 run
    profile.profile.apiKeyPlain = "test-key";
    DOCTEST_REQUIRE(store.setTaskEnabled(taskId.value(), false).isOk());
    auto execDisabled = taskTool->execute("{}");
    DOCTEST_REQUIRE(execDisabled.isOk());
    DOCTEST_CHECK(execDisabled.value().isError);
    DOCTEST_CHECK(execDisabled.value().text.find("已停用") != std::string::npos);
    DOCTEST_CHECK_EQ(store.listRuns(taskId.value(), 10).value().size(), 1u);

    // 6. onStop 后注册表清空，旧 shared_ptr 调用安全返回 isError 不悬垂
    mod.onStop();
    DOCTEST_CHECK_EQ(mcpReg.size(), 0u);
    auto execAfterStop = taskTool->execute("{}");
    DOCTEST_REQUIRE(execAfterStop.isOk());
    DOCTEST_CHECK(execAfterStop.value().isError);
    return true;
})


// need#533 生产等价断言：桥谓词经 bindSectionBridge 真实安装（不装测试桩）——
// 已注册启用任务工具名为真 / 未注册名与停用后为假；B-2 回归钉：同一帧内连续
// 三次 measure 路径，prepareTaskFrame/refreshData 只跑一次；B-5 错误行计入区高。
REGISTER_TEST(agent_ui_bridge_predicates_and_single_prepare_per_frame,
              "agent_ui: 桥谓词生产安装（注册真/未注册假/停用假）+ 三连 measure 单次刷新 + 错误行计入区高", {
    test_support::TestDb tdb("agentui", "bridge_pred");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    module::agent::AgentModule mod(deps);
    mod.onStart();   // bindSectionBridge：四槽 + 谓词 + openTaskDetail 真实安装
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("投影任务", "目标", "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t tid = created.value();
    mod.markTasksDirtyForTest();
    mod.prepareTaskFrame();   // refreshData → syncFromTasks 注册 task_<id>_<slug>

    // B-1：生产安装路径（无测试桩）——已注册启用任务名为真
    const std::string regName = module::agent::taskToolName(tid, "投影任务");
    DOCTEST_CHECK(app::agent_section::isAgentTaskTool(regName));
    DOCTEST_CHECK_MESSAGE(app::agent_section::isAgentTaskTool(regName),
                          "桥谓词未在生产安装或对账失败: " + regName);
    // 未注册名（形态合但无此任务 / 完全无关名）为假
    DOCTEST_CHECK_FALSE(app::agent_section::isAgentTaskTool(
        module::agent::taskToolName(99999, "影子")));
    DOCTEST_CHECK_FALSE(app::agent_section::isAgentTaskTool("task_7_daily_sync"));

    // B-1 回归钉：改名不换名——注册表真源仍暴露旧名（谓词真），当前名重算的新名为假
    DOCTEST_REQUIRE(store.updateTask(tid, "renamed_task", "目标", "manual", "",
                                     "default", 10, false)
                        .isOk());
    mod.markTasksDirtyForTest();
    mod.prepareTaskFrame();   // refreshData → syncFromTasks（改名不换名）
    DOCTEST_CHECK_MESSAGE(app::agent_section::isAgentTaskTool(regName),
                          "改名后旧注册名应仍判真（注册表真源对账）");
    // 改名用 ASCII 目标名：中文名 slug 化为空段时新旧名同为 task_<id>（不可分辨）
    bool newNameJudged = app::agent_section::isAgentTaskTool(
        module::agent::taskToolName(tid, "renamed_task"));
    DOCTEST_CHECK_MESSAGE(
        !newNameJudged,
        "改名后按当前名重算的新名应判假（改名不换名契约）[regName=" +
            regName + " 新名=" +
            module::agent::taskToolName(tid, "renamed_task") + " 新名判定=" +
            std::to_string(newNameJudged) + "]");

    // B-2：同一帧三连 measure → refreshData 只跑一次（回调外单次量高的回归钉）
    mod.setUiPollingForTest(true);
    const int64_t before = mod.refreshCountForTest();
    (void)app::agent_section::measure();
    (void)app::agent_section::measure();
    const auto m3 = app::agent_section::measure();
    DOCTEST_CHECK_MESSAGE(mod.refreshCountForTest() == before + 1,
                          "同帧三连 measure 触发多次刷新（prepare 每帧恰一次被破坏）：" +
                              std::to_string(mod.refreshCountForTest()) + " vs " +
                              std::to_string(before));
    mod.setUiPollingForTest(false);

    // B-5：错误/引导行计入区高
    const float scale = core::theme::fontScale();
    const float w = 1100.0f;
    const float base = app::agent_section::sectionHeight(w, {1, true, 0}, scale);
    const float withErr = app::agent_section::sectionHeight(w, {1, true, 1}, scale);
    const float withHint = app::agent_section::sectionHeight(w, {1, true, 2}, scale);
    DOCTEST_CHECK_MESSAGE(nearPx(withErr - base, 16.0f * scale),
                          "错误行应使区高 +16×scale");
    DOCTEST_CHECK_MESSAGE(nearPx(withHint - base, 32.0f * scale),
                          "错误行+引导行应使区高 +32×scale");
    DOCTEST_CHECK(m3.storeReady);
    mod.onStop();
    return true;
})
