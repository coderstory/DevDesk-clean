// tests/test_modules/test_agent_detail_layout.cpp
// 智能体任务详情弹窗布局与重设计回归测试（标准壳 ExtraWide 720 + contentHeightProvider +
// 事实带 + 下划线 Tab + 流式记录卡 + 按 status 着色选中态 + 2 行省略原地展开）。
//
// 过滤子串：detail_layout（ASCII 可 grep）
#include "doctest.h"
#include "test_support.h"

#include "core/router.h"
#include "core/theme.h"
#include "core/tool.h"
#include "agent_section_bridge.h"
#include "module_agent/agent_module.h"
#include "module_agent/agent_store.h"
#include "platform/http_client.h"

#include <eui/dsl_base.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace {

using namespace module::agent;

const eui::Screen kScreenBig{1600.0f, 1000.0f};
const eui::Screen kScreenMin{1200.0f, 720.0f};

void composeTo(eui::Ui& ui, AgentModule& mod, const eui::Screen& screen,
               const char* pageId) {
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

bool nearPx(float a, float b, float tol = 1.0f) { return std::fabs(a - b) <= tol; }

bool clickId(eui::Ui& ui, const std::string& id) {
    auto* el = ui.find(id);
    if (el == nullptr || !el->onClick) return false;
    el->onClick();
    return true;
}

bool openDetailDialog(eui::Ui& ui, const std::string& tid) {
    return clickId(ui, "agent.task." + tid + ".detail");
}

struct DetailFixture {
    test_support::TestDb tdb;
    test_support::FakeProfileSource profile;
    AgentStore store;
    AgentModule::Deps deps;
    AgentModule mod;
    int64_t taskId = 0;

    static AgentModule::Deps makeDeps(test_support::TestDb& db,
                                      test_support::FakeProfileSource& prof) {
        AgentModule::Deps deps;
        deps.db = &db.handle();
        deps.profileSource = &prof;
        deps.http = [](const platform::http::Request&) {
            platform::http::Response res;
            res.statusCode = 200;
            res.body = "{}";
            return core::Result<platform::http::Response>::ok(res);
        };
        return deps;
    }

    DetailFixture(const char* dbTag, const char* dbName)
        : tdb(dbTag, dbName),
          store(tdb.handle()),
          deps(makeDeps(tdb, profile)),
          mod(deps) {
        mod.onStart();
    }
    ~DetailFixture() { mod.onStop(); }

    bool seedTask(const char* name, const char* triggerType = "manual",
                  const char* triggerCfg = "") {
        auto created = store.createTask(name, "布局验证目标", triggerType,
                                        "default", 10, false, triggerCfg);
        if (created.isFail()) return false;
        taskId = created.value();
        auto r = store.startRun(taskId);
        if (r.isFail()) return false;
        if (!store.appendMessage(r.value(), 0, "user",
                                 R"([{"type":"text","text":"布局探针"}])",
                                 std::nullopt).isOk()) {
            return false;
        }
        return store.finishRun(r.value(), "completed", 2, 120, 340,
                               std::nullopt).isOk();
    }
};

struct FontScaleGuard {
    float saved;
    explicit FontScaleGuard(float next) : saved(core::theme::fontScale()) {
        core::theme::setFontScale(next);
    }
    ~FontScaleGuard() { core::theme::setFontScale(saved); }
};

REGISTER_TEST(agent_ui_detail_layout_elastic_1600x1000,
              "detail_layout: 标准壳 ExtraWide 720 + 事实带 + 2px 绿下划线 Tab + 单条紧凑高", {
    DetailFixture fx("agentdl", "wide");
    DOCTEST_REQUIRE(fx.seedTask("标准壳布局任务"));

    eui::Ui ui;
    composeTo(ui, fx.mod, kScreenBig, "layout_elastic_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(fx.taskId)));

    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreenBig, "layout_elastic_2");

    const auto* panel = ui2.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE_MESSAGE(panel != nullptr, "缺 panel");
    DOCTEST_CHECK_MESSAGE(nearPx(panel->frame.width, 720.0f),
                          "ExtraWide 面板宽应 720，实测 " +
                              std::to_string(panel->frame.width));
    DOCTEST_CHECK_MESSAGE(panel->frame.height >= 319.0f &&
                              panel->frame.height <= 440.0f,
                          "单条记录面板高应紧致收拢至 [320,440]，实测 " +
                              std::to_string(panel->frame.height));

    const auto* title = ui2.find("agent.dialog.detail.title");
    DOCTEST_REQUIRE(title != nullptr);
    DOCTEST_CHECK_EQ(title->text, std::string("标准壳布局任务"));

    // 旧三摘要卡与头区重复按钮/kicker 已彻底退场
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.summary.last") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.summary.next") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.summary.stats") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.header.kicker") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.close") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.edit") == nullptr);

    // 事实带 + 2px 绿下划线 Tab 在场
    DOCTEST_REQUIRE(ui2.find("agent.dialog.detail.fact") != nullptr);
    const auto* indicator0 = ui2.find("agent.dialog.detail.nav.item.0.indicator");
    DOCTEST_REQUIRE(indicator0 != nullptr);
    const auto& tok = core::theme::current();
    DOCTEST_CHECK(nearPx(indicator0->frame.height, 2.0f));
    DOCTEST_CHECK(nearPx(indicator0->color.r, tok.colors.primary.r, 0.02f) &&
                  nearPx(indicator0->color.g, tok.colors.primary.g, 0.02f) &&
                  nearPx(indicator0->color.b, tok.colors.primary.b, 0.02f));
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.nav.item.1.indicator") == nullptr);

    // 标准壳底栏按钮（关闭 | 编辑任务）在场且收在面板内
    const auto* cancelBg = ui2.find("agent.dialog.detail.cancel.bg");
    const auto* confirmBg = ui2.find("agent.dialog.detail.confirm.bg");
    DOCTEST_REQUIRE(cancelBg != nullptr && confirmBg != nullptr);
    DOCTEST_CHECK(cancelBg->frame.x + cancelBg->frame.width <=
                  confirmBg->frame.x + 0.5f);
    DOCTEST_CHECK(confirmBg->frame.y + confirmBg->frame.height <=
                  panel->frame.y + panel->frame.height + 0.5f);
    return true;
})

REGISTER_TEST(agent_ui_detail_layout_narrow_700x560,
              "detail_layout: 窄窗 700×560——面板宽 604（700-96）、三档 Tab 互斥切换、详情指标折 2×2", {
    DetailFixture fx("agentdl", "narrow");
    DOCTEST_REQUIRE(fx.seedTask("窄窗测试"));

    const eui::Screen kScreen700{700.0f, 560.0f};
    eui::Ui ui;
    composeTo(ui, fx.mod, kScreen700, "layout_narrow_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(fx.taskId)));

    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreen700, "layout_narrow_2");
    const auto* panel = ui2.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(panel->frame.width, 604.0f),
                          "窄窗宽应钳至 700-96=604，实测 " +
                              std::to_string(panel->frame.width));
    DOCTEST_CHECK(panel->frame.height <= 560.0f - 96.0f + 0.5f);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist") != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.detail") == nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.config.scroll") == nullptr);

    // 切运行详情（窄窗 604-48-28=528 < 560 → 2×2 指标网格）
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui3;
    composeTo(ui3, fx.mod, kScreen700, "layout_narrow_3");
    DOCTEST_REQUIRE(ui3.find("agent.dialog.detail.detail") != nullptr);
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.detail.metrics.r0") != nullptr);
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.detail.metrics.r1") != nullptr);

    // 切任务配置
    DOCTEST_REQUIRE(clickId(ui3, "agent.dialog.detail.nav.item.2.bg"));
    eui::Ui ui4;
    composeTo(ui4, fx.mod, kScreen700, "layout_narrow_4");
    DOCTEST_REQUIRE(ui4.find("agent.dialog.detail.config.scroll") != nullptr);
    DOCTEST_CHECK(ui4.find("agent.dialog.detail.runlist") == nullptr);
    DOCTEST_CHECK(ui4.find("agent.dialog.detail.detail") == nullptr);
    return true;
})

REGISTER_TEST(agent_ui_detail_layout_shortwide_900x600,
              "detail_layout: 矮窗 900×600——宽 720、高 ≤504、运行详情单层 scrollView 无双层 msgscroll", {
    DetailFixture fx("agentdl", "shortw");
    DOCTEST_REQUIRE(fx.seedTask("矮窗测试"));

    const eui::Screen kScreen900{900.0f, 600.0f};
    eui::Ui ui;
    composeTo(ui, fx.mod, kScreen900, "layout_shortw_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(fx.taskId)));

    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreen900, "layout_shortw_2");
    const auto* panel = ui2.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK(nearPx(panel->frame.width, 720.0f));
    DOCTEST_CHECK(panel->frame.height <= 600.0f - 96.0f + 0.5f);

    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui2n;
    composeTo(ui2n, fx.mod, kScreen900, "layout_shortw_2n");
    DOCTEST_REQUIRE(ui2n.find("agent.dialog.detail.detail.scroll") != nullptr);
    DOCTEST_CHECK(ui2n.find("agent.dialog.detail.msgs.body") == nullptr);

    DOCTEST_REQUIRE(clickId(ui2n, "agent.dialog.detail.msgs.toggle"));
    eui::Ui ui3;
    composeTo(ui3, fx.mod, kScreen900, "layout_shortw_3");
    DOCTEST_REQUIRE(ui3.find("agent.dialog.detail.msgs.body") != nullptr);
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.msgscroll") == nullptr);
    return true;
})

REGISTER_TEST(agent_ui_detail_layout_need339_header_clear_of_cards,
              "detail_layout: 纵向层级无遮挡——标题底 ≤ 事实带顶 ≤ Tab 顶 ≤ 主体顶", {
    DetailFixture fx("agentdl", "ovl");
    DOCTEST_REQUIRE(fx.seedTask("遮挡回归任务"));

    eui::Ui ui;
    composeTo(ui, fx.mod, kScreenMin, "layout_ovl_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(fx.taskId)));
    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreenMin, "layout_ovl_2");

    const auto* title = ui2.find("agent.dialog.detail.title");
    const auto* fact = ui2.find("agent.dialog.detail.fact");
    const auto* nav = ui2.find("agent.dialog.detail.nav");
    const auto* runlist = ui2.find("agent.dialog.detail.runlist");
    DOCTEST_REQUIRE(title && fact && nav && runlist);
    DOCTEST_CHECK(title->frame.y + title->frame.height <= fact->frame.y + 0.5f);
    DOCTEST_CHECK(fact->frame.y + fact->frame.height <= nav->frame.y + 0.5f);
    DOCTEST_CHECK(nav->frame.y + nav->frame.height <= runlist->frame.y + 0.5f);
    return true;
})

// ---- 以下为 need#529 新增专项回归用例 ----

REGISTER_TEST(agent_ui_detail_runcard_flow_columns_derived_from_content,
              "detail_layout: 记录卡列宽随内容派生（时间与状态无固定空沟，100%/125% 均紧致零重叠）", {
    DetailFixture fx("agentdl", "flowcol");
    DOCTEST_REQUIRE(fx.seedTask("流式列宽任务"));

    for (float scale : {1.0f, 1.25f}) {
        FontScaleGuard guard(scale);
        eui::Ui ui;
        composeTo(ui, fx.mod, kScreenBig, "flowcol_1");
        if (ui.find("agent.dialog.detail.panel") == nullptr) {
            DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(fx.taskId)));
        }
        eui::Ui ui2;
        composeTo(ui2, fx.mod, kScreenBig, "flowcol_2");

        const auto* pill = ui2.find("agent.dialog.detail.runlist.0.status.pill");
        const auto* timeEl = ui2.find("agent.dialog.detail.runlist.0.time");
        const auto* durEl = ui2.find("agent.dialog.detail.runlist.0.duration");
        const auto* idEl = ui2.find("agent.dialog.detail.runlist.0.id");
        DOCTEST_REQUIRE(pill && timeEl && durEl && idEl);

        const float gapPillTime =
            timeEl->frame.x - (pill->frame.x + pill->frame.width);
        const float gapTimeDur =
            durEl->frame.x - (timeEl->frame.x + timeEl->frame.width);
        DOCTEST_CHECK_MESSAGE(nearPx(gapPillTime, 10.0f, 1.5f),
                              "状态胶囊与时间间距应约 10px（无 110px 空沟），实测 " +
                                  std::to_string(gapPillTime));
        DOCTEST_CHECK_MESSAGE(nearPx(gapTimeDur, 12.0f, 1.5f),
                              "时间与耗时间距应约 12px（无 950px 空沟），实测 " +
                                  std::to_string(gapTimeDur));
        DOCTEST_CHECK(durEl->frame.x + durEl->frame.width < idEl->frame.x);
    }
    return true;
})

REGISTER_TEST(agent_ui_detail_failed_selected_uses_error_status_color,
              "detail_layout: 失败记录选中态按 status 着色（红色左锚条与红边，绝非绿框）", {
    DetailFixture fx("agentdl", "failcol");
    auto created = fx.store.createTask("失败语义测试", "检查报错", "manual",
                                       "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t tid = created.value();
    auto r = fx.store.startRun(tid);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(fx.store.finishRun(r.value(), "failed", 0, std::nullopt,
                                       std::nullopt,
                                       std::string("上游接口 500 错误")).isOk());

    eui::Ui ui;
    composeTo(ui, fx.mod, kScreenBig, "failcol_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(tid)));
    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreenBig, "failcol_2");

    const auto& tok = core::theme::current();
    const auto* accent = ui2.find("agent.dialog.detail.runlist.0.accent");
    const auto* bg = ui2.find("agent.dialog.detail.runlist.0.bg");
    DOCTEST_REQUIRE(accent != nullptr && bg != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist.0.focus") == nullptr);
    DOCTEST_CHECK(nearPx(accent->color.r, tok.colors.error.r, 0.02f) &&
                  nearPx(accent->color.g, tok.colors.error.g, 0.02f) &&
                  nearPx(accent->color.b, tok.colors.error.b, 0.02f));
    DOCTEST_CHECK(nearPx(bg->border.color.r, tok.colors.error.r, 0.02f) &&
                  nearPx(bg->border.color.g, tok.colors.error.g, 0.02f) &&
                  nearPx(bg->border.color.b, tok.colors.error.b, 0.02f));
    // 绝非绿色 primary 边框
    DOCTEST_CHECK(!(nearPx(bg->border.color.r, tok.colors.primary.r, 0.02f) &&
                    nearPx(bg->border.color.g, tok.colors.primary.g, 0.02f)));
    // 选中失败卡去内红框，改顶 1px 细分隔
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist.0.errbox.div") != nullptr);
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.runlist.0.errbox.bg") == nullptr);
    return true;
})

REGISTER_TEST(agent_ui_detail_single_run_compact_height_no_400px_void,
              "detail_layout: 单条记录弹窗高紧贴自然高（无 400px 空洞），20 条时钳制至 640", {
    DetailFixture fx("agentdl", "compacth");
    DOCTEST_REQUIRE(fx.seedTask("单条高度任务"));

    eui::Ui ui;
    composeTo(ui, fx.mod, kScreenBig, "compacth_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(fx.taskId)));
    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreenBig, "compacth_2");

    const auto* panel1 = ui2.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel1 != nullptr);
    DOCTEST_CHECK_MESSAGE(panel1->frame.height >= 319.0f &&
                              panel1->frame.height < 440.0f,
                          "单条记录弹窗应紧致收拢，实测高 " +
                              std::to_string(panel1->frame.height));

    // 再补 19 条记录达到上限 20 → 弹窗高升至 640 上限并显尾注
    for (int i = 0; i < 19; ++i) {
        auto r = fx.store.startRun(fx.taskId);
        DOCTEST_REQUIRE(r.isOk());
        DOCTEST_REQUIRE(fx.store.finishRun(r.value(), "completed", 1,
                                           std::nullopt, std::nullopt,
                                           std::nullopt).isOk());
    }
    // need#533：onPageEnter 随 Router 页删除——置脏走公开测试缝，
    // prepareTaskFrame 详表随刷新重载（taskRuns_ 才能长到 20 条）
    fx.mod.markTasksDirtyForTest();
    eui::Ui ui3;
    composeTo(ui3, fx.mod, kScreenBig, "compacth_3");
    const auto* panel20 = ui3.find("agent.dialog.detail.panel");
    DOCTEST_REQUIRE(panel20 != nullptr);
    DOCTEST_CHECK_MESSAGE(nearPx(panel20->frame.height, 640.0f, 1.0f),
                          "20 条记录弹窗高应钳至 640，实测 " +
                              std::to_string(panel20->frame.height));
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.runlist.note") != nullptr);
    return true;
})

REGISTER_TEST(agent_ui_detail_long_error_two_line_ellipsis_and_inline_expand,
              "detail_layout: 长错误 2 行省略、点击「展开全文」原地展开且不切 Tab", {
    DetailFixture fx("agentdl", "longerr");
    auto created = fx.store.createTask("长错误任务", "验证折行", "manual",
                                       "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t tid = created.value();
    const std::string longErr =
        "LLM 配置不可用：当前没有任何激活的 Claude profile，请前往 Claude "
        "配置页面检查 Base URL、API Key 以及默认模型槽位绑定；如仍持续失败，"
        "请确认代理端口未被占用、TLS 证书链完整，且账号配额未超限。"
        "附加诊断尾巴-END_MARKER_529";
    auto r = fx.store.startRun(tid);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(fx.store.finishRun(r.value(), "failed", 0, std::nullopt,
                                       std::nullopt, longErr).isOk());

    eui::Ui ui;
    composeTo(ui, fx.mod, kScreenBig, "longerr_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(tid)));
    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreenBig, "longerr_2");

    const auto* cardBefore = ui2.find("agent.dialog.detail.runlist.0");
    const auto* errBefore = ui2.find("agent.dialog.detail.runlist.0.err");
    const auto* expandBtn = ui2.find("agent.dialog.detail.runlist.0.err.expand");
    DOCTEST_REQUIRE(cardBefore && errBefore && expandBtn);
    DOCTEST_CHECK(errBefore->text.find("END_MARKER_529") == std::string::npos);
    DOCTEST_CHECK(errBefore->text.size() >= 3 &&
                  errBefore->text.substr(errBefore->text.size() - 3) == "…");
    DOCTEST_CHECK_EQ(expandBtn->text, std::string("展开全文"));
    const float hBefore = cardBefore->frame.height;

    // 点击展开：必须留在 Tab 0（不切运行详情），卡片自然增高且显示全文
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.runlist.0.err.expand"));
    eui::Ui ui3;
    composeTo(ui3, fx.mod, kScreenBig, "longerr_3");
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.runlist") != nullptr);
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.detail") == nullptr);
    const auto* cardAfter = ui3.find("agent.dialog.detail.runlist.0");
    const auto* errAfter = ui3.find("agent.dialog.detail.runlist.0.err");
    const auto* collapseBtn = ui3.find("agent.dialog.detail.runlist.0.err.expand");
    DOCTEST_REQUIRE(cardAfter && errAfter && collapseBtn);
    // wrapTextToWidth 逐码点折行可能把 ASCII 标记切开（如 529 中 2|9 之间换行），
    // 断言按换行扁平化后匹配（产品只须保真全文，不承诺 ASCII 词不断行）
    std::string flatText;
    flatText.reserve(errAfter->text.size());
    for (char c : errAfter->text) {
        if (c != '\n') flatText += c;
    }
    DOCTEST_CHECK_MESSAGE(flatText.find("END_MARKER_529") != std::string::npos,
                          "展开后扁平文本未含完整标记，按钮: " + collapseBtn->text);
    DOCTEST_CHECK_EQ(collapseBtn->text, std::string("收起"));
    DOCTEST_CHECK(cardAfter->frame.height > hBefore + 1.0f);
    return true;
})

REGISTER_TEST(agent_ui_detail_manual_task_hides_next_run,
              "detail_layout: 手动任务事实带不显示「下次执行」与废话，定时任务显示下次执行", {
    DetailFixture fx("agentdl", "manualnext");
    DOCTEST_REQUIRE(fx.seedTask("手动任务", "manual", ""));

    auto schedCreated = fx.store.createTask("定时任务", "每日汇总", "schedule",
                                            "default", 10, false,
                                            R"({"cron":"0 18 * * *"})");
    DOCTEST_REQUIRE(schedCreated.isOk());
    const int64_t schedId = schedCreated.value();

    eui::Ui ui;
    composeTo(ui, fx.mod, kScreenBig, "manualnext_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(fx.taskId)));
    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreenBig, "manualnext_2");

    const auto* trig = ui2.find("agent.dialog.detail.fact.trigger");
    DOCTEST_REQUIRE(trig != nullptr);
    DOCTEST_CHECK_EQ(trig->text, std::string("手动触发"));
    DOCTEST_CHECK(ui2.find("agent.dialog.detail.fact.next") == nullptr);

    // 关窗后改开定时任务：事实带应出现下次执行
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.cancel.bg"));
    eui::Ui ui3;
    composeTo(ui3, fx.mod, kScreenBig, "manualnext_3");
    DOCTEST_REQUIRE(openDetailDialog(ui3, std::to_string(schedId)));
    eui::Ui ui4;
    composeTo(ui4, fx.mod, kScreenBig, "manualnext_4");
    const auto* schedNext = ui4.find("agent.dialog.detail.fact.next");
    DOCTEST_REQUIRE(schedNext != nullptr);
    DOCTEST_CHECK(schedNext->text.rfind("下次 ", 0) == 0);
    return true;
})

REGISTER_TEST(agent_ui_detail_claude_hint_unregistered_stays_and_toasts,
              "detail_layout: Claude 模块未注册时点「前往 Claude 配置」留在弹窗并弹 toast、不回退首页", {
    DetailFixture fx("agentdl", "unregclaude");
    auto created = fx.store.createTask("配置错误任务", "校验引导", "manual",
                                       "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t tid = created.value();
    auto r = fx.store.startRun(tid);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(fx.store.finishRun(r.value(), "failed", 0, std::nullopt,
                                       std::nullopt,
                                       std::string("LLM 配置不可用：未配置 API Key")).isOk());

    // Router 未注册 ClaudeProxy
    core::Router router;
    test_support::ScopedAppRouter scoped(&router);
    // Mcp 页桩：fixture 要让「当前页=Mcp」成立（navigateTo 只对已注册页生效）
    struct McpPageStub : ::core::Module {
        ::core::PageId pageId() const override { return ::core::PageId::Mcp; }
        std::string displayName() const override { return "MCP"; }
        std::string iconGlyph() const override { return "\xEF\x87\xA6"; }
        void compose(eui::Ui&, const eui::Screen&) override {}
    } mcpStub;
    router.registerModule(&mcpStub);
    router.navigateTo(core::PageId::Mcp);

    eui::Ui ui;
    composeTo(ui, fx.mod, kScreenBig, "unreg_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(tid)));
    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreenBig, "unreg_2");

    const auto* hintBtn = ui2.find("agent.dialog.detail.runlist.0.err.hint");
    DOCTEST_REQUIRE(hintBtn != nullptr);
    DOCTEST_CHECK_EQ(hintBtn->text, std::string("前往 Claude 配置"));
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.runlist.0.err.hint"));

    eui::Ui ui3;
    composeTo(ui3, fx.mod, kScreenBig, "unreg_3");
    // 弹窗未关、路由仍在 Mcp（绝不回退 Home）、且弹出提示 toast
    DOCTEST_CHECK(ui3.find("agent.dialog.detail.panel") != nullptr);
    DOCTEST_CHECK(router.currentPage() == core::PageId::Mcp);
    const auto* toastMsg = ui3.find("agent.detail.toast.message");
    DOCTEST_REQUIRE(toastMsg != nullptr);
    DOCTEST_CHECK(toastMsg->text.find("Claude") != std::string::npos);
    return true;
})

REGISTER_TEST(agent_ui_detail_msgs_toggle_not_clipped_with_source_and_error,
              "detail_layout: 运行详情含触发来源与错误块时 msgs.toggle.bg 完整落在 detail.scroll 视口内", {
    DetailFixture fx("agentdl", "toggleclip");
    auto created = fx.store.createTask("来源错误任务", "校验折叠钮可见", "manual",
                                       "default", 10, false);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t tid = created.value();
    auto r = fx.store.startRun(tid, "mcp_call");
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(fx.store.finishRun(
        r.value(), "failed", 1, 100, 50,
        std::string("LLM 配置不可用：没有激活的 Claude profile")).isOk());

    eui::Ui ui;
    composeTo(ui, fx.mod, kScreenBig, "toggleclip_1");
    DOCTEST_REQUIRE(openDetailDialog(ui, std::to_string(tid)));
    eui::Ui ui2;
    composeTo(ui2, fx.mod, kScreenBig, "toggleclip_2");
    DOCTEST_REQUIRE(clickId(ui2, "agent.dialog.detail.nav.item.1.bg"));
    eui::Ui ui3;
    composeTo(ui3, fx.mod, kScreenBig, "toggleclip_3");

    const auto* sv = ui3.find("agent.dialog.detail.detail.scroll");
    const auto* toggleBg = ui3.find("agent.dialog.detail.msgs.toggle.bg");
    DOCTEST_REQUIRE(sv != nullptr && toggleBg != nullptr);
    DOCTEST_CHECK_MESSAGE(
        toggleBg->frame.y >= sv->frame.y - 0.5f &&
            toggleBg->frame.y + toggleBg->frame.height <=
                sv->frame.y + sv->frame.height + 0.5f,
        "msgs.toggle.bg 越出 detail.scroll 视口（估高遗漏触发来源行）：toggle=[" +
            std::to_string(toggleBg->frame.y) + "," +
            std::to_string(toggleBg->frame.y + toggleBg->frame.height) +
            "] scroll=[" + std::to_string(sv->frame.y) + "," +
            std::to_string(sv->frame.y + sv->frame.height) + "]");
    return true;
})

} // namespace
