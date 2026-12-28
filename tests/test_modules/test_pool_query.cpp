// 组 10 查询配方 UT-QRY-02..10,13,14,15（B2；纯请求构造）。
#include "doctest.h"

#include "module_pool/pool_view_state.h"

#include <string>

using namespace module::pool;
using platform::json::JsonObject;
using platform::json::JsonValue;

namespace {
std::string str(const JsonValue& v, const char* key) {
    const auto o = v.asObject();
    return platform::json::getIfString(o, key).value_or("?");
}
bool has(const JsonValue& v, const char* key) { return v.asObject().has(key); }
int64_t iv(const JsonValue& v, const char* key) {
    return platform::json::getIfInt(v.asObject(), key).value_or(-999);
}
} // namespace

REGISTER_TEST(ut_qry_02, "UT-QRY-02 生命周期映射与 lifecycle 参数", {
    EntryFilters f;
    const auto base = entryListArgs(f, "", 1);
    DOCTEST_CHECK_EQ(str(base, "lifecycle"), std::string("open"));
    DOCTEST_CHECK_FALSE(has(base, "status"));
    f.lifecycle = "deferred";
    DOCTEST_CHECK_EQ(str(entryListArgs(f, "", 1), "lifecycle"), std::string("deferred"));
    f.lifecycle = "closed";
    DOCTEST_CHECK_EQ(str(entryListArgs(f, "", 1), "lifecycle"), std::string("closed"));
    f.lifecycle = "all";
    DOCTEST_CHECK_EQ(str(entryListArgs(f, "", 1), "lifecycle"), std::string("all"));
    DOCTEST_CHECK_EQ(kLifecycleOptionCount, 4);
    DOCTEST_CHECK_EQ(std::string(kLifecycleOptions[0].value), std::string("open"));
    DOCTEST_CHECK_EQ(std::string(kLifecycleOptions[0].label), std::string("打开"));
    DOCTEST_CHECK_EQ(std::string(kLifecycleOptions[1].value), std::string("deferred"));
    DOCTEST_CHECK_EQ(std::string(kLifecycleOptions[2].value), std::string("closed"));
    DOCTEST_CHECK_EQ(std::string(kLifecycleOptions[3].label), std::string("全部状态"));
    DOCTEST_CHECK_EQ(lifecycleLabel("open"), std::string("打开"));
    DOCTEST_CHECK_EQ(lifecycleLabel("deferred"), std::string("推迟"));
    DOCTEST_CHECK_EQ(lifecycleLabel("closed"), std::string("关闭"));
    DOCTEST_CHECK_EQ(lifecycleLabel("all"), std::string("全部状态"));
    DOCTEST_CHECK_EQ(lifecycleLabel(""), std::string("打开"));
    return true;
})

REGISTER_TEST(ut_qry_03, "UT-QRY-03 迭代参数（名/全部）", {
    EntryFilters f;
    f.iteration = "2026-12 终端修复";
    DOCTEST_CHECK_EQ(str(entryListArgs(f, "", 1), "iteration"), std::string("2026-12 终端修复"));
    f.iteration = "all";
    DOCTEST_CHECK_EQ(str(entryListArgs(f, "", 1), "iteration"), std::string("all"));
    return true;
})

REGISTER_TEST(ut_qry_04, "UT-QRY-04 选池种/优先级/负责人切 pool_fetch 与排序标签", {
    EntryFilters none;
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Entries, none, DocFilters{}, ClueFilters{}, ""),
                     std::string("pool_search"));
    DOCTEST_CHECK_EQ(entrySortLabel(none), std::string("排序：编号升序"));
    for (int i = 0; i < 3; ++i) {
        EntryFilters f = none;
        if (i == 0) f.pool = "bug";
        if (i == 1) f.priority = "P0";
        if (i == 2) f.owner = "alice";
        const auto args = entryListArgs(f, "kw", 2);
        DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Entries, f, DocFilters{}, ClueFilters{}, "kw"),
                         std::string("pool_fetch"));
        DOCTEST_CHECK_EQ(entrySortLabel(f), std::string("排序：优先级→编号"));
        DOCTEST_CHECK_EQ(str(args, "keyword"), std::string("kw"));
        DOCTEST_CHECK_EQ(str(args, "iteration"), std::string("all"));
        DOCTEST_CHECK_EQ(str(args, "lifecycle"), std::string("open"));
        DOCTEST_CHECK_FALSE(has(args, "status"));
        if (i == 0) DOCTEST_CHECK_EQ(str(args, "pool"), std::string("bug"));
        if (i == 1) DOCTEST_CHECK_EQ(str(args, "priority"), std::string("P0"));
        if (i == 2) DOCTEST_CHECK_EQ(str(args, "owner"), std::string("alice"));
        DOCTEST_CHECK_EQ(iv(args, "page"), 2);
    }
    return true;
})

REGISTER_TEST(ut_qry_05, "UT-QRY-05 负责人精确透传（ali 原样）", {
    EntryFilters f;
    f.owner = "ali";
    const auto args = entryListArgs(f, "", 1);
    DOCTEST_CHECK_EQ(str(args, "owner"), std::string("ali"));
    ViewListState s;
    s.kind = PoolViewKind::Entries;
    DOCTEST_CHECK(hasEntryFilter(s.entryFilters) == false);
    s.entryFilters.lifecycle = "closed";
    DOCTEST_CHECK(hasEntryFilter(s.entryFilters));
    s.entryFilters.lifecycle = "open";
    s.entryFilters.owner = "ali";
    DOCTEST_CHECK(hasEntryFilter(s.entryFilters));
    return true;
})

REGISTER_TEST(ut_qry_06, "UT-QRY-06 文档无关键词配方（type 省略/local 关联）", {
    DocFilters d;
    const auto all = docListArgs(d, "");
    DOCTEST_CHECK_FALSE(has(all, "type"));
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Docs, EntryFilters{}, d, ClueFilters{}, ""),
                     std::string("doc_list"));
    d.type = "prd";
    const auto typed = docListArgs(d, "");
    DOCTEST_CHECK_EQ(str(typed, "type"), std::string("prd"));
    // 本地按 need_id 为空筛
    ListRowModel general;
    general.id = 1;
    general.title = "通用文档";
    general.docType = "policy";
    general.needId = 0;
    ListRowModel attached;
    attached.id = 2;
    attached.docType = "prd";
    attached.needId = 14;
    DocFilters attachedOnly;
    attachedOnly.attachedOnly = true;
    const auto filtered = filterDocRows({general, attached}, attachedOnly, false);
    DOCTEST_REQUIRE_EQ(filtered.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(filtered[0].id, 2);
    return true;
})

REGISTER_TEST(ut_qry_07, "UT-QRY-07 文档关键词检索 doc_search + 本地筛", {
    DocFilters d;
    d.type = "prd";
    const auto args = docListArgs(d, "全文词");
    DOCTEST_CHECK_EQ(str(args, "keyword"), std::string("全文词"));
    DOCTEST_CHECK_FALSE(has(args, "type"));
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Docs, EntryFilters{}, d, ClueFilters{}, "全文词"),
                     std::string("doc_search"));
    ListRowModel a;
    a.id = 1;
    a.docType = "tech";
    a.needId = 14;
    ListRowModel b;
    b.id = 2;
    b.docType = "prd";
    b.needId = 0;
    d.attachedOnly = true;
    const auto out = filterDocRows({a, b}, d, true);
    DOCTEST_CHECK(out.empty());  // b 类型命中但未挂条目；a 挂条目但类型不命中
    return true;
})

REGISTER_TEST(ut_qry_08, "UT-QRY-08 文档正文 doc_get(id) 不传 version", {
    const auto args = docGetArgs(7);
    DOCTEST_CHECK_EQ(iv(args, "id"), 7);
    DOCTEST_CHECK_FALSE(has(args, "version"));
    return true;
})

REGISTER_TEST(ut_qry_09, "UT-QRY-09 线索列表配方（status/domain 与排序）", {
    ClueFilters c;
    const auto base = clueListArgs(c, "");
    DOCTEST_CHECK_EQ(str(base, "status"), std::string("current"));
    DOCTEST_CHECK_FALSE(has(base, "domain"));
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Clues, EntryFilters{}, DocFilters{}, c, ""),
                     std::string("clue_fetch"));
    c.domain = "auth";
    DOCTEST_CHECK_EQ(str(clueListArgs(c, ""), "domain"), std::string("auth"));
    c.includeStale = true;
    DOCTEST_CHECK_EQ(str(clueListArgs(c, ""), "status"), std::string("all"));
    DOCTEST_CHECK_EQ(clueSortLabel(c), std::string("排序：创建顺序"));
    DOCTEST_CHECK_EQ(clueSortLabel(ClueFilters{}), std::string("排序：最新创建"));
    return true;
})

REGISTER_TEST(ut_qry_10, "UT-QRY-10 线索全文检索 pool_search(attachments=true)", {
    ClueFilters c;
    c.domain = "auth";
    c.includeStale = true;
    const auto args = clueListArgs(c, "独有词");
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Clues, EntryFilters{}, DocFilters{}, c, "独有词"),
                     std::string("pool_search"));
    DOCTEST_CHECK_EQ(str(args, "keyword"), std::string("独有词"));
    DOCTEST_CHECK(platform::json::getIfBool(args.asObject(), "attachments").value_or(false));
    DOCTEST_CHECK_FALSE(has(args, "status"));
    DOCTEST_CHECK_FALSE(has(args, "domain"));
    ListRowModel wrongDomain;
    wrongDomain.id = 1;
    wrongDomain.domain = "ui";
    wrongDomain.isCurrent = true;
    ListRowModel stale;
    stale.id = 2;
    stale.domain = "auth";
    stale.isCurrent = false;
    const auto out = filterClueRows({wrongDomain, stale}, ClueFilters{}, true);
    DOCTEST_REQUIRE_EQ(out.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(out[0].id, 1);  // 默认排除失效 → 只留有效行
    ClueFilters authAll;
    authAll.domain = "auth";
    authAll.includeStale = true;
    const auto out2 = filterClueRows({wrongDomain, stale}, authAll, true);
    DOCTEST_REQUIRE_EQ(out2.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(out2[0].id, 2);  // 领域本地筛 + 显示已失效
    // 真实回包形态：pool_search(attachments=true) 线索在 .clues（不是 rows）
    platform::json::JsonObject clueHit;
    clueHit.set("id", platform::json::makeInt(7));
    clueHit.set("domain", platform::json::makeString("auth"));
    clueHit.set("fact", platform::json::makeString("线索命中事实"));
    clueHit.set("subject", platform::json::makeString("auth:topic"));
    platform::json::JsonValue clueArr = platform::json::makeArray();
    clueArr.append(platform::json::JsonValue(clueHit));
    platform::json::JsonObject payload;
    payload.set("ok", platform::json::makeBool(true));
    payload.set("rows", platform::json::makeArray());
    payload.set("clues", clueArr);
    ViewListState cs;
    cs.kind = PoolViewKind::Clues;
    cs.keyword = "独有词";
    cs.requestSeq = 1;
    DOCTEST_CHECK(applyListPayload(cs, 1, payload, false));
    DOCTEST_REQUIRE_EQ(cs.rows.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(cs.rows[0].id, 7);
    DOCTEST_CHECK_EQ(cs.rows[0].fact, std::string("线索命中事实"));
    DOCTEST_CHECK_EQ(cs.total, 1);
    DOCTEST_CHECK(cs.searchStatus == SearchStatus::Result);
    return true;
})

REGISTER_TEST(ut_qry_13, "UT-QRY-13 新增配方（temp 空负责人省略 owner）", {
    const auto need = poolAddArgs("need", "标题", "P0", "alice", "详情");
    DOCTEST_CHECK_EQ(str(need, "pool"), std::string("need"));
    DOCTEST_CHECK_EQ(str(need, "title"), std::string("标题"));
    DOCTEST_CHECK_EQ(str(need, "priority"), std::string("P0"));
    DOCTEST_CHECK_EQ(str(need, "owner"), std::string("alice"));
    DOCTEST_CHECK_EQ(str(need, "detail"), std::string("详情"));
    DOCTEST_CHECK_FALSE(has(need, "iteration"));
    DOCTEST_CHECK_EQ(iv(need, "allow_expired"), 0);
    const auto temp = poolAddArgs("temp", "临时", "P1", "", "d");
    DOCTEST_CHECK_FALSE(has(temp, "owner"));
    return true;
})

REGISTER_TEST(ut_qry_14, "UT-QRY-14 按 id 直达配方", {
    const auto trace = detailTraceArgs(14);
    DOCTEST_CHECK_EQ(iv(trace, "id"), 14);
    DOCTEST_CHECK_EQ(iv(trace, "events_limit"), 0);
    const auto clues = detailClueArgs(14);
    DOCTEST_CHECK_EQ(iv(clues, "need_id"), 14);
    DOCTEST_CHECK_EQ(str(clues, "status"), std::string("all"));
    return true;
})

REGISTER_TEST(ut_qry_15, "UT-QRY-15 两条条目配方边界", {
    EntryFilters f;
    f.iteration = "2026-12 终端修复";
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Entries, f, DocFilters{}, ClueFilters{}, "kw"),
                     std::string("pool_search"));
    f.lifecycle = "closed";
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Entries, f, DocFilters{}, ClueFilters{}, "kw"),
                     std::string("pool_search"));
    f.pool = "need";
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Entries, f, DocFilters{}, ClueFilters{}, "kw"),
                     std::string("pool_fetch"));
    EntryFilters zero;
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Entries, zero, DocFilters{}, ClueFilters{}, ""),
                     std::string("pool_search"));
    DOCTEST_CHECK_FALSE(usesPoolFetch(zero));
    return true;
})