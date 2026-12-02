// 动态任务 MCP 工具（F-3/F-4/F-7）：每个启用的任务自动注册为一条 IMcpTool，
// 改名不换名、description 与 isDestructive 实时读任务行；通过共享上下文的 clear()
// 锁保证 onStop 销毁 store_ 时在途 shared_ptr 调用不悬垂。
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/llm_profile_source.h"
#include "core/mcp_tool.h"
#include "core/result.h"
#include "module_agent/agent_store.h"

namespace module::agent {

// 外部调用执行链注入缝（将动态任务 tools/call 路由至异步执行派发）。
using TaskToolExecuteFn = std::function<core::Result<core::mcp::ToolResult>(
    int64_t taskId, const std::string& argumentsJson)>;

inline constexpr const char* kTaskToolInputSchemaJson =
    R"({"type":"object","properties":{"input":{"type":"string","description":"本次运行的附加指令（可选，追加到任务目标之后）"}},"required":[]})";

inline constexpr const char* kTaskStatusToolName = "agent_task_status";

inline constexpr const char* kTaskStatusInputSchemaJson =
    R"({"type":"object","properties":{"task_id":{"type":"integer","description":"要查询的 MCP 任务 ID"}},"required":["task_id"]})";

// 命名契约：task_<id>_<sanitized>；非 [-A-Za-z0-9_] 替换为 _、压缩连续 _、
// 去首尾 _、截断至 64 字节；空段（如纯中文名）降级为 task_<id>。
std::string taskToolName(int64_t taskId, const std::string& taskName);

// 实时描述：任务名 + goal 按 UTF-8 码点截断至 200 字 + 轮询引导。
std::string formatTaskToolDescription(const AgentTaskRow& task);

// LLM 端点配置可用性判定（与 DirectLlmClient 前置校验同口径：存在激活 profile 且
// baseUrl / apiKeyPlain 均非空），供外部调用 execute 与 UI 共用。
bool llmEndpointConfigured(core::LlmProfileSource* profileSource);

// 跨线程共享上下文：AgentTaskTool 被注册表与在途调用 shared_ptr 持有，
// AgentModule::onStop/析构在收线程前调 clear()：注销工具 + 置空上下文指针，
// 与 execute 的 ctx_->mu 互斥（在途调用不摸已拆的模块）。
struct TaskToolContext {
    std::mutex mu;
    AgentStore* store = nullptr;
    TaskToolExecuteFn executeFn;
};

class AgentTaskTool final : public core::mcp::IMcpTool {
public:
    AgentTaskTool(int64_t taskId, std::string registeredName,
                  std::shared_ptr<TaskToolContext> ctx);

    std::string name() const override;
    std::string description() const override;
    std::string inputSchemaJson() const override;
    core::Result<core::mcp::ToolResult> execute(
        const std::string& argumentsJson) override;
    bool isDestructive() const override;

    int64_t taskId() const { return taskId_; }

private:
    int64_t taskId_;
    std::string registeredName_;
    std::shared_ptr<TaskToolContext> ctx_;
};

// 伴随只读查询工具 agent_task_status（F-6）：按 task_id 查最近一次运行状态、迭代数、
// Token 用量、错误摘要与 trigger_source；无记录/不存在均返回明确 isError。
class AgentTaskStatusTool final : public core::mcp::IMcpTool {
public:
    explicit AgentTaskStatusTool(std::shared_ptr<TaskToolContext> ctx);

    std::string name() const override;
    std::string description() const override;
    std::string inputSchemaJson() const override;
    core::Result<core::mcp::ToolResult> execute(
        const std::string& argumentsJson) override;
    bool isDestructive() const override { return false; }

private:
    std::shared_ptr<TaskToolContext> ctx_;
};

// 任务动态工具注册表管理器：与目标 McpToolRegistry（生产为 globalMcpTools()）同步。
// 单锁保护 taskId → registeredName 映射；改名不换名、不重注册。
class AgentTaskToolRegistry {
public:
    explicit AgentTaskToolRegistry(
        AgentStore& store,
        core::mcp::McpToolRegistry& target = core::mcp::globalMcpTools(),
        TaskToolExecuteFn executeFn = {});
    ~AgentTaskToolRegistry();

    AgentTaskToolRegistry(const AgentTaskToolRegistry&) = delete;
    AgentTaskToolRegistry& operator=(const AgentTaskToolRegistry&) = delete;

    // 幂等全量扫表同步（onStart 启动扫描或删任务失败恢复时调用）。
    void syncAll();
    // 用已加载的任务列表快照同步（免重复查库，供 refreshData 捕获调度自动停用 / 库导入）。
    void syncFromTasks(const std::vector<AgentTaskRow>& tasks);

    // 单任务注册/注销：enabled=false 视为注销；已注册任务幂等跳过（改名不换名）。
    void registerTask(const AgentTaskRow& task);
    void unregisterTask(int64_t taskId);

    // 查当前已注册的对外工具名（未注册返回空串）；UI 暴露徽章直读此真源。
    std::string registeredName(int64_t taskId) const;

    // 供外部执行链接入或测试替换执行回调。
    void setExecuteFn(TaskToolExecuteFn fn);

    // 注销全部已注册任务工具并断开 store 引用（onStop 在 store_.reset() 前必调）。
    void clear();

private:
    void ensureStatusToolLocked();
    void registerTaskLocked(const AgentTaskRow& task);
    void unregisterTaskLocked(int64_t taskId);

    AgentStore& store_;
    core::mcp::McpToolRegistry& target_;
    std::shared_ptr<TaskToolContext> ctx_;
    mutable std::mutex mu_;
    bool statusToolRegistered_ = false;
    std::map<int64_t, std::string> registered_;
};

}  // namespace module::agent
