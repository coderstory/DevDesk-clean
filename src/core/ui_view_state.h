// 本机视图状态（滚动位置 / 选中项 / 上次打开路径）的库内落点。
//
// 独立成表的契约（P2-16 / #386 交集）：app_config 是整库 dump 的一部分，GitHub Sync
// 跨机导入会带入另一台机器的滚动/选中、两台互相覆盖；sql_dump::defaultSkipTables()
// 整表剔除本表 → 视图状态只留本机。app_config 无法只剔前缀（共用一张表），故单独建表；
// 与 github_sync_state 同款理由（见 schema.h 该表注释）。
// 旧 app_config 视图键不再读取，无迁移通道（need#561 明示放弃，0 用户兼容决策）。
#pragma once

#include <string>

#include "result.h"
#include "sqlite_db.h"

namespace core::ui_view_state {

// 单模块整份状态读。行不存在 → fail(NotFound)（与「值是空串」区分）。
Result<std::string> get(core::data::SqliteDb& db, const std::string& module);

// 行是否存在。
Result<bool> has(core::data::SqliteDb& db, const std::string& module);

// 整份 UPSERT（一次写 = 一次提交）。
Result<void> set(core::data::SqliteDb& db, const std::string& module,
                 const std::string& value);

// 删行（幂等：不存在视为成功；测试清场同一入口）。
Result<void> erase(core::data::SqliteDb& db, const std::string& module);

}  // namespace core::ui_view_state