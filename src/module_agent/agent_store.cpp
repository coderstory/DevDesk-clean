// AgentStore 落库层实现：统一模式 = db_.mutex() 锁内 prepare → bind → step。
// 列序按 brief 固定表、bind 顺序 = 问号顺序；不抛不吞，各步失败逐个透传
#include "module_agent/agent_store.h"

#include <ctime>
#include <mutex>
#include <utility>

#include <sqlite3.h>  // sqlite3_last_insert_rowid

#include "core/app_config.h"

namespace module::agent {

using core::ErrorCode;

namespace {

// Result<void> 无 operator&&，故用 helper 收拢 bind 链——按序绑定、失败即停透传
template <typename... Args>
core::Result<void> bindAll(core::data::Statement& s, Args&&... args) {
    int index = 1;
    core::Result<void> r = core::Result<void>::ok();
    auto one = [&](auto&& v) {
        if (r.isOk()) {
            r = s.bind(index++, std::forward<decltype(v)>(v));
        }
    };
    (one(std::forward<Args>(args)), ...);
    return r;
}

// 行取值 helper：失败转 (code,msg)，成功填 out 返 nullopt（列名漂移不容静默默认值）
using RowError = std::pair<ErrorCode, std::string>;

std::optional<RowError> rowInt(const core::data::SqlRow& row, const char* col,
                               int64_t& out) {
    auto v = row.getInt64(col);
    if (v.isFail()) return RowError{v.errorCode(), v.errorMessage()};
    out = v.value();
    return std::nullopt;
}

std::optional<RowError> rowStr(const core::data::SqlRow& row, const char* col,
                               std::string& out) {
    auto v = row.getString(col);
    if (v.isFail()) return RowError{v.errorCode(), v.errorMessage()};
    out = std::move(v.value());
    return std::nullopt;
}

// agent_tasks 10 列列序：listTasks / getTask 共用同一份列清单与行映射。
// context_note/auto_note 停读（DB 两列带 DEFAULT 保留，删除归 W6）
constexpr const char* kTaskColumns =
    "id,name,goal,trigger_type,trigger_config,model_slot,"
    "max_iterations,allow_destructive,enabled,system_prompt";

// 一行 → AgentTaskRow（列缺失/类型不符一律 fail）
Result<AgentTaskRow> taskRowFrom(const core::data::SqlRow& row) {
    AgentTaskRow t;
    int64_t maxIter = 0, allowDestr = 0, enabled = 0;
    if (auto e = rowInt(row, "id", t.id)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    if (auto e = rowStr(row, "name", t.name)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    if (auto e = rowStr(row, "goal", t.goal)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    if (auto e = rowStr(row, "trigger_type", t.triggerType)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    if (auto e = rowStr(row, "trigger_config", t.triggerConfig)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    if (auto e = rowStr(row, "model_slot", t.modelSlot)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    if (auto e = rowInt(row, "max_iterations", maxIter)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    if (auto e = rowInt(row, "allow_destructive", allowDestr)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    if (auto e = rowInt(row, "enabled", enabled)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    if (auto e = rowStr(row, "system_prompt", t.systemPrompt)) {
        return Result<AgentTaskRow>::fail(e->first, e->second);
    }
    t.maxIterations = static_cast<int>(maxIter);
    t.allowDestructive = (allowDestr != 0);
    t.enabled = (enabled != 0);
    return Result<AgentTaskRow>::ok(std::move(t));
}

// 池428：显示开关的键名（app_config 命名空间前缀 + 任务 id，id 不可改故不复存任务名）
std::string showMcpToolsKey(int64_t taskId) {
    return "agent.show_mcp_tools:" + std::to_string(taskId);
}

} // namespace

AgentStore::AgentStore(core::data::SqliteDb& db) : db_(db) {}

Result<int64_t> AgentStore::createTask(const std::string& name, const std::string& goal,
                                       const std::string& triggerType,
                                       const std::string& modelSlot,
                                       int maxIterations, bool allowDestructive,
                                       const std::string& triggerConfig,
                                       const std::string& systemPrompt) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    // context_note/auto_note 停写：新行取建表 DEFAULT ''/1（列删除归 W6）
    auto st = db_.prepare(
        "INSERT INTO agent_tasks(name, goal, trigger_type, trigger_config, model_slot,"
        " max_iterations, allow_destructive, enabled, system_prompt, created_at,"
        " updated_at)"
        " VALUES(?,?,?,?,?,?,?,1,?,?,?)");
    if (st.isFail()) return propagate<int64_t>(st);
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    auto& s = st.value();
    auto ok = bindAll(s, name, goal, triggerType, triggerConfig, modelSlot,
                      static_cast<int64_t>(maxIterations),
                      static_cast<int64_t>(allowDestructive ? 1 : 0),
                      systemPrompt, now, now);
    if (ok.isFail()) return propagate<int64_t>(ok);
    auto step = s.step();
    if (step.isFail()) return propagate<int64_t>(step);
    return Result<int64_t>::ok(
        static_cast<int64_t>(sqlite3_last_insert_rowid(db_.handle())));
}

Result<std::vector<AgentTaskRow>> AgentStore::listTasks() {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(std::string("SELECT ") + kTaskColumns +
                          " FROM agent_tasks ORDER BY id");
    if (st.isFail()) {
        return propagate<std::vector<AgentTaskRow>>(st);
    }
    auto rows = st.value().fetchAll();
    if (rows.isFail()) {
        return propagate<std::vector<AgentTaskRow>>(rows);
    }
    std::vector<AgentTaskRow> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        auto t = taskRowFrom(row);
        if (t.isFail()) {
            return propagate<std::vector<AgentTaskRow>>(t);
        }
        out.push_back(std::move(t.value()));
    }
    return Result<std::vector<AgentTaskRow>>::ok(std::move(out));
}

Result<AgentTaskRow> AgentStore::getTask(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(std::string("SELECT ") + kTaskColumns +
                          " FROM agent_tasks WHERE id=?");
    if (st.isFail()) return propagate<AgentTaskRow>(st);
    auto& s = st.value();
    if (auto r = s.bind(1, id); r.isFail()) {
        return propagate<AgentTaskRow>(r);
    }
    auto has = s.step();
    if (has.isFail()) return propagate<AgentTaskRow>(has);
    if (!has.value()) {
        return Result<AgentTaskRow>::fail(ErrorCode::NotFound,
                                          "任务不存在：id=" + std::to_string(id));
    }
    auto row = s.currentRow();
    if (row.isFail()) return propagate<AgentTaskRow>(row);
    return taskRowFrom(row.value());
}

Result<int64_t> AgentStore::startRun(int64_t taskId,
                                     const std::string& triggerSource) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(
        "INSERT INTO agent_runs(task_id,status,started_at,trigger_source)"
        " VALUES(?,?,?,?)");
    if (st.isFail()) return propagate<int64_t>(st);
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    auto& s = st.value();
    auto ok = bindAll(s, taskId, std::string("running"), now, triggerSource);
    if (ok.isFail()) return propagate<int64_t>(ok);
    auto step = s.step();
    if (step.isFail()) return propagate<int64_t>(step);
    return Result<int64_t>::ok(
        static_cast<int64_t>(sqlite3_last_insert_rowid(db_.handle())));
}

Result<int64_t> AgentStore::startRunExclusive(int64_t taskId,
                                              const std::string& triggerSource) {
    return startRunExclusiveWithExisting(taskId, triggerSource, nullptr);
}

Result<int64_t> AgentStore::startRunExclusiveWithExisting(
    int64_t taskId, const std::string& triggerSource,
    int64_t* existingRunIdOut) {
    // 查存在性 → 插行同一把锁内（跨线程原子）；手动启动、Scheduler 与外部 MCP 调用都经此闸
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    if (existingRunIdOut != nullptr) *existingRunIdOut = 0;
    auto st = db_.prepare(
        "SELECT id FROM agent_runs WHERE task_id=? AND status='running'"
        " ORDER BY started_at DESC, id DESC LIMIT 1");
    if (st.isFail()) return propagate<int64_t>(st);
    auto& s = st.value();
    if (auto r = s.bind(1, taskId); r.isFail()) {
        return propagate<int64_t>(r);
    }
    auto running = s.step();
    if (running.isFail()) {
        return propagate<int64_t>(running);
    }
    if (running.value()) {
        if (existingRunIdOut != nullptr) {
            auto row = s.currentRow();
            if (row.isOk()) {
                auto idVal = row.value().getInt64("id");
                if (idVal.isOk()) *existingRunIdOut = idVal.value();
            }
        }
        return Result<int64_t>::fail(ErrorCode::AlreadyExists, "任务已在运行");
    }
    return startRun(taskId, triggerSource);   // 锁内 → 与上面的查同样原子
}

Result<void> AgentStore::updateTask(int64_t id, const std::string& name,
                                    const std::string& goal,
                                    const std::string& triggerType,
                                    const std::string& triggerConfig,
                                    const std::string& modelSlot, int maxIterations,
                                    bool allowDestructive,
                                    const std::string& systemPrompt) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    // context_note/auto_note 停写：UPDATE 不触及两列，遗留值保留（删除归 W6）
    auto st = db_.prepare(
        "UPDATE agent_tasks SET name=?,goal=?,trigger_type=?,trigger_config=?,"
        "model_slot=?,max_iterations=?,allow_destructive=?,system_prompt=?,"
        "updated_at=? WHERE id=?");
    if (st.isFail()) return propagate<void>(st);
    auto& s = st.value();
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    auto ok = bindAll(s, name, goal, triggerType, triggerConfig, modelSlot,
                      static_cast<int64_t>(maxIterations),
                      static_cast<int64_t>(allowDestructive ? 1 : 0),
                      systemPrompt, now, id);
    if (ok.isFail()) return propagate<void>(ok);
    auto step = s.step();
    if (step.isFail()) return propagate<void>(step);
    // id 不存在 → fail(NotFound)，不静默 no-op；持锁覆盖 step + sqlite3_changes，计数不被并发插队
    if (sqlite3_changes(db_.handle()) == 0) {
        return Result<void>::fail(ErrorCode::NotFound,
                                  "任务不存在：id=" + std::to_string(id));
    }
    return Result<void>::ok();
}

Result<void> AgentStore::setTaskShowMcpTools(int64_t taskId, bool show) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto task = getTask(taskId);   // 孤儿键会让「删了又建」复用 id 时继承旧偏好
    if (task.isFail()) return propagate<void>(task);
    return core::appconfig::set(db_, showMcpToolsKey(taskId), show ? "1" : "0");
}

Result<bool> AgentStore::getTaskShowMcpTools(int64_t taskId) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto v = core::appconfig::get(db_, showMcpToolsKey(taskId));
    if (v.isFail()) {
        if (v.errorCode() == ErrorCode::NotFound) return Result<bool>::ok(true);
        return propagate<bool>(v);
    }
    return Result<bool>::ok(v.value() != "0");
}

Result<void> AgentStore::setTaskEnabled(int64_t id, bool enabled) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(
        "UPDATE agent_tasks SET enabled=?,updated_at=? WHERE id=?");
    if (st.isFail()) return propagate<void>(st);
    auto& s = st.value();
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    auto ok = bindAll(s, static_cast<int64_t>(enabled ? 1 : 0), now, id);
    if (ok.isFail()) return propagate<void>(ok);
    auto step = s.step();
    if (step.isFail()) return propagate<void>(step);
    // 同 updateTask：id 不存在 → fail(NotFound)
    if (sqlite3_changes(db_.handle()) == 0) {
        return Result<void>::fail(ErrorCode::NotFound,
                                  "任务不存在：id=" + std::to_string(id));
    }
    return Result<void>::ok();
}

// 删任务并清全部运行痕迹：单事务显式 DELETE messages → runs → tasks（顺序子→父，
// 显式删不依赖 FK CASCADE——pragma 状态不属于本层契约）；id 不存在 → NotFound，
// 事务整体 ROLLBACK 前两条 DELETE 一并撤销。全程持 db_ 锁 + 事务内重入同锁
Result<void> AgentStore::deleteTask(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    return db_.transaction([&]() -> Result<void> {
        auto msgStmt = db_.prepare(
            "DELETE FROM agent_messages WHERE run_id IN"
            " (SELECT id FROM agent_runs WHERE task_id=?)");
        if (msgStmt.isFail()) {
            return propagate<void>(msgStmt);
        }
        auto okMsg = bindAll(msgStmt.value(), id);
        if (okMsg.isFail()) {
            return propagate<void>(okMsg);
        }
        auto stepMsg = msgStmt.value().step();
        if (stepMsg.isFail()) {
            return propagate<void>(stepMsg);
        }
        auto runStmt = db_.prepare("DELETE FROM agent_runs WHERE task_id=?");
        if (runStmt.isFail()) {
            return propagate<void>(runStmt);
        }
        auto okRun = bindAll(runStmt.value(), id);
        if (okRun.isFail()) {
            return propagate<void>(okRun);
        }
        auto stepRun = runStmt.value().step();
        if (stepRun.isFail()) {
            return propagate<void>(stepRun);
        }
        auto taskStmt = db_.prepare("DELETE FROM agent_tasks WHERE id=?");
        if (taskStmt.isFail()) {
            return propagate<void>(taskStmt);
        }
        auto okTask = bindAll(taskStmt.value(), id);
        if (okTask.isFail()) {
            return propagate<void>(okTask);
        }
        auto stepTask = taskStmt.value().step();
        if (stepTask.isFail()) {
            return propagate<void>(stepTask);
        }
        // 同 setTaskEnabled：id 不存在 → fail(NotFound)，事务回滚保证三表零变化
        if (sqlite3_changes(db_.handle()) == 0) {
            return Result<void>::fail(ErrorCode::NotFound,
                                      "任务不存在：id=" + std::to_string(id));
        }
        auto erased = core::appconfig::erase(db_, showMcpToolsKey(id));
        if (erased.isFail()) return propagate<void>(erased);
        return Result<void>::ok();
    });
}

Result<void> AgentStore::deleteRun(int64_t runId) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    return db_.transaction([&]() -> Result<void> {
        auto msgStmt = db_.prepare("DELETE FROM agent_messages WHERE run_id=?");
        if (msgStmt.isFail()) return propagate<void>(msgStmt);
        if (auto ok = bindAll(msgStmt.value(), runId); ok.isFail()) {
            return propagate<void>(ok);
        }
        if (auto step = msgStmt.value().step(); step.isFail()) {
            return propagate<void>(step);
        }
        auto runStmt = db_.prepare("DELETE FROM agent_runs WHERE id=?");
        if (runStmt.isFail()) return propagate<void>(runStmt);
        if (auto ok = bindAll(runStmt.value(), runId); ok.isFail()) {
            return propagate<void>(ok);
        }
        if (auto step = runStmt.value().step(); step.isFail()) {
            return propagate<void>(step);
        }
        if (sqlite3_changes(db_.handle()) == 0) {
            return Result<void>::fail(ErrorCode::NotFound,
                                      "执行记录不存在：id=" + std::to_string(runId));
        }
        return Result<void>::ok();
    });
}

Result<void> AgentStore::finishRun(int64_t runId, const std::string& status,
                                   int iterations,
                                   std::optional<int64_t> inputTokens,
                                   std::optional<int64_t> outputTokens,
                                   const std::optional<std::string>& error) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(
        "UPDATE agent_runs SET status=?,ended_at=?,iterations=?,input_tokens=?,"
        "output_tokens=?,error=? WHERE id=?");
    if (st.isFail()) return propagate<void>(st);
    auto& s = st.value();
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    // optional 逐个绑定，nullopt → bind nullptr 表 NULL
    if (auto r = s.bind(1, status); r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = s.bind(2, now); r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = s.bind(3, static_cast<int64_t>(iterations)); r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = inputTokens.has_value() ? s.bind(4, *inputTokens)
                                         : s.bind(4, nullptr);
        r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = outputTokens.has_value() ? s.bind(5, *outputTokens)
                                          : s.bind(5, nullptr);
        r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = error.has_value() ? s.bind(6, *error) : s.bind(6, nullptr);
        r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = s.bind(7, runId); r.isFail()) {
        return propagate<void>(r);
    }
    auto step = s.step();
    if (step.isFail()) return propagate<void>(step);
    return Result<void>::ok();
}

Result<void> AgentStore::appendMessage(int64_t runId, int64_t seq, const std::string& role,
                                       const std::string& contentJson,
                                       const std::optional<std::string>& toolCallId) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(
        "INSERT INTO agent_messages(run_id,seq,role,content_json,tool_call_id,created_at)"
        " VALUES(?,?,?,?,?,?)");
    if (st.isFail()) return propagate<void>(st);
    auto& s = st.value();
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    if (auto r = s.bind(1, runId); r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = s.bind(2, seq); r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = s.bind(3, role); r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = s.bind(4, contentJson); r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = toolCallId.has_value() ? s.bind(5, *toolCallId)
                                        : s.bind(5, nullptr);
        r.isFail()) {
        return propagate<void>(r);
    }
    if (auto r = s.bind(6, now); r.isFail()) {
        return propagate<void>(r);
    }
    auto step = s.step();
    if (step.isFail()) return propagate<void>(step);
    return Result<void>::ok();
}

Result<std::vector<AgentMessageRow>> AgentStore::listMessages(int64_t runId) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(
        "SELECT seq,role,content_json,tool_call_id,created_at"
        " FROM agent_messages WHERE run_id=? ORDER BY seq");
    if (st.isFail()) {
        return propagate<std::vector<AgentMessageRow>>(st);
    }
    auto& s = st.value();
    if (auto r = s.bind(1, runId); r.isFail()) {
        return propagate<std::vector<AgentMessageRow>>(r);
    }
    auto rows = s.fetchAll();
    if (rows.isFail()) {
        return propagate<std::vector<AgentMessageRow>>(rows);
    }
    std::vector<AgentMessageRow> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        AgentMessageRow m;
        if (auto e = rowInt(row, "seq", m.seq)) {
            return Result<std::vector<AgentMessageRow>>::fail(e->first, e->second);
        }
        if (auto e = rowStr(row, "role", m.role)) {
            return Result<std::vector<AgentMessageRow>>::fail(e->first, e->second);
        }
        if (auto e = rowStr(row, "content_json", m.contentJson)) {
            return Result<std::vector<AgentMessageRow>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "created_at", m.createdAt)) {
            return Result<std::vector<AgentMessageRow>>::fail(e->first, e->second);
        }
        if (row.isNull("tool_call_id")) {
            m.toolCallId = std::nullopt;
        } else {
            std::string v;
            if (auto e = rowStr(row, "tool_call_id", v)) {
                return Result<std::vector<AgentMessageRow>>::fail(e->first, e->second);
            }
            m.toolCallId = std::move(v);
        }
        out.push_back(std::move(m));
    }
    return Result<std::vector<AgentMessageRow>>::ok(std::move(out));
}

Result<std::vector<AgentRunRow>> AgentStore::listRuns(int64_t taskId, int limit) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(
        // id DESC 兜底：started_at 秒精度，同秒两 run 并列时 LIMIT 窗口可能返回较旧那条；id 单调故 (started_at, id) 确定
        "SELECT id,task_id,status,started_at,ended_at,iterations,input_tokens,"
        "output_tokens,error,trigger_source FROM agent_runs WHERE task_id=?"
        " ORDER BY started_at DESC, id DESC LIMIT ?");
    if (st.isFail()) {
        return propagate<std::vector<AgentRunRow>>(st);
    }
    auto& s = st.value();
    // LIMIT 以 int64 绑定（bind 只有 int64 整型重载）
    auto ok = bindAll(s, taskId, static_cast<int64_t>(limit));
    if (ok.isFail()) {
        return propagate<std::vector<AgentRunRow>>(ok);
    }
    auto rows = s.fetchAll();
    if (rows.isFail()) {
        return propagate<std::vector<AgentRunRow>>(rows);
    }
    std::vector<AgentRunRow> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        AgentRunRow r;
        int64_t iters = 0;
        if (auto e = rowInt(row, "id", r.id)) {
            return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "task_id", r.taskId)) {
            return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
        }
        if (auto e = rowStr(row, "status", r.status)) {
            return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "started_at", r.startedAt)) {
            return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
        }
        if (row.isNull("ended_at")) {
            r.endedAt = std::nullopt;
        } else {
            int64_t v = 0;
            if (auto e = rowInt(row, "ended_at", v)) {
                return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
            }
            r.endedAt = v;
        }
        if (auto e = rowInt(row, "iterations", iters)) {
            return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
        }
        r.iterations = static_cast<int>(iters);
        if (row.isNull("input_tokens")) {
            r.inputTokens = std::nullopt;
        } else {
            int64_t v = 0;
            if (auto e = rowInt(row, "input_tokens", v)) {
                return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
            }
            r.inputTokens = v;
        }
        if (row.isNull("output_tokens")) {
            r.outputTokens = std::nullopt;
        } else {
            int64_t v = 0;
            if (auto e = rowInt(row, "output_tokens", v)) {
                return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
            }
            r.outputTokens = v;
        }
        if (row.isNull("error")) {
            r.error = std::nullopt;
        } else {
            std::string v;
            if (auto e = rowStr(row, "error", v)) {
                return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
            }
            r.error = std::move(v);
        }
        if (auto e = rowStr(row, "trigger_source", r.triggerSource)) {
            return Result<std::vector<AgentRunRow>>::fail(e->first, e->second);
        }
        out.push_back(std::move(r));
    }
    return Result<std::vector<AgentRunRow>>::ok(std::move(out));
}

// 任务级 run 聚合：COUNT/SUM/MAX 一条 SQL 出全任务，不拉 run 行进内存。
// 时长口径 = 单 run (ended-started) 求和，负差钳 0（与 UI 的 runRowText 同口径），
// running（ended NULL）计 0；last_ended_at = MAX(ended_at)，NULL 自动被 MAX 忽略
Result<std::vector<AgentRunInfoRow>> AgentStore::listRunsFiltered(
    const std::string& status, int64_t sinceSec, int64_t taskId,
    const std::string& triggerType, int limit) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    std::string sql =
        "SELECT r.id,r.task_id,t.name AS task_name,r.status,r.started_at,"
        "r.ended_at,r.iterations,r.error,r.trigger_source FROM agent_runs r "
        "JOIN agent_tasks t ON t.id = r.task_id WHERE 1=1";
    if (status.empty()) {
        // 缺省排除 running：工具调用发生在 running run 内，排除即自指排除
        sql += " AND r.status <> 'running'";
    } else {
        sql += " AND r.status = ?";
    }
    if (sinceSec > 0) sql += " AND r.started_at >= ?";
    if (taskId > 0) sql += " AND r.task_id = ?";
    if (!triggerType.empty()) sql += " AND t.trigger_type = ?";
    // id DESC 兜底同 listRuns：秒精度并列时窗口确定
    sql += " ORDER BY r.started_at DESC, r.id DESC LIMIT ?";
    auto st = db_.prepare(sql);
    if (st.isFail()) {
        return propagate<std::vector<AgentRunInfoRow>>(st);
    }
    auto& s = st.value();
    int idx = 1;
    if (!status.empty()) {
        if (auto r = s.bind(idx, status); r.isFail()) {
            return propagate<std::vector<AgentRunInfoRow>>(r);
        }
        ++idx;
    }
    if (sinceSec > 0) {
        if (auto r = s.bind(idx, sinceSec); r.isFail()) {
            return propagate<std::vector<AgentRunInfoRow>>(r);
        }
        ++idx;
    }
    if (taskId > 0) {
        if (auto r = s.bind(idx, taskId); r.isFail()) {
            return propagate<std::vector<AgentRunInfoRow>>(r);
        }
        ++idx;
    }
    if (!triggerType.empty()) {
        if (auto r = s.bind(idx, triggerType); r.isFail()) {
            return propagate<std::vector<AgentRunInfoRow>>(r);
        }
        ++idx;
    }
    if (auto r = s.bind(idx, static_cast<int64_t>(limit)); r.isFail()) {
        return propagate<std::vector<AgentRunInfoRow>>(r);
    }
    auto rows = s.fetchAll();
    if (rows.isFail()) {
        return propagate<std::vector<AgentRunInfoRow>>(rows);
    }
    std::vector<AgentRunInfoRow> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        AgentRunInfoRow r;
        int64_t iters = 0;
        if (auto e = rowInt(row, "id", r.id)) {
            return Result<std::vector<AgentRunInfoRow>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "task_id", r.taskId)) {
            return Result<std::vector<AgentRunInfoRow>>::fail(e->first, e->second);
        }
        if (auto e = rowStr(row, "task_name", r.taskName)) {
            return Result<std::vector<AgentRunInfoRow>>::fail(e->first, e->second);
        }
        if (auto e = rowStr(row, "status", r.status)) {
            return Result<std::vector<AgentRunInfoRow>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "started_at", r.startedAt)) {
            return Result<std::vector<AgentRunInfoRow>>::fail(e->first, e->second);
        }
        if (row.isNull("ended_at")) {
            r.endedAt = std::nullopt;
        } else {
            int64_t v = 0;
            if (auto e = rowInt(row, "ended_at", v)) {
                return Result<std::vector<AgentRunInfoRow>>::fail(e->first,
                                                                  e->second);
            }
            r.endedAt = v;
        }
        if (auto e = rowInt(row, "iterations", iters)) {
            return Result<std::vector<AgentRunInfoRow>>::fail(e->first, e->second);
        }
        r.iterations = static_cast<int>(iters);
        if (row.isNull("error")) {
            r.error = std::nullopt;
        } else {
            std::string v;
            if (auto e = rowStr(row, "error", v)) {
                return Result<std::vector<AgentRunInfoRow>>::fail(e->first,
                                                                  e->second);
            }
            r.error = v;
        }
        if (auto e = rowStr(row, "trigger_source", r.triggerSource)) {
            return Result<std::vector<AgentRunInfoRow>>::fail(e->first,
                                                              e->second);
        }
        out.push_back(std::move(r));
    }
    return Result<std::vector<AgentRunInfoRow>>::ok(std::move(out));
}

Result<bool> AgentStore::hasRunningRun() {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare("SELECT 1 FROM agent_runs WHERE status='running' LIMIT 1");
    if (st.isFail()) {
        return propagate<bool>(st);
    }
    auto step = st.value().step();
    if (step.isFail()) {
        return propagate<bool>(step);
    }
    return Result<bool>::ok(step.value());
}

Result<std::vector<AgentTaskRunSummary>> AgentStore::listTaskRunSummaries(
    int64_t windowStartSec) {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(
        "SELECT task_id,"
        " COUNT(*) AS total_runs,"
        " SUM(status='completed') AS ok_runs,"
        " SUM(CASE WHEN ended_at IS NULL THEN 0"
        "          WHEN ended_at - started_at > 0 THEN ended_at - started_at"
        "          ELSE 0 END) AS total_seconds,"
        " MAX(ended_at) AS last_ended_at,"
        " SUM(CASE WHEN started_at >= ?1 AND status='completed' THEN 1"
        "          ELSE 0 END) AS ok_runs_7d,"
        " SUM(CASE WHEN started_at >= ?1 AND status IN ('failed','limited')"
        "          THEN 1 ELSE 0 END) AS failed_runs_7d,"
        " SUM(CASE WHEN started_at >= ?1 AND status='limited' THEN 1"
        "          ELSE 0 END) AS limited_runs_7d"
        " FROM agent_runs GROUP BY task_id ORDER BY task_id");
    if (st.isFail()) {
        return propagate<std::vector<AgentTaskRunSummary>>(st);
    }
    // 三个窗口占位绑同一值（?1 复用 = 一处绑定；sqlite 参数序号从 1 起）
    auto& s0 = st.value();
    if (auto r = s0.bind(1, windowStartSec); r.isFail()) {
        return propagate<std::vector<AgentTaskRunSummary>>(r);
    }
    auto rows = s0.fetchAll();
    if (rows.isFail()) {
        return propagate<std::vector<AgentTaskRunSummary>>(rows);
    }
    std::vector<AgentTaskRunSummary> out;
    out.reserve(rows.value().size());
    for (const auto& row : rows.value()) {
        AgentTaskRunSummary s;
        if (auto e = rowInt(row, "task_id", s.taskId)) {
            return Result<std::vector<AgentTaskRunSummary>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "total_runs", s.totalRuns)) {
            return Result<std::vector<AgentTaskRunSummary>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "ok_runs", s.okRuns)) {
            return Result<std::vector<AgentTaskRunSummary>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "total_seconds", s.totalSeconds)) {
            return Result<std::vector<AgentTaskRunSummary>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "ok_runs_7d", s.okRuns7d)) {
            return Result<std::vector<AgentTaskRunSummary>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "failed_runs_7d", s.failedRuns7d)) {
            return Result<std::vector<AgentTaskRunSummary>>::fail(e->first, e->second);
        }
        if (auto e = rowInt(row, "limited_runs_7d", s.limitedRuns7d)) {
            return Result<std::vector<AgentTaskRunSummary>>::fail(e->first, e->second);
        }
        if (row.isNull("last_ended_at")) {
            s.lastEndedAt = std::nullopt;
        } else {
            int64_t v = 0;
            if (auto e = rowInt(row, "last_ended_at", v)) {
                return Result<std::vector<AgentTaskRunSummary>>::fail(e->first,
                                                                      e->second);
            }
            s.lastEndedAt = v;
        }
        out.push_back(std::move(s));
    }
    return Result<std::vector<AgentTaskRunSummary>>::ok(std::move(out));
}

Result<void> AgentStore::sweepStaleRuns() {
    std::lock_guard<std::recursive_mutex> lock(db_.mutex());
    auto st = db_.prepare(
        "UPDATE agent_runs SET status='failed', ended_at=?,"
        " error='应用异常退出（悬挂 run）' WHERE status='running'");
    if (st.isFail()) return propagate<void>(st);
    auto& s = st.value();
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    if (auto r = s.bind(1, now); r.isFail()) {
        return propagate<void>(r);
    }
    auto step = s.step();
    if (step.isFail()) return propagate<void>(step);
    return Result<void>::ok();
}

} // namespace module::agent
