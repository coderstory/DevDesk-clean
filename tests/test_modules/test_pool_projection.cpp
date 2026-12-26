// 组 9 数据投影 UT-PROJ-01..03,05..14（B2；纯函数）。
#include "doctest.h"

#include "module_pool/pool_view_state.h"
#include "platform/json.h"

#include <string>

using namespace module::pool;
using platform::json::JsonObject;

namespace {
JsonObject objOf(const std::string& s) {
    auto parsed = platform::json::parse(s);
    return parsed.value().asObject();
}
const char* kNeed = "\"need\":{\"id\":14,\"pool\":\"need\",\"title\":\"标题\",\"status\":\"进行中\","
                    "\"priority\":\"P0\",\"owner\":\"alice\",\"detail\":\"d\",\"blocker\":\"\","
                    "\"created\":\"2026-12-24 09:30:45 +0800\",\"updated\":\"2026-12-24 09:31:00 +0800\"},\"iteration\":{\"name\":\"2026-12 测试迭代\"}";
} // namespace

REGISTER_TEST(ut_proj_01, "UT-PROJ-01 列表/属性截前 16 字符，详情/事件原样", {
    const std::string raw = "2026-12-24 09:30:45 +0800";
    DOCTEST_CHECK_EQ(formatListTime(raw), std::string("2026-12-24 09:30"));
    DOCTEST_CHECK_EQ(formatDetailTime(raw), raw);
    return true;
})

REGISTER_TEST(ut_proj_02, "UT-PROJ-02 时间不匹配原样保留", {
    for (const char* raw : {"2026/12/24", "", "bad"}) {
        DOCTEST_CHECK_EQ(formatListTime(raw), std::string(raw));
    }
    return true;
})

REGISTER_TEST(ut_proj_03, "UT-PROJ-03 事件 id 倒序 + 徽章 events_total", {
    const auto trace = objOf(std::string("{\"ok\":true,") + kNeed +
                             ",\"events_total\":9,\"events\":["
                             "{\"id\":1,\"time\":\"t1\",\"kind\":\"status\",\"text\":\"a\",\"from_status\":null,\"to_status\":\"在池\"},"
                             "{\"id\":5,\"time\":\"t2\",\"kind\":\"progress\",\"text\":\"b\"},"
                             "{\"id\":9,\"time\":\"t3\",\"kind\":\"bug\",\"text\":\"c\"}]}");
    const auto p = projectTrace(trace, JsonObject{});
    DOCTEST_REQUIRE_EQ(p.events.size(), static_cast<size_t>(3));
    DOCTEST_CHECK_EQ(p.events[0].id, 9);
    DOCTEST_CHECK_EQ(p.events[1].id, 5);
    DOCTEST_CHECK_EQ(p.events[2].id, 1);
    DOCTEST_CHECK_EQ(p.eventsTotal, 9);
    return true;
})

REGISTER_TEST(ut_proj_05, "UT-PROJ-05 软删子行不进列表与计数", {
    const auto trace = objOf(std::string("{\"ok\":true,") + kNeed +
                             ",\"events_total\":0,\"events\":[],"
                             "\"bugs\":[{\"id\":1,\"time\":\"t\",\"note\":\"B1\",\"resolved\":0,\"deleted\":0},"
                             "{\"id\":2,\"time\":\"t\",\"note\":\"B2\",\"resolved\":1,\"deleted\":0},"
                             "{\"id\":3,\"time\":\"t\",\"note\":\"B3\",\"resolved\":0,\"deleted\":1}],"
                             "\"acceptance\":[{\"id\":1,\"time\":\"t\",\"evidence\":\"e\",\"deleted\":1},"
                             "{\"id\":2,\"time\":\"t\",\"evidence\":\"ok\",\"deleted\":0}],"
                             "\"docs\":[{\"id\":1,\"slug\":\"s\",\"type\":\"prd\",\"title\":\"D\",\"version\":2,\"need_id\":14,\"deleted\":1},"
                             "{\"id\":2,\"slug\":\"s2\",\"type\":\"tech\",\"title\":\"D2\",\"version\":1,\"need_id\":14,\"deleted\":0}],"
                             "\"clues\":[{\"id\":1,\"fact\":\"raw\"}]}");
    const auto p = projectTrace(trace, JsonObject{});
    DOCTEST_CHECK_EQ(p.bugs.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(p.acceptance.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.acceptance[0].id, 2);
    DOCTEST_CHECK_EQ(p.docs.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.docs[0].id, 2);
    return true;
})

REGISTER_TEST(ut_proj_06, "UT-PROJ-06 五分区计数与空态", {
    const auto trace = objOf(std::string("{\"ok\":true,") + kNeed +
                             ",\"events_total\":1,\"events\":[{\"id\":1,\"time\":\"t\",\"kind\":\"status\",\"text\":\"x\"}],"
                             "\"bugs\":[{\"id\":1,\"time\":\"t\",\"note\":\"B\",\"resolved\":0,\"deleted\":0}],"
                             "\"acceptance\":[],\"docs\":[{\"id\":1,\"slug\":\"s\",\"type\":\"prd\",\"title\":\"D\",\"version\":1,\"need_id\":14}],"
                             "\"clues\":[]}");
    const auto clues = objOf("{\"ok\":true,\"rows\":[{\"id\":1,\"domain\":\"d\",\"fact\":\"f\",\"is_current\":1}]}");
    const auto p = projectTrace(trace, clues);
    DOCTEST_CHECK_EQ(p.bugs.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.docs.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.cluesActive.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.acceptance.size(), static_cast<size_t>(0));
    DOCTEST_CHECK_EQ(p.eventsTotal, 1);
    return true;
})

REGISTER_TEST(ut_proj_07, "UT-PROJ-07 线索有效性单源 clue_fetch", {
    const auto trace = objOf(std::string("{\"ok\":true,") + kNeed +
                             ",\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],\"docs\":[],"
                             "\"clues\":[{\"id\":1,\"fact\":\"raw1\"},{\"id\":2,\"fact\":\"raw2\"}]}");
    const auto clues = objOf(
        "{\"ok\":true,\"rows\":[{\"id\":1,\"domain\":\"d\",\"fact\":\"f1\",\"is_current\":1},"
        "{\"id\":2,\"domain\":\"d\",\"fact\":\"f2\",\"is_current\":0}]}");
    const auto p = projectTrace(trace, clues);
    DOCTEST_CHECK_EQ(p.cluesActive.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.cluesStale.size(), static_cast<size_t>(1));
    return true;
})

REGISTER_TEST(ut_proj_08, "UT-PROJ-08 is_current 透传不本地复刻", {
    const auto trace = objOf(std::string("{\"ok\":true,") + kNeed +
                             ",\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],\"docs\":[],\"clues\":[]}");
    const auto clues = objOf(
        "{\"ok\":true,\"rows\":[{\"id\":10,\"domain\":\"d\",\"fact\":\"A\",\"is_current\":1,\"superseded_by\":7},"
        "{\"id\":11,\"domain\":\"d\",\"fact\":\"B\",\"is_current\":0,\"superseded_by\":null}]}");
    const auto p = projectTrace(trace, clues);
    DOCTEST_REQUIRE_EQ(p.cluesActive.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.cluesActive[0].id, 10);
    DOCTEST_REQUIRE_EQ(p.cluesStale.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.cluesStale[0].id, 11);
    return true;
})

REGISTER_TEST(ut_proj_09, "UT-PROJ-09 枚举原样输出", {
    const auto trace = objOf(
        "{\"ok\":true,\"need\":{\"id\":1,\"pool\":\"X\",\"title\":\"t\",\"status\":\"未知状态\",\"priority\":\"P9\",\"owner\":\"o\",\"detail\":\"\",\"created\":\"c\",\"updated\":\"u\"},\"iteration\":null,"
        "\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],\"docs\":[],\"clues\":[]}");
    const auto p = projectTrace(trace, JsonObject{});
    DOCTEST_CHECK_EQ(p.pool, std::string("X"));
    DOCTEST_CHECK_EQ(p.status, std::string("未知状态"));
    DOCTEST_CHECK_EQ(p.priority, std::string("P9"));
    DOCTEST_CHECK(p.iteration.empty());
    return true;
})

REGISTER_TEST(ut_proj_10, "UT-PROJ-10 缺失或 deleted 产出 notFound 信号", {
    const auto missing = objOf("{\"ok\":false,\"error\":\"条目 42 不存在\"}");
    DOCTEST_CHECK(projectTrace(missing, JsonObject{}).notFound);
    const auto deleted = objOf(
        "{\"ok\":true,\"need\":{\"id\":42,\"deleted\":1,\"pool\":\"need\",\"title\":\"t\"},\"iteration\":null,"
        "\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],\"docs\":[],\"clues\":[]}");
    DOCTEST_CHECK(projectTrace(deleted, JsonObject{}).notFound);
    return true;
})

REGISTER_TEST(ut_proj_11, "UT-PROJ-11 空态文案区分（项目无条目 vs 筛选无结果）", {
    ViewListState empty;
    empty.kind = PoolViewKind::Entries;
    DOCTEST_CHECK_EQ(listEmptyTitle(empty), std::string("这个项目还没有条目"));
    empty.keyword = "x";
    DOCTEST_CHECK_EQ(listEmptyTitle(empty), std::string("没有匹配的结果"));
    DOCTEST_CHECK_NE(std::string("暂无缺陷"), listEmptyTitle(empty));
    return true;
})

REGISTER_TEST(ut_proj_12, "UT-PROJ-12 已被 #N 取代展示数据（无反向取代）", {
    const auto trace = objOf(std::string("{\"ok\":true,") + kNeed +
                             ",\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],\"docs\":[],\"clues\":[]}");
    const auto clues = objOf(
        "{\"ok\":true,\"rows\":[{\"id\":5,\"domain\":\"d\",\"fact\":\"f\",\"is_current\":1,\"superseded_by\":7,\"subject\":\"d:t\"}]}");
    const auto p = projectTrace(trace, clues);
    DOCTEST_REQUIRE_EQ(p.cluesActive.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.cluesActive[0].supersededBy, 7);
    return true;
})

REGISTER_TEST(ut_proj_13, "UT-PROJ-13 文档只显示当前版本号", {
    const auto trace = objOf(std::string("{\"ok\":true,") + kNeed +
                             ",\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],"
                             "\"docs\":[{\"id\":9,\"slug\":\"s\",\"type\":\"tech\",\"title\":\"D\",\"version\":3,\"need_id\":14}],\"clues\":[]}");
    const auto p = projectTrace(trace, JsonObject{});
    DOCTEST_REQUIRE_EQ(p.docs.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(p.docs[0].version, 3);
    const auto docPayload = objOf(
        "{\"ok\":true,\"doc\":{\"id\":9,\"slug\":\"s\",\"type\":\"tech\",\"title\":\"D\",\"version\":3,\"need_id\":14,\"content\":\"# x\"}}");
    const auto doc = projectDocGet(docPayload);
    DOCTEST_CHECK_EQ(doc.version, 3);
    DOCTEST_CHECK_EQ(doc.content, std::string("# x"));
    return true;
})

REGISTER_TEST(ut_proj_14, "UT-PROJ-14 事件类型徽章/前后值/时间原样", {
    const auto trace = objOf(std::string("{\"ok\":true,") + kNeed +
                             ",\"events_total\":3,\"events\":["
                             "{\"id\":1,\"time\":\"2026-12-24 09:30:45 +0800\",\"kind\":\"status\",\"text\":\"状态行\",\"from_status\":\"在池\",\"to_status\":\"排产\"},"
                             "{\"id\":2,\"time\":\"2026-12-24 09:31:00 +0800\",\"kind\":\"progress\",\"text\":\"进展行\"},"
                             "{\"id\":3,\"time\":\"t\",\"kind\":\"bug\",\"text\":\"缺陷行\",\"from_status\":\"\",\"to_status\":\"\"}],"
                             "\"bugs\":[],\"acceptance\":[],\"docs\":[],\"clues\":[]}");
    const auto p = projectTrace(trace, JsonObject{});
    DOCTEST_REQUIRE_EQ(p.events.size(), static_cast<size_t>(3));
    // id 倒序：3,2,1
    const auto& e1 = p.events[2];
    const auto& e2 = p.events[1];
    const auto& e3 = p.events[0];
    DOCTEST_CHECK_EQ(eventKindLabel(e1.kind), std::string("状态"));
    DOCTEST_CHECK_EQ(eventKindLabel(e2.kind), std::string("进展"));
    DOCTEST_CHECK_EQ(eventKindLabel(e3.kind), std::string("缺陷"));
    DOCTEST_CHECK(eventHasFromTo(e1));
    DOCTEST_CHECK_EQ(eventFromToText(e1), std::string("在池 → 排产"));
    DOCTEST_CHECK_FALSE(eventHasFromTo(e2));
    DOCTEST_CHECK_FALSE(eventHasFromTo(e3));
    DOCTEST_CHECK_EQ(formatDetailTime(e1.time), std::string("2026-12-24 09:30:45 +0800"));
    DOCTEST_CHECK_EQ(e1.text, std::string("状态行"));
    return true;
})