// src/core/db_backup.h
// 数据库完整性检测 + 在线备份（core 层纯函数）。
// need#386：启动一次性备份与损坏自动还原已删除（老板令「没有备份」）；备份只剩
// need#387 的每小时定时备份（DbBackupWatcher 调 createBackup）。检测结果只用于
// 启动期向用户明确报错，不再触发任何自动修复。
#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "result.h"

struct sqlite3;

namespace core::dbmaint {

// 在已打开的连接上跑 PRAGMA quick_check；true = 完整，false = 判定损坏。
// 契约：调用方必须持有该连接的锁（Database::quickCheck() 内部已持 db_.mutex()）
core::Result<bool> quickCheckOnHandle(sqlite3* handle);

// 独立打开 dbFile 跑 quick_check（自开连接、即开即关；不带 CREATE——绝不在检查里顺手造库）。
// 文件不存在 → fail(FileNotFound)；prepare/step 报 CORRUPT/NOTADB → ok(false)（判定损坏）；
// 其余 sqlite 错误（BUSY/IOERR 等瞬态错误）→ fail（检查失败，调用方绝不能当损坏处理）。
// readOnlyOpen：true = SQLITE_OPEN_READONLY 打开（备份文件校验/只读场景）；
//   false = READWRITE——用于主库检测路径，主库是 WAL 模式，只读连接在存在热 -wal 且
//   -shm 不可写时会打开失败，会误判，不能改成只读。
core::Result<bool> quickCheckOk(const std::filesystem::path& dbFile,
                                bool readOnlyOpen = false);

// 主库最新的备份文件（<文件名>.backup-* 里字典序最大者）；无 → ok(nullopt)。
core::Result<std::optional<std::filesystem::path>> latestBackup(
    const std::filesystem::path& dbFile);

// sqlite3_backup 在线备份主库到同目录 <文件名>.backup-<YYYYMMDD-HHMMSS>，滚动保留最近 keepBackups 份。
// 备份文件落成后按 POSIX 收紧到 0600（内容含凭据页，与主库同保护级别），失败仅 LOG_WARN 不回滚。
// 产物是自包含库（页头归一为 rollback journal、无 -wal/-shm 伴生），任何只读打开都能读。
core::Result<std::filesystem::path> createBackup(
    const std::filesystem::path& dbFile, int keepBackups = 5);

// 目录下所有 <prefix>* 文件按文件名字典序（= 时间戳时间序）滚动删除，保留最新 keep 份；
// 返回删除数。prefix 必须自带判别段（如 "devdesk.db.backup-"），空 prefix 是误用、直接 fail
core::Result<int> pruneFilesWithPrefix(const std::filesystem::path& dir,
                                       const std::string& prefix, int keep);

// UTC 时间文件名时间戳 "YYYYMMDD-HHMMSS"（字典序 = 时间序，滚动删除依赖这一点。
// 刻意不用本地时间：DST 回拨时本地时间非单调，新备份名字典序可能小于旧备份）
std::string timestampForFileSuffix();

} // namespace core::dbmaint
