// 工具结果文本预算单一来源：module_agent（AgentLoop/net.fetch）与 module_mcp 不可互相
// include，故共用本头。纯常量头，无 .cpp。
#pragma once
#include <cstddef>
namespace core {
// 单条 tool_result text 硬上限 32KB（防长笔记+多迭代烧爆上下文致上游 400），按字节截断
inline constexpr std::size_t kMaxToolResultBytes = 32u * 1024u;
inline constexpr const char* kToolResultTruncatedMarker = "\n[truncated]";  // 不计入上配额
} // namespace core
