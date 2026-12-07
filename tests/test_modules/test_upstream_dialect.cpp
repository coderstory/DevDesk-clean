// tests/test_modules/test_upstream_dialect.cpp
// 上游协议层（platform::llm）单元测试：模型名标记剥离 / baseUrl 方言分派 /
// 请求头方言化 / 请求体改写 / 流式路径端到端。
// 跨文件前提：
//   - 方言来自 baseUrl 的 host 推断；未知或空值回落 AnthropicDefault，不静默换方言。
//   - applyUpstreamProtocol 只做「覆写 + 清除大小写变体」，非方言所有的头原样透传。
#include "doctest.h"

#include "claude_service.h"
#include "platform/http_client.h"
#include "platform/http_server.h"
#include "platform/llm_upstream.h"
#include "streaming_proxy.h"
#include "test_support.h"

#include <chrono>
#include <map>
#include <string>
#include <thread>

namespace {

using platform::llm::applyUpstreamProtocol;
using platform::llm::Dialect;
using test_support::countCI;
using test_support::headerCI;
using test_support::HeaderMap;

// 客户端（Claude Code / python-urllib 直测）发来的头部形态
HeaderMap clientHeaders() {
    HeaderMap h;
    h["user-agent"] = "Python-urllib/3.14";
    h["x-api-key"] = "sk-client-bogus";
    h["authorization"] = "Bearer sk-client-bogus";
    h["content-type"] = "application/json";
    h["accept"] = "text/event-stream";
    return h;
}

bool hasCI(const HeaderMap& h, const std::string& lowerKey) {
    return countCI(h, lowerKey) > 0;
}

// 组一个最小上游请求并跑一次协议层；返回结果供断言。
// 会话 id 由调用方给（本层只决定何时需要）；测试固定一个可断言的值。
constexpr const char* kTestSessionId = "0123456789abcdef0123456789abcdef";

core::Result<platform::llm::AppliedUpstream> applyOnce(
    platform::http::Request& req, const std::string& baseUrl,
    const std::string& apiKey = "sk-profile-key",
    platform::llm::AuthField field = platform::llm::AuthField::Both) {
    return applyUpstreamProtocol(req, baseUrl, apiKey, field, kTestSessionId);
}

} // namespace

REGISTER_TEST(dialect_strip_one_m_suffix,
              "llm_upstream: stripModelMarker 首个 [ 截断 / 尾部空白", {
    using platform::llm::stripModelMarker;
    DOCTEST_CHECK_EQ(stripModelMarker("deepseek-v4-flash[1M]"),
                     std::string("deepseek-v4-flash"));
    DOCTEST_CHECK_EQ(stripModelMarker("deepseek-v4-flash[1m]"),
                     std::string("deepseek-v4-flash"));
    DOCTEST_CHECK_EQ(stripModelMarker("deepseek-v4-flash [1m]"),
                     std::string("deepseek-v4-flash"));
    DOCTEST_CHECK_EQ(stripModelMarker("deepseek-v4-flash [1M]"),
                     std::string("deepseek-v4-flash"));
    DOCTEST_CHECK_EQ(stripModelMarker("deepseek-v4-flash[1M]   "),
                     std::string("deepseek-v4-flash"));
    DOCTEST_CHECK_EQ(stripModelMarker("deepseek-v4-flash [1M]\t"),
                     std::string("deepseek-v4-flash"));
    DOCTEST_CHECK_EQ(stripModelMarker("deepseek-v4-flash"),
                     std::string("deepseek-v4-flash"));
    // 标记家族一网打尽（旧「尾部恰 [1M]」规则会漏）
    DOCTEST_CHECK_EQ(stripModelMarker("claude-opus-4-5[2M]"),
                     std::string("claude-opus-4-5"));
    DOCTEST_CHECK_EQ(stripModelMarker("glm-5.3[200K]"), std::string("glm-5.3"));
    DOCTEST_CHECK_EQ(stripModelMarker("glm-5.3[1M]-preview"), std::string("glm-5.3"));
    DOCTEST_CHECK_EQ(stripModelMarker("a[1M]b"), std::string("a"));
    DOCTEST_CHECK_EQ(stripModelMarker("bailian/glm-5.2"),
                     std::string("bailian/glm-5.2"));
    DOCTEST_CHECK_EQ(stripModelMarker("glm-5.3  "), std::string("glm-5.3"));
    DOCTEST_CHECK_EQ(stripModelMarker("[1M]"), std::string(""));
    DOCTEST_CHECK_EQ(stripModelMarker("[1M"), std::string(""));
    DOCTEST_CHECK_EQ(stripModelMarker(""), std::string(""));
    return true;
})

REGISTER_TEST(dialect_parse_auth_field_canonical,
              "llm_upstream: parseAuthField 规范值精确映射 / 未知回落 Both", {
    using platform::llm::AuthField;
    using platform::llm::parseAuthField;
    // 库中只有三个规范值（写侧 authFieldToText 只落这三者）
    DOCTEST_CHECK(parseAuthField("both") == AuthField::Both);
    DOCTEST_CHECK(parseAuthField("bearer") == AuthField::Bearer);
    DOCTEST_CHECK(parseAuthField("api_key") == AuthField::ApiKey);
    // 未知 / 空串 → Both（读侧兜底）
    DOCTEST_CHECK(parseAuthField("") == AuthField::Both);
    DOCTEST_CHECK(parseAuthField("bogus") == AuthField::Both);
    // 大小写变体不是规范值 → 与合并前读侧一致，按未知回落 Both
    DOCTEST_CHECK(parseAuthField("Bearer") == AuthField::Both);
    DOCTEST_CHECK(parseAuthField("API_KEY") == AuthField::Both);
    return true;
})

REGISTER_TEST(dialect_for_base_url,
              "llm_upstream: dialectForBaseUrl host 分派", {
    using platform::llm::dialectForBaseUrl;
    DOCTEST_CHECK(dialectForBaseUrl("https://opencode.ai/zen/go") ==
                  Dialect::OpencodeZen);
    DOCTEST_CHECK(dialectForBaseUrl("https://zen.opencode.ai/v1") ==
                  Dialect::OpencodeZen);
    DOCTEST_CHECK(dialectForBaseUrl("HTTPS://OPENCODE.AI/zen/go") ==
                  Dialect::OpencodeZen);
    DOCTEST_CHECK(dialectForBaseUrl("http://opencode.ai:8080/zen") ==
                  Dialect::OpencodeZen);
    DOCTEST_CHECK(dialectForBaseUrl("https://notopencode.ai/x") ==
                  Dialect::AnthropicDefault);
    DOCTEST_CHECK(dialectForBaseUrl("https://opencode.ai.evil.com/x") ==
                  Dialect::AnthropicDefault);
    DOCTEST_CHECK(dialectForBaseUrl("https://api.anthropic.com") ==
                  Dialect::AnthropicDefault);
    DOCTEST_CHECK(dialectForBaseUrl("http://127.0.0.1:1234") ==
                  Dialect::AnthropicDefault);
    // 宿主反例：路径段里出现 anthropic 不等于 opencode 方言（bailian 网关）
    DOCTEST_CHECK(dialectForBaseUrl("https://codingxrui.geely-test.com/bailian/anthropic") ==
                  Dialect::AnthropicDefault);
    DOCTEST_CHECK(dialectForBaseUrl("") == Dialect::AnthropicDefault);
    return true;
})

REGISTER_TEST(dialect_apply_headers_default,
              "llm_upstream: 默认方言覆盖 UA + 鉴权头（无重复头）", {
    platform::http::Request req;
    req.headers = clientHeaders();
    req.url = "/v1/messages";
    DOCTEST_REQUIRE(applyOnce(req, "https://api.anthropic.com").isOk());

    // UA 无条件覆盖：客户端是 python-urllib（会被 Cloudflare 403 封）也不能泄漏
    DOCTEST_CHECK_EQ(headerCI(req.headers, "user-agent"),
                     std::string(platform::llm::kUserAgent));
    DOCTEST_CHECK_EQ(countCI(req.headers, "user-agent"), 1);

    DOCTEST_CHECK_EQ(headerCI(req.headers, "x-api-key"), std::string("sk-profile-key"));
    DOCTEST_CHECK_EQ(countCI(req.headers, "x-api-key"), 1);
    DOCTEST_CHECK_EQ(headerCI(req.headers, "authorization"),
                     std::string("Bearer sk-profile-key"));
    DOCTEST_CHECK_EQ(countCI(req.headers, "authorization"), 1);

    DOCTEST_CHECK_EQ(headerCI(req.headers, "anthropic-version"),
                     std::string("2023-06-01"));

    DOCTEST_CHECK_FALSE(hasCI(req.headers, "x-opencode-session"));

    DOCTEST_CHECK_EQ(headerCI(req.headers, "content-type"),
                     std::string("application/json"));
    DOCTEST_CHECK_EQ(headerCI(req.headers, "accept"), std::string("text/event-stream"));
    return true;
})

REGISTER_TEST(dialect_apply_headers_client_variants,
              "llm_upstream: 客户端头大小写变体被清干净 + 不覆盖显式版本", {
    platform::http::Request req;
    req.url = "/v1/messages";
    req.headers = {
        {"User-Agent", "curl/8.22.0"},
        {"X-Api-Key", "sk-client"},
        {"Authorization", "Bearer sk-client"},
        {"Anthropic-Version", "2024-06-01"},
    };
    DOCTEST_REQUIRE(applyOnce(req, "https://api.anthropic.com").isOk());

    DOCTEST_CHECK_EQ(countCI(req.headers, "user-agent"), 1);
    DOCTEST_CHECK_EQ(headerCI(req.headers, "user-agent"),
                     std::string(platform::llm::kUserAgent));
    DOCTEST_CHECK_EQ(countCI(req.headers, "x-api-key"), 1);
    DOCTEST_CHECK_EQ(countCI(req.headers, "authorization"), 1);
    DOCTEST_CHECK_EQ(headerCI(req.headers, "x-api-key"), std::string("sk-profile-key"));
    // 客户端显式给的版本优先于默认值
    DOCTEST_CHECK_EQ(headerCI(req.headers, "anthropic-version"),
                     std::string("2024-06-01"));
    DOCTEST_CHECK_EQ(countCI(req.headers, "anthropic-version"), 1);

    // 空 key：客户端带来的鉴权头也一并清掉，不能留着裸奔上游
    platform::http::Request req2;
    req2.url = "/v1/messages";
    req2.headers = clientHeaders();
    DOCTEST_REQUIRE(applyOnce(req2, "https://api.anthropic.com", "").isOk());
    DOCTEST_CHECK_EQ(countCI(req2.headers, "x-api-key"), 0);
    DOCTEST_CHECK_EQ(countCI(req2.headers, "authorization"), 0);
    return true;
})

REGISTER_TEST(dialect_apply_headers_opencode_session,
              "llm_upstream: opencodeZen 注入会话头但不覆盖客户端已有值", {
    // 客户端没带 → 注入调用方给的 id（本层只决定何时需要，不生成）
    platform::http::Request req;
    req.url = "/v1/messages";
    req.headers = clientHeaders();
    auto applied = applyOnce(req, "https://zen.opencode.ai");
    DOCTEST_REQUIRE(applied.isOk());
    DOCTEST_CHECK(applied.value().dialect == Dialect::OpencodeZen);
    DOCTEST_CHECK_EQ(countCI(req.headers, "x-opencode-session"), 1);
    DOCTEST_CHECK_EQ(headerCI(req.headers, "x-opencode-session"),
                     std::string(kTestSessionId));

    // 客户端带了 → 原样保留（尊重其会话亲和意图）
    platform::http::Request req2;
    req2.url = "/v1/messages";
    req2.headers = clientHeaders();
    req2.headers["x-opencode-session"] = "client-session-42";
    DOCTEST_REQUIRE(applyOnce(req2, "https://zen.opencode.ai").isOk());
    DOCTEST_CHECK_EQ(headerCI(req2.headers, "x-opencode-session"),
                     std::string("client-session-42"));
    DOCTEST_CHECK_EQ(countCI(req2.headers, "x-opencode-session"), 1);

    // 大写变体也算「客户端已带」
    platform::http::Request req3;
    req3.url = "/v1/messages";
    req3.headers = clientHeaders();
    req3.headers["X-Opencode-Session"] = "client-session-43";
    DOCTEST_REQUIRE(applyOnce(req3, "https://zen.opencode.ai").isOk());
    DOCTEST_CHECK_EQ(headerCI(req3.headers, "x-opencode-session"),
                     std::string("client-session-43"));
    DOCTEST_CHECK_EQ(countCI(req3.headers, "x-opencode-session"), 1);
    return true;
})

// 认证字段三态

REGISTER_TEST(dialect_apply_headers_auth_field_three_states,
              "llm_upstream: 认证字段三态（both/bearer/api_key × 有 key/空 key）", {
    const std::string key = "sk-test";
    platform::http::Request both;
    both.url = "/v1/messages";
    DOCTEST_REQUIRE(applyOnce(both, "https://a.test", key,
                              platform::llm::AuthField::Both).isOk());
    platform::http::Request bearer;
    bearer.url = "/v1/messages";
    DOCTEST_REQUIRE(applyOnce(bearer, "https://a.test", key,
                              platform::llm::AuthField::Bearer).isOk());
    platform::http::Request apiKeyOnly;
    apiKeyOnly.url = "/v1/messages";
    DOCTEST_REQUIRE(applyOnce(apiKeyOnly, "https://a.test", key,
                              platform::llm::AuthField::ApiKey).isOk());
    platform::http::Request emptyKey;
    emptyKey.url = "/v1/messages";
    DOCTEST_REQUIRE(applyOnce(emptyKey, "https://a.test", "",
                              platform::llm::AuthField::Both).isOk());

    DOCTEST_CHECK_EQ(countCI(both.headers, "x-api-key"), 1);
    DOCTEST_CHECK_EQ(countCI(both.headers, "authorization"), 1);
    // bearer：只有 Authorization（负断言是核心）
    DOCTEST_CHECK_EQ(countCI(bearer.headers, "x-api-key"), 0);
    DOCTEST_CHECK_EQ(countCI(bearer.headers, "authorization"), 1);
    DOCTEST_CHECK_EQ(countCI(apiKeyOnly.headers, "x-api-key"), 1);
    DOCTEST_CHECK_EQ(countCI(apiKeyOnly.headers, "authorization"), 0);
    // 空 key：两个都不注入
    DOCTEST_CHECK_EQ(countCI(emptyKey.headers, "x-api-key"), 0);
    DOCTEST_CHECK_EQ(countCI(emptyKey.headers, "authorization"), 0);
    DOCTEST_CHECK_EQ(countCI(bearer.headers, "user-agent"), 1);
    DOCTEST_CHECK_EQ(countCI(bearer.headers, "anthropic-version"), 1);
    return true;
})

REGISTER_TEST(dialect_apply_headers_auth_field_clears_client_creds,
              "llm_upstream: 三态都清客户端凭据（大小写变体）", {
    platform::http::Request hb;
    hb.url = "/v1/messages";
    hb.headers = {
        {"x-api-key", "sk-client-bogus"},
        {"X-Api-Key", "sk-client-bogus-2"},
        {"authorization", "Bearer sk-client-bogus"},
    };
    DOCTEST_REQUIRE(applyOnce(hb, "https://a.test", "sk-profile-key",
                              platform::llm::AuthField::Bearer).isOk());
    DOCTEST_CHECK_EQ(countCI(hb.headers, "x-api-key"), 0);
    DOCTEST_CHECK_EQ(countCI(hb.headers, "authorization"), 1);
    DOCTEST_CHECK_EQ(headerCI(hb.headers, "authorization"),
                     std::string("Bearer sk-profile-key"));

    platform::http::Request ha;
    ha.url = "/v1/messages";
    ha.headers = {
        {"Authorization", "Bearer sk-client-bogus"},
        {"X-Api-Key", "sk-client-bogus"},
    };
    DOCTEST_REQUIRE(applyOnce(ha, "https://a.test", "sk-profile-key",
                              platform::llm::AuthField::ApiKey).isOk());
    DOCTEST_CHECK_EQ(countCI(ha.headers, "authorization"), 0);
    DOCTEST_CHECK_EQ(countCI(ha.headers, "x-api-key"), 1);
    DOCTEST_CHECK_EQ(headerCI(ha.headers, "x-api-key"),
                     std::string("sk-profile-key"));

    platform::http::Request hboth;
    hboth.url = "/v1/messages";
    hboth.headers = clientHeaders();
    DOCTEST_REQUIRE(applyOnce(hboth, "https://a.test", "sk-profile-key",
                              platform::llm::AuthField::Both).isOk());
    DOCTEST_CHECK_EQ(countCI(hboth.headers, "x-api-key"), 1);
    DOCTEST_CHECK_EQ(countCI(hboth.headers, "authorization"), 1);
    DOCTEST_CHECK_EQ(headerCI(hboth.headers, "x-api-key"),
                     std::string("sk-profile-key"));
    DOCTEST_CHECK_EQ(headerCI(hboth.headers, "authorization"),
                     std::string("Bearer sk-profile-key"));
    return true;
})

REGISTER_TEST(dialect_normalize_body_strips_model,
              "llm_upstream: 请求体顶层 model 剥标记，其余字节不动", {
    const std::string body =
        R"({"model":"deepseek-v4-flash[1M]","max_tokens":32,"stream":true,"messages":[{"role":"user","content":"hi"}]})";
    const std::string expected =
        R"({"model":"deepseek-v4-flash","max_tokens":32,"stream":true,"messages":[{"role":"user","content":"hi"}]})";

    platform::http::Request zen;
    zen.url = "/v1/messages";
    zen.body = body;
    auto z = applyOnce(zen, "https://zen.opencode.ai");
    DOCTEST_REQUIRE(z.isOk());
    DOCTEST_CHECK_TRUE(z.value().modelStripped);
    DOCTEST_CHECK_EQ(zen.body, expected);

    // 默认方言同剥（bug212 实证：bailian 系网关带 [1M] 400，剥掉 200）
    platform::http::Request def;
    def.url = "/v1/messages";
    def.body = body;
    auto d = applyOnce(def, "https://api.anthropic.com");
    DOCTEST_REQUIRE(d.isOk());
    DOCTEST_CHECK_TRUE(d.value().modelStripped);
    DOCTEST_CHECK_EQ(def.body, expected);
    return true;
})

REGISTER_TEST(dialect_normalize_body_edge_cases,
              "llm_upstream: 只认顶层 model / 不改坏 body", {
    // 嵌套 model（tool schema 里的同名键）不动，只动顶层
    platform::http::Request nested;
    nested.url = "/v1/messages";
    nested.body =
        R"({"model":"m[1M]","tools":[{"input_schema":{"properties":{"model":{"type":"string"}}}}]})";
    auto n = applyOnce(nested, "https://zen.opencode.ai");
    DOCTEST_REQUIRE(n.isOk());
    DOCTEST_CHECK_TRUE(n.value().modelStripped);
    DOCTEST_CHECK_EQ(nested.body,
                     std::string(R"({"model":"m","tools":[{"input_schema":{"properties":{"model":{"type":"string"}}}}]})"));

    // 字符串值里出现的 "model": "x[1M]" 不能误伤
    platform::http::Request inString;
    inString.url = "/v1/messages";
    inString.body =
        R"({"system":"write \"model\": \"z[1M]\" here","model":"m[1M]"})";
    auto s = applyOnce(inString, "https://zen.opencode.ai");
    DOCTEST_REQUIRE(s.isOk());
    DOCTEST_CHECK_TRUE(s.value().modelStripped);
    DOCTEST_CHECK_EQ(inString.body,
                     std::string(R"({"system":"write \"model\": \"z[1M]\" here","model":"m"})"));

    // 无标记 → 一个字节都不动
    platform::http::Request plain;
    plain.url = "/v1/messages";
    plain.body = R"({"model":"deepseek-v4-flash","stream":false})";
    auto p1 = applyOnce(plain, "https://zen.opencode.ai");
    DOCTEST_REQUIRE(p1.isOk());
    DOCTEST_CHECK_FALSE(p1.value().modelStripped);
    DOCTEST_CHECK_EQ(plain.body, std::string(R"({"model":"deepseek-v4-flash","stream":false})"));

    // 无 model 字段 / model 非字符串 / body 非 JSON → 一个字节都不动
    platform::http::Request noModel;
    noModel.url = "/v1/messages";
    noModel.body = R"({"max_tokens":1,"stream":true})";
    auto p2 = applyOnce(noModel, "https://zen.opencode.ai");
    DOCTEST_REQUIRE(p2.isOk());
    DOCTEST_CHECK_FALSE(p2.value().modelStripped);
    DOCTEST_CHECK_EQ(noModel.body, std::string(R"({"max_tokens":1,"stream":true})"));

    platform::http::Request numModel;
    numModel.url = "/v1/messages";
    numModel.body = R"({"model":123})";
    auto p3 = applyOnce(numModel, "https://zen.opencode.ai");
    DOCTEST_REQUIRE(p3.isOk());
    DOCTEST_CHECK_FALSE(p3.value().modelStripped);
    DOCTEST_CHECK_EQ(numModel.body, std::string(R"({"model":123})"));

    platform::http::Request notJson;
    notJson.url = "/v1/messages";
    notJson.body = "not a json body [1M]";
    auto p4 = applyOnce(notJson, "https://zen.opencode.ai");
    DOCTEST_REQUIRE(p4.isOk());
    DOCTEST_CHECK_FALSE(p4.value().modelStripped);
    DOCTEST_CHECK_EQ(notJson.body, std::string("not a json body [1M]"));
    return true;
})

REGISTER_TEST(dialect_streaming_path_applies_dialect,
              "llm_upstream: sendStreamingClaude 覆盖 UA / 注入 key", {
    platform::http::Server upstream("127.0.0.1", 0);
    HeaderMap seen;  // mock 上游实际收到的头
    upstream.route("POST", R"(/(.*))",
                   [&](const platform::http::RequestCtx& ctx,
                       platform::http::ResponseWriter& w) {
                       seen = ctx.headers;
                       w.setStatus(200);
                       w.setHeader("Content-Type", "text/event-stream");
                       w.write("data: [DONE]\n\n");
                       w.end();
                   });
    DOCTEST_REQUIRE(upstream.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(30));

    module::claude::Profile p;
    p.id = 1;
    p.name = "dialect-stream-test";
    p.baseUrl = "http://127.0.0.1:" + std::to_string(upstream.actualPort());
    p.apiKeyPlain = "sk-profile-key";

    platform::http::Request req;
    req.method = "POST";
    req.url = "/v1/messages";
    req.body = R"({"model":"deepseek-v4-flash[1M]","stream":true,"max_tokens":8})";
    req.headers = clientHeaders();   // 客户端 UA = python-urllib
    req.timeoutMs = 5000;

    auto r = module::claude::sendStreamingClaude(req, p);
    DOCTEST_REQUIRE(r.isOk());
    auto sr = std::move(r.value());
    DOCTEST_REQUIRE(sr != nullptr);
    DOCTEST_REQUIRE(sr->waitForStatus(5000));
    DOCTEST_CHECK_EQ(sr->statusCode(), 200);
    sr->cancel();

    // 上游看到的是统一 UA，不是客户端的 python-urllib
    DOCTEST_CHECK_EQ(headerCI(seen, "user-agent"),
                     std::string(platform::llm::kUserAgent));
    DOCTEST_CHECK_EQ(countCI(seen, "user-agent"), 1);
    // 鉴权头换成 profile 的 key（客户端那份不算数）
    DOCTEST_CHECK_EQ(headerCI(seen, "x-api-key"), std::string("sk-profile-key"));
    DOCTEST_CHECK_EQ(countCI(seen, "x-api-key"), 1);
    DOCTEST_CHECK_EQ(countCI(seen, "authorization"), 1);
    DOCTEST_CHECK_EQ(headerCI(seen, "anthropic-version"), std::string("2023-06-01"));
    // 127.0.0.1 是默认方言 → 不注入会话头
    DOCTEST_CHECK_EQ(countCI(seen, "x-opencode-session"), 0);

    upstream.stop();
    return true;
})
