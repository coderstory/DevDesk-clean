// 智能体落库层：agent_tasks / agent_runs / agent_messages 三表 CRUD + 悬挂 run 清扫，
// 是 AgentLoop / AgentModule 唯一的持久化口
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "core/sqlite_db.h"

namespace module::agent {

using core::Result;

struct AgentTaskRow {
    int64_t id = 0;
    std::string name, goal, triggerType, triggerConfig, modelSlot;
    int maxIterations = 10;
    bool allowDestructive = false;
    bool enabled = true;
    std::string systemPrompt;
};
struct AgentRunRow {
    int64_t id = 0, taskId = 0;
    std::string status;                 // running/completed/failed/limited/cancelled
    int64_t startedAt = 0;
    std::optional<int64_t> endedAt;
    int iterations = 0;
    std::optional<int64_t> inputTokens, outputTokens;
    std::optional<std::string> error;
    std::string triggerSource;          // manual/mcp_call/schedule/once/event
};
struct AgentMessageRow {
    int64_t seq = 0;
    std::string role, contentJson;
    std::optional<std::string> toolCallId;
    int64_t createdAt = 0;   // agent_messages.created_at（NOT NULL；appendMessage 已写列，
                             // 无迁移；旧库异常行读 0 → 消息头时间显示「—」）
};
// 任务级 run 聚合（详情弹窗摘要三卡）：一条 GROUP BY 出全部任务，无 run 的任务不在结果里
struct AgentTaskRunSummary {
    int64_t taskId = 0;
    int64_t totalRuns = 0;                 // 含 running/cancelled/limited
    int64_t okRuns = 0;                    // 仅 status='completed'
    int64_t totalSeconds = 0;              // Σ 单 run 时长（ended-started，负差钳 0，running 计 0）
    std::optional<int64_t> lastEndedAt;    // MAX(ended_at)；全部未结束 → nullopt
    // 近 7 天窗口（started_at >= windowStartSec；D9 口径：成功=completed，
    // 失败=failed+limited，limited 另给子计数；cancelled/running 不计入）
    int64_t okRuns7d = 0;
    int64_t failedRuns7d = 0;
    int64_t limitedRuns7d = 0;             // failedRuns7d 的子集
};

// agent.runs 工具的运行行（need 219 F-02）：JOIN agent_tasks 带任务名；
// status 缺省排除 running = 自指排除在 store 查询层落地
struct AgentRunInfoRow {
    int64_t id = 0, taskId = 0;
    std::string taskName, status;
    int64_t startedAt = 0;
    std::optional<int64_t> endedAt;
    int iterations = 0;
    std::optional<std::string> error;
    std::string triggerSource;
};

class AgentStore {
public:
    explicit AgentStore(core::data::SqliteDb& db);
    // triggerConfig 尾参默认空串；createTask 是「建任务」唯一入口，cron 只经它/updateTask 写入
    Result<int64_t> createTask(const std::string& name, const std::string& goal,
                               const std::string& triggerType,
                               const std::string& modelSlot,
                               int maxIterations, bool allowDestructive,
                               const std::string& triggerConfig = "",
                               const std::string& systemPrompt = "");
    Result<std::vector<AgentTaskRow>> listTasks();
    Result<AgentTaskRow> getTask(int64_t id);                    // 不存在 → NotFound
    // 任务的唯一「同 task 不并发」闸：锁内查 running 再插 = 原子；已有 running → fail(AlreadyExists) 且不落行
    Result<int64_t> startRunExclusive(int64_t taskId,
                                      const std::string& triggerSource = "manual");
    // 同上，但在撞闸（AlreadyExists）时把已在跑的 runId 原子回传给调用方（供外部调用附带提示）
    Result<int64_t> startRunExclusiveWithExisting(int64_t taskId,
                                                  const std::string& triggerSource,
                                                  int64_t* existingRunIdOut);
    Result<int64_t> startRun(int64_t taskId,
                             const std::string& triggerSource = "manual");  // INSERT status='running'
    // 八列覆盖 + updated_at；enabled 归 setTaskEnabled（两动作互不覆盖）；id 不存在 →
    // NotFound。context_note/auto_note 停写（遗留值保留，列删除归 W6）
    Result<void> updateTask(int64_t id, const std::string& name, const std::string& goal,
                            const std::string& triggerType,
                            const std::string& triggerConfig,
                            const std::string& modelSlot, int maxIterations,
                            bool allowDestructive,
                            const std::string& systemPrompt = "");
    Result<void> setTaskEnabled(int64_t id, bool enabled);   // 不存在 → NotFound
    // 池428 显示 MCP 工具列表开关：落 app_config（只影响详情页一块展示，不必动 agent_tasks
    // 迁移白名单）；缺键 = 默认开（既有行为即显示）
    Result<void> setTaskShowMcpTools(int64_t taskId, bool show);   // 不存在 → NotFound
    Result<bool> getTaskShowMcpTools(int64_t taskId);              // 缺键 → true
    // 删任务并清全部运行痕迹：单事务三条显式 DELETE（messages 按 runs 子查询 → runs →
    // tasks），不把级联押在 FK CASCADE 的 pragma 状态上；id 不存在 → NotFound 且三表零变化
    Result<void> deleteTask(int64_t id);
    // 删一条执行记录及其消息（同 deleteTask 的显式 DELETE 口径）；id 不存在 → NotFound。
    // 在跑 run 的拦截不在这里：调用方（AgentModule）按 ActiveRun 判定
    Result<void> deleteRun(int64_t runId);
    Result<void> finishRun(int64_t runId, const std::string& status,
                           int iterations,
                           std::optional<int64_t> inputTokens,
                           std::optional<int64_t> outputTokens,
                           const std::optional<std::string>& error);
    Result<void> appendMessage(int64_t runId, int64_t seq, const std::string& role,
                               const std::string& contentJson,
                               const std::optional<std::string>& toolCallId);
    Result<std::vector<AgentMessageRow>> listMessages(int64_t runId);   // ORDER BY seq
    Result<std::vector<AgentRunRow>> listRuns(int64_t taskId, int limit);
    // 过滤查询运行历史（agent.runs 工具取数口，need 219 F-02）：status 空串=
    // 排除 running（自指排除）；sinceSec>0 = started_at >= since；taskId>0/
    // triggerType 非空按任务过滤。started_at 倒序。
    Result<std::vector<AgentRunInfoRow>> listRunsFiltered(
        const std::string& status, int64_t sinceSec, int64_t taskId,
        const std::string& triggerType, int limit);
    // 库内是否存在 running run（EXISTS 语义，单条 SELECT 不拉行）：pollRunEnd 三守卫
    // 全假时冷启动兜底的唯一探测口——外部直写库插入的 running run 只能靠它发现
    Result<bool> hasRunningRun();
    // 任务级 run 聚合（COUNT/SUM 一条 SQL，不拉全表进内存）；配合 writeVersion 做 UI 侧
    // 缓存。windowStartSec = 近 7 天窗口起点（started_at >= 窗口才算 7d 三字段），
    // 三个窗口占位绑定同一值（bindAll 只支持位置参数）
    Result<std::vector<AgentTaskRunSummary>> listTaskRunSummaries(
        int64_t windowStartSec);
    Result<void> sweepStaleRuns();   // running → failed('应用异常退出（悬挂 run）')
    // UI 侧 version 缓存判脏（读侧 acquire load，无锁不查库；透传 db_ 的写版本号）
    uint64_t writeVersion() const { return db_.writeVersion(); }
private:
    core::data::SqliteDb& db_;
};
} // namespace module::agent
