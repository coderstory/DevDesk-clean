// src/platform/llm_upstream.cpp
#include "platform/llm_upstream.h"

#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <map>
#include <random>
#include <sstream>
#include <string>

#include "core/llm_upstream_url.h"
#include "core/logging.h"
#include "core/str_util.h"
#include "platform/json.h"
#include "platform/llm_json_scan.h"

namespace platform::llm {

namespace {

// 头名大小写不敏感而 map 敏感：同名不同大小写会并存，上游收到重复头。
bool hasHeaderCI(const std::map<std::string, std::string>& h, const std::string& lower) {
    for (const auto& kv : h) {
        if (core::str::toLowerAscii(kv.first) == lower) return true;
    }
    return false;
}

void eraseHeaderCI(std::map<std::string, std::string>& h, const std::string& lower) {
    for (auto it = h.begin(); it != h.end();) {
        if (core::str::toLowerAscii(it->first) == lower) it = h.erase(it);
        else ++it;
    }
}

// URL host（小写，去 scheme / userinfo / port / path）；解析不出返回空串
std::string hostOf(const std::string& url) {
    size_t begin = 0;
    const size_t scheme = url.find("://");
    if (scheme != std::string::npos) begin = scheme + 3;
    size_t end = url.find_first_of("/?#", begin);
    if (end == std::string::npos) end = url.size();
    std::string authority = url.substr(begin, end - begin);
    const size_t at = authority.find('@');
    if (at != std::string::npos) authority.erase(0, at + 1);
    const size_t colon = authority.find(':');
    if (colon != std::string::npos) authority.erase(colon);
    return core::str::toLowerAscii(authority);
}

// opencode.ai 本身或其子域；notopencode.ai 不算
bool isOpencodeHost(const std::string& host) {
    const std::string suffix = "opencode.ai";
    if (host == suffix) return true;
    if (host.size() <= suffix.size() + 1) return false;
    return host.compare(host.size() - suffix.size() - 1, suffix.size() + 1,
                        "." + suffix) == 0;
}

// 顶层 model 值定点替换：只换那一段字节。不用「整解析再序列化」——platform::json
// 按键序输出且浮点走 %.17g，对透明代理是无谓扰动。
bool normalizeModelInBody(std::string& body) {
    if (body.empty()) return false;
    size_t begin = 0;
    size_t end = 0;
    if (!json_scan::findTopLevelValueSpan(body, "model", begin, end)) return false;
    if (begin >= body.size() || body[begin] != '"') return false;
    auto parsed = platform::json::parse(body);
    if (parsed.isFail() || !parsed.value().isObject()) return false;
    const platform::json::JsonValue modelVal = parsed.value().asObject().get("model");
    if (!modelVal.isString()) return false;
    const std::string model = modelVal.asString();
    const std::string stripped = stripModelMarker(model);
    if (stripped == model) return false;
    auto encoded = platform::json::stringify(platform::json::makeString(stripped));
    if (encoded.isFail()) return false;
    // 一致性护栏：扫描片段必须是解析值本身（转义/重复键等形态下可能不一致），
    // 不一致就放弃改写，绝不改坏 body
    auto oldEncoded = platform::json::stringify(platform::json::makeString(model));
    if (oldEncoded.isFail() ||
        body.compare(begin, end - begin, oldEncoded.value()) != 0) {
        LOG_WARN("上游协议：模型名区间与解析值不一致，跳过标记剥离");
        return false;
    }
    body.replace(begin, end - begin, encoded.value());
    return true;
}

} // namespace

AuthField parseAuthField(const std::string& text) {
    // 大小写精确比：写侧只落规范值（both/bearer/api_key），与合并前读侧口径一致；
    // 大写变体不是合法配置值，按未知回落 Both。
    if (text == "bearer") return AuthField::Bearer;
    if (text == "api_key") return AuthField::ApiKey;
    return AuthField::Both;  // 'both' / 未知 / 空串
}

Dialect dialectForBaseUrl(const std::string& baseUrl) {
    return isOpencodeHost(hostOf(baseUrl)) ? Dialect::OpencodeZen
                                           : Dialect::AnthropicDefault;
}

std::string newUpstreamSessionId() {
    std::random_device rd;
    std::uint32_t words[4];
    for (auto& w : words) w = rd();
    std::ostringstream oss;
    for (const auto w : words) {
        oss << std::hex << std::setw(8) << std::setfill('0') << w;
    }
    return oss.str();
}

std::string stripModelMarker(const std::string& model) {
    const size_t cut = model.find('[');
    return json_scan::trim(cut == std::string::npos ? model : model.substr(0, cut));
}

core::Result<AppliedUpstream> applyUpstreamProtocol(
    platform::http::Request& req, const std::string& baseUrl,
    const std::string& apiKey, AuthField authField,
    const std::string& opencodeSessionId) {
    if (baseUrl.empty()) {
        return core::Result<AppliedUpstream>::fail(
            core::ErrorCode::ValidationError, "上游 URL 为空（profile.baseUrl 未配置）");
    }
    req.url = core::joinLlmUpstreamUrl(baseUrl, json_scan::trim(req.url));

    // 鉴权：客户端凭据一律丢弃（代理只用 profile 的 key），再按三态注入
    eraseHeaderCI(req.headers, "x-api-key");
    eraseHeaderCI(req.headers, "authorization");
    if (!apiKey.empty()) {
        if (authField != AuthField::Bearer) req.headers["x-api-key"] = apiKey;
        if (authField != AuthField::ApiKey) {
            req.headers["Authorization"] = "Bearer " + apiKey;
        }
    }
    // UA 无条件覆盖（Cloudflare 按 UA 指纹拦请求）
    eraseHeaderCI(req.headers, "user-agent");
    req.headers["User-Agent"] = kUserAgent;
    // 契约头：客户端没带才补
    if (!hasHeaderCI(req.headers, "anthropic-version")) {
        req.headers["anthropic-version"] = kAnthropicVersion;
    }

    AppliedUpstream applied;
    applied.dialect = dialectForBaseUrl(baseUrl);
    if (applied.dialect == Dialect::OpencodeZen &&
        !hasHeaderCI(req.headers, "x-opencode-session")) {
        req.headers["x-opencode-session"] = opencodeSessionId;
    }
    applied.modelStripped = normalizeModelInBody(req.body);
    return core::Result<AppliedUpstream>::ok(applied);
}

} // namespace platform::llm
