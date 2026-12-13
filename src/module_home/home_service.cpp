// Home 仪表盘数据服务实现
#include "home_service.h"

#include "core/call_rate.h"
#include "core/logging.h"
#include "core/overdue.h"
#include "core/time.h"

#include <cstdio>
#include <utility>

namespace module::home {

int64_t startOfDayEpoch(std::time_t t) {
    std::tm local{};
    core::time::localTime(t, &local);
    local.tm_hour = 0;
    local.tm_min = 0;
    local.tm_sec = 0;
    return static_cast<int64_t>(std::mktime(&local));
}


std::string formatRateTps(double tps) {
    if (tps <= 0.0) return "0";
    char buf[32];
    if (tps < 100.0) {
        std::snprintf(buf, sizeof(buf), "%.1f", tps);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f", tps);
    }
    return buf;
}

HomeService::HomeService(core::data::SqliteDb& db) : db_(db) {}

core::Result<int64_t> HomeService::countBySql(
    const char* sql, std::optional<int64_t> boundValue) {
    auto prep = db_.prepare(sql);
    if (prep.isFail()) {
        return core::propagate<int64_t>(prep);
    }
    auto& stmt = prep.value();
    if (boundValue.has_value()) {
        if (auto b = stmt.bind(1, *boundValue); b.isFail()) {
            return core::propagate<int64_t>(b);
        }
    }
    auto step = stmt.step();
    if (step.isFail()) {
        return core::propagate<int64_t>(step);
    }
    if (!step.value()) {
        return core::Result<int64_t>::fail(core::ErrorCode::Internal,
                                           "count 查询没有返回行");
    }
    auto row = stmt.currentRow();
    if (row.isFail()) {
        return core::propagate<int64_t>(row);
    }
    auto n = row.value().getInt64("n");
    if (n.isFail()) {
        return core::propagate<int64_t>(n);
    }
    return core::Result<int64_t>::ok(n.value());
}


core::Result<DashboardStats> HomeService::getStats(int recentNoteLimit) {
    (void)recentNoteLimit;  // recentNotes 死取数已删（bug658⑤），保留签名兼容调用点
    auto counts = countStats(startOfDayEpoch(std::time(nullptr)));
    if (counts.isFail()) return core::propagate<DashboardStats>(counts);
    const auto& c = counts.value();
    DashboardStats stats;
    stats.todayNotes = c.todayNotes;
    stats.pendingTodos = c.pendingTodos;
    stats.overdueTodos = c.overdueTodos;
    stats.todayApiCalls = c.todayApiCalls;
    return core::Result<DashboardStats>::ok(std::move(stats));
}

// 四个统计 COUNT 一次取回：一次 prepare/step 拿回四列，替旧的四条独立 COUNT
//（每次刷新/进页少 3 次 SQLite 往返，bug658④）。口径与旧逐条版逐项等价：
//逾期仍单源 core/overdue.h 的 kWhereSql；待办只认列 kind（'todo'/'doing'）。
core::Result<HomeService::Counts> HomeService::countStats(int64_t todayStart) {
    const std::string sql =
        std::string(
            "SELECT "
            "(SELECT COUNT(*) FROM markdown_index WHERE modified_at >= ?) AS todayNotes, "
            "(SELECT COUNT(*) FROM todo_tasks t JOIN todo_columns c "
            " ON c.id = t.column_id WHERE t.completed_at IS NULL "
            " AND c.kind IN ('todo','doing')) AS pendingTodos, "
            "(SELECT COUNT(*) FROM todo_tasks WHERE ") +
        core::overdue::kWhereSql +
        ") AS overdueTodos, "
        "(SELECT COUNT(*) FROM claude_call_logs WHERE started_at >= ?) AS todayApiCalls";
    auto prep = db_.prepare(sql);
    if (prep.isFail()) return core::propagate<Counts>(prep);
    auto& stmt = prep.value();
    // 占位符序 = SQL 出现序：markdown_index ? / 逾期 ? / claude_call_logs ?
    for (int i = 1; i <= 3; ++i) {
        if (auto b = stmt.bind(i, todayStart); b.isFail()) {
            return core::propagate<Counts>(b);
        }
    }
    auto step = stmt.step();
    if (step.isFail()) return core::propagate<Counts>(step);
    if (!step.value()) {
        return core::Result<Counts>::fail(core::ErrorCode::Internal,
                                          "countStats 查询没有返回行");
    }
    auto row = stmt.currentRow();
    if (row.isFail()) return core::propagate<Counts>(row);
    const auto& r = row.value();
    Counts out;
    auto read = [&r](const char* col) -> core::Result<int64_t> {
        return r.getInt64(col);
    };
    auto todayNotes = read("todayNotes");
    if (todayNotes.isFail()) return core::propagate<Counts>(todayNotes);
    auto pendingTodos = read("pendingTodos");
    if (pendingTodos.isFail()) return core::propagate<Counts>(pendingTodos);
    auto overdueTodos = read("overdueTodos");
    if (overdueTodos.isFail()) return core::propagate<Counts>(overdueTodos);
    auto todayApiCalls = read("todayApiCalls");
    if (todayApiCalls.isFail()) return core::propagate<Counts>(todayApiCalls);
    out.todayNotes = todayNotes.value();
    out.pendingTodos = pendingTodos.value();
    out.overdueTodos = overdueTodos.value();
    out.todayApiCalls = todayApiCalls.value();
    return core::Result<Counts>::ok(std::move(out));
}

core::Result<LastCallRate> HomeService::getLastCallRate() {
    // 「成功」谓词与 core/call_rate.h 的 isSuccessful 同口径（2xx 且 output_tokens > 0），
    // 两处必须一起改；按 started_at 倒序。
    // 不包 COALESCE：NULL 比较的结果同为 false，包住反而让部分索引
    // idx_call_logs_success_rate（schema.h，谓词逐字相同）不可用 → 全表倒扫（need401 #412）。
    auto prep = db_.prepare(
        "SELECT status_code, output_tokens, latency_ms, started_at "
        "FROM claude_call_logs "
        "WHERE status_code BETWEEN 200 AND 299 "
        "AND output_tokens > 0 "
        "ORDER BY started_at DESC, id DESC LIMIT 1");
    if (prep.isFail()) {
        return core::propagate<LastCallRate>(prep);
    }
    auto step = prep.value().step();
    if (step.isFail()) {
        return core::propagate<LastCallRate>(step);
    }
    LastCallRate out;
    if (!step.value()) {
        return core::Result<LastCallRate>::ok(out);  // 没有成功调用：空态
    }
    auto& stmt = prep.value();
    auto row = stmt.currentRow();
    if (row.isFail()) {
        return core::propagate<LastCallRate>(row);
    }
    auto sc = row.value().getInt64("status_code");
    auto ot = row.value().getInt64("output_tokens");
    auto lm = row.value().getInt64("latency_ms");
    auto sa = row.value().getInt64("started_at");
    if (sc.isFail() || ot.isFail() || lm.isFail()) {
        const auto& e = sc.isFail() ? sc : (ot.isFail() ? ot : lm);
        return core::propagate<LastCallRate>(e);
    }
    out.outputTokens = ot.value();
    out.latencyMs = lm.value();
    if (sa.isOk()) out.startedAt = static_cast<std::time_t>(sa.value());
    // 速率算法（含 latency_ms <= 0 的兜底）单源在 core/call_rate.h
    out.hasValue = core::call_rate::tps(static_cast<int>(sc.value()),
                                        out.outputTokens, out.latencyMs,
                                        out.tps);
    return core::Result<LastCallRate>::ok(out);
}

core::Result<bool> HomeService::isWorkspaceEmpty() {
    // 判据（need365）：笔记/待办/Claude 配置三张主表**全表**为 0 才算零数据。
    // 一个 SQL 取三表之和（一次往返）；刻意不用「今日」口径——昨天建的笔记也是数据。
    // 长尾模块（agent/memory/mcp…）不参与：主表有数据即说明用户已上手。
    auto n = countBySql(
        "SELECT (SELECT COUNT(*) FROM markdown_index) + "
        "(SELECT COUNT(*) FROM todo_tasks) + "
        "(SELECT COUNT(*) FROM claude_profiles) AS n");
    if (n.isFail()) return core::propagate<bool>(n);
    return core::Result<bool>::ok(n.value() == 0);
}

} // namespace module::home
