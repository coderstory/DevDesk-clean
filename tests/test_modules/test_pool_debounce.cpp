// 组 7 防抖与旧响应丢弃 UT-DEB-01..04,06,07,09,10（B3，纯逻辑 + 状态机）。
#include "doctest.h"

#include "module_pool/pool_view_state.h"

#include <string>
#include <vector>

using namespace module::pool;

REGISTER_TEST(ut_deb_01, "UT-DEB-01 300ms 窗口多次输入只发一次（末词）", {
    DebounceState d;
    const int64_t times[] = {0, 100, 200};
    const char* words[] = {"a", "ab", "abc"};
    int fired = 0;
    std::string lastWord;
    for (int i = 0; i < 3; ++i) {
        debounceInput(d, times[i]);
        if (debounceDue(d, times[i])) {
            ++fired;
            lastWord = words[i];
            debounceCancel(d);
        }
    }
    // 推进时钟到 500：窗口内未发出，500 到点发出一次
    if (debounceDue(d, 500)) {
        ++fired;
        lastWord = "abc";
        debounceCancel(d);
    }
    DOCTEST_CHECK_EQ(fired, 1);
    DOCTEST_CHECK_EQ(lastWord, std::string("abc"));
    return true;
})

REGISTER_TEST(ut_deb_02, "UT-DEB-02 Enter 立即发起并摘除原定截止", {
    DebounceState d;
    debounceInput(d, 200);  // 截止 500
    DOCTEST_CHECK(debouncePending(d));
    debounceCancel(d);      // t=250 回车立即
    DOCTEST_CHECK_FALSE(debouncePending(d));
    DOCTEST_CHECK_FALSE(debounceDue(d, 500));
    return true;
})

REGISTER_TEST(ut_deb_03, "UT-DEB-03 清空输入立即回默认列表", {
    ViewListState s;
    s.kind = PoolViewKind::Entries;
    s.rows = {ListRowModel{1, "旧条目"}};
    keywordChanged(s, "abc");
    DOCTEST_CHECK_EQ(s.searchStatus, SearchStatus::Inputing);
    keywordChanged(s, "");
    DOCTEST_CHECK_FALSE(s.searchPending);
    DOCTEST_CHECK_EQ(s.searchStatus, SearchStatus::Default);
    DOCTEST_CHECK_FALSE(hasActiveListQuery(s));
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Entries, s.entryFilters, s.docFilters,
                                  s.clueFilters, ""),
                     std::string("pool_search"));
    return true;
})

REGISTER_TEST(ut_deb_04, "UT-DEB-04 三视图旧响应丢弃只写新词", {
    for (PoolViewKind kind : {PoolViewKind::Entries, PoolViewKind::Docs, PoolViewKind::Clues}) {
        ViewListState s;
        s.kind = kind;
        keywordChanged(s, "x");
        const long long seq1 = ++s.requestSeq;
        keywordChanged(s, "y");
        const long long seq2 = ++s.requestSeq;
        platform::json::JsonObject oldObj;
        oldObj.set("rows", platform::json::makeArray());
        DOCTEST_CHECK_FALSE(applyListPayload(s, seq1, oldObj, false));
        DOCTEST_CHECK(applyListPayload(s, seq2, oldObj, false));
        DOCTEST_CHECK_EQ(s.keyword, std::string("y"));
    }
    return true;
})

REGISTER_TEST(ut_deb_06, "UT-DEB-06 防抖固定 300ms 边界（299 不发 / 300 发）", {
    DebounceState d;
    debounceInput(d, 0);
    DOCTEST_CHECK_FALSE(debounceDue(d, 299));
    DOCTEST_CHECK(debounceDue(d, 300));
    return true;
})

REGISTER_TEST(ut_deb_07, "UT-DEB-07 取消后到点不发", {
    DebounceState d;
    debounceInput(d, 0);
    debounceCancel(d);
    DOCTEST_CHECK_FALSE(debounceDue(d, 300));
    DOCTEST_CHECK_FALSE(debounceDue(d, 1000));
    return true;
})

REGISTER_TEST(ut_deb_09, "UT-DEB-09 输入不阻塞：旧列表保留可读不可点", {
    ViewListState s;
    s.kind = PoolViewKind::Entries;
    s.rows = {ListRowModel{1, "旧一"}, ListRowModel{2, "旧二"}};
    s.total = 2;
    s.searchStatus = SearchStatus::Result;
    keywordChanged(s, "新词");
    DOCTEST_CHECK_EQ(s.rows.size(), static_cast<size_t>(2));  // 不闪空
    DOCTEST_CHECK(s.searchPending);
    DOCTEST_CHECK_FALSE(rowsClickable(s));
    DOCTEST_CHECK_EQ(s.searchStatus, SearchStatus::Inputing);
    return true;
})

REGISTER_TEST(ut_deb_10, "UT-DEB-10 空词不调全文（三视图默认工具）", {
    EntryFilters ef;
    DocFilters df;
    ClueFilters cf;
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Entries, ef, df, cf, ""),
                     std::string("pool_search"));
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Docs, ef, df, cf, ""),
                     std::string("doc_list"));
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Clues, ef, df, cf, ""),
                     std::string("clue_fetch"));
    DOCTEST_CHECK_EQ(listToolName(PoolViewKind::Clues, ef, df, cf, "词"),
                     std::string("pool_search"));
    return true;
})