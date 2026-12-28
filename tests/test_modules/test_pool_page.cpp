// 组 4 分页状态机 UT-PAGE-01..12（B2；纯逻辑池 view_state）。
#include "doctest.h"

#include "module_pool/pool_view_state.h"

#include <string>

using namespace module::pool;
using platform::json::JsonObject;
using platform::json::JsonValue;
using platform::json::makeInt;
using platform::json::makeString;
using platform::json::makeArray;
using platform::json::makeBool;

namespace {

JsonObject entryRow(int id) {
    JsonObject r;
    r.set("id", makeInt(id));
    r.set("title", makeString("条目" + std::to_string(id)));
    r.set("pool", makeString("need"));
    r.set("status", makeString("在池"));
    r.set("priority", makeString("P1"));
    r.set("owner", makeString("alice"));
    return r;
}

JsonValue rowsPayload(int startId, int count, int total, bool hasMore, int nextPage, int page) {
    JsonValue arr = makeArray();
    for (int i = 0; i < count; ++i) arr.append(JsonValue(entryRow(startId + i)));
    JsonObject obj;
    obj.set("ok", makeBool(true));
    obj.set("rows", arr);
    obj.set("total", makeInt(total));
    obj.set("page", makeInt(page));
    obj.set("page_size", makeInt(10));
    obj.set("has_more", makeBool(hasMore));
    if (nextPage > 0) obj.set("next_page", makeInt(nextPage));
    return JsonValue(obj);
}

ViewListState defaultEntries() {
    ViewListState s;
    s.kind = PoolViewKind::Entries;
    return s;
}

} // namespace

REGISTER_TEST(ut_page_01, "UT-PAGE-01 默认视图首读参数", {
    const EntryFilters f;
    const auto args = entryListArgs(f, "", 1);
    const auto obj = args.asObject();
    DOCTEST_CHECK_EQ(platform::json::getIfString(obj, "keyword").value_or("?"), std::string(""));
    DOCTEST_CHECK_EQ(platform::json::getIfInt(obj, "page").value_or(-1), 1);
    DOCTEST_CHECK_EQ(platform::json::getIfInt(obj, "page_size").value_or(-1), 10);
    DOCTEST_CHECK_EQ(platform::json::getIfString(obj, "iteration").value_or("?"), std::string("all"));
    DOCTEST_CHECK_EQ(platform::json::getIfString(obj, "lifecycle").value_or("?"), std::string("open"));
    DOCTEST_CHECK_FALSE(obj.has("status"));
    DOCTEST_CHECK_EQ(std::string(listToolName(PoolViewKind::Entries, f, DocFilters{}, ClueFilters{}, "")),
                     std::string("pool_search"));
    return true;
})

REGISTER_TEST(ut_page_02, "UT-PAGE-02 加载更多用 next_page 请求同条件并 append", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    const auto p1 = rowsPayload(1, 10, 20, true, 2, 1).asObject();
    DOCTEST_CHECK(applyListPayload(s, 1, p1, false));
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(10));
    DOCTEST_CHECK_EQ(s.page, 1);
    DOCTEST_CHECK_EQ(nextRequestPage(s), 2);
    appendPageRequested(s);
    DOCTEST_CHECK(s.loadingMore);
    const auto args2 = entryListArgs(s.entryFilters, s.keyword, nextRequestPage(s)).asObject();
    DOCTEST_CHECK_EQ(platform::json::getIfInt(args2, "page").value_or(0), 2);
    DOCTEST_CHECK_EQ(platform::json::getIfInt(args2, "page_size").value_or(0), 10);
    DOCTEST_CHECK_EQ(platform::json::getIfString(args2, "keyword").value_or("?"), std::string(""));
    DOCTEST_CHECK_EQ(platform::json::getIfString(args2, "iteration").value_or("?"), std::string("all"));
    DOCTEST_CHECK_EQ(platform::json::getIfString(args2, "lifecycle").value_or("?"), std::string("open"));
    DOCTEST_CHECK_FALSE(args2.has("status"));
    s.requestSeq = 2;
    const auto p2 = rowsPayload(11, 10, 20, false, 0, 2).asObject();
    DOCTEST_CHECK(applyListPayload(s, 2, p2, true));
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(20));
    return true;
})

REGISTER_TEST(ut_page_03, "UT-PAGE-03 无 next_page 回退 page+1", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    const auto p1 = rowsPayload(1, 10, 25, true, 0, 1).asObject();
    DOCTEST_CHECK(applyListPayload(s, 1, p1, false));
    DOCTEST_CHECK_EQ(s.nextPage, 0);
    DOCTEST_CHECK_EQ(nextRequestPage(s), 2);
    return true;
})

REGISTER_TEST(ut_page_04, "UT-PAGE-04 全部加载底部文案「已全部加载（共 14 条）」", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    const auto p1 = rowsPayload(1, 10, 14, true, 2, 1).asObject();
    DOCTEST_CHECK(applyListPayload(s, 1, p1, false));
    s.requestSeq = 2;
    const auto p2 = rowsPayload(11, 4, 14, false, 0, 2).asObject();
    DOCTEST_CHECK(applyListPayload(s, 2, p2, true));
    DOCTEST_CHECK_FALSE(s.hasMore);
    DOCTEST_CHECK_EQ(allLoadedText(s), std::string("已全部加载（共 14 条）"));
    DOCTEST_CHECK_EQ(nextRequestPage(s), 0);
    return true;
})

REGISTER_TEST(ut_page_05, "UT-PAGE-05 加载更多在途：已加载行仍可用", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    const auto p1 = rowsPayload(1, 10, 20, true, 2, 1).asObject();
    DOCTEST_CHECK(applyListPayload(s, 1, p1, false));
    appendPageRequested(s);
    DOCTEST_CHECK(s.loadingMore);
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(10));
    DOCTEST_CHECK(rowsClickable(s));
    return true;
})

REGISTER_TEST(ut_page_06, "UT-PAGE-06 第 3 页失败保留 20 行 + 错误 + 重试同页", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    DOCTEST_CHECK(applyListPayload(s, 1, rowsPayload(1, 10, 40, true, 2, 1).asObject(), false));
    s.requestSeq = 2;
    DOCTEST_CHECK(applyListPayload(s, 2, rowsPayload(11, 10, 40, true, 3, 2).asObject(), true));
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(20));
    s.requestSeq = 3;
    appendPageRequested(s);
    applyListFailure(s, 3, "读取失败：E", true);
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(20));
    DOCTEST_CHECK(s.loadMoreError.find("E") != std::string::npos);
    DOCTEST_CHECK_EQ(s.page, 2);
    DOCTEST_CHECK_FALSE(s.loadingMore);
    DOCTEST_CHECK_EQ(nextRequestPage(s), 3);
    return true;
})

REGISTER_TEST(ut_page_07, "UT-PAGE-07 筛选变化重置 page/rows/offset/选中/详情", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    DOCTEST_CHECK(applyListPayload(s, 1, rowsPayload(1, 10, 20, true, 2, 1).asObject(), false));
    s.requestSeq = 2;
    DOCTEST_CHECK(applyListPayload(s, 2, rowsPayload(11, 10, 20, false, 0, 2).asObject(), true));
    s.scrollOffset = 180.0f;
    s.selectedId = 5;
    s.entryFilters.pool = "bug";
    filtersChanged(s);
    DOCTEST_CHECK_EQ(s.page, 1);
    DOCTEST_CHECK(s.rows.empty());
    DOCTEST_CHECK_EQ(s.scrollOffset, 0.0f);
    DOCTEST_CHECK_EQ(s.selectedId, 0);
    DOCTEST_CHECK(s.loading);
    DOCTEST_CHECK(s.searchStatus == SearchStatus::Default);
    const auto args = entryListArgs(s.entryFilters, s.keyword, s.page).asObject();
    DOCTEST_CHECK_EQ(platform::json::getIfString(args, "pool").value_or("?"), std::string("bug"));
    return true;
})

REGISTER_TEST(ut_page_08, "UT-PAGE-08 检索词变化仅重置 page/offset，旧行保留不可点", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    DOCTEST_CHECK(applyListPayload(s, 1, rowsPayload(1, 10, 20, true, 2, 1).asObject(), false));
    s.requestSeq = 2;
    DOCTEST_CHECK(applyListPayload(s, 2, rowsPayload(11, 10, 20, false, 0, 2).asObject(), true));
    s.scrollOffset = 180.0f;
    const long long oldSeq = s.requestSeq;
    keywordChanged(s, "abc");
    DOCTEST_CHECK_EQ(s.page, 1);
    DOCTEST_CHECK_EQ(s.scrollOffset, 0.0f);
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(20));
    DOCTEST_CHECK_FALSE(rowsClickable(s));
    DOCTEST_CHECK(s.searchPending);
    DOCTEST_CHECK(s.searchStatus == SearchStatus::Inputing);
    // 旧响应丢弃
    DOCTEST_CHECK_FALSE(applyListPayload(s, oldSeq, rowsPayload(100, 5, 5, false, 0, 1).asObject(), false));
    // 新结果整体替换
    s.requestSeq = oldSeq + 1;
    DOCTEST_CHECK(applyListPayload(s, s.requestSeq, rowsPayload(200, 3, 3, false, 0, 1).asObject(), false));
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(3));
    DOCTEST_CHECK_EQ(s.rows[0].id, 200);
    DOCTEST_CHECK(rowsClickable(s));
    DOCTEST_CHECK(s.searchStatus == SearchStatus::Result);
    return true;
})

REGISTER_TEST(ut_page_10, "UT-PAGE-10 读工具分页 warning 不保存", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    auto payload = rowsPayload(1, 2, 2, false, 0, 1).asObject();
    payload.set("warning", makeString("分页提示不应展示"));
    DOCTEST_CHECK(applyListPayload(s, 1, payload, false));
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(allLoadedText(s), std::string("已全部加载（共 2 条）"));
    return true;
})

REGISTER_TEST(ut_page_11, "UT-PAGE-11 计数口径与 total=0 空态", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    DOCTEST_CHECK(applyListPayload(s, 1, rowsPayload(1, 10, 35, true, 2, 1).asObject(), false));
    s.requestSeq = 2;
    DOCTEST_CHECK(applyListPayload(s, 2, rowsPayload(11, 10, 35, true, 3, 2).asObject(), true));
    DOCTEST_CHECK_EQ(loadedCountText(s), std::string("已加载 20 / 共 35 条"));
    ViewListState empty = defaultEntries();
    empty.requestSeq = 1;
    DOCTEST_CHECK(applyListPayload(empty, 1, rowsPayload(1, 0, 0, false, 0, 1).asObject(), false));
    DOCTEST_CHECK(loadedCountText(empty).empty());
    DOCTEST_CHECK(allLoadedText(empty).empty());
    DOCTEST_CHECK_EQ(listEmptyTitle(empty), std::string("这个项目还没有条目"));
    return true;
})

REGISTER_TEST(ut_page_12, "UT-PAGE-12 文档/线索视图无分页态，三视图各自保留", {
    ViewListState docs;
    docs.kind = PoolViewKind::Docs;
    docs.rows.push_back(ListRowModel{});
    docs.rows[0].id = 1;
    docs.rows[0].title = "文档";
    docs.total = 1;
    DOCTEST_CHECK_EQ(loadedCountText(docs), std::string("共 1 篇"));
    DOCTEST_CHECK_EQ(listSortLabel(docs), std::string("排序：最近更新"));
    docs.keyword = "kw";
    DOCTEST_CHECK_EQ(listSortLabel(docs), std::string("排序：文档编号"));
    DOCTEST_CHECK(allLoadedText(docs).empty());
    ViewListState clues;
    clues.kind = PoolViewKind::Clues;
    clues.hasMore = true;
    DOCTEST_CHECK_EQ(nextRequestPage(clues), 0);
    clues.rows.push_back(ListRowModel{});
    clues.rows[0].id = 2;
    DOCTEST_CHECK_EQ(loadedCountText(clues), std::string("共 1 条"));
    DOCTEST_CHECK_EQ(listSortLabel(clues), std::string("排序：最新创建"));
    clues.keyword = "kw";
    DOCTEST_CHECK_EQ(listSortLabel(clues), std::string("排序：工具返回序"));
    // 三视图各自保留：独立对象互不影响
    ViewListState entries = defaultEntries();
    entries.scrollOffset = 50.0f;
    docs.scrollOffset = 10.0f;
    DOCTEST_CHECK_EQ(entries.scrollOffset, 50.0f);
    DOCTEST_CHECK_EQ(docs.scrollOffset, 10.0f);
    return true;
})

REGISTER_TEST(ut_page_13, "UT-PAGE-13 线索行解析 need_id/created 与状态三值", {
    ViewListState s;
    s.kind = PoolViewKind::Clues;
    s.requestSeq = 1;
    JsonValue arr = makeArray();
    {
        JsonObject r;
        r.set("id", makeInt(501));
        r.set("domain", makeString("auth"));
        r.set("fact", makeString("线索事实"));
        r.set("subject", makeString("auth:x"));
        r.set("is_current", makeInt(1));
        r.set("superseded_by", JsonValue());
        r.set("need_id", makeInt(14));
        r.set("created", makeString("2026-12-24 10:00:00"));
        arr.append(JsonValue(r));
    }
    {
        JsonObject r;
        r.set("id", makeInt(502));
        r.set("domain", makeString("auth"));
        r.set("fact", makeString("被取代线索"));
        r.set("subject", makeString("auth:y"));
        r.set("is_current", makeInt(0));
        r.set("superseded_by", makeInt(99));
        arr.append(JsonValue(r));
    }
    JsonObject obj;
    obj.set("ok", makeBool(true));
    obj.set("rows", arr);
    obj.set("page", makeInt(1));
    DOCTEST_CHECK(applyListPayload(s, 1, obj, false));
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(s.rows[0].needId, static_cast<int64_t>(14));
    DOCTEST_CHECK_EQ(s.rows[0].updated, std::string("2026-12-24 10:00:00"));
    DOCTEST_CHECK_EQ(s.rows[0].domain, std::string("auth"));
    DOCTEST_CHECK_EQ(s.rows[1].supersededBy, static_cast<int64_t>(99));
    DOCTEST_CHECK_EQ(s.rows[1].needId, static_cast<int64_t>(0));
    return true;
})

REGISTER_TEST(ut_page_14, "UT-PAGE-14 页签拉取区分在途与待重取两态", {
    // 未加载过且无在途 → 取
    DOCTEST_CHECK(viewTabNeedsFetch(false, false, false, false));
    // 已加载且无关键词且空闲 → 不取
    DOCTEST_CHECK_FALSE(viewTabNeedsFetch(true, false, false, false));
    // 已加载但被清待重取（负责人防抖清空条目视图）→ 取
    DOCTEST_CHECK(viewTabNeedsFetch(true, false, false, true));
    // 请求在途（loading 且非待重取）→ 不取，切回不重复派发丢在途回包
    DOCTEST_CHECK_FALSE(viewTabNeedsFetch(true, false, true, false));
    DOCTEST_CHECK_FALSE(viewTabNeedsFetch(false, false, true, false));
    // 已加载带关键词 → 取
    DOCTEST_CHECK(viewTabNeedsFetch(true, true, false, false));
    return true;
})

REGISTER_TEST(ut_page_15, "UT-PAGE-15 错误空态拆分：前缀短句标题 + 原因副行", {
    const auto a = splitListErrorParts("读取失败：条目 #42 不存在或已删除", "");
    DOCTEST_CHECK_EQ(a.title, std::string("读取失败"));
    DOCTEST_CHECK_EQ(a.reason, std::string("条目 #42 不存在或已删除"));
    // 显式原因优先于标题残留（原始错误语料）
    const auto b =
        splitListErrorParts("读取失败：截断前缀", "很长的原始错误原因" + std::string(200, 'x'));
    DOCTEST_CHECK_EQ(b.title, std::string("读取失败"));
    DOCTEST_CHECK(b.reason.find("很长的原始错误原因") == 0);
    // 无冒号短句原样作标题、无副行
    const auto c = splitListErrorParts("读取超时，请重试", "");
    DOCTEST_CHECK_EQ(c.title, std::string("读取超时，请重试"));
    DOCTEST_CHECK(c.reason.empty());
    // 过长前缀不拆，避免标题成半句
    const std::string longPrimary = std::string(60, 'y') + "：tail";
    const auto d = splitListErrorParts(longPrimary, "");
    DOCTEST_CHECK_EQ(d.title, longPrimary);
    DOCTEST_CHECK(d.reason.empty());
    return true;
})

REGISTER_TEST(ut_page_16, "UT-PAGE-16 列表失败落 errorReason；分页失败走 loadMoreError 不污染", {
    ViewListState s = defaultEntries();
    s.requestSeq = 1;
    DOCTEST_CHECK(applyListFailure(s, 1, "读取失败：E", false, "E-raw"));
    DOCTEST_CHECK_EQ(s.errorText, std::string("读取失败：E"));
    DOCTEST_CHECK_EQ(s.errorReason, std::string("E-raw"));
    s.requestSeq = 2;
    appendPageRequested(s);
    DOCTEST_CHECK(applyListFailure(s, 2, "读取失败：F", true, "F-raw"));
    DOCTEST_CHECK_EQ(s.loadMoreError, std::string("读取失败：F"));
    DOCTEST_CHECK_EQ(s.errorReason, std::string("E-raw"));  // 追加页失败不清空态原因
    return true;
})