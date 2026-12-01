// Todo 看板业务逻辑层实现
#include "todo_service.h"

#include "core/logging.h"
#include "core/overdue.h"
#include "core/result.h"
#include "core/sqlite_db.h"
#include "core/str_util.h"
#include "core/time.h"
#include "platform/json.h"

#include <cstring>
#include <ctime>
#include <mutex>
#include <utility>

#include <sqlite3.h>

namespace module::todo {

namespace {

Priority intToPriority(int v) {
    // 值域检查 + 转换（枚举连续 None=0..High=3）。越界 → None。
    if (v < 0 || v > static_cast<int>(Priority::High)) return Priority::None;
    return static_cast<Priority>(v);
}

Period intToPeriod(int v) {
    // 值域检查 + 转换（枚举连续 None=0..Monthly=2）。越界 → None。
    if (v < 0 || v > static_cast<int>(Period::Monthly)) return Period::None;
    return static_cast<Period>(v);
}

// 月天数（含闰年 2 月）；nextPeriodDue 的月末钳制用，与 mktime 归一不同语义
int daysInMonth(int year, int month) {
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30,
                                    31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 31;
    if (month == 2 && (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0))) {
        return 29;
    }
    return kDays[month - 1];
}

// LIKE 模式转义 % _ \（配合 SQL 的 ESCAPE '\'），防查询串里的通配符被当作元字符误命中
using core::str::escapeLikePattern;

} // namespace

// 周期推进（need558 anchor 语义）：本地日历日口径（与 ymdToEpoch 同族——正午 12 点经
// mktime 归一后减回，避开 DST 切换日边界）。
// 每周：基准日之后最近 anchor 周几（不含基准日当天；完成日当天 = 本期，不算下一期）；
// 每月：基准月之后第一月的 anchor 日，月末钳制而非溢出（次月无该日落月末，Todoist 惯例）。
// anchor 未设（0/越界）回退 need557 旧语义：每周 +7 天 / 每月 下月同日钳末——老行（无
// anchor）行为不漂移。基准：anchor 有效时 = 完成日（调用方传），未设时 = 原 due。
int64_t nextPeriodDue(int64_t dueEpoch, Period period, int anchor) {
    if (period == Period::None || dueEpoch <= 0) return dueEpoch;
    std::tm tmv{};
    core::time::localTime(static_cast<std::time_t>(dueEpoch), &tmv);
    int year = tmv.tm_year + 1900;
    int month = tmv.tm_mon + 1;
    int day = tmv.tm_mday;
    // 基准日 ISO 周几（tm_wday 0=周日 → ISO 1=周一..7=周日）
    const int baseIso = tmv.tm_wday == 0 ? 7 : tmv.tm_wday;
    if (period == Period::Weekly) {
        if (periodAnchorValid(Period::Weekly, anchor)) {
            // 完成后最近 anchor 周几：delta 0 = 基准日当天（本期）→ +7 跳下期
            int delta = (anchor - baseIso + 7) % 7;
            if (delta == 0) delta = 7;
            day += delta;
        } else {
            day += 7;   // need557 回退：每周 +7 天
        }
    } else {  // Monthly
        if (periodAnchorValid(Period::Monthly, anchor)) {
            if (month == 12) {
                ++year;
                month = 1;
            } else {
                ++month;
            }
            const int dim = daysInMonth(year, month);
            day = anchor > dim ? dim : anchor;
        } else {
            // need557 回退：下月同日钳末
            if (month == 12) {
                ++year;
                month = 1;
            } else {
                ++month;
            }
            const int dim = daysInMonth(year, month);
            if (day > dim) day = dim;
        }
    }
    std::tm next{};
    next.tm_year = year - 1900;
    next.tm_mon = month - 1;
    next.tm_mday = day;
    next.tm_hour = 12;  // 正午，避开 DST 切换日的边界
    next.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&next)) - 12 * 3600;
}

// 周期任务首个截止日（need558）：从基准日（含当天）推最近 anchor 日。
// 每周：>= 基准日最近的 anchor 周几（当天即锚点日 → 当天）；每月：本月 anchor 日
// 若未过（已过 = 该日 < 基准日当天）→ 下月 anchor 日；均月末钳制。anchor 未设 → 原值。
int64_t firstPeriodDue(int64_t baseEpoch, Period period, int anchor) {
    if (period == Period::None || baseEpoch <= 0 ||
        !periodAnchorValid(period, anchor)) {
        return baseEpoch;
    }
    std::tm tmv{};
    core::time::localTime(static_cast<std::time_t>(baseEpoch), &tmv);
    int year = tmv.tm_year + 1900;
    int month = tmv.tm_mon + 1;
    int day = tmv.tm_mday;
    if (period == Period::Weekly) {
        const int baseIso = tmv.tm_wday == 0 ? 7 : tmv.tm_wday;
        const int delta = (anchor - baseIso + 7) % 7;   // 0 = 当天即锚点日
        day += delta;
    } else {  // Monthly
        const int thisDim = daysInMonth(year, month);
        const int thisAnchor = anchor > thisDim ? thisDim : anchor;
        if (thisAnchor >= day) {
            day = thisAnchor;   // 本月 anchor 日尚未过
        } else {
            if (month == 12) {
                ++year;
                month = 1;
            } else {
                ++month;
            }
            const int dim = daysInMonth(year, month);
            day = anchor > dim ? dim : anchor;
        }
    }
    std::tm next{};
    next.tm_year = year - 1900;
    next.tm_mon = month - 1;
    next.tm_mday = day;
    next.tm_hour = 12;
    next.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&next)) - 12 * 3600;
}

TodoService::TodoService(core::data::SqliteDb& db) : db_(db) {
    // 固定四列全由 applySchema 的种子守卫保证（表非空不插）；旧库四列折算迁移已随
    // need#386 删除（不做向后兼容）。
    ensurePeriodAnchorColumn();
}

// need558 幂等补列 + 存量回填：todo_task_period 是 need557 新表，活库是否带 anchor 列
// 取决于建表时机 —— 缺列库（need557 时期建的）补一次列并从 due 回填 anchor。
// 与 applySchema 同构：每次构造检查（pragma 查列），命中即缺列 → 一次性补，非缺列零开销。
void TodoService::ensurePeriodAnchorColumn() {
    auto chk = db_.prepare(
        "SELECT COUNT(*) AS v FROM pragma_table_info('todo_task_period') WHERE name = 'anchor'");
    if (chk.isFail()) {
        return;   // pragma 查询失败（表都不存在等极端态）：不阻塞启动，后续 SQL 自然报错
    }
    auto rows = chk.value().fetchAll();
    if (rows.isFail() || rows.value().empty()) return;
    if (rows.value()[0].getInt64("v").valueOr(1) > 0) return;   // 列已存在
    // 补列（NOT NULL DEFAULT 0 = need557 老行无锚点 → 生成时回退旧语义）
    auto add = db_.exec("ALTER TABLE todo_task_period ADD COLUMN anchor INTEGER NOT NULL DEFAULT 0");
    if (add.isFail()) return;
    // 存量周期行按其当前 due 回填 anchor：每周 = due 的 ISO 周几；每月 = due 的几号；
    // due 缺失的周期行保持 0（回退旧语义）。strftime 用本地时区与 nextPeriodDue 同口径。
    (void)db_.exec(
        "UPDATE todo_task_period SET anchor = "
        "CASE WHEN period = 1 AND (SELECT due_at FROM todo_tasks WHERE id = todo_task_period.task_id) IS NOT NULL "
        "  THEN ((CAST(strftime('%w', (SELECT due_at FROM todo_tasks WHERE id = todo_task_period.task_id), "
        "    'unixepoch', 'localtime') AS INTEGER) + 6) % 7) + 1 "
        "WHEN period = 2 AND (SELECT due_at FROM todo_tasks WHERE id = todo_task_period.task_id) IS NOT NULL "
        "  THEN CAST(strftime('%d', (SELECT due_at FROM todo_tasks WHERE id = todo_task_period.task_id), "
        "    'unixepoch', 'localtime') AS INTEGER) "
        "ELSE 0 END "
        "WHERE period IN (1, 2)");
}

int64_t TodoService::nowEpochSeconds() {
    return static_cast<int64_t>(std::time(nullptr));
}

core::Result<int> TodoService::nextColumnPosition() {
    auto prep = db_.prepare("SELECT COALESCE(MAX(position), -1) + 1 AS next FROM todo_columns");
    if (prep.isFail()) {
        return core::propagate<int>(prep);
    }
    auto rows = prep.value().fetchAll();
    if (rows.isFail()) {
        return core::propagate<int>(rows);
    }
    if (rows.value().empty()) {
        return core::Result<int>::ok(0);
    }
    return core::Result<int>::ok(static_cast<int>(rows.value()[0].getInt64("next").valueOr(0)));
}

core::Result<int> TodoService::nextTaskPosition(int64_t columnId) {
    auto prep = db_.prepare(
        "SELECT COALESCE(MAX(position), -1) + 1 AS next FROM todo_tasks WHERE column_id = ?");
    if (prep.isFail()) {
        return core::propagate<int>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, columnId); r.isFail()) {
        return core::propagate<int>(r);
    }
    auto rows = stmt.fetchAll();
    if (rows.isFail()) {
        return core::propagate<int>(rows);
    }
    if (rows.value().empty()) {
        return core::Result<int>::ok(0);
    }
    return core::Result<int>::ok(static_cast<int>(rows.value()[0].getInt64("next").valueOr(0)));
}

core::Result<Column> TodoService::parseColumnRow(const core::data::SqlRow& row) {
    auto idResult = row.getInt64("id");
    if (idResult.isFail()) {
        return core::propagate<Column>(idResult);
    }
    auto titleResult = row.getString("title");
    if (titleResult.isFail()) {
        return core::propagate<Column>(titleResult);
    }
    auto posResult = row.getInt64("position");
    if (posResult.isFail()) {
        return core::propagate<Column>(posResult);
    }
    Column c;
    c.id = idResult.value();
    c.title = titleResult.value();
    c.position = static_cast<int>(posResult.value());
    if (!row.isNull("color")) {
        auto colorResult = row.getString("color");
        if (colorResult.isOk()) {
            c.color = colorResult.value();
        }
    }
    // kind 可能为 NULL（migration v4 之前的行）→ 留空 = 普通列
    if (!row.isNull("kind")) {
        auto kindResult = row.getString("kind");
        if (kindResult.isOk()) {
            c.kind = kindResult.value();
        }
    }
    return core::Result<Column>::ok(std::move(c));
}

core::Result<Task> TodoService::parseTaskRow(const core::data::SqlRow& row) {
    auto idResult = row.getInt64("id");
    if (idResult.isFail()) {
        return core::propagate<Task>(idResult);
    }
    auto columnIdResult = row.getInt64("column_id");
    if (columnIdResult.isFail()) {
        return core::propagate<Task>(columnIdResult);
    }
    auto titleResult = row.getString("title");
    if (titleResult.isFail()) {
        return core::propagate<Task>(titleResult);
    }
    auto posResult = row.getInt64("position");
    if (posResult.isFail()) {
        return core::propagate<Task>(posResult);
    }
    auto priorityResult = row.getInt64("priority");
    if (priorityResult.isFail()) {
        return core::propagate<Task>(priorityResult);
    }

    Task t;
    t.id = idResult.value();
    t.columnId = columnIdResult.value();
    t.title = titleResult.value();
    t.position = static_cast<int>(posResult.value());
    t.priority = intToPriority(static_cast<int>(priorityResult.value()));
    // period 随 5 条查询 SELECT 的 COALESCE 恒非空（老库无周期行 → 0 = 无）
    t.period = intToPeriod(
        static_cast<int>(row.getInt64("period").valueOr(0)));
    t.periodAnchor = static_cast<int>(row.getInt64("anchor").valueOr(0));

    if (!row.isNull("description")) {
        auto descResult = row.getString("description");
        if (descResult.isOk()) {
            t.description = descResult.value();
        }
    }
    if (!row.isNull("due_at")) {
        auto dueResult = row.getInt64("due_at");
        if (dueResult.isOk()) {
            t.dueAt = dueResult.value();
        }
    }
    if (!row.isNull("tags")) {
        auto tagsResult = row.getString("tags");
        if (tagsResult.isOk()) {
            auto parsedResult = deserializeTags(tagsResult.value());
            if (parsedResult.isOk()) {
                t.tags = parsedResult.value();
            }
        }
    }
    if (!row.isNull("doc_path")) {
        auto docResult = row.getString("doc_path");
        if (docResult.isOk()) {
            t.docPath = docResult.value();
        }
    }
    if (!row.isNull("completed_at")) {
        auto completedResult = row.getInt64("completed_at");
        if (completedResult.isOk()) {
            t.completedAt = completedResult.value();
        }
    }
    if (!row.isNull("archived_at")) {
        auto archivedResult = row.getInt64("archived_at");
        if (archivedResult.isOk()) {
            t.archivedAt = archivedResult.value();
        }
    }
    if (!row.isNull("created_at")) {
        auto createdResult = row.getInt64("created_at");
        if (createdResult.isOk()) {
            t.createdAt = createdResult.value();
        }
    }
    return core::Result<Task>::ok(std::move(t));
}

std::string TodoService::serializeTags(const std::vector<std::string>& tags) {
    // 走 platform::json 封装（makeStringArray + stringify），不留第二份序列化实现
    auto arr = platform::json::makeStringArray(tags);
    auto out = platform::json::stringify(arr);
    if (out.isFail()) {
        // stringify 当前实现不会失败；防御式退化为空数组
        return "[]";
    }
    return out.value();
}

core::Result<std::vector<std::string>> TodoService::deserializeTags(const std::string& json) {
    if (json.empty()) {
        return core::Result<std::vector<std::string>>::ok({});
    }
    auto parsed = platform::json::parse(json);
    if (parsed.isFail()) {
        return core::Result<std::vector<std::string>>::fail(
            parsed.errorCode(), parsed.errorMessage());
    }
    const auto& root = parsed.value();
    std::vector<std::string> out;
    if (root.isArray()) {
        for (int i = 0; i < root.size(); ++i) {
            auto item = root[i];
            if (item.isString()) {
                out.push_back(item.asString());
            }
        }
    }
    return core::Result<std::vector<std::string>>::ok(std::move(out));
}

core::Result<std::vector<Column>> TodoService::listColumns() {
    // 固定顺序：position ASC。迁移后四列 position = 0..3（待办/进行中/已完成/已归档）；
    // id ASC 仅作并列位置的兜底，保证顺序确定。
    auto prep = db_.prepare(
        "SELECT id, title, position, color, kind FROM todo_columns "
        "ORDER BY position ASC, id ASC");
    if (prep.isFail()) {
        return core::propagate<std::vector<Column>>(prep);
    }
    auto rows = prep.value().fetchAll();
    if (rows.isFail()) {
        return core::propagate<std::vector<Column>>(rows);
    }
    std::vector<Column> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        auto colResult = parseColumnRow(row);
        if (colResult.isFail()) {
            return core::Result<std::vector<Column>>::fail(
                colResult.errorCode(), colResult.errorMessage());
        }
        out.push_back(std::move(colResult).value());
    }
    return core::Result<std::vector<Column>>::ok(std::move(out));
}

core::Result<Column> TodoService::createColumn(const std::string& title) {
    auto nextPosResult = nextColumnPosition();
    if (nextPosResult.isFail()) {
        return core::propagate<Column>(nextPosResult);
    }
    int pos = nextPosResult.value();
    const int64_t now = nowEpochSeconds();

    // INSERT ... RETURNING id 单语句原子取回新 rowid：两步「INSERT 后 SELECT last_insert_rowid()」
    // 会被并发写者改写连接级 last_insert_rowid，取回错误 id
    auto prep = db_.prepare(
        "INSERT INTO todo_columns (title, position, color, created_at) "
        "VALUES (?, ?, NULL, ?) RETURNING id");
    if (prep.isFail()) {
        return core::propagate<Column>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, title); r.isFail()) {
        return core::propagate<Column>(r);
    }
    if (auto r = stmt.bind(2, static_cast<int64_t>(pos)); r.isFail()) {
        return core::propagate<Column>(r);
    }
    if (auto r = stmt.bind(3, now); r.isFail()) {
        return core::propagate<Column>(r);
    }
    auto stepResult = stmt.step();
    if (stepResult.isFail()) {
        return core::propagate<Column>(stepResult);
    }
    if (!stepResult.value()) {
        // RETURNING 理论上必返回一行；防御式处理（DONE 意味着异常路径）
        return core::Result<Column>::fail(
            core::ErrorCode::Internal, "INSERT ... RETURNING id 未返回行");
    }
    auto idRow = stmt.currentRow();
    if (idRow.isFail()) {
        return core::propagate<Column>(idRow);
    }
    auto idVal = idRow.value().getInt64("id");
    if (idVal.isFail()) {
        return core::propagate<Column>(idVal);
    }

    // drain 到 DONE 释放 in-progress 语句：不 drain 则同连接事务 COMMIT 会撞
    // "cannot commit transaction - SQL statements in progress"（recursive_mutex 只逐调用持锁）。
    // 失败极罕见且行已写入，只 WARN
    auto drain = stmt.step();
    if (drain.isFail()) {
        LOG_WARN("Todo: INSERT ... RETURNING 收尾 step 失败（行已写入，继续）: " +
                 drain.errorMessage());
    }

    Column c;
    c.id = idVal.value();
    c.title = title;
    c.position = pos;
    c.color = std::nullopt;
    c.kind = "";  // 用户新建列默认普通列
    return core::Result<Column>::ok(std::move(c));
}

core::Result<void> TodoService::renameColumn(int64_t id, const std::string& title) {
    // 持锁覆盖 UPDATE + changes() 取数，避免并发语句插队导致计数失真（recursive_mutex 可重入）
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());

    auto prep = db_.prepare("UPDATE todo_columns SET title = ? WHERE id = ?");
    if (prep.isFail()) {
        return core::propagate<void>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, title); r.isFail()) return r;
    if (auto r = stmt.bind(2, id); r.isFail()) return r;
    auto stepResult = stmt.step();
    if (stepResult.isFail()) {
        return core::propagate<void>(stepResult);
    }
    // 头文件承诺「id 不存在 → NotFound」：UPDATE 影响 0 行即目标行不存在
    if (sqlite3_changes(db_.handle()) == 0) {
        return core::Result<void>::fail(core::ErrorCode::NotFound, "column not found");
    }
    return core::Result<void>::ok();
}

core::Result<void> TodoService::setColumnColor(int64_t id,
                                                const std::optional<std::string>& color) {
    auto prep = db_.prepare("UPDATE todo_columns SET color = ? WHERE id = ?");
    if (prep.isFail()) {
        return core::propagate<void>(prep);
    }
    auto& stmt = prep.value();
    if (color.has_value()) {
        if (auto r = stmt.bind(1, color.value()); r.isFail()) return r;
    } else {
        if (auto r = stmt.bind(1, nullptr); r.isFail()) return r;
    }
    if (auto r = stmt.bind(2, id); r.isFail()) return r;
    auto stepResult = stmt.step();
    if (stepResult.isFail()) {
        return core::propagate<void>(stepResult);
    }
    return core::Result<void>::ok();
}

core::Result<void> TodoService::deleteColumn(int64_t id) {
    auto prep = db_.prepare("DELETE FROM todo_columns WHERE id = ?");
    if (prep.isFail()) {
        return core::propagate<void>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, id); r.isFail()) return r;
    auto stepResult = stmt.step();
    if (stepResult.isFail()) {
        return core::propagate<void>(stepResult);
    }
    return core::Result<void>::ok();
}

core::Result<void> TodoService::reorderColumns(const std::vector<int64_t>& ids) {
    auto txResult = db_.transaction([&]() -> core::Result<void> {
        // 按 ids 顺序重设 position = 0,1,2...；ids 必须是全部列的一次排列（唯一调用点 doShiftColumn 传全集）。
        // 每次重新 prepare（sqlite3 不允许同一 stmt 多次 step）
        for (size_t i = 0; i < ids.size(); ++i) {
            auto onePrep = db_.prepare("UPDATE todo_columns SET position = ? WHERE id = ?");
            if (onePrep.isFail()) {
                return core::propagate<void>(onePrep);
            }
            auto& oneStmt = onePrep.value();
            if (auto r = oneStmt.bind(1, static_cast<int64_t>(i)); r.isFail()) return r;
            if (auto r = oneStmt.bind(2, ids[i]); r.isFail()) return r;
            auto s = oneStmt.step();
            if (s.isFail()) {
                return core::propagate<void>(s);
            }
        }
        return core::Result<void>::ok();
    });
    return txResult;
}

core::Result<std::vector<Task>> TodoService::listTasks(int64_t columnId) {
    auto prep = db_.prepare(
        "SELECT id, column_id, title, description, priority, due_at, tags, doc_path, position, completed_at, archived_at, created_at, COALESCE(tp.period, 0) AS period, COALESCE(tp.anchor, 0) AS anchor "
        "FROM todo_tasks LEFT JOIN todo_task_period tp ON tp.task_id = todo_tasks.id WHERE column_id = ? ORDER BY position ASC");
    if (prep.isFail()) {
        return core::propagate<std::vector<Task>>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, columnId); r.isFail()) {
        return core::propagate<std::vector<Task>>(r);
    }
    auto rows = stmt.fetchAll();
    if (rows.isFail()) {
        return core::propagate<std::vector<Task>>(rows);
    }
    std::vector<Task> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        auto taskResult = parseTaskRow(row);
        if (taskResult.isFail()) {
            return core::Result<std::vector<Task>>::fail(
                taskResult.errorCode(), taskResult.errorMessage());
        }
        out.push_back(std::move(taskResult).value());
    }
    return core::Result<std::vector<Task>>::ok(std::move(out));
}

core::Result<std::vector<Task>> TodoService::listAllTasks() {
    auto prep = db_.prepare(
        "SELECT id, column_id, title, description, priority, due_at, tags, doc_path, position, completed_at, archived_at, created_at, COALESCE(tp.period, 0) AS period, COALESCE(tp.anchor, 0) AS anchor "
        "FROM todo_tasks LEFT JOIN todo_task_period tp ON tp.task_id = todo_tasks.id ORDER BY column_id ASC, position ASC");
    if (prep.isFail()) {
        return core::propagate<std::vector<Task>>(prep);
    }
    auto rows = prep.value().fetchAll();
    if (rows.isFail()) {
        return core::propagate<std::vector<Task>>(rows);
    }
    std::vector<Task> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        auto taskResult = parseTaskRow(row);
        if (taskResult.isFail()) {
            return core::Result<std::vector<Task>>::fail(
                taskResult.errorCode(), taskResult.errorMessage());
        }
        out.push_back(std::move(taskResult).value());
    }
    return core::Result<std::vector<Task>>::ok(std::move(out));
}

core::Result<Task> TodoService::getTask(int64_t id) {
    auto prep = db_.prepare(
        "SELECT id, column_id, title, description, priority, due_at, tags, doc_path, position, completed_at, archived_at, created_at, COALESCE(tp.period, 0) AS period, COALESCE(tp.anchor, 0) AS anchor "
        "FROM todo_tasks LEFT JOIN todo_task_period tp ON tp.task_id = todo_tasks.id WHERE id = ?");
    if (prep.isFail()) {
        return core::propagate<Task>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, id); r.isFail()) {
        return core::propagate<Task>(r);
    }
    auto rows = stmt.fetchAll();
    if (rows.isFail()) {
        return core::propagate<Task>(rows);
    }
    if (rows.value().empty()) {
        return core::Result<Task>::fail(core::ErrorCode::NotFound,
                                        "任务不存在: id=" + std::to_string(id));
    }
    return parseTaskRow(rows.value()[0]);
}

core::Result<Task> TodoService::createTask(int64_t columnId, const std::string& title) {
    // 旧入口 = 属性全不设置；委托到带属性重载，杜绝第二份 INSERT 实现漂移
    return createTask(columnId, title, NewTaskAttributes{});
}

core::Result<Task> TodoService::createTask(int64_t columnId, const std::string& title,
                                           const NewTaskAttributes& params) {
    // B-14：取 nextPosition 与 INSERT 必须同临界区，否则两个并发新建读到同一 MAX+1、
    // 落库后位次重复（recursive_mutex 可重入，内部 prepare/step 再持一次无副作用）。
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());

    auto nextPosResult = nextTaskPosition(columnId);
    if (nextPosResult.isFail()) {
        return core::propagate<Task>(nextPosResult);
    }
    int pos = nextPosResult.value();
    const int64_t now = nowEpochSeconds();
    // need558 互斥清空后的补位：选了周期但无截止 → 首个截止日由 anchor 从当天推算
    // （「创建时从当天推最近 anchor 日」）。anchor 未设（0/越界）的 API 调用不推导
    // （沿用原 dueAt 或留空，生成走旧回退）。局部拷贝承载推导值（参数为 const）。
    NewTaskAttributes attrs = params;
    if (attrs.period != Period::None && !attrs.dueAt.has_value() &&
        periodAnchorValid(attrs.period, attrs.periodAnchor)) {
        attrs.dueAt = firstPeriodDue(now, attrs.period, attrs.periodAnchor);
    }

    // 同 createColumn：INSERT ... RETURNING id 消除并发写者改写连接级 rowid 的竞态
    auto prep = db_.prepare(
        "INSERT INTO todo_tasks "
        "(column_id, title, description, priority, due_at, tags, position, completed_at, created_at, updated_at) "
        "VALUES (?, ?, ?, ?, ?, '[]', ?, NULL, ?, ?) RETURNING id");
    if (prep.isFail()) {
        return core::propagate<Task>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, columnId); r.isFail()) {
        return core::propagate<Task>(r);
    }
    if (auto r = stmt.bind(2, title); r.isFail()) {
        return core::propagate<Task>(r);
    }
    // description / priority / due_at 与标题同一条 INSERT：属性在这条语句里要么全落要么全不落，
    // 不存在「标题已入库、属性还在等第二次写」的中间态（票面 01 要消灭的正是它）
    if (attrs.description.has_value()) {
        if (auto r = stmt.bind(3, attrs.description.value()); r.isFail()) {
            return core::propagate<Task>(r);
        }
    } else {
        if (auto r = stmt.bind(3, nullptr); r.isFail()) {
            return core::propagate<Task>(r);
        }
    }
    if (auto r = stmt.bind(4, static_cast<int64_t>(attrs.priority)); r.isFail()) {
        return core::propagate<Task>(r);
    }
    if (attrs.dueAt.has_value()) {
        if (auto r = stmt.bind(5, attrs.dueAt.value()); r.isFail()) {
            return core::propagate<Task>(r);
        }
    } else {
        if (auto r = stmt.bind(5, nullptr); r.isFail()) {
            return core::propagate<Task>(r);
        }
    }
    if (auto r = stmt.bind(6, static_cast<int64_t>(pos)); r.isFail()) {
        return core::propagate<Task>(r);
    }
    if (auto r = stmt.bind(7, now); r.isFail()) {
        return core::propagate<Task>(r);
    }
    if (auto r = stmt.bind(8, now); r.isFail()) {
        return core::propagate<Task>(r);
    }
    auto stepResult = stmt.step();
    if (stepResult.isFail()) {
        return core::propagate<Task>(stepResult);
    }
    if (!stepResult.value()) {
        // RETURNING 理论上必返回一行；防御式处理（DONE 意味着异常路径）
        return core::Result<Task>::fail(
            core::ErrorCode::Internal, "INSERT ... RETURNING id 未返回行");
    }
    auto idRow = stmt.currentRow();
    if (idRow.isFail()) {
        return core::propagate<Task>(idRow);
    }
    auto idVal = idRow.value().getInt64("id");
    if (idVal.isFail()) {
        return core::propagate<Task>(idVal);
    }

    // 同 createColumn：drain 到 DONE 关闭 in-progress 窗口
    auto drain = stmt.step();
    if (drain.isFail()) {
        LOG_WARN("Todo: INSERT ... RETURNING 收尾 step 失败（行已写入，继续）: " +
                 drain.errorMessage());
    }
    // 周期独立表落行：任务行与 period 行同函数顺序写（createTask 持锁，
    // 无并发窗口；失败则本次创建整体失败，不留半态）。
    // 首个截止日已在函数头由 anchor 推导好（若周期有值且原 due 为空）。
    if (attrs.period != Period::None) {
        auto periodPrep = db_.prepare(
            "INSERT INTO todo_task_period (task_id, period, anchor) VALUES (?, ?, ?)");
        if (periodPrep.isFail()) {
            return core::propagate<Task>(periodPrep);
        }
        auto& periodStmt = periodPrep.value();
        if (auto r = periodStmt.bind(1, idVal.value()); r.isFail()) {
            return core::propagate<Task>(r);
        }
        if (auto r = periodStmt.bind(2, static_cast<int64_t>(attrs.period));
            r.isFail()) {
            return core::propagate<Task>(r);
        }
        if (auto r = periodStmt.bind(3, static_cast<int64_t>(attrs.periodAnchor));
            r.isFail()) {
            return core::propagate<Task>(r);
        }
        auto periodStep = periodStmt.step();
        if (periodStep.isFail()) {
            return core::propagate<Task>(periodStep);
        }
    }

    Task t;
    t.id = idVal.value();
    t.columnId = columnId;
    t.title = title;
    t.description = attrs.description;  // 回传值 = 刚落库的值，调用点无需再查一次
    t.priority = attrs.priority;
    t.period = attrs.period;
    t.periodAnchor = attrs.periodAnchor;
    t.dueAt = attrs.dueAt;
    t.position = pos;
    t.tags = {};
    t.createdAt = now;
    return core::Result<Task>::ok(std::move(t));
}

core::Result<void> TodoService::updateTask(const Task& task) {
    // handle() 的逃生口契约：锁必须覆盖 step + sqlite3_changes（防并发语句插队把 0 行判成他人变化）
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    const int64_t now = nowEpochSeconds();

    std::string tagsJson = serializeTags(task.tags);

    // need558 编辑保存归一（互斥清空截止后补位）：有周期且原 due 为空 → 首个截止日由
    // anchor 从当天推算（「周期优先、截止由 anchor 推算首个」）；因 generateNextPeriod
    // 的 tags/docPath 补写走 updateTask，dueAt 已有值（下一期已算好）时必须保留原值，
    // 只在表单互斥清空（dueAt 为空）时推导。
    std::optional<int64_t> dueAt = task.dueAt;
    if (task.period != Period::None && !dueAt.has_value() &&
        periodAnchorValid(task.period, task.periodAnchor)) {
        dueAt = firstPeriodDue(now, task.period, task.periodAnchor);
    }

    // 只更新内容字段：column_id / position 改列/改序一律走 moveTask（避免 updateTask 误用时静默挪列或顶到列首）
    auto prep = db_.prepare(
        "UPDATE todo_tasks SET "
        "title = ?, description = ?, priority = ?, "
        "due_at = ?, tags = ?, doc_path = ?, completed_at = ?, updated_at = ? "
        "WHERE id = ?");
    if (prep.isFail()) {
        return core::propagate<void>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, task.title); r.isFail()) return r;
    if (task.description.has_value()) {
        if (auto r = stmt.bind(2, task.description.value()); r.isFail()) return r;
    } else {
        if (auto r = stmt.bind(2, nullptr); r.isFail()) return r;
    }
    if (auto r = stmt.bind(3, static_cast<int64_t>(task.priority)); r.isFail()) return r;
    if (dueAt.has_value()) {
        if (auto r = stmt.bind(4, dueAt.value()); r.isFail()) return r;
    } else {
        if (auto r = stmt.bind(4, nullptr); r.isFail()) return r;
    }
    if (auto r = stmt.bind(5, tagsJson); r.isFail()) return r;
    if (auto r = stmt.bind(6, task.docPath); r.isFail()) return r;
    if (task.completedAt.has_value()) {
        if (auto r = stmt.bind(7, task.completedAt.value()); r.isFail()) return r;
    } else {
        if (auto r = stmt.bind(7, nullptr); r.isFail()) return r;
    }
    if (auto r = stmt.bind(8, now); r.isFail()) return r;
    if (auto r = stmt.bind(9, task.id); r.isFail()) return r;
    auto stepResult = stmt.step();
    if (stepResult.isFail()) {
        return core::propagate<void>(stepResult);
    }
    if (sqlite3_changes(db_.handle()) == 0) {
        return core::Result<void>::fail(core::ErrorCode::NotFound, "任务不存在");
    }
    // 周期行与内容同步（编辑表单全字段更新入口）：有周期 → upsert；无 → 清行。
    // 注册表读侧一律 COALESCE 兜底，行缺失 = 无周期。
    if (task.period != Period::None) {
        auto periodPrep = db_.prepare(
            "INSERT INTO todo_task_period (task_id, period, anchor) VALUES (?, ?, ?) "
            "ON CONFLICT(task_id) DO UPDATE SET period = excluded.period, anchor = excluded.anchor");
        if (periodPrep.isFail()) {
            return core::propagate<void>(periodPrep);
        }
        auto& periodStmt = periodPrep.value();
        if (auto r = periodStmt.bind(1, task.id); r.isFail()) return r;
        if (auto r = periodStmt.bind(2, static_cast<int64_t>(task.period));
            r.isFail()) return r;
        if (auto r = periodStmt.bind(3, static_cast<int64_t>(task.periodAnchor));
            r.isFail()) return r;
        auto periodStep = periodStmt.step();
        if (periodStep.isFail()) {
            return core::propagate<void>(periodStep);
        }
    } else {
        auto periodPrep = db_.prepare(
            "DELETE FROM todo_task_period WHERE task_id = ?");
        if (periodPrep.isFail()) {
            return core::propagate<void>(periodPrep);
        }
        auto& periodStmt = periodPrep.value();
        if (auto r = periodStmt.bind(1, task.id); r.isFail()) return r;
        auto periodStep = periodStmt.step();
        if (periodStep.isFail()) {
            return core::propagate<void>(periodStep);
        }
    }
    return core::Result<void>::ok();
}

core::Result<void> TodoService::deleteTask(int64_t id) {
    auto prep = db_.prepare("DELETE FROM todo_tasks WHERE id = ?");
    if (prep.isFail()) {
        return core::propagate<void>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, id); r.isFail()) return r;
    auto stepResult = stmt.step();
    if (stepResult.isFail()) {
        return core::propagate<void>(stepResult);
    }
    // 周期行随任务删除同步清理（FK 执行态未开启，不能依赖外键级联）
    auto periodPrep = db_.prepare("DELETE FROM todo_task_period WHERE task_id = ?");
    if (periodPrep.isFail()) {
        return core::propagate<void>(periodPrep);
    }
    auto& periodStmt = periodPrep.value();
    if (auto r = periodStmt.bind(1, id); r.isFail()) return r;
    auto periodStep = periodStmt.step();
    if (periodStep.isFail()) {
        return core::propagate<void>(periodStep);
    }
    return core::Result<void>::ok();
}

core::Result<void> TodoService::moveTask(int64_t taskId, int64_t toColumnId, int newPosition) {
    auto txResult = db_.transaction([&]() -> core::Result<void> {
        auto prep1 = db_.prepare("SELECT column_id, position FROM todo_tasks WHERE id = ?");
        if (prep1.isFail()) {
            return core::propagate<void>(prep1);
        }
        auto& stmt1 = prep1.value();
        if (auto r = stmt1.bind(1, taskId); r.isFail()) return r;
        auto rows1 = stmt1.fetchAll();
        if (rows1.isFail()) {
            return core::propagate<void>(rows1);
        }
        if (rows1.value().empty()) {
            return core::Result<void>::fail(core::ErrorCode::NotFound, "task not found");
        }
        int64_t fromColumnId = rows1.value()[0].getInt64("column_id").valueOr(0);
        int oldPos = static_cast<int>(rows1.value()[0].getInt64("position").valueOr(0));

        // 暂挪到目标列 + position = -1（避免后续 update 冲突）
        auto prep2 = db_.prepare(
            "UPDATE todo_tasks SET column_id = ?, position = -1 WHERE id = ?");
        if (prep2.isFail()) {
            return core::propagate<void>(prep2);
        }
        auto& stmt2 = prep2.value();
        if (auto r = stmt2.bind(1, toColumnId); r.isFail()) return r;
        if (auto r = stmt2.bind(2, taskId); r.isFail()) return r;
        auto step2 = stmt2.step();
        if (step2.isFail()) {
            return core::propagate<void>(step2);
        }

        // 老列 position > oldPos 的下移 1 位（T 已在新列，不影响）
        if (fromColumnId != toColumnId) {
            auto prep3 = db_.prepare(
                "UPDATE todo_tasks SET position = position - 1 "
                "WHERE column_id = ? AND position > ?");
            if (prep3.isFail()) {
                return core::propagate<void>(prep3);
            }
            auto& stmt3 = prep3.value();
            if (auto r = stmt3.bind(1, fromColumnId); r.isFail()) return r;
            if (auto r = stmt3.bind(2, static_cast<int64_t>(oldPos)); r.isFail()) return r;
            auto step3 = stmt3.step();
            if (step3.isFail()) {
                return core::propagate<void>(step3);
            }
        }

        // 新列 position >= newPos 的上移 1 位（排除 T at -1）
        auto prep4 = db_.prepare(
            "UPDATE todo_tasks SET position = position + 1 "
            "WHERE column_id = ? AND position >= ? AND id != ?");
        if (prep4.isFail()) {
            return core::propagate<void>(prep4);
        }
        auto& stmt4 = prep4.value();
        if (auto r = stmt4.bind(1, toColumnId); r.isFail()) return r;
        if (auto r = stmt4.bind(2, static_cast<int64_t>(newPosition)); r.isFail()) return r;
        if (auto r = stmt4.bind(3, taskId); r.isFail()) return r;
        auto step4 = stmt4.step();
        if (step4.isFail()) {
            return core::propagate<void>(step4);
        }

        auto prep5 = db_.prepare("UPDATE todo_tasks SET position = ? WHERE id = ?");
        if (prep5.isFail()) {
            return core::propagate<void>(prep5);
        }
        auto& stmt5 = prep5.value();
        if (auto r = stmt5.bind(1, static_cast<int64_t>(newPosition)); r.isFail()) return r;
        if (auto r = stmt5.bind(2, taskId); r.isFail()) return r;
        auto step5 = stmt5.step();
        if (step5.isFail()) {
            return core::propagate<void>(step5);
        }

        const int64_t now = nowEpochSeconds();
        auto prep6 = db_.prepare("UPDATE todo_tasks SET updated_at = ? WHERE id = ?");
        if (prep6.isFail()) {
            return core::propagate<void>(prep6);
        }
        auto& stmt6 = prep6.value();
        if (auto r = stmt6.bind(1, now); r.isFail()) return r;
        if (auto r = stmt6.bind(2, taskId); r.isFail()) return r;
        auto step6 = stmt6.step();
        if (step6.isFail()) {
            return core::propagate<void>(step6);
        }

        // 归档时间戳：进归档列置 now，出归档列置 NULL，其它列间移动留 NULL。
        // 只读判据走列 kind（运行期真相），不靠 archived_at 值——拖出归档列后 archived_at 被清，
        // 但保留在其它列上的卡不应该因 archived_at 残留而被误判只读。
        auto prepKind = db_.prepare("SELECT kind FROM todo_columns WHERE id = ?");
        if (prepKind.isFail()) {
            return core::propagate<void>(prepKind);
        }
        auto& stmtKind = prepKind.value();
        if (auto r = stmtKind.bind(1, toColumnId); r.isFail()) return r;
        auto kindRows = stmtKind.fetchAll();
        std::string targetKind;
        if (kindRows.isOk() && !kindRows.value().empty()) {
            auto k = kindRows.value()[0].getString("kind");
            if (k.isOk()) targetKind = k.value();
        }
        if (targetKind == "archive") {
            auto prepA = db_.prepare("UPDATE todo_tasks SET archived_at = ? WHERE id = ?");
            if (prepA.isFail()) {
                return core::propagate<void>(prepA);
            }
            auto& stmtA = prepA.value();
            if (auto r = stmtA.bind(1, now); r.isFail()) return r;
            if (auto r = stmtA.bind(2, taskId); r.isFail()) return r;
            auto stepA = stmtA.step();
            if (stepA.isFail()) {
                return core::propagate<void>(stepA);
            }
        } else {
            auto prepA = db_.prepare("UPDATE todo_tasks SET archived_at = NULL WHERE id = ?");
            if (prepA.isFail()) {
                return core::propagate<void>(prepA);
            }
            auto& stmtA = prepA.value();
            if (auto r = stmtA.bind(1, taskId); r.isFail()) return r;
            auto stepA = stmtA.step();
            if (stepA.isFail()) {
                return core::propagate<void>(stepA);
            }
        }

        // 完成时间戳（UAT6.2 H30 口径矩阵）。不变量：completed_at 是事实记录，归档一律不清
        // （手动归档与冷启动自动归档 archiveDoneTasksBeforeToday 口径一致）——
        //   ① 任意列 → done：置 now（完成时刻 = 进入 done 列的时刻）
        //   ⑤ 归档 → done：保留原完成时刻，不重写
        //   ③ done → 非归档列：清空（等同取消完成）
        //   ④ 归档 → 非 done 列：清空（等同取消完成）
        //   ⑥ 同列重排（from == to）：不改；非 done/归档 涉及的列间移动：不改
        std::string fromKind;
        if (fromColumnId != toColumnId) {
            auto prepSrcKind =
                db_.prepare("SELECT kind FROM todo_columns WHERE id = ?");
            if (prepSrcKind.isFail()) {
                return core::propagate<void>(prepSrcKind);
            }
            auto& stmtSrcKind = prepSrcKind.value();
            if (auto r = stmtSrcKind.bind(1, fromColumnId); r.isFail()) return r;
            auto srcKindRows = stmtSrcKind.fetchAll();
            if (srcKindRows.isFail()) {
                // 来源列 kind 查询失败不得静默降级为「来源列未知」：DB 瞬态错误下
                // done→待办会不清 completed_at，口径矩阵静默失守。显式失败 + 日志，
                // 事务整体回滚（位置/时间戳改动一并还原）。
                LOG_ERROR("moveTask 查询来源列 kind 失败 taskId=" +
                          std::to_string(taskId) + ": " +
                          srcKindRows.errorMessage());
                return core::propagate<void>(srcKindRows);
            }
            if (!srcKindRows.value().empty()) {
                auto k = srcKindRows.value()[0].getString("kind");
                if (k.isOk()) fromKind = k.value();
            }
        }
        if (fromColumnId != toColumnId && targetKind == "done" &&
            fromKind != "archive") {
            // ① 进入 done 置 now（⑤ 归档 → done 保留原值：不进入本分支）
            auto prepC = db_.prepare("UPDATE todo_tasks SET completed_at = ? WHERE id = ?");
            if (prepC.isFail()) {
                return core::propagate<void>(prepC);
            }
            auto& stmtC = prepC.value();
            if (auto r = stmtC.bind(1, now); r.isFail()) return r;
            if (auto r = stmtC.bind(2, taskId); r.isFail()) return r;
            auto stepC = stmtC.step();
            if (stepC.isFail()) {
                return core::propagate<void>(stepC);
            }
        }
        if (fromColumnId != toColumnId) {
            // ③ 离开 done 到非归档列 / ④ 离开归档列到非 done 列：清空（等同取消完成）。
            // ② 进归档列不碰 completed_at（事实记录保留）。
            const bool leaveDone = fromKind == "done" && targetKind != "archive";
            const bool leaveArchive = fromKind == "archive" && targetKind != "done";
            if (leaveDone || leaveArchive) {
                auto prepC = db_.prepare("UPDATE todo_tasks SET completed_at = NULL WHERE id = ?");
                if (prepC.isFail()) {
                    return core::propagate<void>(prepC);
                }
                auto& stmtC = prepC.value();
                if (auto r = stmtC.bind(1, taskId); r.isFail()) return r;
                auto stepC = stmtC.step();
                if (stepC.isFail()) {
                    return core::propagate<void>(stepC);
                }
            }
        }

        return core::Result<void>::ok();
    });
    return txResult;
}

core::Result<void> TodoService::completeTask(int64_t id) {
    const int64_t now = nowEpochSeconds();
    // 完成标记 + 下一期生成同一事务：生成失败整体回滚，不会出现「已完成但没生成」
    // 的半态（周期待办完成 = 生成下一期，票面裁决）。
    return db_.transaction([&]() -> core::Result<void> {
        auto prep = db_.prepare(
            "UPDATE todo_tasks SET completed_at = ?, updated_at = ? WHERE id = ?");
        if (prep.isFail()) {
            return core::propagate<void>(prep);
        }
        auto& stmt = prep.value();
        if (auto r = stmt.bind(1, now); r.isFail()) return r;
        if (auto r = stmt.bind(2, now); r.isFail()) return r;
        if (auto r = stmt.bind(3, id); r.isFail()) return r;
        auto stepResult = stmt.step();
        if (stepResult.isFail()) {
            return core::propagate<void>(stepResult);
        }
        if (sqlite3_changes(db_.handle()) == 0) {
            return core::Result<void>::ok();  // 不存在的 id：沿用旧契约静默成功
        }
        return generateNextPeriod(id);
    });
}

// 周期校验 + 下一期生成（completeTask 事务内调用；失败 = 已完成标记一并回滚）
core::Result<void> TodoService::generateNextPeriod(int64_t id) {
    auto taskR = getTask(id);   // 已完成行仍在，含 COALESCE 出的 period
    if (taskR.isFail()) {
        return core::propagate<void>(taskR);
    }
    const Task& t = taskR.value();
    if (t.period == Period::None) {
        return core::Result<void>::ok();  // 无周期：仅关闭不生成
    }
    // need558：anchor 版生成——基准 = 完成日（现在），不再依赖旧 due；无截止的周期任务
    // 也生成（旧「无截止仅关闭」行为消亡，由 anchor 推算取代）。anchor 未设（0/越界）的
    // 老行在 nextPeriodDue 内回退旧语义（每周 +7 / 每月下月同日）。
    NewTaskAttributes attrs;
    attrs.description = t.description;
    attrs.priority = t.priority;
    attrs.dueAt = nextPeriodDue(nowEpochSeconds(), t.period, t.periodAnchor);
    attrs.period = t.period;
    attrs.periodAnchor = t.periodAnchor;
    // 下一期落「待办」列（kind='todo' 语义列；缺失 = 数据异常，回滚不生成）
    auto colPrep = db_.prepare(
        "SELECT id FROM todo_columns WHERE kind = 'todo' ORDER BY id LIMIT 1");
    if (colPrep.isFail()) {
        return core::propagate<void>(colPrep);
    }
    auto colRows = colPrep.value().fetchAll();
    if (colRows.isFail()) {
        return core::propagate<void>(colRows);
    }
    if (colRows.value().empty()) {
        return core::Result<void>::fail(core::ErrorCode::Internal,
                                        "未找到 kind='todo' 列，周期任务无法生成下一期");
    }
    auto created = createTask(colRows.value()[0].getInt64("id").valueOr(0),
                              t.title, attrs);
    if (created.isFail()) {
        return core::propagate<void>(created);
    }
    // tags / docPath 不走 NewTaskAttributes（服务签名不变），建后整字段补写
    if (!t.tags.empty() || !t.docPath.empty()) {
        Task next = created.value();
        next.tags = t.tags;
        next.docPath = t.docPath;
        return updateTask(next);
    }
    return core::Result<void>::ok();
}

core::Result<void> TodoService::uncompleteTask(int64_t id) {
    const int64_t now = nowEpochSeconds();

    auto prep = db_.prepare(
        "UPDATE todo_tasks SET completed_at = NULL, updated_at = ? WHERE id = ?");
    if (prep.isFail()) {
        return core::propagate<void>(prep);
    }
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, now); r.isFail()) return r;
    if (auto r = stmt.bind(2, id); r.isFail()) return r;
    auto stepResult = stmt.step();
    if (stepResult.isFail()) {
        return core::propagate<void>(stepResult);
    }
    return core::Result<void>::ok();
}

core::Result<std::vector<Task>> TodoService::search(const std::string& query) {
    if (query.empty()) {
        return listAllTasks();
    }
    auto prep = db_.prepare(
        "SELECT id, column_id, title, description, priority, due_at, tags, doc_path, position, completed_at, archived_at, created_at, COALESCE(tp.period, 0) AS period, COALESCE(tp.anchor, 0) AS anchor "
        "FROM todo_tasks LEFT JOIN todo_task_period tp ON tp.task_id = todo_tasks.id "
        "WHERE title LIKE ? ESCAPE '\\' "
        "   OR (description IS NOT NULL AND description LIKE ? ESCAPE '\\') "
        "   OR (tags IS NOT NULL AND tags LIKE ? ESCAPE '\\') "
        "ORDER BY column_id ASC, position ASC");
    if (prep.isFail()) {
        return core::propagate<std::vector<Task>>(prep);
    }
    auto& stmt = prep.value();
    const std::string like = "%" + escapeLikePattern(query) + "%";
    if (auto r = stmt.bind(1, like); r.isFail()) {
        return core::propagate<std::vector<Task>>(r);
    }
    if (auto r = stmt.bind(2, like); r.isFail()) {
        return core::propagate<std::vector<Task>>(r);
    }
    // 标签也参与匹配：tags 列为 JSON 数组串，LIKE 子串匹配沿用现有 SQL 口径
    if (auto r = stmt.bind(3, like); r.isFail()) {
        return core::propagate<std::vector<Task>>(r);
    }
    auto rows = stmt.fetchAll();
    if (rows.isFail()) {
        return core::propagate<std::vector<Task>>(rows);
    }
    std::vector<Task> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        auto taskResult = parseTaskRow(row);
        if (taskResult.isFail()) {
            return core::Result<std::vector<Task>>::fail(
                taskResult.errorCode(), taskResult.errorMessage());
        }
        out.push_back(std::move(taskResult).value());
    }
    return core::Result<std::vector<Task>>::ok(std::move(out));
}

core::Result<std::vector<Task>> TodoService::listOverdue() {
    const int64_t now = nowEpochSeconds();

    // 逾期谓词单源：core/overdue.h 的 kWhereSql（与 HomeService::getStats 共用，改一处两边同步）
    const std::string sql =
        std::string(
            "SELECT id, column_id, title, description, priority, due_at, tags, doc_path, position, completed_at, archived_at, created_at, COALESCE(tp.period, 0) AS period, COALESCE(tp.anchor, 0) AS anchor "
            "FROM todo_tasks LEFT JOIN todo_task_period tp ON tp.task_id = todo_tasks.id WHERE ") +
        core::overdue::kWhereSql + " ORDER BY due_at ASC";
    auto prep = db_.prepare(sql);
    if (prep.isFail()) {
        return core::propagate<std::vector<Task>>(prep);
    }
    auto& stmt = prep.value();
    // 自然日口径（2026-11-16 老板令）：绑今天本地零点而非 now——当天截止不算逾期
    const int64_t todayStart = static_cast<int64_t>(
        core::time::localMidnightUnix(static_cast<std::time_t>(now)));
    if (auto r = stmt.bind(1, todayStart); r.isFail()) {
        return core::propagate<std::vector<Task>>(r);
    }
    auto rows = stmt.fetchAll();
    if (rows.isFail()) {
        return core::propagate<std::vector<Task>>(rows);
    }
    std::vector<Task> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        auto taskResult = parseTaskRow(row);
        if (taskResult.isFail()) {
            return core::Result<std::vector<Task>>::fail(
                taskResult.errorCode(), taskResult.errorMessage());
        }
        out.push_back(std::move(taskResult).value());
    }
    return core::Result<std::vector<Task>>::ok(std::move(out));
}

} // namespace module::todo
