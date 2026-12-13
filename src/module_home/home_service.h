// Home 仪表盘数据服务：只依赖 core::data::SqliteDb，不依赖任何 module_*（查询的表
// 都是 core::schema 定义的稳定 schema，可独立只读查询）。
#pragma once

#include "core/result.h"
#include "core/sqlite_db.h"

#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <vector>

namespace module::home {


// 最近一次成功调用的速率快照。hasValue=false 三种来源（UI 一律走空态 "--"）：
// 无成功调用 / latency_ms <= 0（无法算速率）/ 查询失败（错误经 Result 单独回传）。
struct LastCallRate {
    bool hasValue = false;
    double tps = 0.0;         // tok/s（仅 hasValue 时有效）
    int64_t outputTokens = 0; // 该次调用的输出 token
    int64_t latencyMs = 0;    // 该次调用的接口耗时
    std::time_t startedAt = 0;
};

struct DashboardStats {
    int64_t todayNotes = 0;     // 今日笔记（markdown_index 当天有 mtime）
    int64_t pendingTodos = 0;   // 待办任务（待办/进行中列内未完成数；历史进行中列靠 kind 空+标题识别，H20 补 doing 后不再依赖标题；自定义列不计）
    int64_t overdueTodos = 0;   // 逾期任务（due_at < now 且未完成）
    int64_t todayApiCalls = 0;  // API 调用（claude_call_logs 当天条数）
};

// 本地时区某时刻所在日的 00:00 epoch 秒（"今日"的统一起点）
int64_t startOfDayEpoch(std::time_t t);

// 速率格式：0→"0"，<100 保留 1 位小数，>=100 整数。
// 仅实时速率（2s 窗口，sparkline 数据源）在用，勿当死代码删。
std::string formatRateTps(double tps);

class HomeService {
public:
    explicit HomeService(core::data::SqliteDb& db);

    // 聚合查询：任一子查询失败 → 整体 fail。recentNoteLimit 保留签名兼容既有调用点
    // （recentNotes 死取数已删，bug658⑤；参数不再消费）。
    core::Result<DashboardStats> getStats(int recentNoteLimit = 5);

    // 最近一次成功调用的速率：按 started_at DESC, id DESC 取首条「2xx 且
    // output_tokens > 0」；速率单源 core/call_rate.h。无此行 → hasValue=false（非错误）。
    core::Result<LastCallRate> getLastCallRate();

    // need365：工作区是否完全无数据（笔记 / 待办 / Claude 配置三张主表全空）。
    // 判据用「全表计数」而非首页「今日」口径——昨天建的笔记同样是「有数据」。
    core::Result<bool> isWorkspaceEmpty();

private:
    core::data::SqliteDb& db_;

    // 单值 COUNT 查询（sql 须形如 "SELECT COUNT(*) AS n ..."）；boundValue 有值则绑定第 1 个占位符。
    core::Result<int64_t> countBySql(
        const char* sql, std::optional<int64_t> boundValue = std::nullopt);

    // 四个统计 COUNT 一次取回（todayStart 绑 3 个占位符）；失败整体 fail。
    struct Counts {
        int64_t todayNotes = 0;
        int64_t pendingTodos = 0;
        int64_t overdueTodos = 0;
        int64_t todayApiCalls = 0;
    };
    core::Result<Counts> countStats(int64_t todayStart);
};

} // namespace module::home
