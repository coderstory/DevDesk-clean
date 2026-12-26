// 池工具通道（一次性 python stdio JSON-RPC）+ 错误分层/映射（方案卡 §4.4/§5）。
#pragma once

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "core/result.h"
#include "platform/json.h"
#include "platform/process_runner.h"

namespace module::pool {

enum class ErrorCategory {
    None,
    LocalDirMissing,
    LocalDbMissing,
    LocalNoPermission,
    PythonMissing,
    PluginToolMissing,
    ProbeTimeout,
    ReadTimeout,
    WriteTimeout,
    ReadonlyRejected,
    DbMissingDegraded,
    DbNotInitialized,
    DbVersionMismatch,
    DbTooOld,
    DbNewerThanPlugin,
    IterationRequired,
    IterationExpired,
    ToolStartupFailed,
    ProcessError,
    ProtocolError,
    ToolResultError,
};

enum class ErrorScene {
    FirstOpen,     // 首次打开 / 恢复
    OpenedRead,    // 项目已打开运行中读
    OpenedRefresh, // 已打开项目刷新 / 重试（探测失败走降级）
    RefreshFailed, // 刷新失败（已打开、非探测失败）
    Switch,        // 切换项目
    Write,         // 表单提交
    IdDirect,      // 按 id 直达
};

enum class ErrorKey {
    None,
    LocalDirMissing,
    LocalDbMissing,
    LocalNoPermission,
    PythonMissing,
    PluginToolMissing,
    ProbeTimeout,
    ReadTimeout,
    WriteTimeout,
    ReadonlyRejected,
    DbMissingDegraded,
    DbNotInitialized,
    DbVersionMismatch,
    DbTooOld,
    DbNewerThanPlugin,
    IterationRequired,
    IterationExpired,
    SwitchFailed,
    FirstOpenFailed,
    RefreshFailed,
    EntryNotFound,
    OtherRead,
    OtherWrite,
};

struct ErrorParams {
    std::string projectName;
    std::string targetName;
    int64_t needId = 0;
    std::string iterationName;
    std::string iterationEnd;
    std::string raw;
    std::string diagnostic;
};

struct ErrorView {
    ErrorKey key = ErrorKey::None;
    const char* prdAnchor = "";
    const char* carrier = "";          // emptyErrorBar / pageErrorBar / contentError / formErrorBar / detailError
    const char* action = "";           // 主操作按钮文案；空 = 无
    const char* secondaryAction = "";  // 次操作（切换失败 [取消]）
    std::string primary;
    std::string guide;
    bool closeable = true;
};

// 错误码/分类 → PRD §7 文案与载体（纯函数，单测覆盖）。
ErrorView mapError(ErrorCategory category, ErrorScene scene, const ErrorParams& params = {});

enum class TimeoutClass { Probe, Read, Write };
long timeoutMsFor(TimeoutClass cls);

struct PoolRuntime {
    std::vector<std::string> pythonArgv;
    std::string mcpScriptAbs;
};

struct ToolReply {
    platform::json::JsonValue payload;
    std::string warning;
};

struct ToolError {
    ErrorCategory category = ErrorCategory::None;
    std::string raw;
    std::string diagnostic;
};

struct CallResult {
    bool ok = false;
    ToolReply reply;
    ToolError error;
};

// ---- 插件目录发现（R-41：omp 布局 + 9 文件闭包）----
const std::vector<std::string>& pluginClosureFiles();  // 相对插件根：tools/pool_*.py
bool hasPluginClosure(const std::filesystem::path& pluginDir, std::string* missing = nullptr);

struct PluginDirResult {
    bool ok = false;
    std::string pluginDir;
    std::string mcpScriptAbs;
    std::string diagnostic;
};
PluginDirResult discoverPluginDirIn(const std::string& homeDir);
PluginDirResult discoverPluginDir();  // homeDir = platform::terminal::homeDir()

// ---- Python 探测（2s + 同候选 4s 单次重试）----
struct ProbeOutcome {
    ErrorCategory category = ErrorCategory::None;
    std::vector<std::string> pythonArgv;
    std::string diagnostic;
    bool ok() const { return category == ErrorCategory::None; }
};
ProbeOutcome probePython(platform::ProcessRunner runner,
                         const std::vector<std::vector<std::string>>& candidates);

class PoolToolClient {
public:
    PoolToolClient(platform::ProcessRunner runner, std::string absPoolDb);

    void setRuntime(PoolRuntime runtime);
    const PoolRuntime& runtime() const { return runtime_; }

    // 一次工具调用（串行化：任意时刻至多 1 个子进程）。
    CallResult call(const std::string& tool, const platform::json::JsonValue& args,
                    TimeoutClass cls);

    static std::string bootstrapCode();
    static std::vector<std::string> buildArgv(const PoolRuntime& runtime,
                                              const std::string& absPoolDb);
    static std::string buildStdin(const std::string& tool, const platform::json::JsonValue& args);

private:
    platform::ProcessRunner runner_;
    std::string poolDbAbs_;
    PoolRuntime runtime_;
    std::mutex mu_;
};

} // namespace module::pool