// 通知收件箱聚合（need382 B 档）测试：聚合去重+容量淘汰+已读 / 多源汇入（含预置已读）。
#include "doctest.h"
#include "test_support.h"
#include "core/database.h"
#include "module_schedule/notice_inbox.h"
#include "module_schedule/schedule_store.h"
#include "module_todo/todo_service.h"
#include <cstdlib>
#include <filesystem>

namespace {
using namespace module::schedule;
NoticeItem mk(const std::string& k, const std::string& src, int64_t at) {
    NoticeItem it;
    it.sourceKey = src;
    it.title = "t" + k;
    it.body = "b" + k;
    it.dueAt = at;
    it.dedupeKey = k;
    return it;
}
constexpr int kCap = static_cast<int>(NoticeInbox::kMaxItems);
}  // namespace

// 聚合去重（同 dedupeKey 不重复推）+ 容量淘汰（超容量先丢最旧已读项）+ 已读状态
REGISTER_TEST(notice_inbox_dedupe_cap_read,
              "通知收件箱: 同 dedupeKey 不重复推 / 超容量丢最旧已读 / 已读状态递减", {
    NoticeInbox box;
    DOCTEST_CHECK(box.push(mk("k1", "todo", 1000)));
    DOCTEST_CHECK_FALSE(box.push(mk("k1", "todo", 1000)));
    for (std::size_t i = 0; i < NoticeInbox::kMaxItems; ++i)
        box.push(mk("f" + std::to_string(i), "todo", static_cast<int64_t>(i + 1)));
    DOCTEST_CHECK_EQ(box.items().size(), NoticeInbox::kMaxItems);
    DOCTEST_CHECK_EQ(box.unreadCount(), kCap);
    DOCTEST_CHECK(box.markRead("k1"));  // dueAt 最小 = 最旧
    DOCTEST_CHECK_FALSE(box.markRead("zzz"));
    DOCTEST_CHECK_EQ(box.unreadCount(), kCap - 1);
    box.push(mk("newest", "schedule", 9999));
    bool hasOld = false, hasNew = false;
    for (const auto& n : box.items()) {
        hasOld |= n.dedupeKey == "k1";
        hasNew |= n.dedupeKey == "newest";
    }
    DOCTEST_CHECK_EQ(box.items().size(), NoticeInbox::kMaxItems);
    DOCTEST_CHECK_FALSE(hasOld);  // 已读最旧被淘汰
    DOCTEST_CHECK(hasNew);
    DOCTEST_CHECK_EQ(box.markAllRead(), kCap);
    DOCTEST_CHECK_EQ(box.unreadCount(), 0);
    return true;
})

// 多源：扫描器把到期待办 + 定时提醒运行汇入同一列表并倒序；成功提醒预置已读、
// 失败/待办未读；跨轮不重复汇入。
REGISTER_TEST(notice_inbox_multi_source_and_read,
              "通知收件箱: 扫描器双源汇入, 成功提醒预置已读, 倒序不重复", {
    auto path = test_support::tempDbPath("devdesk_test_noticeinbox_", "scan");
    std::error_code ec;
    std::filesystem::remove(path, ec);
    auto opened = core::Database::open(path);
    DOCTEST_REQUIRE(opened.isOk());
    DOCTEST_REQUIRE(opened.value().migrate().isOk());
    auto& db = opened.value().db();
    module::todo::TodoService todo(db);
    module::schedule::ScheduleStore store(db);
    NoticeInbox box;
    NoticeInboxWatcher watcher(db, box);

    auto col = todo.listColumns();
    DOCTEST_REQUIRE(col.isOk());
    module::todo::NewTaskAttributes attrs;
    attrs.dueAt = 1000;
    DOCTEST_REQUIRE(todo.createTask(col.value()[0].id, "写周报", attrs).isOk());
    auto addRun = [&](int64_t at, const char* st) {
        module::schedule::RuleRecord rule;
        rule.name = "r";
        rule.kind = "once";
        rule.actionKind = "remind";
        auto row = store.createRule(rule);
        DOCTEST_REQUIRE(row.isOk());
        module::schedule::RunRecord run;
        run.origin = "user";
        run.originKey = "rule:" + std::to_string(row.value().id);
        run.ruleId = row.value().id;
        run.plannedAt = at;
        run.status = st;
        DOCTEST_REQUIRE(store.insertRun(run).isOk());
        return true;
    };
    addRun(1300, "success");
    addRun(1200, "failed");

    watcher.tick(1400);
    DOCTEST_REQUIRE_EQ(box.items().size(), static_cast<size_t>(3));
    DOCTEST_CHECK_EQ(box.items()[0].dueAt, static_cast<int64_t>(1300));  // 倒序首 = 最新
    DOCTEST_CHECK(box.items()[0].read);        // 成功 = 已送达
    DOCTEST_CHECK_FALSE(box.items()[1].read);  // 失败要用户看
    DOCTEST_CHECK_FALSE(box.items()[2].read);  // 待办到期
    DOCTEST_CHECK_EQ(box.unreadCount(), 2);
    watcher.tick(1461);  // 跨一扫描周期
    DOCTEST_CHECK_EQ(box.items().size(), static_cast<size_t>(3));
    return true;
})

// 清空（need#553）：clearAll 后列表空、未读归零；被清掉的 dedupeKey 进屏蔽集，
// 待办到期源下一轮全量重扫不得把条目原样推回（不记屏蔽 = 清掉 60s 内复活）。
REGISTER_TEST(notice_inbox_clear_all_blocks_rescan,
              "通知收件箱: clearAll 清空列表 + 未读归零 + 屏蔽集挡住下轮重扫回流", {
    auto path = test_support::tempDbPath("devdesk_test_noticeinbox_", "clear");
    std::error_code ec;
    std::filesystem::remove(path, ec);
    auto opened = core::Database::open(path);
    DOCTEST_REQUIRE(opened.isOk());
    DOCTEST_REQUIRE(opened.value().migrate().isOk());
    auto& db = opened.value().db();
    module::todo::TodoService todo(db);
    NoticeInbox box;
    NoticeInboxWatcher watcher(db, box);

    auto col = todo.listColumns();
    DOCTEST_REQUIRE(col.isOk());
    module::todo::NewTaskAttributes attrs;
    attrs.dueAt = 1000;
    DOCTEST_REQUIRE(todo.createTask(col.value()[0].id, "到期任务", attrs).isOk());

    watcher.tick(1400);
    DOCTEST_REQUIRE_EQ(box.items().size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(box.unreadCount(), 1);

    // 清空：返回清掉条数，列表空、未读归零
    DOCTEST_CHECK_EQ(box.clearAll(), 1);
    DOCTEST_CHECK(box.items().empty());
    DOCTEST_CHECK_EQ(box.unreadCount(), 0);

    // 跨一轮扫描（已过 60s 节流）：同一条待办到期待办不回流（屏蔽集命中）
    watcher.tick(2061);
    DOCTEST_CHECK(box.items().empty());
    DOCTEST_CHECK_EQ(box.unreadCount(), 0);

    // 屏蔽集只挡被清掉的 key，不挡新条目：另一条新到期任务照常汇入
    module::todo::NewTaskAttributes attrs2;
    attrs2.dueAt = 3000;
    DOCTEST_REQUIRE(todo.createTask(col.value()[0].id, "新到期", attrs2).isOk());
    watcher.tick(3100);
    DOCTEST_REQUIRE_EQ(box.items().size(), static_cast<size_t>(1));
    DOCTEST_CHECK(box.items()[0].body.find("新到期") != std::string::npos);
    return true;
})
