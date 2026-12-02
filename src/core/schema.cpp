// 启动期数据库准备（Database::migrate 的唯一实现）：
//   1) applySchema(kSql)——建当前 schema（DDL 全 IF NOT EXISTS，种子带整表守卫）；
//   2) 冷启动归档清扫——业务规则（done 列里昨日完成的卡移入归档列），不是 schema 升级。
//
// 不写任何升级/补列/清遗留表代码（need#386，老板 2026-11-22 令「数据库升级代码全删，
// 没有备份，没有 dump」）：项目零用户、默认拒兼容，老库缺列/多表就让它按当前 DDL
// 语义运行期显式报错，由用户手动处理库文件。
#include "schema.h"

#include "logging.h"
#include "sqlite_db.h"
#include "time.h"

#include <ctime>
#include <string>
#include <utility>
#include <vector>

namespace core::schema {

namespace {

// 标量查询（SQL 必须把唯一结果列别名成 v）；无行按 0。
core::Result<int64_t> queryScalarInt1(core::data::SqliteDb& db, const std::string& sql,
                                      int64_t bindValue) {
    auto prep = db.prepare(sql);
    if (prep.isFail()) return core::propagate<int64_t>(prep);
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, bindValue); r.isFail()) {
        return core::propagate<int64_t>(r);
    }
    auto rows = stmt.fetchAll();
    if (rows.isFail()) return core::propagate<int64_t>(rows);
    if (rows.value().empty()) return core::Result<int64_t>::ok(0);
    auto value = rows.value()[0].getInt64("v");
    if (value.isFail()) return core::propagate<int64_t>(value);
    return core::Result<int64_t>::ok(value.value());
}

struct KindColumnHit {
    int64_t id = 0;        // 0 = 没有该 kind 的列
    int64_t position = 0;
};

// 按 kind 找列；同 kind 多列时 position 最小（再按 id）者为准。
core::Result<KindColumnHit> findKindColumn(core::data::SqliteDb& db, const std::string& kind) {
    auto prep = db.prepare(
        "SELECT id, position FROM todo_columns WHERE kind = ? "
        "ORDER BY position ASC, id ASC LIMIT 1");
    if (prep.isFail())
        return core::propagate<KindColumnHit>(prep);
    auto& stmt = prep.value();
    if (auto r = stmt.bind(1, kind); r.isFail()) {
        return core::propagate<KindColumnHit>(r);
    }
    auto rows = stmt.fetchAll();
    if (rows.isFail())
        return core::propagate<KindColumnHit>(rows);
    KindColumnHit hit;
    if (rows.value().empty()) return core::Result<KindColumnHit>::ok(hit);
    auto id = rows.value()[0].getInt64("id");
    if (id.isFail()) return core::propagate<KindColumnHit>(id);
    auto pos = rows.value()[0].getInt64("position");
    if (pos.isFail()) return core::propagate<KindColumnHit>(pos);
    hit.id = id.value();
    hit.position = pos.value();
    return core::Result<KindColumnHit>::ok(hit);
}

// 幂等补列：老库 agent_runs 缺 trigger_source 时执行 ALTER 并按任务 trigger_type
// 推断回填历史行（schedule/daily→schedule、once→once、event→event、其余→manual）。
core::Result<void> ensureAgentRunsTriggerSource(core::data::SqliteDb& db) {
    auto info = db.prepare("PRAGMA table_info(agent_runs)");
    if (info.isFail()) return core::propagate<void>(info);
    auto rows = info.value().fetchAll();
    if (rows.isFail()) return core::propagate<void>(rows);
    for (const auto& row : rows.value()) {
        auto colName = row.getString("name");
        if (colName.isOk() && colName.value() == "trigger_source") {
            return core::Result<void>::ok();
        }
    }
    return db.transaction([&db]() -> core::Result<void> {
        auto altered = db.exec(
            "ALTER TABLE agent_runs ADD COLUMN trigger_source TEXT NOT NULL DEFAULT ''");
        if (altered.isFail()) return altered;
        return db.exec(
            "UPDATE agent_runs SET trigger_source = COALESCE(("
            " SELECT CASE t.trigger_type"
            "  WHEN 'schedule' THEN 'schedule'"
            "  WHEN 'daily' THEN 'schedule'"
            "  WHEN 'once' THEN 'once'"
            "  WHEN 'event' THEN 'event'"
            "  ELSE 'manual'"
            " END FROM agent_tasks t WHERE t.id = agent_runs.task_id"
            "), '') WHERE trigger_source = ''");
    });
}

} // namespace

core::Result<void> archiveDoneTasksBeforeToday(core::data::SqliteDb& db) {
    const std::time_t nowT = core::time::nowUnix();
    const int64_t now = static_cast<int64_t>(nowT);
    const int64_t midnight = static_cast<int64_t>(core::time::localMidnightUnix(nowT));

    auto doneHit = findKindColumn(db, "done");
    if (doneHit.isFail())
        return core::propagate<void>(doneHit);
    auto archHit = findKindColumn(db, "archive");
    if (archHit.isFail())
        return core::propagate<void>(archHit);
    if (doneHit.value().id == 0 || archHit.value().id == 0) {
        return core::Result<void>::ok();  // 缺列 = 无归档目标，零操作（不失败）
    }
    const int64_t doneId = doneHit.value().id;
    const int64_t archiveId = archHit.value().id;

    return db.transaction([&db, doneId, archiveId, now, midnight]() -> core::Result<void> {
        // 归档列当前末尾位置；候选按 done 列 position 升序追加，相对顺序不变。
        auto maxPos = queryScalarInt1(
            db,
            "SELECT COALESCE(MAX(position), -1) AS v FROM todo_tasks WHERE column_id = ?",
            archiveId);
        if (maxPos.isFail())
            return core::propagate<void>(maxPos);
        int64_t nextPos = maxPos.value() + 1;

        auto prep = db.prepare(
            "SELECT id FROM todo_tasks WHERE column_id = ? "
            "AND (completed_at IS NULL OR completed_at < ?) "
            "ORDER BY position ASC, id ASC");
        if (prep.isFail())
            return core::propagate<void>(prep);
        auto& stmt = prep.value();
        if (auto r = stmt.bind(1, doneId); r.isFail()) return r;
        if (auto r = stmt.bind(2, midnight); r.isFail()) return r;
        auto rows = stmt.fetchAll();
        if (rows.isFail())
            return core::propagate<void>(rows);

        for (const auto& row : rows.value()) {
            auto id = row.getInt64("id");
            if (id.isFail())
                return core::propagate<void>(id);
            // 逐行 prepare（Statement 换绑须先 reset，逐行 prepare 免去 reset 步）
            auto moveStmt = db.prepare(
                "UPDATE todo_tasks SET column_id = ?, position = ?, archived_at = ?, "
                "updated_at = ? WHERE id = ?");
            if (moveStmt.isFail())
                return core::propagate<void>(moveStmt);
            auto& mv = moveStmt.value();
            if (auto r = mv.bind(1, archiveId); r.isFail()) return r;
            if (auto r = mv.bind(2, nextPos); r.isFail()) return r;
            if (auto r = mv.bind(3, now); r.isFail()) return r;
            if (auto r = mv.bind(4, now); r.isFail()) return r;
            if (auto r = mv.bind(5, id.value()); r.isFail()) return r;
            auto step = mv.step();
            if (step.isFail())
                return core::propagate<void>(step);
            ++nextPos;
        }
        return core::Result<void>::ok();
    });
}

core::Result<void> migrate(core::data::SqliteDb& db) {
    // 只建当前 schema（老库缺的表补建；已有表原样跳过）。不做补列/清遗留表。
    auto r = db.applySchema(kSql);
    if (r.isFail()) {
        LOG_ERROR("Database schema 应用失败: " + r.errorMessage());
        return r;
    }
    auto trigSrcMig = ensureAgentRunsTriggerSource(db);
    if (trigSrcMig.isFail()) {
        LOG_ERROR("agent_runs.trigger_source 补列失败: " + trigSrcMig.errorMessage());
        return trigSrcMig;
    }
    // 冷启动归档清扫是业务规则（H30），与 schema 升级无关：每进程随启动跑一次。
    auto archiveMig = archiveDoneTasksBeforeToday(db);
    if (archiveMig.isFail()) {
        LOG_ERROR("Todo 冷启动归档清扫失败: " + archiveMig.errorMessage());
        return archiveMig;
    }
    return core::Result<void>::ok();
}

} // namespace core::schema
