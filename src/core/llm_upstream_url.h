// LLM 上游 URL 拼接：claude_proxy 转发与 agent 直连是两条独立通道（模块间不得互依），
// 拼接口径只能放 core 共用——两条通道各拼各的曾漏修一处（bug#544）。
#pragma once

#include <string>
#include <string_view>

namespace core {

// pathOrUrl 已是绝对 URL 则原样返回；否则 base + path。base 以 /v1 结尾而 path 又以
// /v1/ 开头时只留一段：OpenCode Go 这类配置的 ANTHROPIC_BASE_URL 本身带 /v1，客户端再接
// /v1/messages 会拼出 /v1/v1/messages 被上游 404。
inline std::string joinLlmUpstreamUrl(const std::string& baseUrl,
                                      const std::string& pathOrUrl) {
    if (pathOrUrl.compare(0, 7, "http://") == 0 ||
        pathOrUrl.compare(0, 8, "https://") == 0) {
        return pathOrUrl;
    }
    std::string base = baseUrl;
    while (!base.empty() && base.back() == '/') base.pop_back();
    std::string path = pathOrUrl;
    if (path.empty()) path = "/";
    if (path.front() != '/') path = "/" + path;
    constexpr std::string_view kV1 = "/v1";
    if (base.size() > kV1.size() && path.compare(0, 4, "/v1/") == 0 &&
        base.compare(base.size() - kV1.size(), kV1.size(), kV1) == 0) {
        base.resize(base.size() - kV1.size());
    }
    return base + path;
}

} // namespace core
