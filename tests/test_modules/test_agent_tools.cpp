// tests/test_modules/test_agent_tools.cpp
// app.stats 只读统计 + ToolRegistry 行为 + AgentModule 生命周期（onStart/onStop、teardown
// 顺序、UI 元素 id 契约、惰性装配、Scheduler 收口）。
// 跨文件前提：
//   - 工具级失败一律 Result ok + isError=true + 中文说明；Result::fail 只留给编程不变量破坏。
//   - ToolRegistry 是进程级单例，不在 test_main 的 resetCaseGlobals 清单里，只能靠用例内
//     ToolGuard 兜底摘除（显式清理会漏 fail-fast 提前 return 的路径）。
//   - AgentModule::onStop 的收口顺序固定：全取消 → 全 join → 停 Scheduler → 清容器 →
//     unregisterTool。把 unregister 提到 join 之前会被 teardown 顺序探针记成 false。
//   - tests/doctest.h 是极简框架：DOCTEST_CHECK 失败展开为 `return false`，进 lambda 只会
//     退出 lambda（用例照样绿），断言必须平铺。
#include "doctest.h"
#include "test_support.h"

#include "core/service_locator.h"
#include "core/tool.h"
#include "agent_section_bridge.h"
#include "module_agent/agent_module.h"
#include "module_agent/agent_store.h"
#include "module_agent/agent_builtin_tools.h"
#include "module_agent/app_stats_tool.h"
#include "platform/http_client.h"
#include "platform/exec_capture.h"
#include "platform/json.h"
#include "platform/process_runner.h"

#include <eui/dsl_base.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

REGISTER_TEST(app_stats_counts_seeded_rows,
              "app.stats: 统计 todo_tasks/markdown_index/agent_tasks 三表行数", {
    test_support::TestDb tdb("agenttools", "stats");

    // todo_tasks 的 column_id=1 靠 todo_columns v2 迁移种子存在，不是本用例建的行；
    // 其余必填列（created_at 等）给占位值。
    DOCTEST_REQUIRE(
        tdb.handle()
            .exec("INSERT INTO todo_tasks (column_id, title, position, "
                  "created_at, updated_at) VALUES "
                  "(1, 't1', 0, 1, 1), (1, 't2', 1, 1, 1)")
            .isOk());
    DOCTEST_REQUIRE(
        tdb.handle()
            .exec("INSERT INTO markdown_index (path, title, size_bytes, "
                  "modified_at, created_at) VALUES "
                  "('a.md', 'A', 10, 1, 1)")
            .isOk());
    DOCTEST_REQUIRE(
        tdb.handle()
            .exec("INSERT INTO agent_tasks (name, goal, trigger_type, "
                  "created_at, updated_at) VALUES "
                  "('整理逾期', '把逾期 todo 全部完成', 'manual', 1, 1)")
            .isOk());

    auto tool = module::agent::makeAppStatsTool(tdb.handle());
    DOCTEST_REQUIRE(tool != nullptr);
    DOCTEST_CHECK_EQ(tool->name(), std::string("app.stats"));

    auto r = tool->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_FALSE(r.value().isError);

    auto parsed = platform::json::parse(r.value().contentJson);
    DOCTEST_REQUIRE(parsed.isOk());
    auto obj = parsed.value().asObject();
    DOCTEST_CHECK_EQ(obj.get("todos").asInt(), 2);
    DOCTEST_CHECK_EQ(obj.get("notes").asInt(), 1);
    DOCTEST_CHECK_EQ(obj.get("agentTasks").asInt(), 1);
    return true;
})

REGISTER_TEST(app_stats_zero_state_and_schema,
              "app.stats: 空库全 0、schema 可读、只读非破坏性", {
    test_support::TestDb tdb("agenttools", "zero");

    auto tool = module::agent::makeAppStatsTool(tdb.handle());
    auto r = tool->execute(core::ToolArgs{""});  // 空参数也要能跑
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_FALSE(r.value().isError);

    auto parsed = platform::json::parse(r.value().contentJson);
    DOCTEST_REQUIRE(parsed.isOk());
    auto obj = parsed.value().asObject();
    DOCTEST_CHECK_EQ(obj.get("todos").asInt(), 0);
    DOCTEST_CHECK_EQ(obj.get("notes").asInt(), 0);
    DOCTEST_CHECK_EQ(obj.get("agentTasks").asInt(), 0);

    const std::string schema = tool->schemaJson();
    DOCTEST_CHECK(schema.find("\"name\":\"app.stats\"") != std::string::npos);
    DOCTEST_CHECK(schema.find("input_schema") != std::string::npos);
    DOCTEST_CHECK_FALSE(tool->isDestructive());
    return true;
})

namespace {

// ToolGuard 不可省：ToolRegistry 是进程级单例、不在 test_main 的 resetCaseGlobals
// 清单里，用例内显式 unregister 会漏掉 fail-fast 提前 return 的路径。
struct ToolGuard {
    std::vector<std::string> names;
    ToolGuard(std::initializer_list<std::string> toolNames) : names(toolNames) {}
    ~ToolGuard() {
        for (const auto& name : names) {
            core::ToolRegistry::instance().unregisterTool(name);
        }
    }
};

// 慢工具：execute 睡 300ms（本组用例唯一允许的长睡——模拟真实工具耗时），
// 醒来后记录那一刻 app.stats / app.notify 是否仍在注册表。teardown 顺序探针：
// 正确顺序（cancel → join → clear → unregister）下，工具执行期间 onStop 还阻塞在
// join，两个自带工具必然尚未注销；若实现把 unregister 提到 join 前，本探针记到 false。
class SlowTool : public core::ITool {
public:
    std::string name() const override { return "test.slow"; }
    std::string schemaJson() const override { return R"({"name":"test.slow"})"; }
    core::Result<core::ToolResult> execute(const core::ToolArgs&) override {
        ++calls;
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        sawAppStatsRegistered =
            core::ToolRegistry::instance().find("app.stats").isOk();
        sawAppNotifyRegistered =
            core::ToolRegistry::instance().find("app.notify").isOk();
        endMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        return core::Result<core::ToolResult>::ok(
            core::ToolResult{false, R"("ok")"});
    }
    std::atomic<int> calls{0};
    std::atomic<bool> sawAppStatsRegistered{false};
    std::atomic<bool> sawAppNotifyRegistered{false};
    std::atomic<long long> endMs{0};  // execute 返回时刻（steady_clock 自 epoch 毫秒）
};

} // namespace

REGISTER_TEST(tool_registry_list_tools_snapshot,
              "tool_registry: listTools 只读枚举（map 序快照，keep-alive）", {
    core::ToolRegistry& reg = core::ToolRegistry::instance();

    class NamedTool : public core::ITool {
    public:
        explicit NamedTool(std::string n) : n_(std::move(n)) {}
        std::string name() const override { return n_; }
        std::string schemaJson() const override {
            return R"({"name":")" + n_ + R"("})";
        }
        core::Result<core::ToolResult> execute(const core::ToolArgs&) override {
            return core::Result<core::ToolResult>::ok(
                core::ToolResult{false, R"("ok")"});
        }
    private:
        std::string n_;
    };

    core::ToolRegistry::instance().unregisterTool("test.zeta");
    core::ToolRegistry::instance().unregisterTool("test.alpha");
    auto a = std::make_shared<NamedTool>("test.alpha");
    auto z = std::make_shared<NamedTool>("test.zeta");
    DOCTEST_REQUIRE(reg.registerTool(a).isOk());
    DOCTEST_REQUIRE(reg.registerTool(z).isOk());
    ToolGuard g1{"test.alpha"};
    ToolGuard g2{"test.zeta"};

    auto tools = reg.listTools();
    bool sawAlpha = false, sawZeta = false;
    int alphaIdx = -1, zetaIdx = -1;
    for (size_t i = 0; i < tools.size(); ++i) {
        if (tools[i]->name() == "test.alpha") { sawAlpha = true; alphaIdx = static_cast<int>(i); }
        if (tools[i]->name() == "test.zeta") { sawZeta = true; zetaIdx = static_cast<int>(i); }
    }
    DOCTEST_CHECK(sawAlpha);
    DOCTEST_CHECK(sawZeta);
    DOCTEST_CHECK_MESSAGE(alphaIdx < zetaIdx,
                          "listTools 应按 map 序（name 字典序）alpha 在 zeta 前");

    // listTools 返回 shared_ptr 快照：摘除注册表条目后快照里的工具仍可用
    reg.unregisterTool("test.alpha");
    bool stillUsable = false;
    for (const auto& t : tools) {
        if (t->name() == "test.alpha") stillUsable = true;
    }
    DOCTEST_CHECK(stillUsable);
    return true;
})

REGISTER_TEST(agent_module_registers_own_tool,
              "agent_module: onStart 注册 app.stats/app.notify、onStop 注销（生命周期）", {
    test_support::TestDb tdb("agenttools", "modtool");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list"};   // 兜底摘除（含 fail-fast 路径）
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");  // 起点干净
    core::ToolRegistry::instance().unregisterTool("hot.list");

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    std::unique_ptr<module::agent::AgentModule> mod(new module::agent::AgentModule(deps));

    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.stats").isFail());
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.notify").isFail());
    mod->onStart();
    auto found = core::ToolRegistry::instance().find("app.stats");
    DOCTEST_REQUIRE(found.isOk());
    DOCTEST_CHECK_EQ(found.value()->name(), std::string("app.stats"));
    DOCTEST_CHECK_FALSE(found.value()->isDestructive());
    auto notify = core::ToolRegistry::instance().find("app.notify");
    DOCTEST_REQUIRE(notify.isOk());
    DOCTEST_CHECK_EQ(notify.value()->name(), std::string("app.notify"));
    DOCTEST_CHECK_FALSE(notify.value()->isDestructive());

    mod->onStop();
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.stats").isFail());
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.notify").isFail());
    return true;
})

REGISTER_TEST(agent_module_onstop_cancels_and_joins,
              "agent_module: onStop 取消+join 完成后才注销工具，run 落库 cancelled", {
    test_support::TestDb tdb("agenttools", "modstop");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");  // 起点干净
    core::ToolRegistry::instance().unregisterTool("hot.list");

    // 慢工具挂进注册表（mock 响应点名调用它；RAII 摘除）
    auto slow = std::make_shared<SlowTool>();
    SlowTool* tool = slow.get();
    DOCTEST_REQUIRE(core::ToolRegistry::instance().registerTool(slow).isOk());
    ToolGuard slowGuard{"test.slow"};

    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("慢工具任务", "调用 test.slow 一次",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t taskId = created.value();

    // Deps 注入：fake 配置来源 + 脚本化 HTTP。首轮吐 tool_use(test.slow)，次轮 end_turn；
    // teardown 正常时次轮到不了——cancel 在首轮工具执行期间已置位。别当死代码删。
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    int httpCalls = 0;
    deps.http = [&httpCalls](const platform::http::Request&) {
        const int n = ++httpCalls;
        platform::http::Response res;
        res.statusCode = 200;
        res.body = n == 1
            ? R"({"id":"m1","stop_reason":"tool_use","content":[)"
              R"({"type":"tool_use","id":"tu1","name":"test.slow","input":{}}],)"
              R"("usage":{"input_tokens":10,"output_tokens":5}})"
            : R"({"id":"m2","stop_reason":"end_turn","content":[)"
              R"({"type":"text","text":"done"}],)"
              R"("usage":{"input_tokens":1,"output_tokens":1}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    std::unique_ptr<module::agent::AgentModule> mod(new module::agent::AgentModule(deps));
    mod->onStart();
    DOCTEST_REQUIRE(core::ToolRegistry::instance().find("app.stats").isOk());
    DOCTEST_REQUIRE(core::ToolRegistry::instance().find("app.notify").isOk());

    // compose 出任务行后点「启动」——手动触发路径就是 compose 的 onClick 回调
    {
        eui::Screen screen;
        screen.width = 1600.0f;
        screen.height = 1000.0f;
        eui::Ui ui;
        ui.begin("agent_stop");
        mod->prepareTaskFrame();
        const float secH = app::agent_section::sectionHeight(
            screen.width,
            {mod->taskCountForBridge(), mod->storeReadyForBridge()},
            core::theme::fontScale());
        mod->composeSectionInto(ui, 0.0f, 0.0f, screen.width, secH);
        mod->composeOverlaysInto(ui, screen);
        ui.end();
        const auto* runBtn = ui.find("agent.task." + std::to_string(taskId) +
                                     ".run.bg");
        DOCTEST_REQUIRE_MESSAGE(runBtn != nullptr,
                                "启动按钮未渲染（任务列表空？）");
        DOCTEST_REQUIRE(runBtn->onClick != nullptr);
        runBtn->onClick();
    }

    // 有界等待（10ms 步进 ≤5s）工具被调一次；此刻它正在睡 300ms——
    // onStop 必须跨过这段睡眠才算真 join
    bool called = false;
    for (int i = 0; i < 500; ++i) {
        if (tool->calls.load() >= 1) {
            called = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE_MESSAGE(called, "run 线程 5s 内未调到慢工具");
    DOCTEST_CHECK_EQ(tool->calls.load(), 1);

    mod->onStop();
    const long long stopEndMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();

    // 100ms 观察窗内工具不再被调用
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    DOCTEST_CHECK_EQ(tool->calls.load(), 1);
    // join 真等了 run 收尾的判据：onStop 返回时刻不早于工具 execute 返回时刻。
    // 不用耗时阈值判定——calls==1 到进入 onStop 之间耗掉大半睡眠是正常调度，慢机上会假红；
    // 未 join 则 onStop 近 0ms 返回，必然早于 endMs。
    DOCTEST_CHECK_MESSAGE(stopEndMs >= tool->endMs.load(),
                          "onStop 在工具 execute 返回前就返回了（未 join run 线程？stopEnd=" +
                              std::to_string(stopEndMs) + " toolEnd=" +
                              std::to_string(tool->endMs.load()) + "ms）");
    // run 落库 cancelled（cancel 下轮迭代前退出 → finishRun("cancelled")）
    auto runs = store.listRuns(taskId, 5);
    DOCTEST_REQUIRE(runs.isOk());
    DOCTEST_REQUIRE_EQ(runs.value().size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(runs.value()[0].status, std::string("cancelled"));
    // teardown 顺序：unregister 发生在 join 之后，提前注销则此处记 false
    DOCTEST_CHECK_MESSAGE(tool->sawAppStatsRegistered.load(),
                          "工具执行期间 app.stats 已被注销（unregister 未等 join）");
    DOCTEST_CHECK_MESSAGE(tool->sawAppNotifyRegistered.load(),
                          "工具执行期间 app.notify 已被注销（unregister 未等 join）");
    return true;
})

REGISTER_TEST(agent_module_ui_id_contract,
              "agent_module: 最小 UI 元素 id 契约（标题/表单/任务行/启动/状态/详情展开）", {
    test_support::TestDb tdb("agenttools", "modui");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    core::ToolRegistry::instance().unregisterTool("hot.list");

    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("整理逾期", "把逾期待办全部完成",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t taskId = created.value();
    const std::string tid = std::to_string(taskId);
    auto runId = store.startRun(taskId);
    DOCTEST_REQUIRE(runId.isOk());
    DOCTEST_REQUIRE(store
                        .appendMessage(runId.value(), 0, "user",
                                       R"([{"type":"text","text":"把逾期待办全部完成"}])",
                                       std::nullopt)
                        .isOk());
    DOCTEST_REQUIRE(store
                        .appendMessage(runId.value(), 1, "assistant",
                                       R"([{"type":"text","text":"好的，我已开始"}])",
                                       std::nullopt)
                        .isOk());
    DOCTEST_REQUIRE(store
                        .finishRun(runId.value(), "completed", 1, std::nullopt,
                                   std::nullopt, std::nullopt)
                        .isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    std::unique_ptr<module::agent::AgentModule> mod(new module::agent::AgentModule(deps));
    mod->onStart();

    const eui::Screen screen{1600.0f, 1000.0f};
    eui::Ui ui;
    ui.begin("agent_ui");
    mod->prepareTaskFrame();
    const float secH0 = app::agent_section::sectionHeight(
        screen.width,
        {mod->taskCountForBridge(), mod->storeReadyForBridge()},
        core::theme::fontScale());
    mod->composeSectionInto(ui, 0.0f, 0.0f, screen.width, secH0);
    mod->composeOverlaysInto(ui, screen);
    ui.end();

    DOCTEST_CHECK(ui.find("agent.section") != nullptr);
    // need#572：区头降为右锚工具条（标题归并宿主页级 tab 行）
    DOCTEST_CHECK(ui.find("agent.section.title") == nullptr);
    // 新建入口是标题行「+ 新建任务」按钮（开弹窗），页内不再有 form.* 节点
    DOCTEST_CHECK(ui.find("agent.form.goal") == nullptr);
    DOCTEST_CHECK(ui.find("agent.form.create") == nullptr);
    DOCTEST_CHECK(ui.find("agent.section.newTask") != nullptr);
    DOCTEST_CHECK(ui.find("agent.section.body") != nullptr);
    DOCTEST_CHECK(ui.find("agent.section.body") != nullptr);   // scrollView 内容列
    DOCTEST_CHECK(ui.find("agent.task." + tid) != nullptr);
    DOCTEST_CHECK(ui.find("agent.task." + tid + ".title") != nullptr);
    // button 的文本挂在 <id>.text.normal 子元素上（逐态实现：core::Color 默认 alpha=1
    // 使单节点 .text 分支永不成立）
    const auto* runText = ui.find("agent.task." + tid + ".run.text.normal");
    DOCTEST_REQUIRE(runText != nullptr);
    DOCTEST_CHECK_EQ(runText->text, std::string("启动"));
    // 最近 run 完成 → 状态列含「成功」；状态元素恒存在（无 run 显示「—」）
    const auto* status = ui.find("agent.task." + tid + ".status");
    DOCTEST_REQUIRE(status != nullptr);
    DOCTEST_CHECK(status->text.find("成功") != std::string::npos);
    DOCTEST_CHECK(ui.find("agent.dialog.detail.msgs.body") == nullptr);

    {
        const auto* detailBtn = ui.find("agent.task." + tid + ".detail");
        DOCTEST_REQUIRE(detailBtn != nullptr);
        DOCTEST_REQUIRE(detailBtn->onClick != nullptr);
        detailBtn->onClick();
        eui::Ui ui2;
        ui2.begin("agent_ui2");
        mod->prepareTaskFrame();
        const float secH2 = app::agent_section::sectionHeight(
            screen.width,
            {mod->taskCountForBridge(), mod->storeReadyForBridge()},
            core::theme::fontScale());
        mod->composeSectionInto(ui2, 0.0f, 0.0f, screen.width, secH2);
        mod->composeOverlaysInto(ui2, screen);
        ui2.end();
        DOCTEST_CHECK(ui2.find("agent.dialog.detail") != nullptr);
        DOCTEST_CHECK(ui2.find("agent.dialog.detail.fact.trigger") != nullptr);
        // 切「运行详情」tab：消息区默认折叠，先点 .msgs.toggle 再看消息行
        DOCTEST_CHECK(ui2.find("agent.dialog.detail.msgs.body") == nullptr);
        const auto* navTab1 = ui2.find("agent.dialog.detail.nav.item.1.bg");
        DOCTEST_REQUIRE(navTab1 != nullptr);
        DOCTEST_REQUIRE(navTab1->onClick != nullptr);
        navTab1->onClick();
        eui::Ui ui2a;
        ui2a.begin("agent_ui2a");
        mod->prepareTaskFrame();
        const float secH2a = app::agent_section::sectionHeight(
            screen.width,
            {mod->taskCountForBridge(), mod->storeReadyForBridge()},
            core::theme::fontScale());
        mod->composeSectionInto(ui2a, 0.0f, 0.0f, screen.width, secH2a);
        mod->composeOverlaysInto(ui2a, screen);
        ui2a.end();
        const auto* msgsToggle = ui2a.find("agent.dialog.detail.msgs.toggle");
        DOCTEST_REQUIRE(msgsToggle != nullptr);
        DOCTEST_REQUIRE(msgsToggle->onClick != nullptr);
        msgsToggle->onClick();
        eui::Ui ui2b;
        ui2b.begin("agent_ui2b");
        mod->prepareTaskFrame();
        const float secH2b = app::agent_section::sectionHeight(
            screen.width,
            {mod->taskCountForBridge(), mod->storeReadyForBridge()},
            core::theme::fontScale());
        mod->composeSectionInto(ui2b, 0.0f, 0.0f, screen.width, secH2b);
        mod->composeOverlaysInto(ui2b, screen);
        ui2b.end();
        DOCTEST_CHECK(ui2b.find("agent.dialog.detail.msgs.body") != nullptr);
        // msg.<i> 是容器元素：role 在 .badge、预览文本在 .preview
        const auto* badge0 = ui2b.find("agent.dialog.detail.msg.0.badge");
        DOCTEST_REQUIRE(badge0 != nullptr);
        DOCTEST_CHECK(badge0->text == std::string("用户"));
        const auto* preview0 = ui2b.find("agent.dialog.detail.msg.0.preview");
        DOCTEST_REQUIRE(preview0 != nullptr);
        DOCTEST_CHECK(preview0->text.find("把逾期待办全部完成") != std::string::npos);
        const auto* closeBtn = ui2b.find("agent.dialog.detail.cancel.bg");
        DOCTEST_REQUIRE(closeBtn != nullptr);
        DOCTEST_REQUIRE(closeBtn->onClick != nullptr);
        closeBtn->onClick();
        eui::Ui ui3;
        ui3.begin("agent_ui3");
        mod->prepareTaskFrame();
        const float secH3 = app::agent_section::sectionHeight(
            screen.width,
            {mod->taskCountForBridge(), mod->storeReadyForBridge()},
            core::theme::fontScale());
        mod->composeSectionInto(ui3, 0.0f, 0.0f, screen.width, secH3);
        mod->composeOverlaysInto(ui3, screen);
        ui3.end();
        DOCTEST_CHECK(ui3.find("agent.dialog.detail.msgs.body") == nullptr);
        DOCTEST_CHECK(ui3.find("agent.task." + tid + ".title") != nullptr);
    }

    mod->onStop();
    return true;
})

REGISTER_TEST(agent_module_onstart_reentry_idempotent,
              "agent_module: onStart→onStop→onStart 重入 + 双 onStart/双 onStop no-op", {
    test_support::TestDb tdb("agenttools", "reentry");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");  // 起点干净
    core::ToolRegistry::instance().unregisterTool("hot.list");
    module::agent::AgentModule mod({&tdb.handle(), &profile, nullptr});

    // 双 onStart 的可观察面（find 之外）：重入幂等 = 不重跑 onStart 体——
    // sweepStaleRuns 会把 running run 清成 failed，二次清扫对「重入期间新出现的
    // running run」是数据误伤（活门控 on→on 重复 onStart 时它可能是活 run）
    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("重入任务", "双 onStart 不应二次清扫",
                                    "manual", "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t taskId = created.value();
    auto runningCount = [&]() -> int {
        auto runs = store.listRuns(taskId, 10);
        if (runs.isFail()) return -1;
        int n = 0;
        for (const auto& r : runs.value()) {
            if (r.status == "running") ++n;
        }
        return n;
    };

    // 先种一条悬挂 running run，否则下面的 count==0 是空集恒真——真正把它清成 failed
    // 的是首 onStart 的 sweepStaleRuns
    DOCTEST_REQUIRE(store.startRun(taskId).isOk());

    mod.onStart();
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.stats").isOk());
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.notify").isOk());
    DOCTEST_CHECK_EQ(runningCount(), 0);   // 首次 onStart 清扫：种下的悬挂 run 已清

    DOCTEST_REQUIRE(store.startRun(taskId).isOk());   // 双 onStart 前再种一条
    mod.onStart();   // 双 onStart：no-op（不重复注册、不重建成员、不重跑清扫）
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.stats").isOk());
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.notify").isOk());
    DOCTEST_CHECK_EQ(runningCount(), 1);   // ← 回退守卫即红：二次清扫会把它清成 failed

    mod.onStop();
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.stats").isFail());
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.notify").isFail());
    mod.onStop();    // 双 onStop：no-op
    mod.onStart();   // off→on 循环：工具恢复
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.stats").isOk());
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.notify").isOk());
    mod.onStop();
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.stats").isFail());
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.notify").isFail());
    return true;
})

// onStart 建 scheduler_ 并 start()；onStop 的 stopAll() 排在「全取消 → 全 join → 清容器」
// 之后、unregisterTool("app.stats") 之前。断言三件：cron 真被 tick 线程派发（装配缺失即红）、
// 在跑 run 收尾落 cancelled、onStop 之后工具与上游请求都不再发生（收尾不外溢）。
// 时钟经 Deps::schedulerNow 注入假时钟；tick 轮询粒度 200ms 是唯一的墙钟等待。
REGISTER_TEST(agent_module_onstop_stops_scheduler_runs,
              "agent_module: onStop 收口 Scheduler 在跑 run（cancel→join→停线程→注销工具）", {
    test_support::TestDb tdb("agenttools", "schedstop");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");   // 起点干净
    core::ToolRegistry::instance().unregisterTool("hot.list");
    core::ToolRegistry::instance().unregisterTool("test.slow");
    auto slow = std::make_shared<SlowTool>();
    SlowTool* tool = slow.get();
    DOCTEST_REQUIRE(core::ToolRegistry::instance().registerTool(slow).isOk());
    ToolGuard slowGuard{"test.slow"};

    module::agent::AgentStore store(tdb.handle());
    auto created = store.createTask("定时慢", "调用 test.slow 一次", "schedule",
                                    "default", 10, false, R"({"cron":"* * * * *"})");
    DOCTEST_REQUIRE(created.isOk());
    const int64_t taskId = created.value();

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    std::atomic<int64_t> fakeNow{3600 * 24};
    deps.schedulerNow = [&fakeNow] { return fakeNow.load(); };    // 假时钟注入
    int httpCalls = 0;
    deps.http = [&httpCalls](const platform::http::Request&) {
        ++httpCalls;
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"tool_use","content":[)"
                   R"({"type":"tool_use","id":"tu1","name":"test.slow","input":{}}],)"
                   R"("usage":{"input_tokens":10,"output_tokens":5}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    std::unique_ptr<module::agent::AgentModule> mod(new module::agent::AgentModule(deps));
    mod->onStart();
    fakeNow.store(3600 * 24 + 60);      // 推进一分钟 → tick 线程 ≤200ms 内探到翻转
    for (int i = 0; i < 500 && tool->calls.load() < 1; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    DOCTEST_REQUIRE_MESSAGE(tool->calls.load() == 1,
                            "tick 线程 5s 内未派发 cron run（装配缺失？）");

    mod->onStop();                       // 阻塞到 cancel+join+停线程完成
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.stats").isFail());
    DOCTEST_CHECK(core::ToolRegistry::instance().find("app.notify").isFail());
    DOCTEST_CHECK_EQ(tool->calls.load(), 1);   // onStop 后不再被调
    DOCTEST_CHECK_EQ(httpCalls, 1);            // join 真等到了 run 收尾，收尾后无新请求
    auto runs = store.listRuns(taskId, 10);
    DOCTEST_REQUIRE(runs.isOk());
    DOCTEST_REQUIRE_EQ(runs.value().size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(runs.value()[0].status, std::string("cancelled"));
    return true;
})

// 惰性装配契约：onStart 时配置来源未装配 → 早退（llm_ / loop_ / scheduler_ 均不建，
// 工具照常注册）；会话内后置注册服务后由**首次使用路径**（页面帧 / 手动启动）补建。
// 补建入口必须同时建 scheduler_，否则惰性路径下 cron 永不触发——本用例第二条 REQUIRE
// 钉的就是这个面。
REGISTER_TEST(agent_module_lazy_assembly_first_use,
              "agent_module: 配置来源后置注册 → 首次使用解析（手动起 run + 惰性补建 Scheduler 跑 cron）", {
    test_support::TestDb tdb("agenttools", "lazyassembly");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");   // 起点干净
    core::ToolRegistry::instance().unregisterTool("hot.list");

    module::agent::AgentStore store(tdb.handle());
    auto manual = store.createTask("手动", "直接回复完成", "manual", "default", 10, false);
    DOCTEST_REQUIRE(manual.isOk());
    auto scheduled = store.createTask("定时", "直接回复完成", "schedule", "default", 10,
                                      false, R"({"cron":"* * * * *"})");
    DOCTEST_REQUIRE(scheduled.isOk());

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = nullptr;   // 起点无服务（test_main 每用例 ServiceLocator::resetForTest）
    std::atomic<int64_t> fakeNow{3600 * 24};
    deps.schedulerNow = [&fakeNow] { return fakeNow.load(); };
    deps.http = [](const platform::http::Request&) {
        platform::http::Response res;
        res.statusCode = 200;
        res.body = R"({"id":"m1","stop_reason":"end_turn","content":[)"
                   R"({"type":"text","text":"done"}],)"
                   R"("usage":{"input_tokens":1,"output_tokens":1}})";
        return core::Result<platform::http::Response>::ok(res);
    };
    std::unique_ptr<module::agent::AgentModule> mod(new module::agent::AgentModule(deps));
    mod->onStart();   // 早退分支：LLM 通道未建，自带工具照常注册
    DOCTEST_REQUIRE(core::ToolRegistry::instance().find("app.stats").isOk());
    DOCTEST_REQUIRE(core::ToolRegistry::instance().find("app.notify").isOk());
    auto before = store.listRuns(manual.value(), 10);
    DOCTEST_REQUIRE(before.isOk());
    DOCTEST_REQUIRE(before.value().empty());   // 起点确无 run（下面的落行断言非空集恒真）

    // 后置注册：模拟会话内用户拨开 claude 模块（不 off→on 本模块）
    core::ScopedService<core::LlmProfileSource> late(&profile);

    const eui::Screen screen{1600.0f, 1000.0f};
    eui::Ui ui;
    ui.begin("agent_lazy_assembly");
    mod->prepareTaskFrame();
    const float secH0 = app::agent_section::sectionHeight(
        screen.width,
        {mod->taskCountForBridge(), mod->storeReadyForBridge()},
        core::theme::fontScale());
    mod->composeSectionInto(ui, 0.0f, 0.0f, screen.width, secH0);
    mod->composeOverlaysInto(ui, screen);
    ui.end();
    const auto* runBtn =
        ui.find("agent.task." + std::to_string(manual.value()) + ".run.bg");
    DOCTEST_REQUIRE_MESSAGE(runBtn != nullptr, "启动按钮未渲染（任务列表空？）");
    DOCTEST_REQUIRE(runBtn->onClick != nullptr);
    runBtn->onClick();

    auto waitCompleted = [&store](int64_t taskId) {
        for (int i = 0; i < 500; ++i) {
            auto runs = store.listRuns(taskId, 1);
            if (runs.isOk() && !runs.value().empty() &&
                runs.value().front().status == "completed") {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    DOCTEST_REQUIRE_MESSAGE(waitCompleted(manual.value()),
                            "首次使用路径未起 run（惰性解析缺失？）");
    DOCTEST_REQUIRE_MESSAGE(waitCompleted(scheduled.value()),
                            "惰性路径下 cron 未被派发（scheduler_ 未在同一入口补建？）");
    mod->onStop();
    return true;
})

// hot.list 注册进模块工具表（T3c2）：与 app.stats/app.notify 同一注册/注销口径。
// 非破坏性只读工具（isDestructive 默认 false）；AgentLoop 的工具表白名单经
// allSchemasJson 动态收集，注册进注册表即自动进 prompt，零硬编码。
REGISTER_TEST(agent_module_registers_hot_list,
              "agent_module: onStart 注册 hot.list（非破坏性）、onStop 注销（生命周期）", {
    test_support::TestDb tdb("agenttools", "modhot");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    core::ToolRegistry::instance().unregisterTool("hot.list");   // 起点干净

    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    deps.profileSource = &profile;
    std::unique_ptr<module::agent::AgentModule> mod(new module::agent::AgentModule(deps));

    DOCTEST_CHECK(core::ToolRegistry::instance().find("hot.list").isFail());
    mod->onStart();
    auto found = core::ToolRegistry::instance().find("hot.list");
    DOCTEST_REQUIRE(found.isOk());
    DOCTEST_CHECK_EQ(found.value()->name(), std::string("hot.list"));
    DOCTEST_CHECK_FALSE(found.value()->isDestructive());   // 拉热榜无不可逆副作用

    mod->onStop();
    DOCTEST_CHECK(core::ToolRegistry::instance().find("hot.list").isFail());
    return true;
})

REGISTER_TEST(agent_module_hot_list_reentry_idempotent,
              "agent_module: hot.list 随 onStart→onStop→onStart 循环恢复，双 onStart/双 onStop no-op", {
    test_support::TestDb tdb("agenttools", "hotreentry");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    core::ToolRegistry::instance().unregisterTool("hot.list");   // 起点干净
    module::agent::AgentModule mod({&tdb.handle(), &profile, nullptr});

    mod.onStart();
    DOCTEST_CHECK(core::ToolRegistry::instance().find("hot.list").isOk());
    mod.onStart();   // 双 onStart：no-op（started_ 闸，不重复注册）
    DOCTEST_CHECK(core::ToolRegistry::instance().find("hot.list").isOk());

    mod.onStop();
    DOCTEST_CHECK(core::ToolRegistry::instance().find("hot.list").isFail());
    mod.onStop();    // 双 onStop：no-op
    mod.onStart();   // off→on 循环：工具恢复
    DOCTEST_CHECK(core::ToolRegistry::instance().find("hot.list").isOk());
    mod.onStop();
    DOCTEST_CHECK(core::ToolRegistry::instance().find("hot.list").isFail());
    return true;
})

REGISTER_TEST(agent_module_hot_list_in_all_schemas,
              "agent_module: hot.list 注册后进入 allSchemasJson（AgentLoop 工具表动态收集，零硬编码）", {
    test_support::TestDb tdb("agenttools", "hotschema");
    test_support::FakeProfileSource profile;
    ToolGuard statsGuard{"app.stats", "app.notify", "hot.list"};
    core::ToolRegistry::instance().unregisterTool("app.stats");
    core::ToolRegistry::instance().unregisterTool("app.notify");
    core::ToolRegistry::instance().unregisterTool("hot.list");   // 起点干净
    module::agent::AgentModule mod({&tdb.handle(), &profile, nullptr});

    const std::string schemasBefore =
        core::ToolRegistry::instance().allSchemasJson();
    mod.onStart();
    const std::string schemas =
        core::ToolRegistry::instance().allSchemasJson();
    DOCTEST_CHECK_MESSAGE(schemas.find("hot.list") != std::string::npos,
                          "allSchemasJson 未收录 hot.list");
    DOCTEST_CHECK_MESSAGE(schemasBefore.find("hot.list") == std::string::npos,
                          "起点注册表已含 hot.list（前置清理失效）");
    mod.onStop();
    DOCTEST_CHECK(core::ToolRegistry::instance()
                      .allSchemasJson()
                      .find("hot.list") == std::string::npos);
    return true;
})

// ========================================================================
// UAT6 内置工具 14 件测试（文件五件 + bash + git 八件）
// 场景：用临时目录 fixture 做往返验证，禁全量套件
// ========================================================================

namespace {

// 将字符串包装为 JSON 字符串值（"..."）
std::string jsonStr(const std::string& s) { return "\"" + s + "\""; }

// 构建工具参数 JSON 字符串：每对 key、value（value 是已格式化的 JSON 值字符串）
// 按值接收以支持 brace-init
std::string buildArgs(std::vector<std::pair<std::string, std::string>> kvs) {
    std::ostringstream oss;
    oss << "{";
    for (size_t i = 0; i < kvs.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "\"" << kvs[i].first << "\":" << kvs[i].second;
    }
    oss << "}";
    return oss.str();
}

// 在 CWD 下建临时目录，注册清理回调，返回相对路径
struct TmpDir {
    std::filesystem::path dir;
    explicit TmpDir(const std::string& suffix) {
        std::string name = "agenttools_tmp_" + suffix + "_" +
                           std::to_string(std::chrono::steady_clock::now()
                                              .time_since_epoch()
                                              .count());
        dir = std::filesystem::current_path() / name;
        std::filesystem::create_directories(dir);
    }
    ~TmpDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string relPath() const {
        return std::filesystem::relative(dir, std::filesystem::current_path())
            .generic_string();
    }
    void writeFile(const std::string& fname, const std::string& content) {
        auto p = dir / fname;
        std::filesystem::create_directories(p.parent_path());
        std::ofstream f(p, std::ios::binary);
        f << content;
    }
};

} // namespace

// ========================================================================
// UAT6 内置工具 14 件测试（文件五件 + bash + git 八件）
// 工具参数用原始 JSON 字符串构建（不经过 platform::json 工厂）
// ========================================================================

REGISTER_TEST(builtin_fs_glob_patterns,
              "fs.glob: 通配搜索（* / ** / {a,b}），mtime 降序，上限 1000", {
    TmpDir td("fsglob");
    td.writeFile("a.cpp", "// cpp");
    td.writeFile("b.h", "// header");
    td.writeFile("sub/x.txt", "// nested");
    td.writeFile("a.h", "// another header");

    module::agent::registerAgentBuiltinTools();
    ToolGuard guard{"fs.glob", "fs.grep", "fs.read", "fs.write", "fs.edit",
                    "bash.run", "git.clone", "git.status", "git.log", "git.diff",
                    "git.branch", "git.checkout", "git.pull", "git.commit"};

    auto found = core::ToolRegistry::instance().find("fs.glob");
    DOCTEST_REQUIRE(found.isOk());

    std::string pattern = td.relPath() + "/*.{h,cpp}";
    auto r = found.value()->execute(core::ToolArgs{
        buildArgs({{"pattern", jsonStr(pattern)},
                   {"path", jsonStr(td.relPath())}})});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_FALSE(r.value().isError);

    auto parsed = platform::json::parse(r.value().contentJson);
    DOCTEST_REQUIRE(parsed.isOk());
    DOCTEST_CHECK(parsed.value().asObject().get("count").asInt() >= 1);

    auto r2 = found.value()->execute(core::ToolArgs{
        buildArgs({{"pattern", jsonStr("**/*.txt")},
                   {"path", jsonStr(td.relPath())}})});
    DOCTEST_REQUIRE(r2.isOk());
    auto p2 = platform::json::parse(r2.value().contentJson);
    DOCTEST_REQUIRE(p2.isOk());
    DOCTEST_CHECK_EQ(p2.value().asObject().get("count").asInt(), 1);  // ** 递归匹配 sub/x.txt

    auto r3 = found.value()->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r3.isOk());
    DOCTEST_CHECK(r3.value().isError);

    DOCTEST_CHECK(found.value()->schemaJson().find("fs.glob") != std::string::npos);
    DOCTEST_CHECK_FALSE(found.value()->isDestructive());
    return true;
})

REGISTER_TEST(builtin_fs_grep_modes,
              "fs.grep: 正则搜索三模式（content/files/count）+ 行号开关", {
    TmpDir td("fsgrep");
    td.writeFile("test.txt", "hello world\\nfoo bar\\nhello again\\nbaz qux\\n");

    module::agent::registerAgentBuiltinTools();
    ToolGuard guard{"fs.glob", "fs.grep", "fs.read", "fs.write", "fs.edit",
                    "bash.run", "git.clone", "git.status", "git.log", "git.diff",
                    "git.branch", "git.checkout", "git.pull", "git.commit"};

    auto found = core::ToolRegistry::instance().find("fs.grep");
    DOCTEST_REQUIRE(found.isOk());

    // content 模式
    auto r = found.value()->execute(core::ToolArgs{
        buildArgs({{"pattern", jsonStr("hello")},
                   {"path", jsonStr(td.relPath())}})});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_FALSE(r.value().isError);
    auto text = platform::json::parse(r.value().contentJson);
    DOCTEST_REQUIRE(text.isOk());
    std::string body = text.value().asString();
    DOCTEST_CHECK(body.find("test.txt") != std::string::npos);
    DOCTEST_CHECK(body.find("hello") != std::string::npos);

    // files 模式
    auto r2 = found.value()->execute(core::ToolArgs{
        buildArgs({{"pattern", jsonStr("hello")},
                   {"mode", jsonStr("files")},
                   {"path", jsonStr(td.relPath())}})});
    DOCTEST_REQUIRE(r2.isOk());
    auto p2 = platform::json::parse(r2.value().contentJson);
    DOCTEST_REQUIRE(p2.isOk());
    DOCTEST_CHECK(p2.value().asObject().get("count").asInt() >= 1);

    // count 模式
    auto r3 = found.value()->execute(core::ToolArgs{
        buildArgs({{"pattern", jsonStr("hello")},
                   {"mode", jsonStr("count")},
                   {"path", jsonStr(td.relPath())}})});
    DOCTEST_REQUIRE(r3.isOk());

    auto r4 = found.value()->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r4.isOk());
    DOCTEST_CHECK(r4.value().isError);
    return true;
})

REGISTER_TEST(builtin_fs_read_write_roundtrip,
              "fs.read/fs.write: 写后读往返，行号、offset/limit", {
    TmpDir td("fsread");
    std::string fname = td.relPath() + "/test.md";

    module::agent::registerAgentBuiltinTools();
    ToolGuard guard{"fs.glob", "fs.grep", "fs.read", "fs.write", "fs.edit",
                    "bash.run", "git.clone", "git.status", "git.log", "git.diff",
                    "git.branch", "git.checkout", "git.pull", "git.commit"};

    auto writeTool = core::ToolRegistry::instance().find("fs.write");
    DOCTEST_REQUIRE(writeTool.isOk());
    auto readTool = core::ToolRegistry::instance().find("fs.read");
    DOCTEST_REQUIRE(readTool.isOk());

    std::string content = "line1\\nline2\\nline3\\nline4\\nline5\\n";
    auto w = writeTool.value()->execute(core::ToolArgs{
        buildArgs({{"path", jsonStr(fname)},
                   {"content", jsonStr(content)}})});
    DOCTEST_REQUIRE(w.isOk());
    DOCTEST_CHECK_FALSE(w.value().isError);

    auto r = readTool.value()->execute(core::ToolArgs{
        buildArgs({{"path", jsonStr(fname)}})});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_FALSE(r.value().isError);
    auto text = platform::json::parse(r.value().contentJson);
    DOCTEST_REQUIRE(text.isOk());
    std::string body = text.value().asString();
    DOCTEST_CHECK(body.find("1\tline1") != std::string::npos);
    DOCTEST_CHECK(body.find("5\tline5") != std::string::npos);

    // offset/limit
    auto r2 = readTool.value()->execute(core::ToolArgs{
        buildArgs({{"path", jsonStr(fname)},
                   {"offset", "2"},
                   {"limit", "2"}})});
    DOCTEST_REQUIRE(r2.isOk());
    auto t2 = platform::json::parse(r2.value().contentJson);
    DOCTEST_REQUIRE(t2.isOk());
    DOCTEST_CHECK(t2.value().asString().find("2\tline2") != std::string::npos);

    auto r3 = readTool.value()->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r3.isOk());
    DOCTEST_CHECK(r3.value().isError);

    DOCTEST_CHECK(writeTool.value()->isDestructive());
    return true;
})

REGISTER_TEST(builtin_fs_edit_uniqueness,
              "fs.edit: 唯一匹配替换 / 多命中报错 / replace_all / 0 命中报错", {
    TmpDir td("fsedit");
    std::string fname = td.relPath() + "/data.txt";
    td.writeFile("data.txt", "hello world\\nhello universe\\nbye world\\n");

    module::agent::registerAgentBuiltinTools();
    ToolGuard guard{"fs.glob", "fs.grep", "fs.read", "fs.write", "fs.edit",
                    "bash.run", "git.clone", "git.status", "git.log", "git.diff",
                    "git.branch", "git.checkout", "git.pull", "git.commit"};

    auto editTool = core::ToolRegistry::instance().find("fs.edit");
    DOCTEST_REQUIRE(editTool.isOk());

    // 多命中 → 报错
    auto r1 = editTool.value()->execute(core::ToolArgs{
        buildArgs({{"path", jsonStr(fname)},
                   {"old_string", jsonStr("hello")},
                   {"new_string", jsonStr("hi")}})});
    DOCTEST_REQUIRE(r1.isOk());
    DOCTEST_CHECK(r1.value().isError);

    // replace_all
    auto r2 = editTool.value()->execute(core::ToolArgs{
        buildArgs({{"path", jsonStr(fname)},
                   {"old_string", jsonStr("hello")},
                   {"new_string", jsonStr("hi")},
                   {"replace_all", "true"}})});
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_CHECK_FALSE(r2.value().isError);

    // 0 命中
    auto r3 = editTool.value()->execute(core::ToolArgs{
        buildArgs({{"path", jsonStr(fname)},
                   {"old_string", jsonStr("NONEXISTENT")},
                   {"new_string", jsonStr("X")}})});
    DOCTEST_REQUIRE(r3.isOk());
    DOCTEST_CHECK(r3.value().isError);

    // 唯一匹配
    auto r4 = editTool.value()->execute(core::ToolArgs{
        buildArgs({{"path", jsonStr(fname)},
                   {"old_string", jsonStr("bye")},
                   {"new_string", jsonStr("goodbye")}})});
    DOCTEST_REQUIRE(r4.isOk());
    DOCTEST_CHECK_FALSE(r4.value().isError);

    DOCTEST_CHECK(editTool.value()->isDestructive());
    return true;
})

REGISTER_TEST(builtin_bash_run_echo,
              "bash.run: 平台 shell echo 回显 + 非零退出码 isError", {
    module::agent::registerAgentBuiltinTools();
    ToolGuard guard{"fs.glob", "fs.grep", "fs.read", "fs.write", "fs.edit",
                    "bash.run", "git.clone", "git.status", "git.log", "git.diff",
                    "git.branch", "git.checkout", "git.pull", "git.commit"};

    auto shell = core::ToolRegistry::instance().find("bash.run");
    DOCTEST_REQUIRE(shell.isOk());

    auto r = shell.value()->execute(core::ToolArgs{
        buildArgs({{"cmd", jsonStr("echo hello_agent")}})});
    DOCTEST_REQUIRE(r.isOk());
    // 失败现场带内容：isError=true 时 contentJson 就是工具错误文本
    DOCTEST_CHECK_MESSAGE(!r.value().isError,
                          "bash.run 结果: " + r.value().contentJson);

    auto parsed = platform::json::parse(r.value().contentJson);
    DOCTEST_REQUIRE(parsed.isOk());
    auto obj = parsed.value().asObject();
    DOCTEST_CHECK_EQ(obj.get("exit_code").asInt(), 0);
    DOCTEST_CHECK(obj.get("stdout").asString().find("hello_agent") != std::string::npos);

    // 非零退出码
    auto r2 = shell.value()->execute(core::ToolArgs{
        buildArgs({{"cmd", jsonStr("exit 1")}})});
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_CHECK(r2.value().isError);

    auto r3 = shell.value()->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r3.isOk());
    DOCTEST_CHECK(r3.value().isError);

    DOCTEST_CHECK(shell.value()->isDestructive());
    auto schemaParsed = platform::json::parse(shell.value()->schemaJson());
    DOCTEST_CHECK(schemaParsed.isOk());
    return true;
})

REGISTER_TEST(builtin_git_smoke,
              "git.*: status smoke + commit isDestructive + bad-repo error", {
    // runner 环境守卫（2026-11-03 CI 首跑 0ms 红）：spawn「git」解析失败即环境
    // 缺口而非工具语义回归——git 不在 PATH 时跳过，语义由本机档把守
    if (!platform::executableOnPath("git")) {
        DOCTEST_SKIP("runner PATH 无 git 可执行——工具语义回归由本机档把守");
    }
    module::agent::registerAgentBuiltinTools();
    ToolGuard guard{"fs.glob", "fs.grep", "fs.read", "fs.write", "fs.edit",
                    "bash.run", "git.clone", "git.status", "git.log", "git.diff",
                    "git.branch", "git.checkout", "git.pull", "git.commit"};

    platform::json::JsonObject args;
    // 仓库路径用 repoRoot() 自发现，不写死绝对路径——CI checkout 在
    // D:/a/DevDesk/...，写死本机路径会让 git.status 对不存在路径返回错误
    args.set("repo", platform::json::makeString(
                         test_temp::repoRoot().generic_string()));

    auto tool = core::ToolRegistry::instance().find("git.status");
    DOCTEST_REQUIRE(tool.isOk());
    auto r = tool.value()->execute(core::ToolArgs{
        platform::json::stringify(platform::json::JsonValue(args)).value()});
    // 载荷随行诊断：CI runner 上此用例曾「FAIL 但零断言行」（2026-10-26），把
    // 工具级错误文本带进断言消息，失败时一眼看到 git 报了什么
    DOCTEST_REQUIRE_MESSAGE(r.isOk(), "git.status 执行通道失败: " +
                                          (r.isOk() ? "" : r.errorMessage()));
    DOCTEST_CHECK_MESSAGE(!r.value().isError,
                          "git.status 报错，载荷: " + r.value().contentJson);

    auto commit = core::ToolRegistry::instance().find("git.commit");
    DOCTEST_REQUIRE(commit.isOk());
    DOCTEST_CHECK(commit.value()->isDestructive());

    TmpDir td2("gitnone");
    platform::json::JsonObject badArgs;
    badArgs.set("repo", platform::json::makeString(td2.relPath()));
    auto bad = tool.value()->execute(core::ToolArgs{
        platform::json::stringify(platform::json::JsonValue(badArgs)).value()});
    DOCTEST_REQUIRE_MESSAGE(bad.isOk(), "坏仓库探测执行通道失败: " +
                                            (bad.isOk() ? "" : bad.errorMessage()));
    DOCTEST_CHECK(bad.value().isError);
    return true;
})

REGISTER_TEST(builtin_schema_json_validity,
              "内置工具 14 件: schemaJson 全部合法 JSON", {
    module::agent::registerAgentBuiltinTools();
    ToolGuard guard{"fs.glob", "fs.grep", "fs.read", "fs.write", "fs.edit",
                    "bash.run", "git.clone", "git.status", "git.log", "git.diff",
                    "git.branch", "git.checkout", "git.pull", "git.commit"};

    const char* kNames[] = {
        "fs.glob",    "fs.grep",    "fs.read",   "fs.write", "fs.edit",
        "bash.run",   "git.clone",  "git.status","git.log", "git.diff",
        "git.branch", "git.checkout","git.pull", "git.commit"};

    for (const char* name : kNames) {
        auto found = core::ToolRegistry::instance().find(name);
        DOCTEST_REQUIRE_MESSAGE(found.isOk(),
                                std::string("工具 ") + name + " 未注册");
        const std::string schema = found.value()->schemaJson();
        DOCTEST_CHECK_MESSAGE(
            schema.find("\"name\":\"" + std::string(name) + "\"") !=
                std::string::npos,
            name + std::string(" schema 不含正确 name"));
        DOCTEST_CHECK_MESSAGE(schema.find("input_schema") != std::string::npos,
                              name + std::string(" schema 缺 input_schema"));
        auto parsed = platform::json::parse(schema);
        DOCTEST_CHECK_MESSAGE(parsed.isOk(),
                              name + std::string(" schema 非合法 JSON: ") +
                                  parsed.errorMessage());
    }
    return true;
})

// process_runner 128KB 载荷的跨平台装配（2026-11-03 CI 实证：runner 无 /bin/sh，
// Windows 侧 CreateProcessW 解析不了 POSIX 路径）——POSIX 用 dd 现产零字节；
// Windows 用 cmd type 输出临时文件（子进程 stdout 同样超 64KB 管道上限，死锁
// 场景等价）。平台分支收在文件作用域 helper：REGISTER_TEST 宏参内嵌 #if 指令
// 是未定义行为（-Werror=-Wembedded-directive 拦）。
struct PrPayload {
    std::vector<std::string> argv;
    std::size_t tailBytes = 0;
    std::filesystem::path file;  // Windows 分支的临时文件，析构即删
    ~PrPayload() {
        if (!file.empty()) {
            std::error_code ec;
            std::filesystem::remove(file, ec);
        }
    }
};

inline PrPayload makePrPayload() {
    PrPayload p;
#if defined(_WIN32)
    // 文件落 cwd（测试进程 = build-release/，可写）+ 相对文件名：绝对路径经
    // ProcessRunner 的 arg 拼接进 cmd /c 后引号嵌套被吃（2026-11-03 R5 实证
    // got=9 = type 零输出 = 文件没找到），相对名无空格无引号绕开整个引号坑
    p.file = std::filesystem::current_path() / "devdesk_test_pr_128k.bin";
    {
        std::ofstream f(p.file, std::ios::binary);
        const std::string block(1024, 'x');
        for (int i = 0; i < 128; ++i) f.write(block.data(), block.size());
    }
    p.argv = {"cmd", "/c", "type devdesk_test_pr_128k.bin & echo TAIL_OK"};
    p.tailBytes = 10;  // "TAIL_OK\r\n"（cmd echo 带 CRLF）
#else
    p.argv = {"/bin/sh", "-c",
              "dd if=/dev/zero bs=1024 count=128 2>/dev/null; echo TAIL_OK"};
    p.tailBytes = 8;  // "TAIL_OK\n"
#endif
    return p;
}

REGISTER_TEST(process_runner_large_stdout_no_deadlock,
              "process_runner: 子进程输出超管道缓冲(128KB) → 全量收回、不误杀不截断", {
    // 场景：agent bash.run 跑编译/扫描类命令，输出一超 64KB 管道上限，
    // 「先等退出再读输出」的实现会让子进程卡在 write、父进程卡在 wait。
    // 防的具体事故：设了超时 → 子进程被误杀 + 输出截断；不设 → 永久挂死。
    DOCTEST_REQUIRE(platform::processRunnerSupported());
    auto runner = platform::systemProcessRunner();
    const PrPayload payload = makePrPayload();
    auto r = runner(payload.argv, "", "", 20000);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_MESSAGE(!r.value().timedOut,
                          "大输出不应触发超时误杀（timedOut=true 即死锁病复发）");
    DOCTEST_CHECK_EQ(r.value().exitCode, 0);
    // 全量收回：128*1024 载荷 + 尾标记。尾标记字节两档（"TAIL_OK\r\n"=9——
    // R6 实证 cmd 原样 CRLF 不归一；"TAIL_OK\n"=8 POSIX）；载荷缺一个字节
    // 都会撞出这两档之外 = 截断
    const std::size_t got = r.value().stdoutText.size();
    DOCTEST_CHECK_MESSAGE(got == 128 * 1024 + 8 || got == 128 * 1024 + 9,
                          "stdout 尺寸越界（截断或多收）: " + std::to_string(got));
    DOCTEST_CHECK(r.value().stdoutText.substr(128 * 1024).rfind("TAIL_OK", 0) ==
                  0);
    return true;
})