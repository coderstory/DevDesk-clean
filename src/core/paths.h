#pragma once

#include <filesystem>
#include <string>

#include "result.h"

namespace core::paths {

// 应用数据唯一根：macOS/Linux ~/DevDesk/、Windows %USERPROFILE%/DevDesk/，DEVDESK_DATA_ROOT 非空则用；
// 刻意不用系统默认隐藏位置（数据要默认可见，笔记目录要进 git）。全部应用数据路径经此派生，
// 例外：executableDir 与 claudeSettingsFile 不随数据根迁移（见各自注释）
std::filesystem::path appDataDir();

// 平台默认数据根（paths_*.cpp 实现），非业务入口——业务走 appDataDir()；供回落与测试对照
std::filesystem::path platformDefaultAppDataDir();

// 当前可执行文件所在目录（随包资源解析用），只返回目录不含文件名，不做存在性保证。
// 失败返回空 path——绝不拿 cwd 冒充；调用方须判空跳过（空路径拼接会退化成相对 cwd）
std::filesystem::path executableDir();

// SQLite 数据库文件
std::filesystem::path sqliteDbFile();

// 数据根内置的 .gitignore：db/-wal 有凭据页（WAL 默认 0644），防 `git add .` 误提交；
// 与 file_perms.h 两道互补闸（防误提交 / 防同机他人直读）。路径可经 DEVDESK_GITIGNORE_PATH 覆盖
std::filesystem::path dataRootGitignoreFile();

// 在数据根写入/校正 .gitignore：幂等追加，只补缺失必需项，齐全时一字节不动，绝不覆盖用户规则。
// 写失败返回 Result（调用方记日志不阻断启动）
core::Result<void> ensureDataRootGitignore();

// Markdown 笔记根目录。覆盖优先级：DEVDESK_NOTES_DIR > DEVDESK_DATA_ROOT（<根>/notes）> 平台默认根
std::filesystem::path markdownDir();

// 日志目录
std::filesystem::path logsDir();

// 主日志文件
std::filesystem::path logFile();

// Claude Code 用户级 settings.json（接管通道写入目标）：Windows %USERPROFILE%\.claude\、macOS ~/.claude/。
// DEVDESK_CLAUDE_CONFIG_DIR 可覆盖（测试隔离）；刻意不随 DEVDESK_DATA_ROOT 迁移（改了 Claude Code 读不到）
std::filesystem::path claudeSettingsFile();

// DEVDESK_CLAUDE_CONFIG_DIR 覆盖分支：已设 → <env>/settings.json；未设 → 空 path，
// 调用方走各平台 home 默认分支
std::filesystem::path claudeConfigDirOverride();

// Claude Code 用户级全局配置 ~/.claude.json（顶层 mcpServers 所在文件）。
// DEVDESK_CLAUDE_CONFIG_DIR 可覆盖为 <env>/.claude.json（测试隔离，与
// claudeSettingsFile 同源覆盖变量）；同样不随 DEVDESK_DATA_ROOT 迁移
std::filesystem::path claudeConfigFile();

// Claude Code 企业托管 managed-settings.json（上层覆盖检测用，只读不写）。Windows
// C:\ProgramData\ClaudeCode\；macOS /Library/Application Support/ClaudeCode/；POSIX /etc/claude-code/
std::filesystem::path claudeManagedSettingsFile();

// ZCode 全局配置 <home>/.zcode/cli/config.json（need279：顶层 mcp.servers 所在文件）。
// 无覆盖 env、刻意不随 DEVDESK_DATA_ROOT 迁移（改了 ZCode 读不到）。Windows 主目录
// 取 USERPROFILE；macOS/POSIX 取 HOME
std::filesystem::path zcodeConfigFile();

// omp 用户级 MCP 配置 <home>/.omp/agent/mcp.json（顶层 mcpServers；omp 19.4.11
// 实测 vr("user") → <configRoot>/agent/mcp.json，configRoot = PI_CONFIG_DIR 或 ~/.omp）。
// 宿主判定 = agent 目录存在（同 zcodeConfigFile 的 cli 目录口径）。无覆盖 env、
// 刻意不随 DEVDESK_DATA_ROOT 迁移（改了 omp 读不到）。Windows 取 USERPROFILE
std::filesystem::path ompConfigFile();

// dsh profile MCP 配置 $DSH_HOME/profiles/<profile>/cordis.patch.yml（loader patch
// 数组；DSH_HOME 默认 ~/.dsh）。宿主判定 = profile 目录存在。dsh 只读该 profile
// 的这一个文件，故按 profile 名拼路径（本机 desktop；profile 由 DSH 启动参数定）。
std::filesystem::path dshConfigFile();

// GitHub Sync 相关路径
// SQL dump 文件路径（**数据根目录**下的 database.sql，即 `~/DevDesk/database.sql`；
// 不是同步仓库根目录 —— 仓库里那份由导入/导出方自己决定放哪）
std::filesystem::path sqlDumpFile();

// 确保所有目录存在
void ensureDirectoriesExist();

// fs::path → UTF-8 std::string（跨平台统一口径，bug362）。
// 用途：喂给要求 UTF-8 的 C API（sqlite3_open_v2 / libcurl / mpv JSON 命令等）。
// Windows：u8string() 产出 UTF-8 字节；POSIX：narrow 已是 UTF-8。
// ❌ 禁止直接 path::string() 喂上述 C API —— Windows ACP 转换会破坏非 ASCII 路径。
inline std::string toUtf8(const std::filesystem::path& path) {
    // C++20 的 u8string() 是 std::u8string（char8_t），不能直接 .c_str() 当 const char*，
    // 必须逐字节搬进 std::string
    const auto u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
}

} // namespace core::paths