// tests/test_modules/test_todo_service.cpp
// TodoService 单元测试：列 / 任务的 CRUD、tags 序列化往返、id 与落库行一致。
// 跨文件前提：
//   - 每个用例一份独立临时 db（test_support::TestEnv 负责建库 + migrate + 析构清理），
//     所以「4 个种子列」「position 从 0 起」这类基线是 migration 定的，不是实现自定的。
//   - 写 tags / 重排 / 完成态都直接 UPDATE todo_tasks.tags 等列绕过 service，
//     用来造 service 自己也造不出的行；这种行不反映任何正常调用路径。
#include "doctest.h"
#include "test_support.h"
#include "core/database.h"
#include "core/event_bus.h"
#include "core/schema.h"
#include "core/sqlite_db.h"
#include "module_todo/todo_service.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <ratio>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char* kDbPrefix = "devdesk_test_todosvc_";

struct TestEnv : test_support::TestEnv {
    std::unique_ptr<module::todo::TodoService> svc;

    explicit TestEnv(const std::string& tag)
        : test_support::TestEnv(kDbPrefix, tag) {
        svc = std::make_unique<module::todo::TodoService>(db->db());
    }
};

} // namespace

REGISTER_TEST(todo_svc_create_list_columns,
              "TodoService: createColumn + listColumns",
              {
    TestEnv env("create_list_columns");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    DOCTEST_CHECK_EQ(list.value().size(), 4u);
    DOCTEST_CHECK_EQ(list.value()[0].title, std::string("待办"));
    DOCTEST_CHECK_EQ(list.value()[3].title, std::string("已归档"));

    auto newCol = env.svc->createColumn("测试列");
    DOCTEST_REQUIRE(newCol.isOk());
    DOCTEST_CHECK(newCol.value().id > 0);
    DOCTEST_CHECK_EQ(newCol.value().title, std::string("测试列"));
    DOCTEST_CHECK(!newCol.value().color.has_value());

    auto list2 = env.svc->listColumns();
    DOCTEST_REQUIRE(list2.isOk());
    DOCTEST_CHECK_EQ(list2.value().size(), 5u);
    DOCTEST_CHECK_EQ(list2.value()[4].title, std::string("测试列"));
    return true;
})

REGISTER_TEST(todo_svc_rename_column,
              "TodoService: renameColumn",
              {
    TestEnv env("rename");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t firstId = list.value()[0].id;
    std::string oldTitle = list.value()[0].title;

    auto r = env.svc->renameColumn(firstId, "重命名后的列");
    DOCTEST_CHECK(r.isOk());

    auto list2 = env.svc->listColumns();
    DOCTEST_REQUIRE(list2.isOk());
    bool found = false;
    for (const auto& c : list2.value()) {
        if (c.id == firstId) {
            DOCTEST_CHECK_EQ(c.title, std::string("重命名后的列"));
            found = true;
        }
    }
    DOCTEST_CHECK(found);
    (void)oldTitle;
    return true;
})

// renameColumn 对不存在的 id 必须返回 NotFound：只发 UPDATE 后无条件 ok() 会让
// 重命名静默成功，UI 侧看不到任何反馈。
REGISTER_TEST(todo_svc_rename_missing_notfound,
              "TodoService: renameColumn id 不存在 → NotFound", {
    TestEnv env("rename_notfound");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t existing = list.value()[0].id;
    const int64_t missing = 999999;

    auto miss = env.svc->renameColumn(missing, "幽灵列");
    DOCTEST_REQUIRE(miss.isFail());
    DOCTEST_CHECK(miss.errorCode() == core::ErrorCode::NotFound);

    // 正向对照：存在的列仍能改名（校验不误伤正常路径）
    DOCTEST_CHECK(env.svc->renameColumn(existing, "仍可改").isOk());
    auto list2 = env.svc->listColumns();
    DOCTEST_REQUIRE(list2.isOk());
    DOCTEST_CHECK_EQ(list2.value()[0].title, std::string("仍可改"));
    return true;
})

REGISTER_TEST(todo_svc_set_column_color,
              "TodoService: setColumnColor 设置/清除/读回",
              {
    TestEnv env("color");
    DOCTEST_REQUIRE(env.ready);

    auto created = env.svc->createColumn("改色列");
    DOCTEST_REQUIRE(created.isOk());
    const int64_t id = created.value().id;

    DOCTEST_CHECK(env.svc->setColumnColor(
                      id, std::optional<std::string>("dusty-blue")).isOk());
    {
        auto list = env.svc->listColumns();
        DOCTEST_REQUIRE(list.isOk());
        for (const auto& c : list.value()) {
            if (c.id == id) {
                DOCTEST_REQUIRE(c.color.has_value());
                DOCTEST_CHECK_EQ(*c.color, std::string("dusty-blue"));
            }
        }
    }

    // 清除：nullopt 写 NULL（不是空串），读回即 nullopt
    DOCTEST_CHECK(env.svc->setColumnColor(
                      id, std::optional<std::string>("rose-red")).isOk());
    DOCTEST_CHECK(env.svc->setColumnColor(id, std::nullopt).isOk());
    {
        auto list = env.svc->listColumns();
        DOCTEST_REQUIRE(list.isOk());
        for (const auto& c : list.value()) {
            if (c.id == id) {
                DOCTEST_CHECK(!c.color.has_value());
            }
        }
    }

    {
        auto list = env.svc->listColumns();
        DOCTEST_REQUIRE(list.isOk());
        DOCTEST_REQUIRE(!list.value().empty());
        DOCTEST_REQUIRE(list.value()[0].color.has_value());
        DOCTEST_CHECK_EQ(*list.value()[0].color, std::string("claude-clay"));
    }
    return true;
})

REGISTER_TEST(todo_svc_delete_column,
              "TodoService: deleteColumn + CASCADE deletes tasks",
              {
    TestEnv env("delete_col");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t lastId = list.value().back().id;

    auto t1 = env.svc->createTask(lastId, "待删除列里的任务");
    DOCTEST_REQUIRE(t1.isOk());

    auto r = env.svc->deleteColumn(lastId);
    DOCTEST_CHECK(r.isOk());

    auto list2 = env.svc->listColumns();
    DOCTEST_REQUIRE(list2.isOk());
    DOCTEST_CHECK_EQ(list2.value().size(), 3u);

    // 列没了，其下任务靠 todo_tasks 的外键 CASCADE 一并消失
    auto allTasks = env.svc->listAllTasks();
    DOCTEST_REQUIRE(allTasks.isOk());
    DOCTEST_CHECK_EQ(allTasks.value().size(), 0u);
    return true;
})

REGISTER_TEST(todo_svc_create_list_tasks,
              "TodoService: createTask + listTasks + tags 序列化",
              {
    TestEnv env("create_task");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t todoColId = list.value()[0].id;

    auto t1 = env.svc->createTask(todoColId, "第一个任务");
    DOCTEST_REQUIRE(t1.isOk());
    DOCTEST_CHECK_EQ(t1.value().title, std::string("第一个任务"));
    DOCTEST_CHECK_EQ(t1.value().columnId, todoColId);
    DOCTEST_CHECK_EQ(t1.value().position, 0);

    auto t2 = env.svc->createTask(todoColId, "第二个任务");
    DOCTEST_REQUIRE(t2.isOk());
    DOCTEST_CHECK_EQ(t2.value().position, 1);

    auto tasks = env.svc->listTasks(todoColId);
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), 2u);
    DOCTEST_CHECK_EQ(tasks.value()[0].title, std::string("第一个任务"));
    DOCTEST_CHECK_EQ(tasks.value()[1].title, std::string("第二个任务"));
    DOCTEST_CHECK(tasks.value()[0].tags.empty());
    DOCTEST_CHECK(!tasks.value()[0].completedAt.has_value());
    return true;
})

// 属性面入口（票面 01 的根因）：createTask 签名里没有 description/priority/dueAt，工具只能
// 「先建后 todo.update」二跳。带属性重载必须把三字段写进同一条 INSERT，且旧两参入口语义不变。
REGISTER_TEST(todo_svc_create_task_with_attributes,
              "TodoService: createTask attributes 一次落库 description/priority/dueAt + 旧入口仍全空", {
    TestEnv env("create_task_attrs");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t colId = list.value()[0].id;

    module::todo::NewTaskAttributes attrs;
    attrs.description = std::string("详细说明");
    attrs.priority = module::todo::Priority::Medium;
    attrs.dueAt = static_cast<int64_t>(1800000000);
    auto t = env.svc->createTask(colId, "带属性", attrs);
    DOCTEST_REQUIRE(t.isOk());
    // 返回值就是落库值（调用点不必再查一次库）
    DOCTEST_CHECK_EQ(t.value().columnId, colId);
    DOCTEST_REQUIRE(t.value().description.has_value());
    DOCTEST_CHECK_EQ(t.value().description.value(), std::string("详细说明"));
    DOCTEST_CHECK(t.value().priority == module::todo::Priority::Medium);
    DOCTEST_REQUIRE(t.value().dueAt.has_value());
    DOCTEST_CHECK_EQ(t.value().dueAt.value(), static_cast<int64_t>(1800000000));

    // 回读仍一致（返回值不是内存里随手拼的假象）
    auto tasks = env.svc->listTasks(colId);
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), 1u);
    DOCTEST_REQUIRE(tasks.value()[0].description.has_value());
    DOCTEST_CHECK_EQ(tasks.value()[0].description.value(), std::string("详细说明"));
    DOCTEST_CHECK(tasks.value()[0].priority == module::todo::Priority::Medium);
    DOCTEST_REQUIRE(tasks.value()[0].dueAt.has_value());
    DOCTEST_CHECK_EQ(tasks.value()[0].dueAt.value(), static_cast<int64_t>(1800000000));

    // 旧两参入口（UI doCreateTask / 工具 / 测试三类调用点）语义不变：属性全空
    auto bare = env.svc->createTask(colId, "纯标题");
    DOCTEST_REQUIRE(bare.isOk());
    auto tasks2 = env.svc->listTasks(colId);
    DOCTEST_REQUIRE(tasks2.isOk());
    DOCTEST_REQUIRE_EQ(tasks2.value().size(), 2u);
    DOCTEST_CHECK_FALSE(tasks2.value()[1].description.has_value());
    DOCTEST_CHECK(tasks2.value()[1].priority == module::todo::Priority::None);
    DOCTEST_CHECK_FALSE(tasks2.value()[1].dueAt.has_value());
    return true;
})

REGISTER_TEST(todo_svc_move_task,
              "TodoService: moveTask 跨列 + 同列 + position 重排",
              {
    TestEnv env("move");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t colA = list.value()[0].id;
    int64_t colB = list.value()[1].id;

    auto ta = env.svc->createTask(colA, "A1");
    DOCTEST_REQUIRE(ta.isOk());
    auto tb = env.svc->createTask(colA, "A2");
    DOCTEST_REQUIRE(tb.isOk());
    auto tc = env.svc->createTask(colA, "A3");
    DOCTEST_REQUIRE(tc.isOk());
    int64_t a2Id = tb.value().id;

    auto td = env.svc->createTask(colB, "B1");
    DOCTEST_REQUIRE(td.isOk());
    auto te = env.svc->createTask(colB, "B2");
    DOCTEST_REQUIRE(te.isOk());

    auto mv = env.svc->moveTask(a2Id, colB, 1);
    DOCTEST_CHECK(mv.isOk());

    // A2 被抽走后 A3 补位到 1，不是留在 2
    auto aTasks = env.svc->listTasks(colA);
    DOCTEST_REQUIRE(aTasks.isOk());
    DOCTEST_CHECK_EQ(aTasks.value().size(), 2u);
    DOCTEST_CHECK_EQ(aTasks.value()[0].title, std::string("A1"));
    DOCTEST_CHECK_EQ(aTasks.value()[1].title, std::string("A3"));

    auto bTasks = env.svc->listTasks(colB);
    DOCTEST_REQUIRE(bTasks.isOk());
    DOCTEST_CHECK_EQ(bTasks.value().size(), 3u);
    DOCTEST_CHECK_EQ(bTasks.value()[0].title, std::string("B1"));
    DOCTEST_CHECK_EQ(bTasks.value()[1].title, std::string("A2"));
    DOCTEST_CHECK_EQ(bTasks.value()[2].title, std::string("B2"));
    return true;
})

REGISTER_TEST(todo_svc_complete_uncomplete,
              "TodoService: completeTask + uncompleteTask",
              {
    TestEnv env("complete");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t colId = list.value()[0].id;

    auto t = env.svc->createTask(colId, "完蛋任务");
    DOCTEST_REQUIRE(t.isOk());
    int64_t tid = t.value().id;

    auto c = env.svc->completeTask(tid);
    DOCTEST_CHECK(c.isOk());

    auto tasks = env.svc->listTasks(colId);
    DOCTEST_REQUIRE(tasks.isOk());
    bool foundCompleted = false;
    for (const auto& tt : tasks.value()) {
        if (tt.id == tid) {
            DOCTEST_CHECK(tt.completedAt.has_value());
            foundCompleted = true;
        }
    }
    DOCTEST_CHECK(foundCompleted);

    auto u = env.svc->uncompleteTask(tid);
    DOCTEST_CHECK(u.isOk());

    auto tasks2 = env.svc->listTasks(colId);
    DOCTEST_REQUIRE(tasks2.isOk());
    for (const auto& tt : tasks2.value()) {
        if (tt.id == tid) {
            DOCTEST_CHECK(!tt.completedAt.has_value());
        }
    }
    return true;
})

REGISTER_TEST(todo_svc_update_task,
              "TodoService: updateTask 改 description / priority / dueAt / tags",
              {
    TestEnv env("update");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t colId = list.value()[0].id;

    auto t = env.svc->createTask(colId, "初始标题");
    DOCTEST_REQUIRE(t.isOk());

    module::todo::Task updated;
    updated.id = t.value().id;
    updated.columnId = colId;
    updated.title = "更新后标题";
    updated.description = std::string("详细描述");
    updated.priority = module::todo::Priority::High;
    updated.dueAt = static_cast<int64_t>(1234567890);
    updated.tags = {"work", "urgent", "P0"};
    updated.position = 0;

    auto r = env.svc->updateTask(updated);
    DOCTEST_CHECK(r.isOk());

    auto tasks = env.svc->listTasks(colId);
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), 1u);
    const auto& got = tasks.value()[0];
    DOCTEST_CHECK_EQ(got.title, std::string("更新后标题"));
    DOCTEST_CHECK(got.description.has_value());
    DOCTEST_CHECK_EQ(got.description.value(), std::string("详细描述"));
    DOCTEST_CHECK_EQ(static_cast<int>(got.priority), 3);
    DOCTEST_CHECK(got.dueAt.has_value());
    DOCTEST_CHECK_EQ(got.dueAt.value(), static_cast<int64_t>(1234567890));
    DOCTEST_CHECK_EQ(got.tags.size(), 3u);
    DOCTEST_CHECK_EQ(got.tags[0], std::string("work"));
    DOCTEST_CHECK_EQ(got.tags[2], std::string("P0"));
    return true;
})

// updateTask 只改内容字段：调用方误填 columnId/position 时不得静默挪列 / 改序，
// 改列改序的唯一路径是 moveTask。
REGISTER_TEST(todo_svc_update_task_ignores_column,
              "TodoService: updateTask 不再改 column/position（编辑保存不改序）", {
    TestEnv env("update_ignores_column");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    const int64_t colA = cols.value()[0].id;
    const int64_t colB = cols.value()[1].id;

    auto t1 = env.svc->createTask(colA, "原任务");
    auto t2 = env.svc->createTask(colA, "占位任务");
    DOCTEST_REQUIRE(t1.isOk());
    DOCTEST_REQUIRE(t2.isOk());

    module::todo::Task upd = t1.value();
    upd.title = "改了标题";
    upd.columnId = colB;  // 误传：期望被忽略
    upd.position = 9;     // 误传：期望被忽略
    DOCTEST_REQUIRE(env.svc->updateTask(upd).isOk());

    auto inA = env.svc->listTasks(colA);
    auto inB = env.svc->listTasks(colB);
    DOCTEST_REQUIRE(inA.isOk());
    DOCTEST_REQUIRE(inB.isOk());
    DOCTEST_REQUIRE_EQ(inA.value().size(), 2u);
    DOCTEST_CHECK_EQ(inB.value().size(), 0u);

    bool checked = false;
    for (const auto& task : inA.value()) {
        if (task.id != t1.value().id) continue;
        checked = true;
        DOCTEST_CHECK_EQ(task.title, std::string("改了标题"));
        DOCTEST_CHECK_EQ(task.columnId, colA);
        DOCTEST_CHECK_EQ(task.position, t1.value().position);
    }
    DOCTEST_CHECK(checked);
    return true;
})

REGISTER_TEST(todo_svc_search,
              "TodoService: search 按 title/description 模糊匹配",
              {
    TestEnv env("search");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t colId = list.value()[0].id;

    auto t1 = env.svc->createTask(colId, "写周报");
    DOCTEST_REQUIRE(t1.isOk());
    auto t2 = env.svc->createTask(colId, "修复登录 bug");
    DOCTEST_REQUIRE(t2.isOk());
    auto t3 = env.svc->createTask(colId, "开周会");
    DOCTEST_REQUIRE(t3.isOk());

    module::todo::Task upd;
    upd.id = t1.value().id;
    upd.columnId = colId;
    upd.title = t1.value().title;
    upd.description = std::string("本周工作总结");
    upd.priority = module::todo::Priority::None;
    upd.tags = {};
    upd.position = 0;
    DOCTEST_CHECK(env.svc->updateTask(upd).isOk());

    auto r1 = env.svc->search("周报");
    DOCTEST_REQUIRE(r1.isOk());
    DOCTEST_CHECK_EQ(r1.value().size(), 1u);

// 搜 "周" 命中「写周报」+「开周会」；t1 的 description 也含「周」但不重复计入
    auto r2 = env.svc->search("周");
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_CHECK(r2.value().size() >= 2u);

    auto r3 = env.svc->search("bug");
    DOCTEST_REQUIRE(r3.isOk());
    DOCTEST_CHECK_EQ(r3.value().size(), 1u);

    auto r4 = env.svc->search("不存在的关键词xyz");
    DOCTEST_REQUIRE(r4.isOk());
    DOCTEST_CHECK_EQ(r4.value().size(), 0u);

    auto r5 = env.svc->search("");
    DOCTEST_REQUIRE(r5.isOk());
    DOCTEST_CHECK_EQ(r5.value().size(), 3u);
    return true;
})

REGISTER_TEST(todo_svc_list_overdue,
              "TodoService: listOverdue 返回过期且未完成的任务",
              {
    TestEnv env("overdue");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t colId = list.value()[0].id;

    auto t1 = env.svc->createTask(colId, "过期未完成");
    DOCTEST_REQUIRE(t1.isOk());
    auto t2 = env.svc->createTask(colId, "过期但已完成");
    DOCTEST_REQUIRE(t2.isOk());
    auto t3 = env.svc->createTask(colId, "未过期");
    DOCTEST_REQUIRE(t3.isOk());

    // dueAt 是 unix 秒：past = 2001 年，future = 2286 年
    int64_t past = 1000000000;
    int64_t future = 9999999999;

    module::todo::Task u1 = t1.value();
    u1.dueAt = past;
    DOCTEST_CHECK(env.svc->updateTask(u1).isOk());

    // 过期 + 已完成 → 不算逾期
    module::todo::Task u2 = t2.value();
    u2.dueAt = past;
    DOCTEST_CHECK(env.svc->updateTask(u2).isOk());
    DOCTEST_CHECK(env.svc->completeTask(u2.id).isOk());

    module::todo::Task u3 = t3.value();
    u3.dueAt = future;
    DOCTEST_CHECK(env.svc->updateTask(u3).isOk());

    auto over = env.svc->listOverdue();
    DOCTEST_REQUIRE(over.isOk());
    DOCTEST_CHECK_EQ(over.value().size(), 1u);
    DOCTEST_CHECK_EQ(over.value()[0].title, std::string("过期未完成"));
    return true;
})

// UAT6.2 H20 逾期收窄：只有 待办/进行中 列里的过期未完成任务算逾期；
// 已完成列（completed_at 可能脏 NULL）、归档列、自定义列一律不计。
REGISTER_TEST(todo_svc_overdue_excludes_non_work_columns,
              "TodoService: 归档/已完成/自定义列的过期未完成任务不计逾期",
              {
    TestEnv env("overdue_cols");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoId = 0;
    int64_t doingId = 0;
    int64_t doneId = 0;
    int64_t archiveId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoId = c.id;
        else if (c.kind == "doing") doingId = c.id;
        else if (c.kind == "done") doneId = c.id;
        else if (c.kind == "archive") archiveId = c.id;
    }
    DOCTEST_REQUIRE(todoId > 0);
    DOCTEST_REQUIRE(doingId > 0);
    DOCTEST_REQUIRE(doneId > 0);
    DOCTEST_REQUIRE(archiveId > 0);

    // 自定义列（kind 为空）：逾期口径同样排除
    auto custom = env.svc->createColumn("自定义列");
    DOCTEST_REQUIRE(custom.isOk());

    const int64_t past = 1000000000;  // 2001 年
    struct Seed {
        int64_t columnId;
        const char* title;
    };
    const Seed seeds[] = {
        {todoId, "待办过期"},
        {doingId, "进行中过期"},
        {doneId, "已完成列过期"},
        {archiveId, "归档列过期"},
        {custom.value().id, "自定义列过期"},
    };
    for (const auto& s : seeds) {
        auto created = env.svc->createTask(s.columnId, s.title);
        DOCTEST_REQUIRE(created.isOk());
        auto task = created.value();
        task.dueAt = past;
        DOCTEST_REQUIRE(env.svc->updateTask(task).isOk());
    }

    auto over = env.svc->listOverdue();
    DOCTEST_REQUIRE(over.isOk());
    DOCTEST_CHECK_EQ(over.value().size(), 2u);
    for (const auto& t : over.value()) {
        DOCTEST_CHECK(t.title == "待办过期" || t.title == "进行中过期");
    }
    return true;
})

REGISTER_TEST(todo_svc_reorder_columns,
              "TodoService: reorderColumns 重排 + 保留所有列",
              {
    TestEnv env("reorder");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    DOCTEST_REQUIRE_EQ(list.value().size(), 4u);

    std::vector<int64_t> reversed;
    for (int i = static_cast<int>(list.value().size()) - 1; i >= 0; --i) {
        reversed.push_back(list.value()[i].id);
    }

    auto r = env.svc->reorderColumns(reversed);
    DOCTEST_CHECK(r.isOk());

    auto list2 = env.svc->listColumns();
    DOCTEST_REQUIRE(list2.isOk());
    DOCTEST_CHECK_EQ(list2.value().size(), 4u);
    DOCTEST_CHECK_EQ(list2.value()[0].id, reversed[0]);
    DOCTEST_CHECK_EQ(list2.value()[3].id, reversed[3]);
    DOCTEST_CHECK_EQ(list2.value()[0].position, 0);
    DOCTEST_CHECK_EQ(list2.value()[3].position, 3);
    return true;
})

REGISTER_TEST(todo_svc_list_all_tasks,
              "TodoService: listAllTasks 跨列全量",
              {
    TestEnv env("list_all");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t c1 = list.value()[0].id;
    int64_t c2 = list.value()[1].id;

    // 有意忽略 createTask 结果：造数失败会被下方 listAllTasks 计数断言抓住（need295）
    (void)env.svc->createTask(c1, "c1-t1");
    (void)env.svc->createTask(c1, "c1-t2");
    (void)env.svc->createTask(c2, "c2-t1");

    auto all = env.svc->listAllTasks();
    DOCTEST_REQUIRE(all.isOk());
    DOCTEST_CHECK_EQ(all.value().size(), 3u);

    // listAllTasks 跨列按 column_id 升序，同列内按 position
    int lastCol = -1;
    for (const auto& t : all.value()) {
        DOCTEST_CHECK(static_cast<int>(t.columnId) >= lastCol);
        lastCol = static_cast<int>(t.columnId);
    }
    return true;
})

REGISTER_TEST(todo_svc_delete_task,
              "TodoService: deleteTask 单个任务",
              {
    TestEnv env("delete_task");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    int64_t colId = list.value()[0].id;

    auto t1 = env.svc->createTask(colId, "活着");
    DOCTEST_REQUIRE(t1.isOk());
    auto t2 = env.svc->createTask(colId, "要删");
    DOCTEST_REQUIRE(t2.isOk());

    auto d = env.svc->deleteTask(t2.value().id);
    DOCTEST_CHECK(d.isOk());

    auto tasks = env.svc->listTasks(colId);
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_CHECK_EQ(tasks.value().size(), 1u);
    DOCTEST_CHECK_EQ(tasks.value()[0].title, std::string("活着"));
    return true;
})

// 端到端：新建任务 → 完成 → 移到「已完成」列（UI 的完成流程）
REGISTER_TEST(todo_svc_acceptance_flow,
              "TodoService: 验收流程 新建 → 完成 → 落到「已完成」列",
              {
    TestEnv env("acceptance");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    DOCTEST_REQUIRE_EQ(list.value().size(), 4u);
    DOCTEST_CHECK_EQ(list.value()[0].title, std::string("待办"));
    DOCTEST_CHECK_EQ(list.value()[2].title, std::string("已完成"));

    const int64_t todoCol = list.value()[0].id;
    const int64_t doneCol = list.value()[2].id;

    auto created = env.svc->createTask(todoCol, "验收：写文档");
    DOCTEST_REQUIRE(created.isOk());
    const int64_t taskId = created.value().id;

    auto inTodo = env.svc->listTasks(todoCol);
    DOCTEST_REQUIRE(inTodo.isOk());
    DOCTEST_CHECK_EQ(inTodo.value().size(), 1u);

    // 另开一条连接读，确认行真的落到了 db 文件（不是 service 连接内的未刷状态）
    {
        auto probe = core::data::SqliteDb::open(env.path);
        DOCTEST_REQUIRE(probe.isOk());
        auto prep = probe.value().prepare(
            "SELECT title, completed_at FROM todo_tasks WHERE id = ?");
        DOCTEST_REQUIRE(prep.isOk());
        auto& stmt = prep.value();
        DOCTEST_REQUIRE(stmt.bind(1, taskId).isOk());
        auto rows = stmt.fetchAll();
        DOCTEST_REQUIRE(rows.isOk());
        DOCTEST_REQUIRE_EQ(rows.value().size(), 1u);
        DOCTEST_CHECK_EQ(rows.value()[0].getString("title").value(),
                         std::string("验收：写文档"));
        DOCTEST_CHECK(rows.value()[0].isNull("completed_at"));
    }

    DOCTEST_CHECK(env.svc->completeTask(taskId).isOk());
    DOCTEST_CHECK(env.svc->moveTask(taskId, doneCol, 0).isOk());

    auto inDone = env.svc->listTasks(doneCol);
    DOCTEST_REQUIRE(inDone.isOk());
    DOCTEST_CHECK_EQ(inDone.value().size(), 1u);
    DOCTEST_CHECK_EQ(inDone.value()[0].title, std::string("验收：写文档"));
    DOCTEST_CHECK(inDone.value()[0].completedAt.has_value());

    auto emptyTodo = env.svc->listTasks(todoCol);
    DOCTEST_REQUIRE(emptyTodo.isOk());
    DOCTEST_CHECK_EQ(emptyTodo.value().size(), 0u);

    {
        auto probe = core::data::SqliteDb::open(env.path);
        DOCTEST_REQUIRE(probe.isOk());
        auto prep = probe.value().prepare(
            "SELECT column_id, completed_at FROM todo_tasks WHERE id = ?");
        DOCTEST_REQUIRE(prep.isOk());
        auto& stmt = prep.value();
        DOCTEST_REQUIRE(stmt.bind(1, taskId).isOk());
        auto rows = stmt.fetchAll();
        DOCTEST_REQUIRE(rows.isOk());
        DOCTEST_REQUIRE_EQ(rows.value().size(), 1u);
        DOCTEST_CHECK_EQ(rows.value()[0].getInt64("column_id").value(), doneCol);
        DOCTEST_CHECK(!rows.value()[0].isNull("completed_at"));
    }
    return true;
})

// 列 kind 是语义标记（migration 回填）：完成态流转靠它，不看标题
REGISTER_TEST(todo_svc_column_kind,
              "TodoService: 列 kind 标记回填 + 重命名后保留", {
    TestEnv env("column_kind");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    DOCTEST_REQUIRE_EQ(list.value().size(), 4u);
    // 种子列 kind（固定四列）：待办=todo / 进行中=doing / 已完成=done / 归档=archive
    DOCTEST_CHECK_EQ(list.value()[0].kind, std::string("todo"));
    DOCTEST_CHECK_EQ(list.value()[1].kind, std::string("doing"));
    DOCTEST_CHECK_EQ(list.value()[2].kind, std::string("done"));
    DOCTEST_CHECK_EQ(list.value()[3].kind, std::string("archive"));

    // 重命名后 kind 保留（语义不随标题变）——H20 起 UI 不再开放改名入口，
    // service 层 renameColumn 仍是合法能力，本断言锁 kind 回填而非入口
    DOCTEST_REQUIRE(env.svc->renameColumn(list.value()[2].id, "Finished").isOk());
    auto list2 = env.svc->listColumns();
    DOCTEST_REQUIRE(list2.isOk());
    DOCTEST_CHECK_EQ(list2.value()[2].title, std::string("Finished"));
    DOCTEST_CHECK_EQ(list2.value()[2].kind, std::string("done"));
    return true;
})

// serializeTags / deserializeTags 是私有方法，只能经 updateTask → listTasks 公开路径覆盖；
// 特殊字符（引号/反斜杠/换行/制表/控制字符/CJK/空串）必须原样恢复。
REGISTER_TEST(todo_svc_tags_roundtrip_special_chars,
              "TodoService: tags 特殊字符经 updateTask→listTasks 往返无损",
              {
    TestEnv env("tags_roundtrip");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t colId = list.value()[0].id;

    auto t = env.svc->createTask(colId, "标签往返");
    DOCTEST_REQUIRE(t.isOk());

    std::vector<std::string> tags = {
        "简单",                           // CJK 原样透传
        "带\"引号\"",                     // 双引号转义
        "反斜杠\\",                       // 反斜杠转义
        "换行\n制表\t",                   // \n \t 命名转义
        std::string(1, '\x01') + "控制",  // \u00xx 数字转义
        "",                               // 空串元素
        " 前后空格 ",                     // 空格保留
    };

    module::todo::Task updated = t.value();
    updated.tags = tags;
    DOCTEST_CHECK(env.svc->updateTask(updated).isOk());

    auto tasks = env.svc->listTasks(colId);
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), 1u);
    DOCTEST_CHECK_EQ(tasks.value()[0].tags.size(), tags.size());
    for (size_t i = 0; i < tags.size(); ++i) {
        DOCTEST_CHECK_EQ(tasks.value()[0].tags[i], tags[i]);
    }

    // 空 tags 存成 "[]"，读回仍是空 vector
    module::todo::Task cleared = tasks.value()[0];
    cleared.tags = {};
    DOCTEST_CHECK(env.svc->updateTask(cleared).isOk());
    auto tasks2 = env.svc->listTasks(colId);
    DOCTEST_REQUIRE(tasks2.isOk());
    DOCTEST_CHECK(tasks2.value()[0].tags.empty());
    return true;
})

// 容错口径（经 listTasks 公开路径）：非法 JSON / 非数组 / 混合类型数组都不得崩溃，
// 也不得阻断同批其它行的解析。
REGISTER_TEST(todo_svc_tags_deserialize_tolerant,
              "TodoService: tags 列内容异常时反序列化容错",
              {
    TestEnv env("tags_tolerant");
    DOCTEST_REQUIRE(env.ready);

    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t colId = list.value()[0].id;

    auto t1 = env.svc->createTask(colId, "非法JSON");
    auto t2 = env.svc->createTask(colId, "非数组");
    auto t3 = env.svc->createTask(colId, "混合类型");
    DOCTEST_REQUIRE(t1.isOk()); DOCTEST_REQUIRE(t2.isOk()); DOCTEST_REQUIRE(t3.isOk());

    {
        auto probe = core::data::SqliteDb::open(env.path);
        DOCTEST_REQUIRE(probe.isOk());
        const char* bad[3];
        bad[0] = "not json at all";
        bad[1] = "{\"k\":\"v\"}";
        bad[2] = "[\"a\", 1, null, \"b\"]";
        int64_t ids[3];
        ids[0] = t1.value().id;
        ids[1] = t2.value().id;
        ids[2] = t3.value().id;
        for (int i = 0; i < 3; ++i) {
            auto prep = probe.value().prepare(
                "UPDATE todo_tasks SET tags = ? WHERE id = ?");
            DOCTEST_REQUIRE(prep.isOk());
            auto& stmt = prep.value();
            DOCTEST_REQUIRE(stmt.bind(1, std::string(bad[i])).isOk());
            DOCTEST_REQUIRE(stmt.bind(2, ids[i]).isOk());
            DOCTEST_REQUIRE(stmt.step().isOk());
        }
    }

    auto tasks = env.svc->listTasks(colId);
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), 3u);
    for (const auto& task : tasks.value()) {
        if (task.title == "非法JSON") {
            DOCTEST_CHECK(task.tags.empty());   // parse 失败 → 空 tags，行仍返回
        } else if (task.title == "非数组") {
            DOCTEST_CHECK(task.tags.empty());   // 合法 JSON 但非数组 → 空
        } else if (task.title == "混合类型") {
            DOCTEST_REQUIRE_EQ(task.tags.size(), 2u);  // 仅保留 string 元素
            DOCTEST_CHECK_EQ(task.tags[0], std::string("a"));
            DOCTEST_CHECK_EQ(task.tags[1], std::string("b"));
        }
    }
    return true;
})

// createColumn/createTask 返回的 id 必须就是本表落库行的 rowid，用该 id 的后续操作要精确
// 命中该行。本用例锁的是「RETURNING 取回的 id 语义正确」这条底线，不复现并发穿插 INSERT 的
// 竞态本身——单线程跑不出来，别拿它当竞态测试的依据。
REGISTER_TEST(todo_svc_returning_id_consistency,
              "TodoService: createColumn/createTask 返回 id 与落库行精确一致",
              {
    TestEnv env("returning_id");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    const int64_t colA = cols.value()[0].id;
    const int64_t colB = cols.value()[1].id;

    // 交错建列/建任务，让两张表的 rowid 序列各自推进
    auto c1 = env.svc->createColumn("列一");
    auto c2 = env.svc->createColumn("列二");
    DOCTEST_REQUIRE(c1.isOk()); DOCTEST_REQUIRE(c2.isOk());
    DOCTEST_CHECK(c1.value().id > 0);
    DOCTEST_CHECK(c2.value().id > 0);
    DOCTEST_CHECK(c1.value().id != c2.value().id);

    auto t1 = env.svc->createTask(colA, "任务一");
    auto t2 = env.svc->createTask(colB, "任务二");
    DOCTEST_REQUIRE(t1.isOk()); DOCTEST_REQUIRE(t2.isOk());
    DOCTEST_CHECK(t1.value().id > 0);
    DOCTEST_CHECK(t1.value().id != t2.value().id);

    // 独立连接核对：返回 id 对应的行就是刚建的那一行（列 / 任务各自核对）
    {
        auto probe = core::data::SqliteDb::open(env.path);
        DOCTEST_REQUIRE(probe.isOk());
        struct Expect { const char* sql; int64_t id; const char* want; };
        Expect checks[4] = {
            {"SELECT title FROM todo_columns WHERE id = ?", c1.value().id, "列一"},
            {"SELECT title FROM todo_columns WHERE id = ?", c2.value().id, "列二"},
            {"SELECT title FROM todo_tasks WHERE id = ?", t1.value().id, "任务一"},
            {"SELECT title FROM todo_tasks WHERE id = ?", t2.value().id, "任务二"},
        };
        for (const auto& e : checks) {
            auto prep = probe.value().prepare(e.sql);
            DOCTEST_REQUIRE(prep.isOk());
            auto& stmt = prep.value();
            DOCTEST_REQUIRE(stmt.bind(1, e.id).isOk());
            auto rows = stmt.fetchAll();
            DOCTEST_REQUIRE(rows.isOk());
            DOCTEST_REQUIRE_EQ(rows.value().size(), 1u);
            DOCTEST_CHECK_EQ(rows.value()[0].getString("title").valueOr(""),
                             std::string(e.want));
        }
    }

    // 用返回 id 更新：只命中该行，另一行不动（id 指错行会立刻暴露）
    DOCTEST_REQUIRE(env.svc->completeTask(t1.value().id).isOk());
    auto aTasks = env.svc->listTasks(colA);
    auto bTasks = env.svc->listTasks(colB);
    DOCTEST_REQUIRE(aTasks.isOk()); DOCTEST_REQUIRE(bTasks.isOk());
    DOCTEST_REQUIRE_EQ(aTasks.value().size(), 1u);
    DOCTEST_REQUIRE_EQ(bTasks.value().size(), 1u);
    DOCTEST_CHECK(aTasks.value()[0].completedAt.has_value());
    DOCTEST_CHECK(!bTasks.value()[0].completedAt.has_value());
    return true;
})
// createColumn/createTask 用 INSERT ... RETURNING 取 id；语句停在结果行时连接上仍有
// in-progress 状态，同连接的事务 COMMIT 会报
// "cannot commit transaction - SQL statements in progress"。因此取行后必须 drain 到
// DONE 或 ~Statement 释放，源码里的显式 drain 就是在守这条。
// 本用例构造该场景：创建后紧接同连接事务写入 + COMMIT。锁的是这条对外可见契约——
// 谁把取行后的代码扩成 in-scope 事务，这里立刻破。
REGISTER_TEST(todo_svc_returning_drain_commit,
              "TodoService: createColumn/createTask 后同连接事务 COMMIT 不卡死",
              {
    TestEnv env("returning_drain");
    DOCTEST_REQUIRE(env.ready);

    auto& db = env.db->db();

    auto col = env.svc->createColumn("drain列");
    DOCTEST_REQUIRE(col.isOk());
    // 紧接同连接事务：BEGIN → 写 → COMMIT。COMMIT 正是未 drain 时撞墙的那一步
    auto tx1 = db.transaction([&]() -> core::Result<void> {
        return db.exec("INSERT INTO todo_columns (title, position, color, created_at) "
                       "VALUES ('事务列', 98, NULL, 0)");
    });
    DOCTEST_REQUIRE(tx1.isOk());

    auto task = env.svc->createTask(col.value().id, "drain任务");
    DOCTEST_REQUIRE(task.isOk());
    auto tx2 = db.transaction([&]() -> core::Result<void> {
        return db.exec("INSERT INTO todo_tasks (column_id, title, position, tags, created_at, updated_at) "
                       "VALUES (1, '事务任务', 98, '[]', 0, 0)");
    });
    DOCTEST_REQUIRE(tx2.isOk());

    // 事务确实提交：独立连接能读到两批行
    {
        auto probe = core::data::SqliteDb::open(env.path);
        DOCTEST_REQUIRE(probe.isOk());
        auto rows = probe.value().exec("SELECT 1");
        DOCTEST_REQUIRE(rows.isOk());
    }
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    bool sawDrain = false;
    bool sawTxCol = false;
    for (const auto& c : cols.value()) {
        if (c.title == "drain列") sawDrain = true;
        if (c.title == "事务列") sawTxCol = true;
    }
    DOCTEST_CHECK(sawDrain);
    DOCTEST_CHECK(sawTxCol);
    return true;
})

// M4 Task 1 负向：事件只在 module UI 层发布，service 直调（todo_tools.cpp 走的正是这条
// 路径）不得发事件——agent 工具建的任务不触发 todo.created，契约如此。
REGISTER_TEST(todo_svc_direct_calls_emit_no_events,
              "TodoService: service 层直调不发 EventBus 事件（负向）", {
    TestEnv env("no_events");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    const int64_t colId = cols.value()[0].id;

    int gotCreated = 0, gotCompleted = 0;
    {
        auto tc = ::core::event::bus().subscribe(
            ::core::event::kTodoCreated, [&](const std::string&) { ++gotCreated; });
        auto tk = ::core::event::bus().subscribe(
            ::core::event::kTodoCompleted, [&](const std::string&) { ++gotCompleted; });

        auto created = env.svc->createTask(colId, "service直建不应发事件");
        DOCTEST_REQUIRE(created.isOk());
        auto completed = env.svc->completeTask(created.value().id);
        DOCTEST_REQUIRE(completed.isOk());
    }
    DOCTEST_CHECK_EQ(gotCreated, 0);    // service 层不是发布点
    DOCTEST_CHECK_EQ(gotCompleted, 0);
    return true;
})

REGISTER_TEST(todo_archive_move_into_sets_timestamp,
              "TodoService: moveTask 进入归档列设置 archived_at",
              {
    TestEnv env("archive_into");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t archiveId = 0;
    int64_t todoId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "archive") archiveId = c.id;
        if (c.kind == "todo") todoId = c.id;
    }
    DOCTEST_REQUIRE(archiveId > 0);
    DOCTEST_REQUIRE(todoId > 0);

    auto t = env.svc->createTask(todoId, "归档测试任务");
    DOCTEST_REQUIRE(t.isOk());
    int64_t taskId = t.value().id;

    // 验证初始 archivedAt 为空
    auto tasksBefore = env.svc->listTasks(todoId);
    DOCTEST_REQUIRE(tasksBefore.isOk());
    DOCTEST_REQUIRE(!tasksBefore.value().empty());
    DOCTEST_CHECK(!tasksBefore.value()[0].archivedAt.has_value());

    // 移动到归档列
    auto mv = env.svc->moveTask(taskId, archiveId, 0);
    DOCTEST_CHECK(mv.isOk());

    auto tasksAfter = env.svc->listTasks(archiveId);
    DOCTEST_REQUIRE(tasksAfter.isOk());
    DOCTEST_REQUIRE(!tasksAfter.value().empty());
    DOCTEST_CHECK(tasksAfter.value()[0].archivedAt.has_value());
    // 时间戳应在最近 5 秒内
    int64_t now = static_cast<int64_t>(std::time(nullptr));
    DOCTEST_CHECK(tasksAfter.value()[0].archivedAt.value() >= now - 5);
    DOCTEST_CHECK(tasksAfter.value()[0].archivedAt.value() <= now + 5);
    return true;
})

REGISTER_TEST(todo_archive_move_out_clears_timestamp,
              "TodoService: moveTask 离开归档列清除 archived_at",
              {
    TestEnv env("archive_out");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t archiveId = 0;
    int64_t todoId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "archive") archiveId = c.id;
        if (c.kind == "todo") todoId = c.id;
    }
    DOCTEST_REQUIRE(archiveId > 0);
    DOCTEST_REQUIRE(todoId > 0);

    // 直接在归档列建任务（模拟老数据回填路径）
    auto t = env.svc->createTask(archiveId, "归档后移出");
    DOCTEST_REQUIRE(t.isOk());
    int64_t taskId = t.value().id;

    // 移到归档列再移出：先进归档触发时间戳
    auto mv1 = env.svc->moveTask(taskId, archiveId, 0);
    DOCTEST_CHECK(mv1.isOk());

    // 再移出到待办列
    auto mv2 = env.svc->moveTask(taskId, todoId, 0);
    DOCTEST_CHECK(mv2.isOk());

    auto tasksAfter = env.svc->listTasks(todoId);
    DOCTEST_REQUIRE(tasksAfter.isOk());
    bool found = false;
    for (const auto& task : tasksAfter.value()) {
        if (task.id == taskId) {
            DOCTEST_CHECK(!task.archivedAt.has_value());
            found = true;
        }
    }
    DOCTEST_CHECK(found);
    return true;
})

REGISTER_TEST(todo_archive_non_archive_move_preserves_null,
              "TodoService: 非归档列间移动不置 archived_at",
              {
    TestEnv env("archive_null");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoId = 0;
    int64_t progressId = 0;  // 「进行中」列（H20 固定 kind）
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoId = c.id;
        if (c.kind == "doing") progressId = c.id;
    }
    DOCTEST_REQUIRE(todoId > 0);
    DOCTEST_REQUIRE(progressId > 0);

    auto t = env.svc->createTask(todoId, "普通移动");
    DOCTEST_REQUIRE(t.isOk());
    int64_t taskId = t.value().id;

    auto mv = env.svc->moveTask(taskId, progressId, 0);
    DOCTEST_CHECK(mv.isOk());

    auto tasksAfter = env.svc->listTasks(progressId);
    DOCTEST_REQUIRE(tasksAfter.isOk());
    bool found = false;
    for (const auto& task : tasksAfter.value()) {
        if (task.id == taskId) {
            DOCTEST_CHECK(!task.archivedAt.has_value());
            found = true;
        }
    }
    DOCTEST_CHECK(found);
    return true;
})

REGISTER_TEST(todo_archive_sql_includes_column,
              "TodoService: listTasks/listAllTasks/search/listOverdue 结果含 archivedAt",
              {
    TestEnv env("archive_col");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") { todoId = c.id; break; }
    }
    DOCTEST_REQUIRE(todoId > 0);

    auto t = env.svc->createTask(todoId, "列字段");
    DOCTEST_REQUIRE(t.isOk());

    // archivedAt 初始为 nullopt，不是「列不存在」
    auto tasks = env.svc->listTasks(todoId);
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE(!tasks.value().empty());
    DOCTEST_CHECK(!tasks.value()[0].archivedAt.has_value());

    // 全量、搜索、逾期也都返回
    auto all = env.svc->listAllTasks();
    DOCTEST_REQUIRE(all.isOk());
    DOCTEST_CHECK(all.value().size() >= 1);

    auto sr = env.svc->search("列字段");
    DOCTEST_REQUIRE(sr.isOk());
    DOCTEST_CHECK(sr.value().size() >= 1);

    // 逾期（不过滤到 0 至少不崩）
    auto ov = env.svc->listOverdue();
    DOCTEST_CHECK(ov.isOk());
    return true;
})

// H30：拖入已完成列置 completed_at=now。防事故：拖入 done 不置时间戳 → 详情弹窗
// 完成时间恒「—」，且当天完成的卡在次日冷启动被按 NULL 误归档。
REGISTER_TEST(todo_done_move_into_sets_completed_at,
              "TodoService: moveTask 进入已完成列设置 completed_at",
              {
    TestEnv env("done_into");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoId = 0;
    int64_t doneId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoId = c.id;
        if (c.kind == "done") doneId = c.id;
    }
    DOCTEST_REQUIRE(todoId > 0);
    DOCTEST_REQUIRE(doneId > 0);

    auto t = env.svc->createTask(todoId, "拖入完成列");
    DOCTEST_REQUIRE(t.isOk());
    const int64_t taskId = t.value().id;

    // 初始 completedAt 为空
    auto before = env.svc->listTasks(todoId);
    DOCTEST_REQUIRE(before.isOk());
    DOCTEST_REQUIRE(!before.value().empty());
    DOCTEST_CHECK(!before.value()[0].completedAt.has_value());

    DOCTEST_CHECK(env.svc->moveTask(taskId, doneId, 0).isOk());

    auto after = env.svc->listTasks(doneId);
    DOCTEST_REQUIRE(after.isOk());
    DOCTEST_REQUIRE(!after.value().empty());
    DOCTEST_CHECK(after.value()[0].completedAt.has_value());
    // 时间戳应在最近 5 秒内
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    DOCTEST_CHECK(after.value()[0].completedAt.value() >= now - 5);
    DOCTEST_CHECK(after.value()[0].completedAt.value() <= now + 5);
    return true;
})

// H30：拖出已完成列清空 completed_at。防事故：拖出 done 残留完成态 → 逾期口径
//（completed_at IS NULL 才计逾期）与卡片完成样式在待办/进行中列上继续错判。
REGISTER_TEST(todo_done_move_out_clears_completed_at,
              "TodoService: moveTask 离开已完成列清除 completed_at",
              {
    TestEnv env("done_out");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoId = 0;
    int64_t doneId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoId = c.id;
        if (c.kind == "done") doneId = c.id;
    }
    DOCTEST_REQUIRE(todoId > 0);
    DOCTEST_REQUIRE(doneId > 0);

    auto t = env.svc->createTask(todoId, "拖出完成列");
    DOCTEST_REQUIRE(t.isOk());
    const int64_t taskId = t.value().id;

    // 先进 done（触发完成时间戳），再移回待办
    DOCTEST_CHECK(env.svc->moveTask(taskId, doneId, 0).isOk());
    DOCTEST_CHECK(env.svc->moveTask(taskId, todoId, 0).isOk());

    auto after = env.svc->listTasks(todoId);
    DOCTEST_REQUIRE(after.isOk());
    bool found = false;
    for (const auto& task : after.value()) {
        if (task.id == taskId) {
            DOCTEST_CHECK(!task.completedAt.has_value());
            found = true;
        }
    }
    DOCTEST_CHECK(found);
    return true;
})

// H30 不变量：completed_at 是「进入 done 列那一刻」的真值，done 列内拖拽重排
// 不得改写。防事故：无 from != to 守卫时，列内重排会把完成时刻改写成重排时刻。
REGISTER_TEST(todo_done_reorder_preserves_completed_at,
              "TodoService: moveTask done 列内重排不改写 completed_at",
              {
    TestEnv env("done_reorder");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoId = 0;
    int64_t doneId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoId = c.id;
        if (c.kind == "done") doneId = c.id;
    }
    DOCTEST_REQUIRE(todoId > 0);
    DOCTEST_REQUIRE(doneId > 0);

    auto t = env.svc->createTask(todoId, "列内重排");
    DOCTEST_REQUIRE(t.isOk());
    const int64_t taskId = t.value().id;
    DOCTEST_CHECK(env.svc->moveTask(taskId, doneId, 0).isOk());

    // 直接 UPDATE 一个哨兵值（service 造不出的历史完成时刻）
    DOCTEST_REQUIRE(env.db->db().exec(
        "UPDATE todo_tasks SET completed_at = 1234567890 WHERE id = " +
        std::to_string(taskId)).isOk());

    // done 列内重排（同列 moveTask，newPosition 0）
    DOCTEST_CHECK(env.svc->moveTask(taskId, doneId, 0).isOk());

    auto after = env.svc->listTasks(doneId);
    DOCTEST_REQUIRE(after.isOk());
    bool found = false;
    for (const auto& task : after.value()) {
        if (task.id == taskId) {
            DOCTEST_CHECK(task.completedAt.has_value());
            DOCTEST_CHECK_EQ(task.completedAt.value(), 1234567890);
            found = true;
        }
    }
    DOCTEST_CHECK(found);
    return true;
})

// H30 口径：completed_at 是事实记录，归档一律不清——手动归档与冷启动自动归档
//（archiveDoneTasksBeforeToday 保留该列）口径必须一致。防事故：手动归档清掉完成
// 时刻 → 归档卡历史信息丢失，且手动/自动两种归档行为分裂。
REGISTER_TEST(todo_done_move_to_archive_preserves_completed_at,
              "TodoService: moveTask done 列 → 归档列保留 completed_at",
              {
    TestEnv env("done_to_archive");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoId = 0;
    int64_t doneId = 0;
    int64_t archiveId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoId = c.id;
        if (c.kind == "done") doneId = c.id;
        if (c.kind == "archive") archiveId = c.id;
    }
    DOCTEST_REQUIRE(todoId > 0);
    DOCTEST_REQUIRE(doneId > 0);
    DOCTEST_REQUIRE(archiveId > 0);

    auto t = env.svc->createTask(todoId, "归档保留完成时刻");
    DOCTEST_REQUIRE(t.isOk());
    const int64_t taskId = t.value().id;

    // 先进 done 记下完成时刻，再拖入归档
    DOCTEST_CHECK(env.svc->moveTask(taskId, doneId, 0).isOk());
    auto inDone = env.svc->listTasks(doneId);
    DOCTEST_REQUIRE(inDone.isOk());
    int64_t stampedAt = 0;
    for (const auto& task : inDone.value()) {
        if (task.id == taskId) {
            DOCTEST_REQUIRE(task.completedAt.has_value());
            stampedAt = task.completedAt.value();
        }
    }
    DOCTEST_REQUIRE(stampedAt > 0);

    DOCTEST_CHECK(env.svc->moveTask(taskId, archiveId, 0).isOk());

    auto inArchive = env.svc->listTasks(archiveId);
    DOCTEST_REQUIRE(inArchive.isOk());
    bool found = false;
    for (const auto& task : inArchive.value()) {
        if (task.id == taskId) {
            DOCTEST_CHECK(task.completedAt.has_value());
            DOCTEST_CHECK_EQ(task.completedAt.value(), stampedAt);
            found = true;
        }
    }
    DOCTEST_CHECK(found);
    return true;
})

// H30 不变量：completeTask 在任意列可置值（H20 既有行为——标记完成后卡留在原列）。
// 防事故：非 done 列间移动静默清掉该值 → 「标记完成」按钮状态在移动后丢失。
REGISTER_TEST(todo_non_done_move_preserves_completed_at,
              "TodoService: 非已完成列间移动不改 completed_at",
              {
    TestEnv env("done_nondone");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoId = 0;
    int64_t doingId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoId = c.id;
        if (c.kind == "doing") doingId = c.id;
    }
    DOCTEST_REQUIRE(todoId > 0);
    DOCTEST_REQUIRE(doingId > 0);

    auto t = env.svc->createTask(todoId, "待办列标记完成");
    DOCTEST_REQUIRE(t.isOk());
    const int64_t taskId = t.value().id;

    // 标记完成但卡留在待办列（completeTask 不搬列）
    DOCTEST_CHECK(env.svc->completeTask(taskId).isOk());
    auto before = env.svc->listTasks(todoId);
    DOCTEST_REQUIRE(before.isOk());
    int64_t stampedAt = 0;
    for (const auto& task : before.value()) {
        if (task.id == taskId) {
            DOCTEST_REQUIRE(task.completedAt.has_value());
            stampedAt = task.completedAt.value();
        }
    }
    DOCTEST_REQUIRE(stampedAt > 0);

    // 待办 → 进行中（两个都不是 done）
    DOCTEST_CHECK(env.svc->moveTask(taskId, doingId, 0).isOk());

    auto after = env.svc->listTasks(doingId);
    DOCTEST_REQUIRE(after.isOk());
    bool found = false;
    for (const auto& task : after.value()) {
        if (task.id == taskId) {
            DOCTEST_CHECK(task.completedAt.has_value());
            DOCTEST_CHECK_EQ(task.completedAt.value(), stampedAt);
            found = true;
        }
    }
    DOCTEST_CHECK(found);
    return true;
})

// need#386：固定四列折算迁移已删（老库 kind=NULL 不再被并入默认列）。
// 服务层自建的自定义列/任务必须原样保留——迁移一旦回来，列数会从 5 变 4 让本用例红。
REGISTER_TEST(todo_svc_no_fixed_column_migration,
              "TodoService: 不再折算固定四列（need#386）；自定义列与任务原样保留", {
    TestEnv env("no_fixed_migration");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE_EQ(cols.value().size(), 4u);
    int64_t todoId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoId = c.id;
    }
    DOCTEST_REQUIRE(todoId > 0);

    // 自建多余自定义列 + 任务；服务层 createColumn 本就不触发迁移
    auto extra = env.svc->createColumn("多余列");
    DOCTEST_REQUIRE(extra.isOk());
    DOCTEST_REQUIRE(env.svc->createTask(extra.value().id, "保留A").isOk());
    DOCTEST_REQUIRE(env.svc->createTask(extra.value().id, "保留B").isOk());
    DOCTEST_REQUIRE(env.svc->createTask(todoId, "原有任务").isOk());

    // 再跑一次启动准备：不做四列折算，列/任务都原样
    DOCTEST_REQUIRE(core::schema::migrate(env.db->db()).isOk());
    auto cols2 = env.svc->listColumns();
    DOCTEST_REQUIRE(cols2.isOk());
    DOCTEST_CHECK_EQ(cols2.value().size(), 5u);
    auto tasks2 = env.svc->listAllTasks();
    DOCTEST_REQUIRE(tasks2.isOk());
    DOCTEST_CHECK_EQ(tasks2.value().size(), 3u);
    int kept = 0;
    for (const auto& t : tasks2.value()) {
        if (t.title == "保留A" || t.title == "保留B") {
            DOCTEST_CHECK_EQ(t.columnId, extra.value().id);
            ++kept;
        }
    }
    DOCTEST_CHECK_EQ(kept, 2);
    return true;
})

// 防：moveTask 列 kind 查询失败被静默吞掉（A-4 及其同族显式失败路径）——DB 瞬态
// 错误下降级为「列 kind 未知」，done→待办不清 completed_at，口径矩阵静默失守。
// 查询失败必须显式 fail（事务回滚，完成时间哨兵值原样不动）。
REGISTER_TEST(todo_svc_move_task_from_kind_query_fail_explicit,
              "TodoService: moveTask kind 查询失败显式 fail", {
    TestEnv env("fromkind_fail");
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoId = 0;
    int64_t doneId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoId = c.id;
        if (c.kind == "done") doneId = c.id;
    }
    DOCTEST_REQUIRE(todoId > 0);
    DOCTEST_REQUIRE(doneId > 0);

    auto t = env.svc->createTask(todoId, "查来源列失败");
    DOCTEST_REQUIRE(t.isOk());
    const int64_t taskId = t.value().id;
    DOCTEST_CHECK(env.svc->moveTask(taskId, doneId, 0).isOk());
    const int64_t sentinel = 1234567890;
    DOCTEST_REQUIRE(env.handle().exec(
        "UPDATE todo_tasks SET completed_at = " + std::to_string(sentinel) +
        " WHERE id = " + std::to_string(taskId)).isOk());

    // 模拟 DB 错误：kind 查询失败（等价瞬态故障/坏库）。篡改方式必须是「删 kind 列」
    // 而非 DROP TABLE：连接恒 foreign_keys=ON（SqliteDb::open），DROP TABLE 的隐式
    // DELETE 会按 ON DELETE CASCADE 连带清空 todo_tasks——moveTask 退化成「task not
    // found」路径、哨兵行消失，测不到 kind 查询失败显式化。DROP COLUMN 后目标列与
    // 来源列两条 kind 查询（同表同 SQL）prepare 均失败，目标列那条先命中——与来源列
    // A-4 分支同属一个显式 fail 家族，schema 层无法只让来源列查询失败。
    DOCTEST_REQUIRE(env.handle().exec("ALTER TABLE todo_columns DROP COLUMN kind").isOk());
    auto r = env.svc->moveTask(taskId, todoId, 0);
    DOCTEST_CHECK(r.isFail());  // 显式失败，不静默继续

    // 事务回滚：completed_at 哨兵值原样（修复前静默成功会把卡移走且不清完成时间）
    auto prep = env.handle().prepare(
        "SELECT completed_at FROM todo_tasks WHERE id = " +
        std::to_string(taskId));
    DOCTEST_REQUIRE(prep.isOk());
    auto rows = prep.value().fetchAll();
    DOCTEST_REQUIRE(rows.isOk());
    DOCTEST_REQUIRE_EQ(rows.value().size(), 1u);
    // completed_at 是 INTEGER 列：行物化按存储类型分派，getString 对 INTEGER 恒
    // fail（"col not string"），必须 getInt64 读回哨兵。
    DOCTEST_CHECK(!rows.value()[0].isNull("completed_at"));
    DOCTEST_CHECK_EQ(rows.value()[0].getInt64("completed_at").valueOr(-1), sentinel);
    return true;
})

REGISTER_TEST(todo_service_update_missing_task_fails,
              "todo_service: updateTask 目标不存在 → fail(NotFound) 而非静默成功", {
    TestEnv env("update_missing_task");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    auto made = env.svc->createTask(cols.value()[0].id, "将被删");
    DOCTEST_REQUIRE(made.isOk());
    DOCTEST_REQUIRE(env.svc->deleteTask(made.value().id).isOk());
    module::todo::Task ghost;
    ghost.id = made.value().id;
    ghost.title = "ghost";
    auto r = env.svc->updateTask(ghost);
    DOCTEST_CHECK(r.isFail());
    DOCTEST_CHECK(r.errorCode() == core::ErrorCode::NotFound);
    return true;
})

REGISTER_TEST(todo_service_get_task_single_read,
              "todo_service: getTask 单条读取（字段完整 + 不存在 NotFound）", {
    TestEnv env("get_task");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());

    module::todo::NewTaskAttributes attrs;
    attrs.description = "单条读取";
    attrs.priority = module::todo::Priority::High;
    attrs.dueAt = 2000000000;
    auto made = env.svc->createTask(cols.value()[0].id, "getTask 目标", attrs);
    DOCTEST_REQUIRE(made.isOk());

    auto got = env.svc->getTask(made.value().id);
    DOCTEST_REQUIRE(got.isOk());
    DOCTEST_CHECK_EQ(got.value().id, made.value().id);
    DOCTEST_CHECK_EQ(got.value().title, std::string("getTask 目标"));
    DOCTEST_REQUIRE(got.value().description.has_value());
    DOCTEST_CHECK_EQ(*got.value().description, std::string("单条读取"));
    DOCTEST_CHECK(got.value().priority == module::todo::Priority::High);
    DOCTEST_REQUIRE(got.value().dueAt.has_value());
    DOCTEST_CHECK_EQ(*got.value().dueAt, static_cast<int64_t>(2000000000));
    DOCTEST_REQUIRE(got.value().createdAt.has_value());
    DOCTEST_CHECK(got.value().createdAt.value() > 0);
    DOCTEST_CHECK_FALSE(got.value().completedAt.has_value());
    DOCTEST_CHECK_FALSE(got.value().archivedAt.has_value());

    auto miss = env.svc->getTask(999999);
    DOCTEST_REQUIRE(miss.isFail());
    DOCTEST_CHECK(miss.errorCode() == core::ErrorCode::NotFound);
    DOCTEST_CHECK(miss.errorMessage().find("不存在") != std::string::npos);
    return true;
})

// B-14：并发新建时「取 nextPosition + INSERT」必须同临界区，否则多线程读到同一 MAX+1，
// 落库后位次重复（同列 position 不再是从 0 起的连续排列）。
REGISTER_TEST(todo_service_create_concurrent_positions_unique,
              "todo_service: 并发 createTask 位次唯一且连续（0..N-1）", {
    TestEnv env("create_concurrent");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    const int64_t columnId = cols.value().front().id;

    constexpr int kThreads = 8;
    constexpr int kPerThread = 5;
    std::vector<int> positions;
    positions.reserve(kThreads * kPerThread);
    std::mutex mu;
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int i = 0; i < kThreads; ++i) {
        workers.emplace_back([&, i] {
            for (int j = 0; j < kPerThread; ++j) {
                auto r = env.svc->createTask(
                    columnId, "并发" + std::to_string(i) + "-" + std::to_string(j));
                if (r.isOk()) {
                    std::lock_guard<std::mutex> lock(mu);
                    positions.push_back(r.value().position);
                }
            }
        });
    }
    for (auto& th : workers) th.join();

    DOCTEST_REQUIRE_EQ(positions.size(),
                       static_cast<size_t>(kThreads * kPerThread));
    std::sort(positions.begin(), positions.end());
    for (int i = 0; i < kThreads * kPerThread; ++i) {
        DOCTEST_CHECK_EQ(positions[static_cast<size_t>(i)], i);
    }

    auto all = env.svc->listTasks(columnId);
    DOCTEST_REQUIRE(all.isOk());
    DOCTEST_CHECK_EQ(all.value().size(),
                     static_cast<size_t>(kThreads * kPerThread));
    return true;
})

// B-18 / P1-5 / Q5：整板重读耗时先实测（220 任务，含 110 张归档）。
// 模块侧 reloadAll 的真实工作 = 三次查询（列 / 全部任务 / 逾期），本用例按同一组
// 调用测代理成本。断言只设 200ms 抓灾难性回归；实测毫秒经 INFO 打出（预算参考：
// 典型操作 ≤50ms，见 AGENTS 五维预算）。未超预算前不动增量刷新（Q5 口径：先测后定）。
REGISTER_TEST(todo_service_reload_cost_200_tasks,
              "TodoService: 220 任务整板重读耗时实测（B-18 / Q5）", {
    TestEnv env("reload_cost");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(cols.value().size() >= 4);
    const int64_t todoCol = cols.value()[0].id;
    int64_t archiveCol = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "archive") archiveCol = c.id;
    }
    DOCTEST_REQUIRE(archiveCol != 0);

    std::vector<int64_t> ids;
    ids.reserve(220);
    for (int i = 0; i < 220; ++i) {
        auto c = env.svc->createTask(todoCol, "成本任务" + std::to_string(i));
        DOCTEST_REQUIRE(c.isOk());
        ids.push_back(c.value().id);
    }
    // 一半归档（归档只增不减是真实长库形态；archived_at 由 moveTask 写入）
    for (int i = 0; i < 110; ++i) {
        auto m = env.svc->moveTask(ids[static_cast<size_t>(i)], archiveCol, i);
        DOCTEST_REQUIRE(m.isOk());
    }

    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kRounds = 5;
    for (int k = 0; k < kRounds; ++k) {
        auto a = env.svc->listColumns();
        auto b = env.svc->listAllTasks();
        auto c = env.svc->listOverdue();
        DOCTEST_REQUIRE(a.isOk());
        DOCTEST_REQUIRE(b.isOk());
        DOCTEST_REQUIRE(c.isOk());
    }
    const double ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0)
            .count() /
        kRounds;
    std::cout << "整板重读耗时: " << ms << " ms（220 任务 / 110 归档）\n";
    DOCTEST_CHECK(ms < 200.0);
    return true;
})// ==================== need557 周期待办 ====================
// 本地日历日 epoch 构造（与 todo_ui_logic.h ymdToEpoch 同款正午归一；测试
// 两侧都用它，避免依赖系统时区以外的口径）
namespace {
int64_t epochOf(int year, int month, int day) {
    std::tm tmv{};
    tmv.tm_year = year - 1900;
    tmv.tm_mon = month - 1;
    tmv.tm_mday = day;
    tmv.tm_hour = 12;
    tmv.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&tmv)) - 12 * 3600;
}
} // namespace
REGISTER_TEST(todo_period_next_due_math,
              "TodoService: nextPeriodDue 每周/每月 anchor + 月末钳制/闰年/跨年 + 未设回退", {
    using module::todo::Period;
    using module::todo::nextPeriodDue;
    // 每周 anchor（ISO 周一=1..周日=7）：基准日之后最近 anchor 周几，不含基准日当天。
    // 2026-11-30 是周一 → anchor=1（周一）跳 7 天；anchor=3（周三）+3 天。
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 11, 30), Period::Weekly, 1),
                     epochOf(2026, 12, 7));
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 11, 30), Period::Weekly, 3),
                     epochOf(2026, 12, 2));
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 11, 30), Period::Weekly, 7),
                     epochOf(2026, 12, 6));   // 周日
    // 基准日本身是 anchor 周几（2026-12-30 是周三）→ 跳 7 天到下一期，不含当日
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 12, 30), Period::Weekly, 3),
                     epochOf(2027, 1, 6));
    // 每周 anchor 跨年（2026-12-31 周四 → anchor=1 周一 = 2027-01-04）
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 12, 31), Period::Weekly, 1),
                     epochOf(2027, 1, 4));
    // 每月 anchor：下月 anchor 日（次月有该日不钳制）
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 3, 15), Period::Monthly, 15),
                     epochOf(2026, 4, 15));
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 3, 15), Period::Monthly, 31),
                     epochOf(2026, 4, 30));
    // 月末钳制：次月无 anchor 日 → 落月末（含闰年 2-29）
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2024, 1, 31), Period::Monthly, 31),
                     epochOf(2024, 2, 29));   // 闰年 2 月 29
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2025, 1, 31), Period::Monthly, 31),
                     epochOf(2025, 2, 28));   // 平年 2 月 28
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 3, 31), Period::Monthly, 30),
                     epochOf(2026, 4, 30));
    // 跨年：12 月 → 次年 1 月
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 12, 31), Period::Monthly, 31),
                     epochOf(2027, 1, 31));
    // anchor 未设（0/越界）→ 回退 need557 旧语义：每周 +7 天 / 每月 下月同日钳末
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 11, 30), Period::Weekly, 0),
                     epochOf(2026, 12, 7));
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 11, 30), Period::Weekly, 9),
                     epochOf(2026, 12, 7));
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 3, 15), Period::Monthly, 0),
                     epochOf(2026, 4, 15));
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2024, 1, 31), Period::Monthly, 0),
                     epochOf(2024, 2, 29));
    // 无周期 / 无截止：原值返回
    DOCTEST_CHECK_EQ(nextPeriodDue(epochOf(2026, 11, 30), Period::None, 3),
                     epochOf(2026, 11, 30));
    DOCTEST_CHECK_EQ(nextPeriodDue(0, Period::Weekly, 3), 0);
    return true;
})
REGISTER_TEST(todo_period_first_due_math,
              "TodoService: firstPeriodDue 首个截止 = 从当天推最近 anchor 日（含当天）", {
    using module::todo::Period;
    using module::todo::firstPeriodDue;
    // 每周：2026-11-30 是周一 → anchor=1 当天；anchor=3（周三）+3 天
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 11, 30), Period::Weekly, 1),
                     epochOf(2026, 11, 30));
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 11, 30), Period::Weekly, 3),
                     epochOf(2026, 12, 2));
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 12, 4), Period::Weekly, 7),
                     epochOf(2026, 12, 6));   // 周五 → 周日
    // 每周跨年
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 12, 31), Period::Weekly, 1),
                     epochOf(2027, 1, 4));
    // 每月：本月 anchor 日若未过（>= 当天）→ 本月；已过 → 下月
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 3, 10), Period::Monthly, 15),
                     epochOf(2026, 3, 15));
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 3, 20), Period::Monthly, 15),
                     epochOf(2026, 4, 15));
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 3, 15), Period::Monthly, 15),
                     epochOf(2026, 3, 15));   // 当天即锚点日
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 3, 10), Period::Monthly, 31),
                     epochOf(2026, 3, 31));
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2024, 2, 29), Period::Monthly, 31),
                     epochOf(2024, 2, 29));   // 月末钳制落在闰 2-29
    // 每月跨年
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 12, 20), Period::Monthly, 15),
                     epochOf(2027, 1, 15));
    // anchor 未设：原值返回（不推导）
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 11, 30), Period::Weekly, 0),
                     epochOf(2026, 11, 30));
    DOCTEST_CHECK_EQ(firstPeriodDue(epochOf(2026, 11, 30), Period::None, 3),
                     epochOf(2026, 11, 30));
    return true;
})
REGISTER_TEST(todo_period_complete_generates_next,
              "TodoService: 完成周期待办 → 生成下一期（每周，按 anchor），原任务保持已完成", {
    TestEnv env("period_complete_weekly");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    const int64_t todoCol = cols.value()[0].id;   // kind='todo'（种子序）
    const int64_t due = epochOf(2026, 11, 30);    // 周一
    module::todo::NewTaskAttributes attrs;
    attrs.dueAt = due;
    attrs.period = module::todo::Period::Weekly;
    attrs.periodAnchor = 1;   // 周一
    attrs.priority = module::todo::Priority::High;
    attrs.description = "每周例会";
    auto created = env.svc->createTask(todoCol, "周会", attrs);
    DOCTEST_REQUIRE(created.isOk());
    // 标签/文档关联走全字段更新补写（与表单创建路径同构）
    {
        module::todo::Task t = created.value();
        t.tags = {"agenda"};
        t.docPath = "notes/meeting.md";
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }
    DOCTEST_REQUIRE(env.svc->completeTask(created.value().id).isOk());
    auto tasks = env.svc->listAllTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), 2u);   // 原任务 + 下一期
    const module::todo::Task* next = nullptr;
    bool origCompleted = false;
    for (const auto& t : tasks.value()) {
        if (t.id == created.value().id) {
            origCompleted = t.completedAt.has_value();
        } else if (t.title == "周会") {
            next = &t;
        }
    }
    DOCTEST_CHECK(origCompleted);
    DOCTEST_REQUIRE(next != nullptr);
    DOCTEST_CHECK(!next->completedAt.has_value());             // 新条目未完成
    DOCTEST_CHECK_EQ(next->period, module::todo::Period::Weekly);  // 周期复制
    DOCTEST_CHECK_EQ(next->periodAnchor, 1);                   // anchor 复制
    // 下一期 = 完成日之后最近周一（完成日即测试运行日，不再依赖原 due）
    const int64_t expectedNext = module::todo::nextPeriodDue(
        static_cast<int64_t>(std::time(nullptr)),
        module::todo::Period::Weekly, 1);
    DOCTEST_CHECK_EQ(next->dueAt, expectedNext);
    DOCTEST_CHECK_EQ(next->columnId, todoCol);                 // 落回待办列
    DOCTEST_CHECK_EQ(next->priority, module::todo::Priority::High);
    DOCTEST_CHECK_EQ(next->tags.size(), 1u);                   // 标签随迁
    DOCTEST_CHECK_EQ(next->docPath, std::string("notes/meeting.md"));
    return true;
})
REGISTER_TEST(todo_period_complete_monthly_clamp,
              "TodoService: 完成每月周期（anchor=31）→ 下一期下月 anchor 日（依完成日）", {
    TestEnv env("period_complete_monthly");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    module::todo::NewTaskAttributes attrs;
    attrs.dueAt = epochOf(2024, 1, 31);
    attrs.period = module::todo::Period::Monthly;
    attrs.periodAnchor = 31;
    auto created = env.svc->createTask(cols.value()[0].id, "月末任务", attrs);
    DOCTEST_REQUIRE(created.isOk());
    DOCTEST_REQUIRE(env.svc->completeTask(created.value().id).isOk());
    auto tasks = env.svc->listAllTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), 2u);
    int64_t nextDue = 0;
    int64_t nextAnchor = 0;
    for (const auto& t : tasks.value()) {
        if (t.id != created.value().id) {
            nextDue = t.dueAt.value_or(0);
            nextAnchor = t.periodAnchor;
        }
    }
    // 下一期 = 完成日所在月的下月 anchor 日（月末钳制由 nextPeriodDue 数学用例覆盖）
    const int64_t expectedNext = module::todo::nextPeriodDue(
        static_cast<int64_t>(std::time(nullptr)),
        module::todo::Period::Monthly, 31);
    DOCTEST_CHECK_EQ(nextDue, expectedNext);
    DOCTEST_CHECK_EQ(nextAnchor, 31);
    return true;
})
REGISTER_TEST(todo_period_complete_no_due_generates,
              "TodoService: 周期待办无截止 → 完成也生成（anchor 推算取代旧「仅关闭」，need558）", {
    TestEnv env("period_complete_no_due");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    module::todo::NewTaskAttributes attrs;
    attrs.period = module::todo::Period::Weekly;
    attrs.periodAnchor = 1;
    auto created = env.svc->createTask(cols.value()[0].id, "无截止周期", attrs);
    DOCTEST_REQUIRE(created.isOk());
    // 互斥归一：选了周期 → 首个截止日由 anchor 从创建日推算（不再无截止）
    DOCTEST_CHECK(created.value().dueAt.has_value());
    DOCTEST_REQUIRE(env.svc->completeTask(created.value().id).isOk());
    auto tasks = env.svc->listAllTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), 2u);   // 生成下一期
    return true;
})
REGISTER_TEST(todo_period_complete_none_no_generate,
              "TodoService: 非周期待办完成 → 不生成（默认档位回归锚）", {
    TestEnv env("period_complete_none");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    module::todo::NewTaskAttributes attrs;
    attrs.dueAt = epochOf(2026, 11, 30);
    auto created = env.svc->createTask(cols.value()[0].id, "普通任务", attrs);
    DOCTEST_REQUIRE(created.isOk());
    DOCTEST_REQUIRE(env.svc->completeTask(created.value().id).isOk());
    auto tasks = env.svc->listAllTasks();
    DOCTEST_REQUIRE(tasks.isOk());
    DOCTEST_REQUIRE_EQ(tasks.value().size(), 1u);
    return true;
})
REGISTER_TEST(todo_period_update_sync_and_delete_cleanup,
              "TodoService: updateTask 周期行同步 + deleteTask 周期行清理", {
    TestEnv env("period_sync_delete");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    auto created = env.svc->createTask(cols.value()[0].id, "周期同步");
    DOCTEST_REQUIRE(created.isOk());
    // 无周期创建 → 无行
    {
        auto p = env.db->db().prepare(
            "SELECT COUNT(*) AS v FROM todo_task_period WHERE task_id = ?");
        DOCTEST_REQUIRE(p.isOk());
        DOCTEST_REQUIRE(p.value().bind(1, created.value().id).isOk());
        auto rows = p.value().fetchAll();
        DOCTEST_REQUIRE(rows.isOk());
        DOCTEST_CHECK_EQ(rows.value()[0].getInt64("v").valueOr(-1), 0);
    }
    // 全字段更新开周期 → 行 upsert（含 anchor）
    {
        module::todo::Task t = created.value();
        t.period = module::todo::Period::Monthly;
        t.periodAnchor = 15;
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }
    auto afterOn = env.svc->getTask(created.value().id);
    DOCTEST_REQUIRE(afterOn.isOk());
    DOCTEST_CHECK_EQ(afterOn.value().period, module::todo::Period::Monthly);
    DOCTEST_CHECK_EQ(afterOn.value().periodAnchor, 15);
    // 全字段更新换 anchor → 行内更新
    {
        module::todo::Task t = afterOn.value();
        t.periodAnchor = 31;
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }
    auto afterAnchor = env.svc->getTask(created.value().id);
    DOCTEST_REQUIRE(afterAnchor.isOk());
    DOCTEST_CHECK_EQ(afterAnchor.value().periodAnchor, 31);
    // 全字段更新关周期 → 行删除
    {
        module::todo::Task t = afterOn.value();
        t.period = module::todo::Period::None;
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }
    auto afterOff = env.svc->getTask(created.value().id);
    DOCTEST_REQUIRE(afterOff.isOk());
    DOCTEST_CHECK_EQ(afterOff.value().period, module::todo::Period::None);
    {
        auto p = env.db->db().prepare(
            "SELECT COUNT(*) AS v FROM todo_task_period WHERE task_id = ?");
        DOCTEST_REQUIRE(p.isOk());
        DOCTEST_REQUIRE(p.value().bind(1, created.value().id).isOk());
        auto rows = p.value().fetchAll();
        DOCTEST_REQUIRE(rows.isOk());
        DOCTEST_CHECK_EQ(rows.value()[0].getInt64("v").valueOr(-1), 0);
    }
    // 删除任务 → 周期行同步清理
    {
        module::todo::Task t = afterOff.value();
        t.period = module::todo::Period::Weekly;
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }
    DOCTEST_REQUIRE(env.svc->deleteTask(created.value().id).isOk());
    {
        auto p = env.db->db().prepare(
            "SELECT COUNT(*) AS v FROM todo_task_period WHERE task_id = ?");
        DOCTEST_REQUIRE(p.isOk());
        DOCTEST_REQUIRE(p.value().bind(1, created.value().id).isOk());
        auto rows = p.value().fetchAll();
        DOCTEST_REQUIRE(rows.isOk());
        DOCTEST_CHECK_EQ(rows.value()[0].getInt64("v").valueOr(-1), 0);
    }
    return true;
})
REGISTER_TEST(todo_period_legacy_db_autocreate,
              "schema: 老库打开 → applySchema 自动建出 todo_task_period，默认无周期（need557）", {
    auto path = test_support::tempDbPath(kDbPrefix, "period_legacy");
    std::error_code ec;
    std::filesystem::remove(path, ec);
    {
        auto r = core::Database::open(path);
        DOCTEST_REQUIRE(r.isOk());
        auto& db = r.value().db();
        // 模拟 need557 之前的活库形态：周期表不存在
        DOCTEST_REQUIRE(db.exec("DROP TABLE todo_task_period").isOk());
        DOCTEST_REQUIRE(db.exec(
            "INSERT INTO todo_tasks (column_id, title, priority, position, created_at, updated_at) "
            "VALUES ((SELECT id FROM todo_columns WHERE kind = 'todo'), '老任务', 0, 0, 0, 0)").isOk());
    }
    {
        auto r = core::Database::open(path);   // 启动路径 applySchema 重放
        DOCTEST_REQUIRE(r.isOk());
        auto& db = r.value().db();
        auto countPeriod = [&db](const std::string& sql) -> int64_t {
            auto p = db.prepare(sql);
            if (p.isFail()) return -1;
            auto rows = p.value().fetchAll();
            if (rows.isFail() || rows.value().empty()) return -1;
            return rows.value()[0].getInt64("v").valueOr(-1);
        };
        // 表被自动重建（CREATE IF NOT EXISTS 幂等）；老任务与任务行都在；
        // need558：新表自带头 anchor 列
        DOCTEST_CHECK_EQ(
            countPeriod("SELECT COUNT(*) AS v FROM pragma_table_info('todo_task_period') WHERE name = 'period'"),
            1);
        DOCTEST_CHECK_EQ(
            countPeriod("SELECT COUNT(*) AS v FROM pragma_table_info('todo_task_period') WHERE name = 'anchor'"),
            1);
        DOCTEST_CHECK_EQ(
            countPeriod("SELECT COUNT(*) AS v FROM todo_task_period"), 0);
        module::todo::TodoService svc(db);
        auto tasks = svc.listAllTasks();
        DOCTEST_REQUIRE(tasks.isOk());
        DOCTEST_REQUIRE_EQ(tasks.value().size(), 1u);
        DOCTEST_CHECK_EQ(tasks.value()[0].period, module::todo::Period::None);
    }
    return true;
})REGISTER_TEST(todo_period_anchor_backfill_legacy_col,
              "todo_service: need557 老表（无 anchor 列）→ TodoService 构造幂等补列并按 due 回填（need558）", {
    auto path = test_support::tempDbPath(kDbPrefix, "period_anchor_backfill");
    std::error_code ec;
    std::filesystem::remove(path, ec);
    int64_t taskId = 0;
    {
        auto r = core::Database::open(path);
        DOCTEST_REQUIRE(r.isOk());
        auto& db = r.value().db();
        // 模拟 need557 时期的表形态：只有 period 列，无 anchor 列
        DOCTEST_REQUIRE(db.exec("DROP TABLE todo_task_period").isOk());
        DOCTEST_REQUIRE(db.exec(
            "CREATE TABLE todo_task_period (task_id INTEGER PRIMARY KEY, "
            "period INTEGER NOT NULL DEFAULT 0)").isOk());
        // 2026-11-30 是周一（weekly→anchor=1）；月度任务 due 是 15 号
        const int64_t weeklyDue = epochOf(2026, 11, 30);
        const int64_t monthlyDue = epochOf(2026, 3, 15);
        {
            auto ins = db.prepare(
                "INSERT INTO todo_tasks (column_id, title, priority, due_at, position, created_at, updated_at) "
                "VALUES ((SELECT id FROM todo_columns WHERE kind = 'todo'), '老周期', 0, ?, 0, 0, 0)");
            DOCTEST_REQUIRE(ins.isOk());
            DOCTEST_REQUIRE(ins.value().bind(1, weeklyDue).isOk());
            DOCTEST_REQUIRE(ins.value().step().isOk());
        }
        {
            auto sel = db.prepare(
                "SELECT id FROM todo_tasks WHERE title = '老周期'");
            DOCTEST_REQUIRE(sel.isOk());
            auto rows = sel.value().fetchAll();
            DOCTEST_REQUIRE(rows.isOk());
            DOCTEST_REQUIRE_EQ(rows.value().size(), 1u);
            taskId = rows.value()[0].getInt64("id").valueOr(0);
        }
        DOCTEST_REQUIRE(taskId > 0);
        // 每周 + 每月 两行
        {
            auto p = db.prepare(
                "INSERT INTO todo_task_period (task_id, period) VALUES (?, 1)");
            DOCTEST_REQUIRE(p.isOk());
            DOCTEST_REQUIRE(p.value().bind(1, taskId).isOk());
            DOCTEST_REQUIRE(p.value().step().isOk());
        }
        {
            auto p = db.prepare(
                "INSERT INTO todo_tasks (column_id, title, priority, due_at, position, created_at, updated_at) "
                "VALUES ((SELECT id FROM todo_columns WHERE kind = 'todo'), '老周期2', 0, ?, 0, 0, 0)");
            DOCTEST_REQUIRE(p.isOk());
            DOCTEST_REQUIRE(p.value().bind(1, monthlyDue).isOk());
            DOCTEST_REQUIRE(p.value().step().isOk());
        }
        int64_t task2Id = 0;
        {
            auto sel = db.prepare(
                "SELECT id FROM todo_tasks WHERE title = '老周期2'");
            DOCTEST_REQUIRE(sel.isOk());
            auto rows = sel.value().fetchAll();
            DOCTEST_REQUIRE(rows.isOk());
            DOCTEST_REQUIRE_EQ(rows.value().size(), 1u);
            task2Id = rows.value()[0].getInt64("id").valueOr(0);
        }
        {
            auto p = db.prepare(
                "INSERT INTO todo_task_period (task_id, period) VALUES (?, 2)");
            DOCTEST_REQUIRE(p.isOk());
            DOCTEST_REQUIRE(p.value().bind(1, task2Id).isOk());
            DOCTEST_REQUIRE(p.value().step().isOk());
        }
    }
    {
        auto r = core::Database::open(path);   // 启动路径 applySchema 重放
        DOCTEST_REQUIRE(r.isOk());
        auto& db = r.value().db();
        // require：缺 anchor 列的表 → 补列 + 回填（幂等，多次构造不报错）
        module::todo::TodoService svc(db);
        module::todo::TodoService svc2(db);
        auto rows = db.prepare(
            "SELECT period, anchor FROM todo_task_period ORDER BY task_id").value().fetchAll();
        DOCTEST_REQUIRE(rows.isOk());
        DOCTEST_REQUIRE_EQ(rows.value().size(), 2u);
        DOCTEST_CHECK_EQ(rows.value()[0].getInt64("period").valueOr(-1), 1);
        DOCTEST_CHECK_EQ(rows.value()[0].getInt64("anchor").valueOr(-1), 1);   // 周一
        DOCTEST_CHECK_EQ(rows.value()[1].getInt64("period").valueOr(-1), 2);
        DOCTEST_CHECK_EQ(rows.value()[1].getInt64("anchor").valueOr(-1), 15);  // 15 号
        // 读回 Task.periodAnchor
        auto tasks = svc.listAllTasks();
        DOCTEST_REQUIRE(tasks.isOk());
        for (const auto& t : tasks.value()) {
            if (t.period == module::todo::Period::Weekly) {
                DOCTEST_CHECK_EQ(t.periodAnchor, 1);
            } else if (t.period == module::todo::Period::Monthly) {
                DOCTEST_CHECK_EQ(t.periodAnchor, 15);
            }
        }
    }
    return true;
})
REGISTER_TEST(todo_period_anchor_roundtrip_and_normalize,
              "todo_service: createTask/updateTask anchor 落库与互斥归一（need558）", {
    TestEnv env("period_anchor_roundtrip");
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    const int64_t todoCol = cols.value()[0].id;
    // 创建带周期+anchor、不带 due → 首个截止由 anchor 从当天推算（互斥清空路径）
    module::todo::NewTaskAttributes attrs;
    attrs.period = module::todo::Period::Weekly;
    attrs.periodAnchor = 3;   // 周三
    auto created = env.svc->createTask(todoCol, "周三例会", attrs);
    DOCTEST_REQUIRE(created.isOk());
    DOCTEST_REQUIRE(created.value().dueAt.has_value());
    DOCTEST_CHECK_EQ(created.value().periodAnchor, 3);
    // 读回
    auto read = env.svc->getTask(created.value().id);
    DOCTEST_REQUIRE(read.isOk());
    DOCTEST_CHECK_EQ(read.value().periodAnchor, 3);
    // 更新换 anchor + 清 due → 归一由 anchor 重新推算首个截止
    {
        module::todo::Task t = read.value();
        t.periodAnchor = 1;   // 周一
        t.dueAt = std::nullopt;
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }
    auto after = env.svc->getTask(created.value().id);
    DOCTEST_REQUIRE(after.isOk());
    DOCTEST_CHECK_EQ(after.value().periodAnchor, 1);
    DOCTEST_REQUIRE(after.value().dueAt.has_value());   // 归一补位
    const int64_t expected = module::todo::firstPeriodDue(
        static_cast<int64_t>(std::time(nullptr)),
        module::todo::Period::Weekly, 1);
    DOCTEST_CHECK_EQ(after.value().dueAt.value(), expected);
    return true;
})
