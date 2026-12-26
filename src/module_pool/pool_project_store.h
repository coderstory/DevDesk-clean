// 池台账最近项目存储与池库路径解析（PRD R-06/R-38）。
#pragma once

#include <cstddef>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "core/result.h"

namespace module::pool {

// 本地校验失败分类（供 PRD §7.4 映射）。
enum class LocalFailKind { None, DirMissing, DbMissing, NoPermission };

struct ResolveResult {
    LocalFailKind fail = LocalFailKind::None;
    std::string dbPath;  // 成功时为池库绝对路径（UTF-8）
    bool ok() const { return fail == LocalFailKind::None; }
};

// 按 pool_common.resolve_pool_dir 同口径解析池库（纯函数）。
ResolveResult resolvePoolDb(const std::string& projectRoot);

// 去重键：lexically_normal().generic_string()，去尾分隔符，ASCII 折叠小写。
std::string normalizeProjectKey(const std::string& path);

struct PoolProjectMemory {
    std::string lastProjectPath;
    std::vector<std::string> recentProjects;  // 新→旧
};

constexpr size_t kMaxRecentProjects = 8;

// 数据根 pool_manager.json（DEVDESK_DATA_ROOT 可覆盖）。
std::filesystem::path poolManagerFile();

// 坏 JSON / 缺字段 / 类型不符 → 空记忆（不视为错误）。
PoolProjectMemory loadProjectMemory();

// 整文件一次格式写盘；失败仅记日志（最佳努力）。
core::Result<void> saveProjectMemory(const PoolProjectMemory& memory);

// 成功打开后：last=path，recent 前插去重（保留新打开的原始显示串），上限 8 淘汰末尾。
PoolProjectMemory addRecentProject(PoolProjectMemory memory, const std::string& projectPath);

// 读盘 → addRecentProject → 写盘（仅成功打开调用）。
core::Result<void> recordProjectOpened(const std::string& projectPath);

// 清理失效项：unavailableKeys 为本地探测不可用 + DB_* 会话标记行的规范化键。
// 若 lastProjectPath 被删则置空；返回删除条数。
size_t cleanupUnavailableProjects(PoolProjectMemory& memory,
                                  const std::set<std::string>& unavailableKeys);

} // namespace module::pool