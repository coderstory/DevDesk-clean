#include "module_agent/agent_task_tools.h"

#include <cmath>
#include <set>
#include <utility>

#include "core/logging.h"
#include "platform/json.h"

namespace module::agent {
namespace {

constexpr std::size_t kMaxSlugBytes = 64;
constexpr std::size_t kMaxGoalChars = 200;

bool isSlugChar(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
}

// 按 UTF-8 码点截断，避免拆断多字节字符；超长时追加省略号。
std::string truncateUtf8Chars(const std::string& text, std::size_t maxChars) {
    std::size_t chars = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        if (chars == maxChars) {
            return text.substr(0, i) + "…";
        }
        const unsigned char b = static_cast<unsigned char>(text[i]);
        std::size_t step = 1;
        if ((b & 0xE0) == 0xC0) step = 2;
        else if ((b & 0xF0) == 0xE0) step = 3;
        else if ((b & 0xF8) == 0xF0) step = 4;
        if (i + step > text.size()) break;
        i += step;
        ++chars;
    }
    return text;
}

std::string sanitizeSlug(const std::string& taskName) {
    std::string out;
    out.reserve(taskName.size());
    bool prevUnderscore = false;
    for (char raw : taskName) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (isSlugChar(c)) {
            if (c == '_') {
                if (!prevUnderscore && !out.empty()) {
                    out.push_back('_');
                    prevUnderscore = true;
                }
            } else {
                out.push_back(static_cast<char>(c));
                prevUnderscore = false;
            }
        } else if (!prevUnderscore && !out.empty()) {
            out.push_back('_');
            prevUnderscore = true;
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.size() > kMaxSlugBytes) {
        out.resize(kMaxSlugBytes);
        while (!out.empty() && out.back() == '_') out.pop_back();
    }
    return out;
}

}  // namespace

std::string taskToolName(int64_t taskId, const std::string& taskName) {
    const std::string base = "task_" + std::to_string(taskId);
    const std::string slug = sanitizeSlug(taskName);
    return slug.empty() ? base : (base + "_" + slug);
}

std::string formatTaskToolDescription(const AgentTaskRow& task) {
    return "MCP 任务：" + task.name + "——" +
           truncateUtf8Chars(task.goal, kMaxGoalChars) +
           "。调用即启动一次运行，用 agent_task_status 查询进度";
}

bool llmEndpointConfigured(core::LlmProfileSource* profileSource) {
    if (profileSource == nullptr) return false;
    auto prof = profileSource->currentProfile();
    if (prof.isFail()) return false;
    return !prof.value().baseUrl.empty() && !prof.value().apiKeyPlain.empty();
}

AgentTaskTool::AgentTaskTool(int64_t taskId, std::string registeredName,
                             std::shared_ptr<TaskToolContext> ctx)
    : taskId_(taskId),
      registeredName_(std::move(registeredName)),
      ctx_(std::move(ctx)) {}

std::string AgentTaskTool::name() const {
    return registeredName_;
}

std::string AgentTaskTool::description() const {
    std::lock_guard<std::mutex> lock(ctx_->mu);
    if (ctx_->store == nullptr) {
        return "MCP 任务 #" + std::to_string(taskId_);
    }
    auto row = ctx_->store->getTask(taskId_);
    if (row.isFail()) {
        return "MCP 任务 #" + std::to_string(taskId_);
    }
    return formatTaskToolDescription(row.value());
}

std::string AgentTaskTool::inputSchemaJson() const {
    return kTaskToolInputSchemaJson;
}

bool AgentTaskTool::isDestructive() const {
    std::lock_guard<std::mutex> lock(ctx_->mu);
    if (ctx_->store == nullptr) return false;
    auto row = ctx_->store->getTask(taskId_);
    if (row.isFail()) return false;
    return row.value().allowDestructive;
}

core::Result<core::mcp::ToolResult> AgentTaskTool::execute(
    const std::string& argumentsJson) {
    TaskToolExecuteFn fn;
    {
        std::lock_guard<std::mutex> lock(ctx_->mu);
        if (ctx_->store == nullptr) {
            return core::Result<core::mcp::ToolResult>::ok(
                core::mcp::ToolResult{true, "任务已停用或服务已停止"});
        }
        auto row = ctx_->store->getTask(taskId_);
        if (row.isFail()) {
            const std::string msg =
                row.errorCode() == core::ErrorCode::NotFound
                    ? "任务不存在"
                    : ("读取任务失败：" + row.errorMessage());
            return core::Result<core::mcp::ToolResult>::ok(
                core::mcp::ToolResult{true, msg});
        }
        if (!row.value().enabled) {
            return core::Result<core::mcp::ToolResult>::ok(
                core::mcp::ToolResult{true, "任务已停用"});
        }
    }
    // 锁内整段调用（P2）：executeFn 捕获 AgentModule this——teardown 期
    // clear()/onStop 与本调用经 ctx_->mu 互斥，模块析构被挡在锁外；
    // shared_ptr 保活只救 ctx 救不了模块，出锁调用就是 use-after-free 窗口
    {
        std::lock_guard<std::mutex> execLock(ctx_->mu);
        if (ctx_->executeFn) {
            return ctx_->executeFn(taskId_, argumentsJson);
        }
    }
    return core::Result<core::mcp::ToolResult>::ok(
        core::mcp::ToolResult{true, "任务执行服务未就绪"});
}

AgentTaskStatusTool::AgentTaskStatusTool(std::shared_ptr<TaskToolContext> ctx)
    : ctx_(std::move(ctx)) {}

std::string AgentTaskStatusTool::name() const {
    return kTaskStatusToolName;
}

std::string AgentTaskStatusTool::description() const {
    return "查询指定 MCP 任务最近一次运行的状态、迭代数、Token 用量、错误摘要与触发来源（只读）";
}

std::string AgentTaskStatusTool::inputSchemaJson() const {
    return kTaskStatusInputSchemaJson;
}

core::Result<core::mcp::ToolResult> AgentTaskStatusTool::execute(
    const std::string& argumentsJson) {
    using core::mcp::ToolResult;
    namespace pj = platform::json;

    auto parsed = pj::parse(argumentsJson.empty() ? "{}" : argumentsJson);
    if (parsed.isFail() || !parsed.value().isObject()) {
        return core::Result<ToolResult>::ok(
            ToolResult{true, "参数解析失败：arguments 必须为 JSON 对象"});
    }
    const pj::JsonValue idVal = parsed.value().asObject().get("task_id");
    if (!idVal.isNumber()) {
        return core::Result<ToolResult>::ok(
            ToolResult{true, "参数 task_id 必须为正整数"});
    }
    const double d = idVal.asDouble();
    const int64_t taskId = idVal.asInt();
    if (!std::isfinite(d) || d != static_cast<double>(taskId) || taskId <= 0) {
        return core::Result<ToolResult>::ok(
            ToolResult{true, "参数 task_id 必须为正整数"});
    }

    AgentTaskRow task;
    AgentRunRow latestRun;
    {
        std::lock_guard<std::mutex> lock(ctx_->mu);
        if (ctx_->store == nullptr) {
            return core::Result<ToolResult>::ok(
                ToolResult{true, "任务服务已停止"});
        }
        auto taskR = ctx_->store->getTask(taskId);
        if (taskR.isFail()) {
            const std::string msg =
                taskR.errorCode() == core::ErrorCode::NotFound
                    ? ("任务不存在：id=" + std::to_string(taskId))
                    : ("读取任务失败：" + taskR.errorMessage());
            return core::Result<ToolResult>::ok(ToolResult{true, msg});
        }
        task = std::move(taskR.value());
        auto runsR = ctx_->store->listRuns(taskId, 1);
        if (runsR.isFail()) {
            return core::Result<ToolResult>::ok(
                ToolResult{true, "读取运行记录失败：" + runsR.errorMessage()});
        }
        if (runsR.value().empty()) {
            return core::Result<ToolResult>::ok(
                ToolResult{true, "该任务尚无运行记录"});
        }
        latestRun = std::move(runsR.value().front());
    }

    pj::JsonObject out;
    out.set("task_id", pj::makeInt(task.id));
    out.set("task_name", pj::makeString(task.name));
    out.set("run_id", pj::makeInt(latestRun.id));
    out.set("status", pj::makeString(latestRun.status));
    out.set("started_at", pj::makeInt(latestRun.startedAt));
    out.set("ended_at", latestRun.endedAt.has_value()
                            ? pj::JsonValue(latestRun.endedAt.value())
                            : pj::JsonValue(nullptr));
    out.set("iterations", pj::makeInt(static_cast<int64_t>(latestRun.iterations)));
    out.set("input_tokens", latestRun.inputTokens.has_value()
                                ? pj::JsonValue(latestRun.inputTokens.value())
                                : pj::JsonValue(nullptr));
    out.set("output_tokens", latestRun.outputTokens.has_value()
                                 ? pj::JsonValue(latestRun.outputTokens.value())
                                 : pj::JsonValue(nullptr));
    out.set("error", latestRun.error.has_value()
                         ? pj::JsonValue(latestRun.error.value())
                         : pj::JsonValue(nullptr));
    out.set("trigger_source", pj::makeString(latestRun.triggerSource));

    auto text = pj::stringify(pj::JsonValue(std::move(out)));
    if (text.isFail()) {
        return core::Result<ToolResult>::fail(
            core::ErrorCode::Internal,
            "任务状态序列化失败：" + text.errorMessage());
    }
    return core::Result<ToolResult>::ok(ToolResult{false, text.value()});
}

AgentTaskToolRegistry::AgentTaskToolRegistry(
    AgentStore& store, core::mcp::McpToolRegistry& target,
    TaskToolExecuteFn executeFn)
    : store_(store),
      target_(target),
      ctx_(std::make_shared<TaskToolContext>()) {
    ctx_->store = &store_;
    ctx_->executeFn = std::move(executeFn);
    std::lock_guard<std::mutex> lock(mu_);
    ensureStatusToolLocked();
}

AgentTaskToolRegistry::~AgentTaskToolRegistry() {
    clear();
}

void AgentTaskToolRegistry::syncAll() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        ensureStatusToolLocked();
    }
    auto tasks = store_.listTasks();
    if (tasks.isFail()) {
        LOG_WARN("Agent: 动态任务工具扫描读库失败: " + tasks.errorMessage());
        return;
    }
    syncFromTasks(tasks.value());
}

void AgentTaskToolRegistry::syncFromTasks(
    const std::vector<AgentTaskRow>& tasks) {
    std::lock_guard<std::mutex> lock(mu_);
    std::set<int64_t> seenEnabled;
    for (const auto& t : tasks) {
        if (t.enabled) {
            seenEnabled.insert(t.id);
            registerTaskLocked(t);
        } else {
            unregisterTaskLocked(t.id);
        }
    }
    for (auto it = registered_.begin(); it != registered_.end();) {
        if (seenEnabled.count(it->first) == 0) {
            target_.unregisterTool(it->second);
            it = registered_.erase(it);
        } else {
            ++it;
        }
    }
}

void AgentTaskToolRegistry::registerTask(const AgentTaskRow& task) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!task.enabled) {
        unregisterTaskLocked(task.id);
        return;
    }
    registerTaskLocked(task);
}

void AgentTaskToolRegistry::unregisterTask(int64_t taskId) {
    std::lock_guard<std::mutex> lock(mu_);
    unregisterTaskLocked(taskId);
}

std::string AgentTaskToolRegistry::registeredName(int64_t taskId) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = registered_.find(taskId);
    return it == registered_.end() ? std::string() : it->second;
}

void AgentTaskToolRegistry::setExecuteFn(TaskToolExecuteFn fn) {
    std::lock_guard<std::mutex> lock(ctx_->mu);
    ctx_->executeFn = std::move(fn);
}

void AgentTaskToolRegistry::clear() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& [taskId, name] : registered_) {
            (void)taskId;
            target_.unregisterTool(name);
        }
        registered_.clear();
        if (statusToolRegistered_) {
            target_.unregisterTool(kTaskStatusToolName);
            statusToolRegistered_ = false;
        }
    }
    std::lock_guard<std::mutex> ctxLock(ctx_->mu);
    ctx_->store = nullptr;
    ctx_->executeFn = {};
}

void AgentTaskToolRegistry::ensureStatusToolLocked() {
    if (statusToolRegistered_) return;
    auto tool = std::make_shared<AgentTaskStatusTool>(ctx_);
    auto r = target_.registerTool(tool);
    if (r.isFail()) {
        target_.unregisterTool(kTaskStatusToolName);
        r = target_.registerTool(tool);
        if (r.isFail()) {
            LOG_ERROR("Agent: agent_task_status 注册失败: " + r.errorMessage());
            return;
        }
    }
    statusToolRegistered_ = true;
}

void AgentTaskToolRegistry::registerTaskLocked(const AgentTaskRow& task) {
    if (registered_.find(task.id) != registered_.end()) {
        return;  // 幂等且改名不换名：已注册任务沿用原工具名
    }
    const std::string name = taskToolName(task.id, task.name);
    auto tool = std::make_shared<AgentTaskTool>(task.id, name, ctx_);
    auto r = target_.registerTool(tool);
    if (r.isFail()) {
        // 目标注册表可能残留上次未清理的同名实例：注销后重试一次保幂等
        target_.unregisterTool(name);
        r = target_.registerTool(tool);
        if (r.isFail()) {
            LOG_ERROR("Agent: 动态任务工具注册失败（" + name +
                      "）: " + r.errorMessage());
            return;
        }
    }
    registered_.emplace(task.id, name);
}

void AgentTaskToolRegistry::unregisterTaskLocked(int64_t taskId) {
    auto it = registered_.find(taskId);
    if (it == registered_.end()) return;
    target_.unregisterTool(it->second);
    registered_.erase(it);
}

}  // namespace module::agent
