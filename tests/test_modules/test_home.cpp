// Home 模块测试：仪表盘真实数据聚合 + 格式化纯函数 + Token 速率卡片口径。
// 跨文件前提：
//   - 「逾期」的谓词单源在 core/overdue.h：首页 getStats 走 COUNT 聚合、Todo 页
//     listOverdue 走列表查询，两条 SQL 用同一份 kWhereSql。口径分叉（改列名 /
//     改比较符 / 只改其中一处）由本文件的一致性用例钉住。
//   - Token 数字口径 = 最近一次成功调用的速率（core/call_rate.h 的 tps 单源），
//     非累计、非实时；无数据时是空态「--」。
#include "toast_notice_bridge.h"  // bug658①②：轻提示桥（测试捕获 toast 文案）
#include "doctest.h"
#include <thread>
#include "test_support.h"
#include "core/call_rate.h"
#include "core/database.h"
#include "core/module_interface.h"
#include "core/overdue.h"
#include "core/proxy_stats.h"
#include "core/router.h"
#include "core/theme.h"
#include "core/time.h"
#include "home_anim_bridge.h"  // 池553：动画层门槛单源（home_anim::animLayerVisible）
#include "module_home/home_service.h"
// 跨模块逾期口径一致性用例需要同时问首页与 Todo 两条读取路径
#include "module_todo/todo_service.h"
#include "ui_kit/glass.h"
#include "ui_kit/jelly.h"


#include <algorithm>
#include <initializer_list>
#include <memory>
#include <vector>
#include "frame_env.h"   // screen1600 / composePage（无头帧驱动共用）

namespace {

constexpr const char* kDbPrefix = "devdesk_test_homesvc_";

// 模块注册门控用例的最小占位模块（只为让 Router 记住「这些页开着」）。
class GatingStubModule : public ::core::Module {
public:
    GatingStubModule(::core::PageId page, std::string name)
        : page_(page), name_(std::move(name)) {}
    ::core::PageId pageId() const override { return page_; }
    std::string displayName() const override { return name_; }
    std::string iconGlyph() const override { return "•"; }
    void compose(eui::Ui&, const eui::Screen&) override {}

private:
    ::core::PageId page_;
    std::string name_;
};

} // namespace

// PageId 顺序不变量（PageId::Home == 0）只在 test_todo.cpp 的 todo_pageid 钉一份，
// 本文件刻意不重复。

extern "C" ::core::Module* create_home_module();

// 宽窗档 compose：badge 并入 label 后，窄卡按设计丢弃 badge（合并文本超卡宽只留
// 指标名，弱信息不溢出）——badge 文案语义一律在 4000 宽窗档断言
struct WideCompose {
    std::unique_ptr<::core::Module> mod{create_home_module()};
    eui::Screen screen{4000.0f, 1000.0f};
    eui::Ui ui;
    // withStart=true 时 onStart：lastRate_ 等数据只在 onStart 后加载，badge
    // 「最近一次」分档依赖它（不 onStart 的档断言的是空态口径）
    explicit WideCompose(const char* name, bool withStart = false) {
        if (withStart) mod->onStart();
        ui.begin(name);
        mod->compose(ui, screen);
        ui.end();
    }
    const core::dsl::Element* find(const std::string& id) const { return ui.find(id); }
};

REGISTER_TEST(home_service_real_stats,
              "HomeService: 仪表盘统计聚合 + 纯函数",
              {
    test_support::TestEnv env(kDbPrefix, "stats");
    DOCTEST_REQUIRE(env.ready);

    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    const int64_t day = 86400;
    // 日界锚定种子（根治跨零点 flake，R10 CI run 41549502192）：「今天」seed 不再用
    // now-30/-60/-120 这类贴 now 偏移——本地零点刚过时它们落进昨日窗，而 getStats 的
    // 「今天」起点按运行时刻现取（home_service.cpp getStats→startOfDayEpoch），窗口
    // 错位则 todayNotes/todayApiCalls 翻转。改为锚定 getStats 同源的日界：今天 seed
    // 取「今日本地零点+正午侧偏移」，昨天 seed 取昨日正午，任何时刻运行都落在稳定侧。
    const int64_t dayStart = module::home::startOfDayEpoch(
        static_cast<std::time_t>(now));
    const int64_t todayNoon = dayStart + 12 * 3600;  // 今天窗正中：距两侧日界均 12h
    const int64_t yestNoon = dayStart - 12 * 3600;   // 昨日窗正中：恒在今天窗外

    // 种子数据：markdown_index（a/b 今天正午锚，c 前天正午=窗外）
    auto& sq = env.db->db();
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO markdown_index (path, title, size_bytes, modified_at, created_at) VALUES "
        "('a.md', '笔记A', 10, " + std::to_string(todayNoon - 60) + ", " + std::to_string(todayNoon - 3600) + "), "
        "('b.md', '笔记B', 20, " + std::to_string(todayNoon - 120) + ", " + std::to_string(todayNoon - 3600) + "), "
        "('c.md', '笔记C', 30, " + std::to_string(yestNoon - 2 * day) + ", " + std::to_string(yestNoon - 2 * day - day) + ")"
    ).isOk());

    // todo_tasks：未完成无截止 / 未完成已逾期 / 未完成未来截止 / 已完成
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO todo_tasks (column_id, title, priority, position, due_at, completed_at, created_at, updated_at) VALUES "
        "(1, 't1', 0, 0, NULL, NULL, " + std::to_string(now) + ", " + std::to_string(now) + "), "
        // t2 逾期种子按自然日口径取「前天」（2026-11-16）：now-3600 属当天，已不算逾期
        "(1, 't2', 0, 1, " + std::to_string(now - 2 * 86400) + ", NULL, " + std::to_string(now) + ", " + std::to_string(now) + "), "
        "(1, 't3', 0, 2, " + std::to_string(now + day) + ", NULL, " + std::to_string(now) + ", " + std::to_string(now) + "), "
        "(1, 't4', 0, 3, " + std::to_string(now - 7200) + ", " + std::to_string(now) + ", " + std::to_string(now) + ", " + std::to_string(now) + ")"
    ).isOk());

    // H21 待办口径只认列 kind（schema.h 禁止按标题匹配）：t5（kind='doing'）计入；
    // t6(kind='done')/t7(kind='archive')/t8 与 t9（kind NULL 的自定义列，其一标题
    // 就叫「进行中」）均不计。五行 due_at 均为 NULL，不影响 overdueTodos。
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO todo_tasks (column_id, title, priority, position, due_at, completed_at, archived_at, created_at, updated_at) VALUES "
        "(2, 't5', 0, 4, NULL, NULL, NULL, " + std::to_string(now) + ", " + std::to_string(now) + "), "
        "(3, 't6', 0, 5, NULL, NULL, NULL, " + std::to_string(now) + ", " + std::to_string(now) + "), "
        "(4, 't7', 0, 6, NULL, NULL, " + std::to_string(now) + ", " + std::to_string(now) + ", " + std::to_string(now) + ")"
    ).isOk());

    // 自定义普通列：kind 为空——必须被口径排除；其一标题叫「进行中」，
    // 钉住「不得按标题兜底」（schema.h 契约）。
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO todo_columns (title, position, color, created_at, kind) VALUES "
        "('自定义', 4, NULL, " + std::to_string(now) + ", NULL), "
        "('进行中', 5, NULL, " + std::to_string(now) + ", NULL)"
    ).isOk());
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO todo_tasks (column_id, title, priority, position, due_at, completed_at, created_at, updated_at) VALUES "
        "((SELECT id FROM todo_columns WHERE title = '自定义'), 't8', 0, 7, NULL, NULL, " + std::to_string(now) + ", " + std::to_string(now) + "), "
        "((SELECT id FROM todo_columns WHERE title = '进行中' AND kind IS NULL), 't9', 0, 8, NULL, NULL, " + std::to_string(now) + ", " + std::to_string(now) + ")"
    ).isOk());

    // claude_call_logs：先建 profile（FK ON），2 条今天 + 1 条昨天
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO claude_profiles (name, base_url, api_key_hint, api_key_check, "
        "model, created_at, updated_at) VALUES "
        "('p1', 'http://x', 'sk-***', 'chk', 'm', " +
        std::to_string(now) + ", " + std::to_string(now) + ")"
    ).isOk());
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO claude_call_logs (profile_id, method, path, started_at) VALUES "
        "(1, 'POST', '/v1/messages', " + std::to_string(todayNoon - 30) + "), "
        "(1, 'POST', '/v1/messages', " + std::to_string(todayNoon - 60) + "), "
        "(1, 'POST', '/v1/messages', " + std::to_string(yestNoon) + ")"
    ).isOk());

    module::home::HomeService svc(sq);
    auto r = svc.getStats(5);
    DOCTEST_REQUIRE_MESSAGE(r.isOk(), "getStats 失败: " + r.errorMessage());
    const auto& s = r.value();
    // 跨零点残余守卫：种子与断言之间若恰好翻过本地日界（窗口≈语句间隙毫秒级），
    // 「今天」窗整体平移、正午锚 seed 全部落出新窗 → 期望 0；同日 → 期望 2。
    // 两支都钉死具体值：跨零点不再变红，也不放松断言语义（翻日支钉的是
    // 「窗平移后旧 seed 必须出窗」的口径本身）。
    const bool sameDay = module::home::startOfDayEpoch(
                             static_cast<std::time_t>(std::time(nullptr))) == dayStart;
    DOCTEST_CHECK_EQ(s.todayNotes, sameDay ? 2 : 0);        // a + b（翻日则全部出窗）
    // 待办口径 = 待办列 + 进行中列 的未完成任务：t1 t2 t3（待办列）+ t5（进行中列）
    // t4 已完成；t6 在 kind='done' 列（completed_at 脏 NULL 也不放宽）；
    // t7 归档列；t8/t9 在 kind 为空的自定义列（t9 标题为「进行中」也不按标题计入）
    DOCTEST_CHECK_EQ(s.pendingTodos, 4);
    DOCTEST_CHECK_EQ(s.overdueTodos, 1);      // t2（t4 已完成；t5-t9 无截止时间）
    DOCTEST_CHECK_EQ(s.todayApiCalls, sameDay ? 2 : 0);
    // bug658⑤：recentNotes 死取数已删，DashboardStats 只剩四个计数。
    // 纯函数：startOfDayEpoch 是本地零点
    const int64_t todayStart = module::home::startOfDayEpoch(
        static_cast<std::time_t>(now));
    DOCTEST_CHECK(todayStart <= now);
    DOCTEST_CHECK(now - todayStart < 86400);
    std::tm midnight{};
    core::time::localTime(static_cast<std::time_t>(todayStart), &midnight);
    DOCTEST_CHECK_EQ(midnight.tm_hour, 0);
    DOCTEST_CHECK_EQ(midnight.tm_min, 0);
    DOCTEST_CHECK_EQ(midnight.tm_sec, 0);

    return true;
})

REGISTER_TEST(home_prune_call_logs,
              "Database::pruneCallLogs: 30 天滚动清理 + 幂等",
              {
    test_support::TestEnv env(kDbPrefix, "prune");
    DOCTEST_REQUIRE(env.ready);

    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    auto& sq = env.db->db();
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO claude_profiles (name, base_url, api_key_hint, api_key_check, "
        "model, created_at, updated_at) VALUES "
        "('p1', 'http://x', 'sk-***', 'chk', 'm', " +
        std::to_string(now) + ", " + std::to_string(now) + ")"
    ).isOk());
    // 40 天前 / 35 天前 / 5 天前 各一条
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO claude_call_logs (profile_id, method, path, started_at) VALUES "
        "(1, 'POST', '/v1/messages', " + std::to_string(now - 40LL * 86400) + "), "
        "(1, 'POST', '/v1/messages', " + std::to_string(now - 35LL * 86400) + "), "
        "(1, 'POST', '/v1/messages', " + std::to_string(now - 5LL * 86400) + ")"
    ).isOk());

    // 第一次清理：删 2 条（40 天 / 35 天前）
    auto first = env.db->pruneCallLogs(30);
    DOCTEST_REQUIRE_MESSAGE(first.isOk(), "pruneCallLogs 失败: " + first.errorMessage());
    DOCTEST_CHECK_EQ(first.value(), static_cast<int64_t>(2));

    // 只剩 5 天前那条
    auto prep = sq.prepare("SELECT COUNT(*) AS n FROM claude_call_logs");
    DOCTEST_REQUIRE(prep.isOk());
    DOCTEST_CHECK(prep.value().step().isOk());
    auto row = prep.value().currentRow();
    DOCTEST_REQUIRE(row.isOk());
    DOCTEST_CHECK_EQ(row.value().getInt64("n").value(),
                     static_cast<int64_t>(1));

    // 幂等：再跑一遍删 0 条
    auto second = env.db->pruneCallLogs(30);
    DOCTEST_REQUIRE(second.isOk());
    DOCTEST_CHECK_EQ(second.value(), static_cast<int64_t>(0));
    return true;
})


REGISTER_TEST(home_rate_format_function,
              "Token 速率卡片: formatRateTps 纯函数（bug658⑤ 删死取数后唯一留存格式函数）", {
    using module::home::formatRateTps;
    DOCTEST_CHECK_EQ(formatRateTps(0.0), std::string("0"));
    DOCTEST_CHECK_EQ(formatRateTps(47.26), std::string("47.3"));
    DOCTEST_CHECK_EQ(formatRateTps(99.94), std::string("99.9"));
    DOCTEST_CHECK_EQ(formatRateTps(123.6), std::string("124"));
    return true;
})

REGISTER_TEST(home_token_rate_card_compose,
              "Token 速率卡片: 无头 compose 冒烟（5 卡 + 三态 + onTimer 元素）", {
    core::proxy_stats::resetForTest();

    // 空闲态：activeStreams=0 → 数字 0、badge 空闲文案
    {
        std::unique_ptr<::core::Module> mod(create_home_module());
        eui::Screen screen;
        screen.width = 1200.0f; // 最小窗口宽度（卡片 208px 仍可容纳）
        screen.height = 720.0f;
        eui::Ui ui;
        ui.begin("home_idle");
        mod->compose(ui, screen);
        ui.end();

        DOCTEST_CHECK(ui.find("home.stat.tokens") != nullptr);
        DOCTEST_CHECK(ui.find("home.stat.notes") != nullptr);
        DOCTEST_CHECK(ui.find("home.stat.todo") != nullptr);
        DOCTEST_CHECK(ui.find("home.stat.overdue") != nullptr);
        DOCTEST_CHECK(ui.find("home.stat.api") != nullptr);
        // 空闲态（无采样/无流）不挂周期 timer：常挂 onTimer 会驱动整页 2Hz 重排
        // 重绘 + 常驻 animating_，反复打断 5 卡 hover 0.1s 过渡致闪烁；空闲静默后
        // 过渡完整跑完、hover 命中缓存恢复有效
        DOCTEST_CHECK(ui.find("home.stat.tokens.timer") == nullptr);
        // 未 onStart（整页没加载成功）→ 错误态 badge 并入 label 同行（5694df44），
        // 文案是「加载失败」，与「加载中」区分
        DOCTEST_REQUIRE_FIND(notesLabel, ui.find("home.stat.notes.label"));
        DOCTEST_CHECK(notesLabel->text.find("加载失败") != std::string::npos);
        DOCTEST_REQUIRE_FIND(number, ui.find("home.stat.tokens.number"));
        // 数字来自最近一次成功调用；未加载到数据时是空态「--」，不是实时速率「0」
        DOCTEST_CHECK_EQ(number->text, std::string("--"));
        // 同 notes 卡口径「加载失败」，不冒充「暂无成功调用」。窄卡按设计丢弃
        // badge（合并文本超卡宽时只留指标名，弱信息不溢出），语义在宽窗档验证。
        DOCTEST_CHECK(ui.find("home.stat.tokens.label") != nullptr);
        {
            std::unique_ptr<::core::Module> modWide(create_home_module());
            eui::Screen wide;
            wide.width = 4000.0f;
            wide.height = 1000.0f;
            eui::Ui uiWide;
            uiWide.begin("home_error_wide");
            modWide->compose(uiWide, wide);
            uiWide.end();
            DOCTEST_REQUIRE_FIND(wl, uiWide.find("home.stat.tokens.label"));
            DOCTEST_CHECK(wl->text.find("加载失败") != std::string::npos);
            DOCTEST_CHECK(wl->text.find("累计") == std::string::npos);
        }
        mod->onStop();
    }

    // 流式中态：注入 usage → activeStreams=1 → badge 带并发数 + 「最近一次」
    {
        const uint64_t id = core::proxy_stats::beginStream();
        core::proxy_stats::updateStream(id, 42);

        std::unique_ptr<::core::Module> mod(create_home_module());
        eui::Screen screen = test_support::screen1600();
        eui::Ui ui;
        ui.begin("home_streaming");
        mod->compose(ui, screen);
        ui.end();

        // 流式中：周期重绘挂载（1s、仅活动期）
        DOCTEST_CHECK(ui.find("home.stat.tokens.timer") != nullptr);
        DOCTEST_CHECK(ui.find("home.stat.tokens.label") != nullptr);
        {
            // B7 D1：正常态只留指标名，不再拼「· 说明」（流式路数也只由数字主色体现）。
            // 本节未 onStart → 统计未加载 = 错误态，标签是「指标名 · 加载失败」。
            WideCompose w("home_streaming_wide");
            DOCTEST_REQUIRE_FIND(wl, w.find("home.stat.tokens.label"));
            DOCTEST_CHECK_EQ(wl->text, std::string("Token 速率 · 加载失败"));
            DOCTEST_CHECK(wl->text.find("路生成中") == std::string::npos);
        }
        mod->onStop();

        core::proxy_stats::endStream(id);
    }

    core::proxy_stats::resetForTest();
    return true;
})

// 玻璃统计卡契约（home_module.cpp drawSolidStatCard）：底色统一 glassFill，不再五色实底
// 防的事故：
//  ① 五卡背景色写错/漏卡（逐卡 RGB 断言，S6.6 五色：cardGreen/cardBlue/cardOrange/cardPurple/cardCyan）
//  ② 玻璃层组残留（.glass.* 节点应全部缺位）
//  ③ 点击层仍可用 + 文字层级完整（label/number 两行，badge 已并入 label）
//  ④ 对比度门槛：数字 textPrimary on 辅色底 ≥4.5:1（WCAG AA），三级灰档 S6.6 预设
namespace {

double solidLuminance(const eui::Color& c) {
    const auto lin = [](double v) {
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
}

double solidContrast(const eui::Color& a, const eui::Color& b) {
    const double la = solidLuminance(a);
    const double lb = solidLuminance(b);
    const double hi = la > lb ? la : lb;
    const double lo = la > lb ? lb : la;
    return (hi + 0.05) / (lo + 0.05);
}

// 半透前景压在不透明底上的合成色（玻璃卡对比度必须按这个算，不能拿纯白凑）
eui::Color compositeOver(const eui::Color& fg, const eui::Color& bg) {
    const float a = fg.a;
    return {fg.r * a + bg.r * (1.0f - a),
            fg.g * a + bg.g * (1.0f - a),
            fg.b * a + bg.b * (1.0f - a),
            1.0f};
}

} // namespace

REGISTER_TEST(home_glass_stat_cards,
              "Home 玻璃统计卡: glassFill 半透 + 无旧玻璃层残留 + 点击 + 对比度护栏", {
    core::proxy_stats::resetForTest();
    core::theme::setLight();

    std::unique_ptr<::core::Module> mod(create_home_module());
    eui::Screen screen;
    screen.width = 1200.0f;
    screen.height = 720.0f;
    eui::Ui ui;
    ui.begin("home_glass");
    mod->compose(ui, screen);
    ui.end();

    const auto& t = core::theme::current();
    const eui::Color wantBg = ui_kit::glassFill(t);
    const char* kIds[] = {"home.stat.tokens", "home.stat.notes", "home.stat.todo",
                          "home.stat.overdue", "home.stat.api"};

    // —— ① 五卡统一玻璃底：半透 + 数值等于 glassFill(t) ——
    // 2026-11-01 重构去掉五色实底：那 5 色不承载状态语义，纯装饰，五个彩色焦点反而都不聚焦。
    // 指标身份交给 label 文案与数字着色，底色统一走玻璃层。
    for (const char* raw : kIds) {
        const std::string id(raw);
        const auto* bgEl = ui.find(id + ".bg");
        DOCTEST_REQUIRE_MESSAGE(bgEl != nullptr, id + ": 缺卡片底色 .bg");
        DOCTEST_CHECK_MESSAGE(
            std::fabs(bgEl->color.r - wantBg.r) < 1e-4f &&
                std::fabs(bgEl->color.g - wantBg.g) < 1e-4f &&
                std::fabs(bgEl->color.b - wantBg.b) < 1e-4f &&
                std::fabs(bgEl->color.a - wantBg.a) < 1e-4f,
            id + ": 卡底应等于 ui_kit::glassFill(t)");
        // 池127（2026-11-03）「明显更实」：浅色 0.94 档——不再是旧 0.72 半透，
        // 但保 6% 透维持玻璃呼吸感，禁回纯实 1.0（纯白板）或回旧透档
        DOCTEST_CHECK_MESSAGE(bgEl->color.a > 0.85f && bgEl->color.a < 1.0f,
                              id + ": 浅色看板卡应为近实半透（0.85~1.0，池127 新档）");

        // —— ② 旧玻璃层组已退役（S6.1）：.glass.* 节点全部缺位 ——
        DOCTEST_CHECK(ui.find(id + ".glass.tint") == nullptr);
        DOCTEST_CHECK(ui.find(id + ".glass.hl.top") == nullptr);
        DOCTEST_CHECK(ui.find(id + ".glass.hl.side") == nullptr);
        DOCTEST_CHECK(ui.find(id + ".glass.topline") == nullptr);
        DOCTEST_CHECK(ui.find(id + ".glass.stain.0.halo") == nullptr);

        // —— ③ 文字层级完整 + 点击层可用 ——
        DOCTEST_CHECK(ui.find(id + ".label") != nullptr);
        DOCTEST_CHECK(ui.find(id + ".number") != nullptr);
        const auto* press = ui.find(id + ".press");
        DOCTEST_REQUIRE_MESSAGE(press != nullptr, id + ": 缺整卡点击层 .press");
        DOCTEST_CHECK(press->onClick != nullptr);
        DOCTEST_CHECK(press->hasStateColors);
        DOCTEST_CHECK(press->color.a < 1e-4f);   // normal 态全透明
    }

    // —— ④ 对比度护栏：半透底要按「玻璃叠页面底」的合成色算，不能拿纯白凑数 ——
    const eui::Color effective = compositeOver(wantBg, t.colors.background);
    const double numCt = solidContrast(t.colors.textPrimary, effective);
    const double labelCt = solidContrast(t.colors.textTertiary, effective);
    const double redCt = solidContrast(t.colors.errorText, effective);
    DOCTEST_CHECK_MESSAGE(numCt >= 4.5,
        "数字对比度 " + std::to_string(numCt) + " < 4.5");
    // 池166 撤销（老板 2026-11-04 令）：白卡面三级字恢复 4.5 全门（原口径）；
    // 曾在绿卡面按设计契约 F1 临时降至 3.0，随浓绿需求一并撤销。
    DOCTEST_CHECK_MESSAGE(labelCt >= 4.5,
        "标签对比度 " + std::to_string(labelCt) + " < 4.5");
    DOCTEST_CHECK_MESSAGE(redCt >= 4.5,
        "逾期红字对比度 " + std::to_string(redCt) + " < 4.5");

    // —— ⑤ 深色模式：玻璃底提亮到 0.92，避免深底半透透成一块灰 ——
    {
        core::theme::setDark();
        eui::Ui uiD;
        uiD.begin("home_glass_dark");
        mod->compose(uiD, screen);
        uiD.end();
        DOCTEST_REQUIRE_FIND(bgD, uiD.find("home.stat.notes.bg"));
        const eui::Color wantD = ui_kit::glassFill(core::theme::current());
        DOCTEST_CHECK(std::fabs(bgD->color.a - wantD.a) < 1e-4f);
        DOCTEST_CHECK_MESSAGE(bgD->color.a >= 0.9f, "暗色卡底应 0.92 实感");
        const eui::Color effD = compositeOver(wantD, core::theme::current().colors.background);
        DOCTEST_CHECK(solidContrast(core::theme::current().colors.textPrimary, effD) >= 4.5);
        core::theme::setLight();
    }

    mod->onStop();
    core::proxy_stats::resetForTest();
    return true;
})

// 「最近一次调用速率」是「手算值与查询值必须相等」的数值断言：把速率算成累计/
// 实时值、把「最近一次」算成首条或任意成功调用，本用例就红。
// （逐时 token 合计/去头去尾随今日 token 图表卡一起删除——C-2 need380。）
REGISTER_TEST(home_last_rate,
              "HomeService: 最近一次成功调用速率（手算对照）",
              {
    test_support::TestEnv env(kDbPrefix, "rate_tokens", true);  // 注册 appDatabase
    DOCTEST_REQUIRE(env.ready);
    auto& sq = env.db->db();
    const int64_t dayStart = module::home::startOfDayEpoch(std::time(nullptr));
    DOCTEST_REQUIRE(sq.exec(
        "INSERT INTO claude_profiles (name, base_url, api_key_hint, "
        "api_key_check, model, created_at, updated_at) "
        "VALUES ('p1', 'http://x', 'sk-***', 'chk', 'm', 1000, 1000)")
                        .isOk());

    // 阶段 A：只有老行（status_code / output_tokens 全 NULL）→ 没有成功调用
    DOCTEST_REQUIRE(sq.exec(
        "INSERT INTO claude_call_logs (profile_id, method, path, started_at) "
        "VALUES (1, 'POST', '/v1/messages', " +
        std::to_string(dayStart + 3600) + ")").isOk());
    {
        module::home::HomeService svc(sq);
        auto lr = svc.getLastCallRate();
        DOCTEST_REQUIRE(lr.isOk());
        // NULL（未采集）≠ 0 个 token，也不算「成功调用」（status NULL）
        DOCTEST_CHECK_FALSE(lr.value().hasValue);

        // UI 空态：数字「--」+ 副标题「暂无成功调用」（B7 D1 后不拼副题，见下）
        auto mod = test_support::startModule(create_home_module);
        // 4000 宽窗：卡片足够宽，「指标名 · badge」合并不触发丢 badge 分支，
        // 副题语义（暂无成功调用 / 待办副题）在此档断言；窄屏档 badge 按设计丢弃。
        eui::Screen screen{4000.0f, 720.0f};
        eui::Ui ui;
        ui.begin("home_rate_empty");
        mod->compose(ui, screen);
        ui.end();
        const auto* number = ui.find("home.stat.tokens.number");
        const auto* badge = ui.find("home.stat.tokens.label");
        DOCTEST_REQUIRE(number != nullptr);
        DOCTEST_REQUIRE(badge != nullptr);
        DOCTEST_CHECK_EQ(number->text, std::string("--"));
        // B7 D1：正常态只留指标名（空态「--」也不再拼「暂无成功调用」）
        DOCTEST_CHECK_EQ(badge->text, std::string("Token 速率"));
        DOCTEST_REQUIRE_FIND(todoBadge, ui.find("home.stat.todo.label"));
        DOCTEST_CHECK_EQ(todoBadge->text, std::string("待办任务"));
        // C-2（need380）：今日 token 图表卡已砍（小时分布收敛到 Claude 页）
        DOCTEST_CHECK(ui.find("home.api.chart") == nullptr);
        mod->onStop();
    }

    // 阶段 B：只有一条「2xx + output>0 但 latency_ms=0」的行 → 仍无速率
    // （除零兜底：耗时未采集时不能伪造速率）
    DOCTEST_REQUIRE(sq.exec(
        "INSERT INTO claude_call_logs (profile_id, method, path, status_code, "
        "latency_ms, output_tokens, started_at) VALUES "
        "(1, 'POST', '/v1/messages', 200, 0, 120, " +
        std::to_string(dayStart + 3600 * 4) + ")").isOk());
    {
        module::home::HomeService svc(sq);
        auto lr = svc.getLastCallRate();
        DOCTEST_REQUIRE(lr.isOk());
        DOCTEST_CHECK_FALSE(lr.value().hasValue);
        DOCTEST_CHECK_EQ(lr.value().outputTokens, static_cast<int64_t>(120));
        DOCTEST_CHECK_EQ(lr.value().latencyMs, static_cast<int64_t>(0));
    }

    // 阶段 C：补齐三维（成功 / 非 2xx / 昨天）→ 手算值对照
    //   2 时  200 / 1200ms / out  60  → 速率 50.0
    //   3 时  500 /  100ms / out NULL → 非 2xx：速率不参与
    //   5 时  200 / 2400ms / out 240  → 速率 100.0（最近一次成功调用）
    //   昨天  200 / 1000ms / out 777  → 日界外：不是「最近」
    DOCTEST_REQUIRE(sq.exec(
        "INSERT INTO claude_call_logs (profile_id, method, path, status_code, "
        "latency_ms, output_tokens, started_at) VALUES "
        "(1, 'POST', '/v1/messages', 200, 1200, 60, " +
        std::to_string(dayStart + 3600 * 2) + "), "
        "(1, 'POST', '/v1/messages', 500, 100, NULL, " +
        std::to_string(dayStart + 3600 * 3) + "), "
        "(1, 'POST', '/v1/messages', 200, 2400, 240, " +
        std::to_string(dayStart + 3600 * 5) + "), "
        "(1, 'POST', '/v1/messages', 200, 1000, 777, " +
        std::to_string(dayStart - 3600 * 2) + ")").isOk());
    {
        module::home::HomeService svc(sq);
        // ① 手算：240 / (2400/1000) = 100.0（5 时那条：2xx 且 output>0 中 started_at
        // 最大；3 时的 500 更晚但非成功、昨天的更早）
        auto lr = svc.getLastCallRate();
        DOCTEST_REQUIRE(lr.isOk());
        DOCTEST_CHECK(lr.value().hasValue);
        DOCTEST_CHECK_EQ(lr.value().outputTokens, static_cast<int64_t>(240));
        DOCTEST_CHECK_EQ(lr.value().latencyMs, static_cast<int64_t>(2400));
        DOCTEST_CHECK(std::fabs(lr.value().tps - 100.0) < 1e-9);
        DOCTEST_CHECK_EQ(core::call_rate::formatTps(lr.value().tps),
                         std::string("100.0"));

        // 单源口径（core/call_rate.h）边界：非 2xx / 0 token / 0 耗时都无速率
        double tps = 0.0;
        DOCTEST_CHECK_FALSE(core::call_rate::tps(500, 240, 2400, tps));
        DOCTEST_CHECK_FALSE(core::call_rate::tps(200, 0, 2400, tps));
        DOCTEST_CHECK_FALSE(core::call_rate::tps(200, 240, 0, tps));
        DOCTEST_CHECK_FALSE(core::call_rate::tps(199, 240, 2400, tps));
        DOCTEST_CHECK_FALSE(core::call_rate::tps(300, 240, 2400, tps));
        DOCTEST_CHECK(core::call_rate::tps(299, 1, 2000, tps));
        DOCTEST_CHECK(std::fabs(tps - 0.5) < 1e-9);
        // 恒 1 位小数（不随量级切换成整数）
        DOCTEST_CHECK_EQ(core::call_rate::formatTps(0.5), std::string("0.5"));
        DOCTEST_CHECK_EQ(core::call_rate::formatTps(123.44),
                         std::string("123.4"));
    }

    // 流式档 + 已加载：数字仍是「最近一次」的速率；副标题（B7 D1 起）不再陈述口径
    {
        core::proxy_stats::resetForTest();
        const uint64_t sid = core::proxy_stats::beginStream();
        core::proxy_stats::updateStream(sid, 42);
        auto mod = test_support::startModule(create_home_module);
        eui::Screen screen{1200.0f, 720.0f};
        eui::Ui ui;
        ui.begin("home_rate_streaming");
        mod->compose(ui, screen);
        ui.end();
        const auto* number = ui.find("home.stat.tokens.number");
        const auto* badge = ui.find("home.stat.tokens.label");
        DOCTEST_REQUIRE(number != nullptr);
        DOCTEST_REQUIRE(badge != nullptr);
        DOCTEST_CHECK_EQ(number->text, std::string("100.0"));
        {
            // B7 D1：正常态（含流式）标签只有指标名，无「· 说明」后缀
            WideCompose w("home_last_rate_wide", /*withStart=*/true);
            DOCTEST_REQUIRE_FIND(wl, w.find("home.stat.tokens.label"));
            DOCTEST_CHECK_EQ(wl->text, std::string("Token 速率"));
            DOCTEST_CHECK(wl->text.find("累计") == std::string::npos);
        }
        mod->onStop();
        core::proxy_stats::endStream(sid);
        core::proxy_stats::resetForTest();
    }
    return true;
})
// C-2（need380）+ 限高（need#7）后 H18 契约：图表卡已砍，余高归统计行但单卡
// 封顶 120（96 基准 + 24）。双档（600/960）锁「卡钳在上限、卡内两行不重叠、
// 页底留白」——600 档余高 199.5、960 档余高 559.5 均超上限，两档都钳在 120。
REGISTER_TEST(home_stat_chart_dual_tier,
              "home_module: H18 统计卡纵向弹性双档（页高 600 / 960；图表卡已砍）", {
    core::proxy_stats::resetForTest();
    core::theme::setLight();
    // 字号档是进程级全局态：用户档固定 100%（窗高封顶已废止 → 600 档 fs=1）
    core::theme::setFontScale(1.0f);

    std::unique_ptr<::core::Module> mod(create_home_module());

    // 600 档：真实最小页高，fs=1 下验证弹性基准几何
    {
        core::theme::setWindowHeight(600.0f);
        const float fs = core::theme::fontScale();
        DOCTEST_REQUIRE_MESSAGE(std::fabs(fs - 1.0f) < 1e-4f,
                                "600 档生效字号应为用户档 1.0（窗高封顶已废止），实际 " +
                                    std::to_string(fs));
        eui::Ui ui;
        eui::Screen screen{1000.0f, 600.0f};
        test_support::composePage(mod, ui, screen, "home_tier_600");
        const auto* stat = ui.find("home.stat.notes");
        const auto* number = ui.find("home.stat.notes.number");
        const auto* label = ui.find("home.stat.notes.label");
        const auto* root = ui.find("home.root");
        DOCTEST_REQUIRE(stat != nullptr);
        DOCTEST_REQUIRE(number != nullptr);
        DOCTEST_REQUIRE(label != nullptr);
        DOCTEST_REQUIRE(root != nullptr);
        // 图表卡已砍；限高后卡钳在上限 120（±1 容浮点）
        DOCTEST_CHECK(ui.find("home.api.chart") == nullptr);
        DOCTEST_CHECK_MESSAGE(stat->frame.height > 119.0f && stat->frame.height < 121.0f,
            "600 档统计卡应钳在上限 120，实际 " + std::to_string(stat->frame.height));
        // 卡内两行随卡高派生：仍在卡内、label 与 number 不重叠
        const float cardTop = stat->frame.y;
        const float cardBottom = cardTop + stat->frame.height;
        DOCTEST_CHECK(number->frame.y >= label->frame.y + label->frame.height);
        DOCTEST_CHECK(number->frame.y >= cardTop);
        DOCTEST_CHECK(number->frame.y + number->frame.height <= cardBottom);
        // need506 起余高归留白动画层：内容正好收在视口内（−0.5 余量），不溢出
        const float bottomMargin =
            screen.height - (root->frame.y + root->frame.height);
        DOCTEST_CHECK_MESSAGE(
            bottomMargin > -1.0f && bottomMargin < 1.0f,
            "600 档内容应正好收在视口内（不溢出），实际余量 " +
                std::to_string(bottomMargin));
    }

    // 960 档（1600×1000 真实页高，fs=1）：余高 559.5 超单卡上限 → 卡钳在 120
    {
        core::theme::setWindowHeight(960.0f);
        const float fs = core::theme::fontScale();
        DOCTEST_REQUIRE_MESSAGE(std::fabs(fs - 1.0f) < 1e-4f,
                                "960 档应保持用户档 1.0，实际 " +
                                    std::to_string(fs));
        eui::Ui ui;
        eui::Screen screen{1600.0f, 960.0f};
        test_support::composePage(mod, ui, screen, "home_tier_960");
        const auto* stat = ui.find("home.stat.notes");
        const auto* number = ui.find("home.stat.notes.number");
        const auto* label = ui.find("home.stat.notes.label");
        const auto* root = ui.find("home.root");
        DOCTEST_REQUIRE(stat != nullptr);
        DOCTEST_REQUIRE(number != nullptr);
        DOCTEST_REQUIRE(label != nullptr);
        DOCTEST_REQUIRE(root != nullptr);
        DOCTEST_CHECK(ui.find("home.api.chart") == nullptr);
        // 限高后卡钳在上限 120（±1 容浮点）
        DOCTEST_CHECK_MESSAGE(stat->frame.height > 119.0f && stat->frame.height < 121.0f,
            "960 档统计卡应钳在上限 120，实际 " + std::to_string(stat->frame.height));
        // 卡高增长后卡内两行仍居中分布、在卡内且不重叠
        const float cardTop = stat->frame.y;
        const float cardBottom = cardTop + stat->frame.height;
        DOCTEST_CHECK(number->frame.y >= label->frame.y + label->frame.height);
        DOCTEST_CHECK(number->frame.y >= cardTop);
        DOCTEST_CHECK(number->frame.y + number->frame.height <= cardBottom);
        // need506 起余高归留白动画层（页底不再留空白）：图层是第 4 个流式子块，
        // 内容高应正好收在视口内（−0.5 余量）；溢出 = 伪滚动条回归。
        const float bottomMargin =
            screen.height - (root->frame.y + root->frame.height);
        DOCTEST_CHECK_MESSAGE(
            bottomMargin > -1.0f && bottomMargin < 1.0f,
            "960 档内容应正好收在视口内（不溢出不留空白），实际余量 " +
                std::to_string(bottomMargin));
        DOCTEST_REQUIRE_FIND(layer, ui.find("home.anim.layer"));
        DOCTEST_CHECK_MESSAGE(layer->frame.height > 200.0f,
            "余高应由留白动画层承接，实际层高 " +
                std::to_string(layer->frame.height));
    }

    // 复位进程级全局态，避免污染其它用例
    core::theme::setWindowHeight(1000.0f);
    mod->onStop();
    core::proxy_stats::resetForTest();
    return true;
})

// bug657①：1000×640@130% 最小窗档内容底距视口底余量须 ≥1.5px（旧固定 0.5px
// 在字号放大后不足，字号栈一变即溢出/误出滚动条）。100% 档余量保持 0.5px 不变。
// 真机 1000×640 窗口的页区 = 800×600（扣 200 侧栏 + 40 标题条），故按页区几何
// 复现真机 dump（root 800×599.5）；另附 1000×640 整页档无溢出断言。
REGISTER_TEST(home_130_min_window_margin,
              "home_module: 1000×640@130% 内容底余量 ≥1.5px 且无溢出滚动（bug657①）", {
    test_support::TestEnv env(kDbPrefix, "margin130", true);
    core::proxy_stats::resetForTest();
    core::theme::setLight();
    core::theme::setFontScale(1.3f);
    // 留白动画层开着会按余高预算多占一个列 gap，把本用例的余量变成预算的函数；
    // 本用例只测「内容底余量」，钉关动画层。
    home_anim::setEnabled(false);

    // 真机 1000×640 窗口的页区 = 800×600（扣 200 侧栏 + 40 标题条），旧 0.5px
    // 固定余量在此档不足：字号放大后浮点求和误差即越过视口。页区口径即被测档。
    auto mod = test_support::startModule(create_home_module);
    eui::Ui ui;
    eui::Screen screen{800.0f, 600.0f};
    test_support::composePage(mod, ui, screen, "home_margin130_page");
    const auto* root = ui.find("home.root");
    DOCTEST_REQUIRE(root != nullptr);
    const float bottomMargin = 600.0f - (root->frame.y + root->frame.height);
    DOCTEST_CHECK_MESSAGE(bottomMargin >= 1.5f - 1e-3f,
        "130% 页区档内容底余量应 ≥1.5px，实际 " + std::to_string(bottomMargin));
    DOCTEST_CHECK_MESSAGE(ui.find("home.scroll.scroll") == nullptr,
        "130% 页区档不应出现滚动条（内容溢出视口）");

    core::theme::setFontScale(1.0f);
    home_anim::resetForTests();
    mod->onStop();
    core::proxy_stats::resetForTest();
    return true;
})

// C-2（need380）改写 + 限高（need#7）：今日 token 图表卡已砍（原 need270「与
// Claude 注册态解耦」随卡片移除失去对象）。本用例锁定：无图表卡 + 5 张统计卡
// 恒在场 + 卡钳在上限 120、余高归留白动画层。
REGISTER_TEST(home_no_chart_extra_to_stats,
              "home_module: 图表卡已砍、5 统计卡恒在场、单卡限高 120（C-2 need380 / need#7）", {
    core::theme::setFontScale(1.0f);
    core::theme::setWindowHeight(960.0f);  // 窗高不封顶 → fs=1

    ::core::Router router;
    GatingStubModule home(::core::PageId::Home, "home");
    GatingStubModule markdown(::core::PageId::Markdown, "markdown");
    GatingStubModule todo(::core::PageId::Todo, "todo");
    router.registerModule(&home);
    router.registerModule(&markdown);
    router.registerModule(&todo);
    test_support::ScopedAppRouter scoped(&router);

    std::unique_ptr<::core::Module> mod(create_home_module());
    eui::Screen screen{1600.0f, 960.0f};
    eui::Ui ui;
    test_support::composePage(mod, ui, screen, "home_no_chart");

    // 图表卡已砍
    DOCTEST_CHECK(ui.find("home.api.chart") == nullptr);
    // 5 张统计卡恒在场
    for (const char* id : {"home.stat.tokens", "home.stat.notes", "home.stat.todo",
                           "home.stat.overdue", "home.stat.api"}) {
        DOCTEST_CHECK(ui.find(id) != nullptr);
    }
    const auto* stat = ui.find("home.stat.notes");
    const auto* root = ui.find("home.root");
    DOCTEST_REQUIRE(stat != nullptr);
    DOCTEST_REQUIRE(root != nullptr);
    // 限高：余高超上限 → 卡钳在 120，页底留白（不再吃满）
    DOCTEST_CHECK_MESSAGE(stat->frame.height > 119.0f && stat->frame.height < 121.0f,
        "统计卡应钳在上限 120，实际 " + std::to_string(stat->frame.height));
    const float bottomMargin =
        screen.height - (root->frame.y + root->frame.height);
    DOCTEST_CHECK_MESSAGE(
        bottomMargin > -1.0f && bottomMargin < 1.0f,
        "内容应正好收在视口内（不溢出不留空白），实际余量 " +
            std::to_string(bottomMargin));
    DOCTEST_REQUIRE_FIND(layer, ui.find("home.anim.layer"));
    DOCTEST_CHECK_MESSAGE(layer->frame.height > 200.0f,
        "余高应由留白动画层承接，实际层高 " +
            std::to_string(layer->frame.height));

    core::theme::setWindowHeight(1000.0f);
    mod->onStop();
    return true;
})

// 池553：留白动画层显示门槛按「未扣列 gap」的预算判（旧口径 220）。
// 减 gap(20) 后渲染高可低至 200；若门槛误用扣 gap 值，余高 220~240 的窗口
// （用户装机档）会整层消失。本用例扫描页高 600..960：凡出现层，层高必须 ≥200；
// 且必须存在层高 <220 的窗口（证明门槛吃的是未扣 gap 预算）。
REGISTER_TEST(home_anim_min_height_gate,
              "home_module: 留白动画层门槛按未扣 gap 预算（pool#553）", {
    core::proxy_stats::resetForTest();
    core::theme::setLight();
    core::theme::setFontScale(1.0f);
    std::unique_ptr<::core::Module> mod(create_home_module());

    float minSeen = 1e9f;
    bool seen = false;
    for (float h = 600.0f; h <= 960.0f; h += 20.0f) {
        core::theme::setWindowHeight(h);
        eui::Ui ui;
        eui::Screen screen{1600.0f, h};
        test_support::composePage(mod, ui, screen, "home_gate_scan");
        const auto* layer = ui.find("home.anim.layer");
        if (layer != nullptr) {
            seen = true;
            minSeen = std::min(minSeen, layer->frame.height);
        }
    }
    DOCTEST_CHECK(seen);                     // 960 档必然出现
    // 门槛语义边界（单源函数）：220 预算可见，219.9 不可见。
    DOCTEST_CHECK_FALSE(::home_anim::animLayerVisible(219.9f));
    DOCTEST_CHECK(::home_anim::animLayerVisible(220.0f));
    // 渲染高 = 预算 − gap：出现层的最小高度不得低于 220 − 20 = 200
    DOCTEST_CHECK_MESSAGE(minSeen >= 199.5f,
                          "出现层的窗口里最小层高应 ≥200（220−gap），实际 " +
                              std::to_string(minSeen));

    core::theme::setWindowHeight(1000.0f);
    mod->onStop();
    return true;
})

// 同一批种子数据同时问两条读取路径，把它们钉在同一个数字上——口径分叉即红
REGISTER_TEST(home_todo_overdue_consistency,
              "HomeService/TodoService: 逾期口径单源一致性",
              {
    // 谓词边界（纯函数）：自然日口径（2026-11-16 老板令）——截止【日】早于今天才逾期，
    // 「截止 16 号、今天 16 号」不算，17 号才算。旧断言按秒比（99 < 100 即逾期）已废。
    using core::overdue::isOverdue;
    const int64_t nowD = static_cast<int64_t>(std::time(nullptr));
    const int64_t daySecs = 86400;
    DOCTEST_CHECK_FALSE(isOverdue(std::nullopt, std::nullopt, nowD));
    DOCTEST_CHECK_FALSE(isOverdue(nowD - 2 * daySecs, nowD - 2 * daySecs, nowD));  // 已完成
    DOCTEST_CHECK_FALSE(isOverdue(nowD + daySecs, std::nullopt, nowD));  // 未到期
    DOCTEST_CHECK_FALSE(isOverdue(nowD, std::nullopt, nowD));            // 截止当天不算
    DOCTEST_CHECK_FALSE(isOverdue(nowD - 1, std::nullopt, nowD));        // 当天早些时刻也不算
    DOCTEST_CHECK(isOverdue(nowD - 2 * daySecs, std::nullopt, nowD));    // 前天截止 → 逾期

    test_support::TestEnv env(kDbPrefix, "overdue_xmod");
    DOCTEST_REQUIRE(env.ready);

    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    const int64_t day = 86400;

    // 种子：覆盖「无截止 / 逾期未完成 / 逾期已完成 / 未到期」四种组合。
    // REGISTER_TEST 走 __VA_ARGS__，花括号初始化列表的顶层逗号不会被当宏实参
    // 分隔符，可直接在用例体内初始化
    struct Seed {
        const char* title;
        std::optional<int64_t> dueAt;
        std::optional<int64_t> completedAt;
    };
    std::vector<Seed> seeds{
        Seed{"s1-no-due", std::nullopt, std::nullopt},
        Seed{"s2-past-open", now - 3600, std::nullopt},
        Seed{"s3-past-done", now - 7200, now - 60},
        Seed{"s4-future", now + day, std::nullopt},
        Seed{"s5-past-open2", now - 7 * day, std::nullopt},
    };

    std::string insert =
        "INSERT INTO todo_tasks (column_id, title, priority, position, due_at, "
        "completed_at, created_at, updated_at) VALUES ";
    int64_t expected = 0;
    for (size_t i = 0; i < seeds.size(); ++i) {
        if (i != 0) insert += ", ";
        insert += "(1, '" + std::string(seeds[i].title) + "', 0, " +
                  std::to_string(i) + ", ";
        insert += seeds[i].dueAt.has_value()
                      ? std::to_string(*seeds[i].dueAt)
                      : std::string("NULL");
        insert += ", ";
        insert += seeds[i].completedAt.has_value()
                      ? std::to_string(*seeds[i].completedAt)
                      : std::string("NULL");
        insert += ", " + std::to_string(now) + ", " + std::to_string(now) + ")";
        // 期望值由 core 谓词对同一批种子值算出（与两侧 SQL 无关的第三只眼）
        if (isOverdue(seeds[i].dueAt, seeds[i].completedAt, now)) ++expected;
    }

    auto& sq = env.db->db();
    DOCTEST_REQUIRE(sq.exec(insert).isOk());

    // 路径 A：首页聚合
    module::home::HomeService home(sq);
    auto stats = home.getStats(5);
    DOCTEST_REQUIRE_MESSAGE(stats.isOk(), "getStats 失败: " + stats.errorMessage());

    // 路径 B：Todo 逾期列表
    module::todo::TodoService todo(sq);
    auto overdue = todo.listOverdue();
    DOCTEST_REQUIRE_MESSAGE(overdue.isOk(),
                            "listOverdue 失败: " + overdue.errorMessage());

    // 三方一致：首页计数 == Todo 条数 == core 谓词判定
    DOCTEST_CHECK_EQ(stats.value().overdueTodos, expected);
    DOCTEST_CHECK_EQ(static_cast<int64_t>(overdue.value().size()), expected);
    return true;
})

// B-15：首页逾期统计卡向待办页传 overdue 负载（A 路负责消费弹逾期列表）。
REGISTER_TEST(home_overdue_card_nav_payload,
              "Home: 逾期卡点击负载 overdue（目标页可凭 consumePendingPayload 取到）", {
    core::Router router;
    test_support::ScopedAppRouter scoped(&router);

    // navigateTo 对未注册页会回退 Home（负载不落地）——注册一个占位 Todo 页，
    // 使用例只验证 Home 侧负载，不依赖真实 Todo 模块。
    struct StubTodoModule : core::Module {
        core::PageId pageId() const override { return core::PageId::Todo; }
        std::string displayName() const override { return "Todo"; }
        std::string iconGlyph() const override { return ""; }
        void compose(eui::Ui&, const eui::Screen&) override {}
    };
    StubTodoModule todoStub;
    router.registerModule(&todoStub);

    // 库需已注册：onStart 才会查数（逾期 >0 才投负载，bug657②）
    test_support::TestEnv env(kDbPrefix, "overdue_payload", true);
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    DOCTEST_REQUIRE(env.db->db().exec(
        "INSERT INTO todo_tasks (column_id, title, priority, position, due_at, "
        "completed_at, created_at, updated_at) VALUES "
        "(1, 'overdue-seed', 0, 0, " + std::to_string(now - 2 * 86400) +
        ", NULL, " + std::to_string(now) + ", " + std::to_string(now) + ")").isOk());

    std::unique_ptr<::core::Module> mod(create_home_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1200.0f;
    screen.height = 720.0f;
    eui::Ui ui;
    ui.begin("home_overdue_payload");
    mod->compose(ui, screen);
    ui.end();

    DOCTEST_REQUIRE_FIND(press, ui.find("home.stat.overdue.press"));
    DOCTEST_REQUIRE(press->onClick != nullptr);
    press->onClick();

    DOCTEST_CHECK(router.currentPage() == core::PageId::Todo);
    DOCTEST_CHECK_EQ(router.consumePendingPayload(core::PageId::Todo),
                     std::string("overdue"));
    // 一次性消费：取走后为空
    DOCTEST_CHECK_EQ(router.consumePendingPayload(core::PageId::Todo),
                     std::string(""));
    router.unregisterModule(&todoStub);
    return true;
})

// bug657②：逾期=0 时点卡不再投 "overdue" 负载（对端会弹空的「逾期任务 (0)」对话框）。
// 库空 = 逾期 0；onStart 后 compose，点卡 → 落 Todo 页但负载为空串。
REGISTER_TEST(home_overdue_zero_card_no_payload,
              "Home: 逾期=0 点卡只跳页不投 overdue 负载（bug657②）", {
    test_support::TestEnv env(kDbPrefix, "overdue_zero", true);
    core::Router router;
    test_support::ScopedAppRouter scoped(&router);
    struct StubTodoModule : core::Module {
        core::PageId pageId() const override { return core::PageId::Todo; }
        std::string displayName() const override { return "Todo"; }
        std::string iconGlyph() const override { return ""; }
        void compose(eui::Ui&, const eui::Screen&) override {}
    };
    StubTodoModule todoStub;
    router.registerModule(&todoStub);

    auto mod = test_support::startModule(create_home_module);
    eui::Screen screen{1200.0f, 720.0f};
    eui::Ui ui;
    test_support::composePage(mod, ui, screen, "home_overdue_zero");
    DOCTEST_REQUIRE_FIND(press, ui.find("home.stat.overdue.press"));
    DOCTEST_REQUIRE(press->onClick != nullptr);
    DOCTEST_REQUIRE_FIND(number, ui.find("home.stat.overdue.number"));
    DOCTEST_CHECK_EQ(number->text, std::string("0"));
    press->onClick();

    DOCTEST_CHECK(router.currentPage() == core::PageId::Todo);
    DOCTEST_CHECK_EQ(router.consumePendingPayload(core::PageId::Todo),
                     std::string(""));
    mod->onStop();
    router.unregisterModule(&todoStub);
    return true;
})

// C-2（need380）：趋势卡折叠用例随图表卡整卡移除（折叠功能不复存在）。

// 防（need338，need334 同根因迁 home 统计卡）：jelly zIndex(20)/scale 曾挂 .bg，
// .content（图表/文字/命中层）是 .bg 兄弟 → 560ms 内玻璃面盖内容 + bg 独缩错位露灰底。
// 迁移后 transform/zIndex 施加在整卡 stack（<id>），.bg 只管 radius 形变与卡面。
REGISTER_TEST(home_stat_card_jelly_whole_stack_layer,
              "home 统计卡果冻：transform/zIndex 在整卡 stack、bg 只管 radius（need338 迁 need334 范式）", {
    core::proxy_stats::resetForTest();
    core::theme::setLight();

    std::unique_ptr<::core::Module> mod(create_home_module());
    eui::Screen screen;
    screen.width = 1200.0f;
    screen.height = 720.0f;
    const std::string id = "home.stat.tokens";
    const auto nearOne = [](float v) { return v > 0.995f && v < 1.005f; };
    const auto offOne = [](float v) { return v < 0.995f || v > 1.005f; };

    // 静息帧：stack z=0 无缩放；bg z=0、radius=radiusOverlay
    eui::Ui ui;
    ui.begin("home_jelly_rest");
    mod->compose(ui, screen);
    ui.end();
    {
        auto* stack = ui.find(id);
        auto* bg = ui.find(id + ".bg");
        auto* press = ui.find(id + ".press");
        DOCTEST_REQUIRE(stack != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_REQUIRE(press != nullptr);
        DOCTEST_CHECK(stack->zIndex == 0);
        DOCTEST_CHECK(nearOne(stack->transform.scale.x));
        DOCTEST_CHECK(bg->zIndex == 0);
        const auto& t = core::theme::current();
        DOCTEST_CHECK(bg->radius > t.sizes.radiusOverlay - 0.5f);
        DOCTEST_CHECK(bg->radius < t.sizes.radiusOverlay + 0.5f);
    }
    // hover 进入（.press onHover 写集，下帧读）→ z 抬整卡、bg 不抬
    {
        auto* press = ui.find(id + ".press");
        DOCTEST_REQUIRE(press->onHoverChanged != nullptr);
        press->onHoverChanged(true);
    }
    // need348：时间线相位点走虚拟时钟（jelly.h 测试缝）确定性给定——真墙钟下
    // 慢机/CI 的 compose 开销曾把 elapsed 漂进 jellyPose 形变过零窗（base scale
    // 穿越 1.0、wobble 衰减后落回 ±0.005 内），本机绿 CI 红（CI#44411345024）。
    ui_kit::jellyVirtualNowMsForTests = 0;  // 进入沿：下帧起表 t0=0
    eui::Ui ui2;
    ui2.begin("home_jelly_active");
    mod->compose(ui2, screen);
    ui2.end();
    {
        auto* stack = ui2.find(id);
        auto* bg = ui2.find(id + ".bg");
        DOCTEST_REQUIRE(stack != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(stack->zIndex == 20);   // 动画期整卡盖邻卡
        DOCTEST_CHECK(bg->zIndex == 0);       // 玻璃面不再压内容
    }
    // 时间线行进中：stack 缩放、bg 恒 1（虚拟 elapsed=150 → P2 中段，真形变）
    ui_kit::jellyVirtualNowMsForTests = 150;
    eui::Ui ui3;
    ui3.begin("home_jelly_mid");
    mod->compose(ui3, screen);
    ui3.end();
    {
        auto* stack = ui3.find(id);
        auto* bg = ui3.find(id + ".bg");
        DOCTEST_REQUIRE(stack != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(offOne(stack->transform.scale.x));
        DOCTEST_CHECK(nearOne(bg->transform.scale.x));
        DOCTEST_CHECK(nearOne(bg->transform.scale.y));
    }
    ui_kit::jellyVirtualNowMsForTests = -1;  // 退出相位窗外（hovered=false 本就回常态），还原真实时钟
    // hover 退出 → 回落
    {
        DOCTEST_REQUIRE_FIND_MUT(press2, ui2.find(id + ".press"));
        press2->onHoverChanged(false);
    }
    eui::Ui ui4;
    ui4.begin("home_jelly_exit");
    mod->compose(ui4, screen);
    ui4.end();
    {
        auto* stack = ui4.find(id);
        auto* bg = ui4.find(id + ".bg");
        DOCTEST_REQUIRE(stack != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(stack->zIndex == 0);
        DOCTEST_CHECK(nearOne(stack->transform.scale.x));
        DOCTEST_CHECK(nearOne(bg->transform.scale.x));
    }
    return true;
})

// need365 首启引导（形态 A：首页顶部「开始使用」卡）。零数据判据单源
// HomeService::isWorkspaceEmpty（笔记/待办/Claude 配置三表全表为 0）。
REGISTER_TEST(home_onboarding_gate,
              "Home 首启引导: 零数据可见（两档字重+三步骤）/ 有数据隐藏 / 跳过重启不复现", {
    // 一次「启动」= 新模块实例 onStart + compose 到无头树；返回树供断言。
    auto launch = [](const char* tag, float fs = 1.0f) {
        core::theme::setFontScale(fs);
        auto mod = test_support::startModule(create_home_module);
        eui::Ui ui;
        eui::Screen screen{1200.0f, 720.0f};
        ui.begin(tag);
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        mod->onStop();
        core::theme::setFontScale(1.0f);  // 复位进程级全局态
        return ui;
    };
    test_support::TestEnv env(kDbPrefix, "onboard", true);
    {   // ① 零数据：可见 + 两档字重 + 三步骤 + 跳过；统计卡仍在（叠加非替换）
        auto ui = launch("home_onboard_empty");
        DOCTEST_REQUIRE(ui.find("home.onboard") != nullptr);
        DOCTEST_CHECK_EQ(ui.find("home.onboard.title")->fontWeight, 600);
        DOCTEST_CHECK_EQ(ui.find("home.onboard.sub")->fontWeight, 400);
        for (const char* id : {"home.onboard.step.note.bg", "home.onboard.step.todo.bg",
                               "home.onboard.step.claude.bg", "home.onboard.skip.bg"})
            DOCTEST_CHECK(ui.find(id) != nullptr);
        DOCTEST_CHECK(ui.find("home.stat.notes") != nullptr);
        // 两档字号：85% / 130% 卡都在、按钮不越出卡右边（scaled() 派生几何成立）
        for (float fs : {0.85f, 1.3f}) {
            auto uiS = launch("home_onboard_scale", fs);
            const auto* card = uiS.find("home.onboard");
            const auto* claude = uiS.find("home.onboard.step.claude");
            DOCTEST_REQUIRE_MESSAGE(card && claude, "字号档缺节点");
            DOCTEST_CHECK_MESSAGE(
                claude->frame.x + claude->frame.width <= card->frame.x + card->frame.width + 1.0f,
                "字号档 " + std::to_string(fs) + " 步骤按钮越出卡右缘");
        }
        // ② 点跳过 → 落库；新实例重读（= 重启）→ 不再出现。
        // ⚠ 必须在模块存活期触发 onClick（其捕获模块 this，契约 = App 内每帧活
        //   模块）；旧写法在 launch 返回的树上触发 = 对已析构模块回调——ASan 实锤
        //   heap-use-after-free（run 47277623831 崩溃现场，home_module.cpp:651 读
        //   已释放内存），故此处内联一次「活模块启动→compose→点击」而非复用 ① 的树。
        {
            core::theme::setFontScale(1.0f);
            auto mod = test_support::startModule(create_home_module);
            eui::Ui uiSkip;
            eui::Screen screenSkip{1200.0f, 720.0f};
            test_support::composePage(mod, uiSkip, screenSkip, "home_onboard_skip");
            uiSkip.find("home.onboard.skip.bg")->onClick();
            mod->onStop();
        }
        auto got = core::appconfig::get(env.db->db(), "home.onboarding.dismissed");
        DOCTEST_REQUIRE_MESSAGE(got.isOk(), "跳过标记未落库");
        DOCTEST_CHECK_EQ(got.value(), std::string("1"));
        DOCTEST_CHECK(launch("home_onboard_restart").find("home.onboard") == nullptr);
    }
    {   // ③ 有数据（一条笔记）→ 隐藏；先清跳过标记，隔离「零数据 gate」本身
        DOCTEST_REQUIRE(env.db->db().exec(
            "INSERT INTO markdown_index (path,title,size_bytes,modified_at,created_at)"
            " VALUES ('a.md','A',1,100,100)").isOk());
        (void)core::appconfig::erase(env.db->db(), "home.onboarding.dismissed");
        DOCTEST_CHECK(launch("home_onboard_data").find("home.onboard") == nullptr);
    }
    return true;
})

// bug656：首启引导行的模块门控。关闭的模块对应引导行不建（不是置灰），
// 避免新用户点了没反应的死入口；三步全关时整卡不建。判定源与 kActionButtons
// 同一条 moduleRegistered（关模块 = 不进 Router）。
REGISTER_TEST(home_onboard_filter_closed,
              "Home 首启引导: 关闭模块的引导行不建、三步全关整卡不建（bug656）", {
    test_support::TestEnv env(kDbPrefix, "onboard_filter", true);
    // pages = 本轮「开着（已注册）」的模块；未列出即关闭。每次 launch 重建
    // Router + 新模块实例，scoped 作用域覆盖 compose 全程。
    auto launch = [&](const char* tag, std::initializer_list<::core::PageId> pages) {
        ::core::Router router;
        std::vector<std::unique_ptr<GatingStubModule>> stubs;
        for (::core::PageId p : pages) {
            stubs.push_back(std::make_unique<GatingStubModule>(p, "m"));
        }
        for (const auto& s : stubs) router.registerModule(s.get());
        test_support::ScopedAppRouter scoped(&router);
        core::theme::setFontScale(1.0f);
        auto mod = test_support::startModule(create_home_module);
        eui::Ui ui;
        eui::Screen screen{1200.0f, 720.0f};
        test_support::composePage(mod, ui, screen, tag);
        mod->onStop();
        return ui;
    };
    const char* kNote = "home.onboard.step.note";
    const char* kTodo = "home.onboard.step.todo";
    const char* kClaude = "home.onboard.step.claude";
    {   // ① 默认态：三模块全开 → 三行全在
        auto ui = launch("home_filter_all", {::core::PageId::Markdown,
                                             ::core::PageId::Todo,
                                             ::core::PageId::ClaudeProxy});
        DOCTEST_REQUIRE(ui.find("home.onboard") != nullptr);
        for (const char* id : {kNote, kTodo, kClaude}) {
            DOCTEST_CHECK(ui.find(id) != nullptr);
            DOCTEST_CHECK(ui.find(std::string(id) + ".bg") != nullptr);
        }
    }
    {   // ② 关 markdown + todo → 只剩 claude 行，另两行不建
        auto ui = launch("home_filter_partial", {::core::PageId::ClaudeProxy});
        DOCTEST_REQUIRE(ui.find("home.onboard") != nullptr);
        DOCTEST_CHECK(ui.find(kClaude) != nullptr);
        DOCTEST_CHECK(ui.find(kNote) == nullptr);
        DOCTEST_CHECK(ui.find(kTodo) == nullptr);
    }
    {   // ③ 三模块全关 → 整卡不建（连卡头标题也没有）
        auto ui = launch("home_filter_none", {});
        DOCTEST_CHECK(ui.find("home.onboard") == nullptr);
        DOCTEST_CHECK(ui.find("home.onboard.title") == nullptr);
        DOCTEST_CHECK(ui.find(kNote) == nullptr);
        DOCTEST_CHECK(ui.find(kClaude) == nullptr);
    }
    return true;
})

// bug657③：统计查询失败时顶部出现全局错误条 + 重试按钮（此前失败只拆进 5 张卡的
// badge，丢指标名且无重试入口）。用「无 appDatabase」构造失败态：onStart 记
// statsError_ 后 compose，断言错误条与重试入口在场；成功态（隔离组）不建。
REGISTER_TEST(home_stats_error_bar_and_retry,
              "Home: 统计加载失败显示全局错误条 + 重试入口（bug657③）", {
    // 失败态：无 appDatabase → onStart 直接记 statsError_（库坏了的同构失败态）
    ::core::registerAppDatabase(nullptr);
    {
        auto mod = test_support::startModule(create_home_module);
        eui::Screen screen{1200.0f, 720.0f};
        eui::Ui ui;
        test_support::composePage(mod, ui, screen, "home_stats_error");
        DOCTEST_REQUIRE_FIND(bar, ui.find("home.stats.error"));
        DOCTEST_REQUIRE_FIND(text, ui.find("home.stats.error.text"));
        DOCTEST_CHECK(text->text.find("统计加载失败") != std::string::npos);
        DOCTEST_REQUIRE_FIND(retry, ui.find("home.btn.retry.bg"));
        DOCTEST_REQUIRE(retry->onClick != nullptr);
        mod->onStop();
    }
    // 隔离组：正常库 → 无错误条（防「恒真」断言）
    {
        test_support::TestEnv env(kDbPrefix, "stats_err_ok", true);
        auto mod = test_support::startModule(create_home_module);
        eui::Screen screen{1200.0f, 720.0f};
        eui::Ui ui;
        test_support::composePage(mod, ui, screen, "home_stats_error_ok");
        DOCTEST_CHECK(ui.find("home.stats.error") == nullptr);
        DOCTEST_CHECK(ui.find("home.btn.retry") == nullptr);
        mod->onStop();
    }
    return true;
})

// bug658②：刷新按钮点击有反馈（toast 桥可捕获）。onStart 后点刷新 → 桥收到
// 「已刷新 / 数据已更新」；无库失败态 → 「刷新失败」。
REGISTER_TEST(home_refresh_toast_feedback,
              "Home: 刷新按钮点击投轻提示（bug658②）", {
    test_support::TestEnv env(kDbPrefix, "refresh_toast", true);
    static std::vector<std::pair<std::string, std::string>> shown;
    shown.clear();
    ::app::toast_notice::setHandler([](const std::string& t, const std::string& b) {
        shown.emplace_back(t, b);
    });
    auto mod = test_support::startModule(create_home_module);
    eui::Screen screen{1200.0f, 720.0f};
    eui::Ui ui;
    test_support::composePage(mod, ui, screen, "home_refresh_toast");
    DOCTEST_REQUIRE_FIND(btn, ui.find("home.btn.refresh.bg"));
    DOCTEST_REQUIRE(btn->onClick != nullptr);
    btn->onClick();
    ::app::toast_notice::setHandler(nullptr);
    DOCTEST_REQUIRE_EQ(shown.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(shown[0].first, std::string("已刷新"));
    mod->onStop();
    return true;
})

// bug658①：中文界面的模块名——点已关停模块的卡，toast 正文用中文短名（不是英文
// pageId）。注册 Home + Todo，未注册 ClaudeProxy → 点 ClaudeProxy 卡（Token 速率）。
REGISTER_TEST(home_closed_module_toast_chinese_name,
              "Home: 已关停模块提示用中文模块名（bug658①）", {
    ::core::Router router;
    test_support::ScopedAppRouter scoped(&router);
    struct StubHomeModule : core::Module {
        core::PageId pageId() const override { return core::PageId::Home; }
        std::string displayName() const override { return "Home"; }
        std::string iconGlyph() const override { return ""; }
        void compose(eui::Ui&, const eui::Screen&) override {}
    };
    struct StubTodoModule : core::Module {
        core::PageId pageId() const override { return core::PageId::Todo; }
        std::string displayName() const override { return "Todo"; }
        std::string iconGlyph() const override { return ""; }
        void compose(eui::Ui&, const eui::Screen&) override {}
    };
    StubHomeModule homeStub;
    StubTodoModule todoStub;
    router.registerModule(&homeStub);
    router.registerModule(&todoStub);

    static std::vector<std::pair<std::string, std::string>> shown;
    shown.clear();
    ::app::toast_notice::setHandler([](const std::string& t, const std::string& b) {
        shown.emplace_back(t, b);
    });
    std::unique_ptr<::core::Module> mod(create_home_module());
    eui::Screen screen{1200.0f, 720.0f};
    eui::Ui ui;
    ui.begin("home_closed_toast");
    mod->compose(ui, screen);
    ui.end();
    // Token 速率卡目标 = ClaudeProxy（未注册）
    DOCTEST_REQUIRE_FIND(press, ui.find("home.stat.tokens.press"));
    DOCTEST_REQUIRE(press->onClick != nullptr);
    press->onClick();
    ::app::toast_notice::setHandler(nullptr);
    DOCTEST_REQUIRE_EQ(shown.size(), static_cast<size_t>(1));
    DOCTEST_CHECK(shown[0].second.find("ClaudeProxy") == std::string::npos);
    DOCTEST_CHECK(shown[0].second.find("「Claude」") != std::string::npos);
    router.unregisterModule(&todoStub);
    router.unregisterModule(&homeStub);
    return true;
})

// bug658③：统计数字元素带 maxWidth + clip（超长数字不再溢出到卡外）。
REGISTER_TEST(home_stat_number_clip_guard,
              "Home: 统计卡数字有 maxWidth+clip 防溢出（bug658③）", {
    std::unique_ptr<::core::Module> mod(create_home_module());
    eui::Screen screen{1600.0f, 960.0f};
    eui::Ui ui;
    test_support::composePage(mod, ui, screen, "home_number_clip");
    for (const char* id : {"home.stat.notes", "home.stat.todo",
                           "home.stat.overdue", "home.stat.api",
                           "home.stat.tokens"}) {
        const auto* number = ui.find(std::string(id) + ".number");
        DOCTEST_REQUIRE_MESSAGE(number != nullptr, id);
        DOCTEST_CHECK(number->clip);
        DOCTEST_CHECK(number->maxWidth > 0.0f);
    }
    mod->onStop();
    return true;
})

// bug#612③：Token 速率卡空态「--」的说明挂 hover tooltip（不占版面）；有速率 /
// 加载失败两态不挂（前者已有数字、后者有「加载失败」badge）。防回归：tooltip 被删、
// 或 source 指向拿不到 hover blend 的元素（那样 tooltip 永不显形）。
REGISTER_TEST(home_token_rate_empty_tooltip,
              "Home: Token 速率空态挂「完成一次调用后显示」tooltip（bug612③）", {
    core::proxy_stats::resetForTest();
    core::theme::setLight();
    // 空库 + onStart：lastRate_.hasValue=false → 数字「--」、label 无 badge
    test_support::TestEnv env(kDbPrefix, "rate_tip", true);
    auto mod = test_support::startModule(create_home_module);
    eui::Screen screen{1600.0f, 960.0f};
    eui::Ui ui;
    test_support::composePage(mod, ui, screen, "home_rate_tip");

    DOCTEST_REQUIRE_FIND(number, ui.find("home.stat.tokens.number"));
    DOCTEST_CHECK_EQ(number->text, std::string("--"));
    DOCTEST_REQUIRE_FIND(tip, ui.find("home.stat.tokens.empty.tip"));
    DOCTEST_CHECK_EQ(tip->hoverHiddenOpacity, 0.0f);   // 常态隐没，不占版面
    DOCTEST_CHECK(tip->hoverOpacitySourceId.find("home.stat.tokens.press") !=
                  std::string::npos);
    DOCTEST_REQUIRE_FIND(tipText, ui.find("home.stat.tokens.empty.tip.text"));
    DOCTEST_CHECK_EQ(tipText->text, std::string("完成一次调用后显示"));

    // 反例：有速率（数字不是「--」）→ tooltip 不建，防「恒挂」与误导
    const uint64_t sid = core::proxy_stats::beginStream();
    core::proxy_stats::updateStream(sid, 42);
    eui::Ui ui2;
    test_support::composePage(mod, ui2, screen, "home_rate_tip_stream");
    core::proxy_stats::endStream(sid);
    DOCTEST_CHECK(ui2.find("home.stat.tokens.empty.tip") == nullptr);

    mod->onStop();
    core::proxy_stats::resetForTest();
    return true;
})
