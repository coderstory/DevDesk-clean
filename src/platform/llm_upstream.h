// src/platform/llm_upstream.h
// 上游 Anthropic-compatible 网关协议的唯一实现：URL / 方言 / 鉴权头 / 会话头 / 模型名标记。
// 探测、缓冲转发、流式转发与智能体四处同源。放 platform 而非 core：本层用
// platform::http::Request 与 platform::json，core 禁依赖 platform。
#pragma once

#include <string>

#include "core/result.h"
#include "platform/http_client.h"

namespace platform::llm {

// opencode.ai 前置 Cloudflare 按 UA 指纹拦请求，全网关统一用 Claude Code 签名
inline constexpr const char* kUserAgent = "claude-cli/2.1.0 (external, cli)";
inline constexpr const char* kMessagesPath = "/v1/messages";
inline constexpr const char* kAnthropicVersion = "2023-06-01";
// 非流式上游总超时（流式另有无总上限 + 空闲超时）
inline constexpr long kUpstreamTimeoutMs = 120000;

// 鉴权头三态：Both=双发；Bearer=只发 Authorization；ApiKey=只发 x-api-key
enum class AuthField { Both, Bearer, ApiKey };
// 文本 → 枚举（大小写精确比）：'bearer' / 'api_key' / 其余（含未知、空串）→ Both
AuthField parseAuthField(const std::string& text);

// 方言：目前只有 opencode zen 有差异（要求会话头、不认模型名标记）
enum class Dialect { AnthropicDefault, OpencodeZen };
Dialect dialectForBaseUrl(const std::string& baseUrl);

// 生成一个 32 hex 会话 id。只提供生成器；生命周期归调用方（代理与智能体各持
// 进程级一份，取值互不相同）。
std::string newUpstreamSessionId();

// 首个 '[' 起全截断再 trim 尾部空白：真实模型 id 不含 '['（[1M]/[200K] 是
// 客户端侧标记家族，网关一律不认）。
std::string stripModelMarker(const std::string& model);

struct AppliedUpstream {
    Dialect dialect = Dialect::AnthropicDefault;
    bool modelStripped = false;
};

// 就地改写上游请求：相对 URL 拼到 baseUrl；清凭据大小写变体 → 按三态注入 → UA
// 覆盖 → anthropic-version 缺失补 → opencode 会话头缺失补 opencodeSessionId；
// 顶层 model 剥标记（区间替换，其余字节不动）。baseUrl 为空 → fail。
// 会话 id 由调用方给：本层只决定「何时需要」。
[[nodiscard]] core::Result<AppliedUpstream> applyUpstreamProtocol(
    platform::http::Request& req, const std::string& baseUrl,
    const std::string& apiKey, AuthField authField,
    const std::string& opencodeSessionId);

} // namespace platform::llm
