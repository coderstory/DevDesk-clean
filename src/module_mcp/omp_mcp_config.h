// omp 全局 MCP 配置（~/.omp/agent/mcp.json 顶层 mcpServers）读写。
//
// 与 claude_mcp_config（cc）同构镜像：DevDesk 的 MCP 是**单一 HTTP 服务**，按
// 服务级一条注册（key = devdesk）；全量 DOM 读改写只动一键、备份 + 原子写。
// omp 侧先例见 claude_mcp_config.h。
//
// 宿主判定与文件口径（实测 2026-12）：omp 19.4.11 读**用户级** mcp.json =
// <configRoot>/agent/mcp.json，configRoot = $PI_CONFIG_DIR 或 ~/.omp
//（omp 源码 config-writer：vr("user") → join(agentDir,"mcp.json")，agentDir =
// join(configRoot,"agent")）。故宿主 = agent 目录存在（同 ZCode 的 cli 目录口径），
// mcp.json 缺失时安装补建默认骨架。
#pragma once

#include <filesystem>
#include <string>

#include "core/result.h"

namespace module::mcp::omp {

// 配置 key：omp 侧看到的 server 名（与 cc::kServerName / zc::kServerName 同源）
inline constexpr const char* kServerName = "devdesk";

// 文件级状态快照：每次现读，不跨会话缓存
struct ConfigState {
    bool agentDirPresent = false;  // agent 目录存在 = omp 已安装（宿主判定）
    bool filePresent = false;      // mcp.json 是否存在（缺失时安装补建骨架）
    bool installed = false;        // mcpServers.devdesk 键是否存在（含异址冲突态）
    std::string installedUrl;      // 已装条目 url（未装 / 缺 url / 非串 = 空）
    std::string error;             // 读取/解析失败原因（空 = 正常）
};

ConfigState readConfigState(const std::filesystem::path& file);

// 纯函数（单测钉，不碰磁盘）：
// 安装三分判定 —— 无键=写入 {"type":"http","url"}（changed=true）；
// 有键且 url 相同=幂等 no-op（原文本返回，changed=false，不覆盖）；
// 有键且 url 不同/缺失/非串=冲突 fail（ErrorCode::Conflict，中文引导先移除再安装）
core::Result<std::string> applyServerEntry(const std::string& jsonText,
                                           const std::string& url,
                                           bool* changed);
// 卸载 —— 只摘 mcpServers.kServerName；其余 server 与其他顶层字段原样。
// 本就没有该键（含 mcpServers 缺失）→ 原样返回（changed=false）
core::Result<std::string> removeServerEntry(const std::string& jsonText,
                                            bool* changed);

// 文件级编排：agent 目录缺失 = omp 未安装，fail 拒写；文件缺失 = 新建默认骨架
//（{} 根 + mcpServers.devdesk 条目，无备份——无原文件可备）；文件存在时同旧契约：
// 有改动先备份到 <file>.bak-devdesk（备份失败即整体失败，不写目标文件）
core::Result<void> installServerFile(const std::filesystem::path& file,
                                     const std::string& url);
core::Result<void> removeServerFile(const std::filesystem::path& file);

// 备份路径 = <file>.bak-devdesk
std::filesystem::path backupFile(const std::filesystem::path& file);

}  // namespace module::mcp::omp
