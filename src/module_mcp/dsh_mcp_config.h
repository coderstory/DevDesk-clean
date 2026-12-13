// dsh 全局 MCP 配置（$DSH_HOME/profiles/<profile>/cordis.patch.yml 的
// loader patch 数组）读写。与 omp_mcp_config 同构镜像：服务级一条注册
//（id = devdesk）。
//
// 宿主判定与文件口径（实测 2026-12）：dsh 0.2.3-alpha.3 的 MCP server 是
// profile 的 cordis.patch.yml 里一条 `@deepseek-ai/dsh-mcp-client` loader 行
//（config.serverName + transport + url）；dsh 只读这一个 profile 的该文件
//（另有 $DSH_HOME/cordis.patch.yml 兜底层，无 profile 时用）。profile 目录
//存在 = dsh 已安装（同 ZCode cli 目录口径）；patch 文件缺失时安装补建。
//
// 安全边界：只动 id=devdesk 那一条，其余 patch 行与行内未知键原样保留；
// 写路径 = 读全量 → 改行 → 备份 → 原子写（core::atomicWriteFile）。
// cordis.patch.yml 是 YAML 序列，本模块只在「顶层数组项」层面增删改：
// 匹配 id=devdesk 的项整块替换，其余行按原文搬移（不解析内部 YAML）。
#pragma once

#include <filesystem>
#include <string>

#include "core/result.h"

namespace module::mcp::dsh {

// loader 行 id（dsh 侧看到的 server 名；工具前缀同源）
inline constexpr const char* kServerName = "devdesk";
// loader 插件名（dsh MCP 客户端）
inline constexpr const char* kMcpClientName = "@deepseek-ai/dsh-mcp-client";

// 文件级状态快照：每次现读，不跨会话缓存
struct ConfigState {
    bool profileDirPresent = false;  // profile 目录存在 = dsh 已安装（宿主判定）
    bool filePresent = false;        // cordis.patch.yml 是否存在（缺失时安装补建）
    bool installed = false;          // id=devdesk 行是否存在（含异址冲突态）
    std::string installedUrl;        // 已装行 url（未装 / 缺 url / 非串 = 空）
    std::string error;               // 读取/解析失败原因（空 = 正常）
};

ConfigState readConfigState(const std::filesystem::path& file);

// 纯函数（单测钉，不碰磁盘）：
// 安装三分判定 —— 无行=追加 devdesk 行（changed=true）；
// 有行且 url 相同=幂等 no-op（原文本返回，changed=false，不覆盖）；
// 有行且 url 不同/缺失=冲突 fail（ErrorCode::Conflict，中文引导先移除再安装）
core::Result<std::string> applyServerEntry(const std::string& yamlText,
                                           const std::string& url,
                                           bool* changed);
// 卸载 —— 只摘 id=devdesk 行；其余 patch 行原样。本就没有 → 原样返回（changed=false）
core::Result<std::string> removeServerEntry(const std::string& yamlText,
                                            bool* changed);

// 文件级编排：profile 目录缺失 = dsh 未安装，fail 拒写；文件缺失 = 新建默认骨架
//（仅 devdesk 一行，无备份——无原文件可备）；文件存在时同旧契约：有改动先备份到
// <file>.bak-devdesk（备份失败即整体失败，不写目标文件）
core::Result<void> installServerFile(const std::filesystem::path& file,
                                     const std::string& url);
core::Result<void> removeServerFile(const std::filesystem::path& file);

// 备份路径 = <file>.bak-devdesk
std::filesystem::path backupFile(const std::filesystem::path& file);

}  // namespace module::mcp::dsh
