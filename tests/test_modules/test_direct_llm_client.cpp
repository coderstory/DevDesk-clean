// tests/test_modules/test_direct_llm_client.cpp
// DirectLlmClient 契约：直连上游（不经本地代理）的请求组装、槽位解析、鉴权头三态、
// 上游方言、错误分类，以及**与代理解耦**的硬证据；协议规则与代理转发同源
// （platform/llm_upstream）的静态与动态证据。
//
// 跨文件前提：
//   - model 形参是槽位**键名**，客户端内部自行解析成实际 model id——形参原文不进 body。
//   - 配置来源 = core::LlmProfileSource（生产 = 激活 profile）；本文件一律注入
//     test_support::FakeProfileSource，不起代理、不发真实网络。
//   - 错误文案前缀「LLM 配置不可用」是 needsClaudePageHint 的匹配面（agent_module.h 契约），
//     文案一变 test_agent_ui.cpp 的前缀用例即红。
#include "doctest.h"
#include "test_support.h"

#include "claude_service.h"
#include "core/claude_proxy_service.h"
#include "core/llm_endpoint.h"
#include "core/result.h"
#include "core/service_locator.h"
#include "module_agent/direct_llm_client.h"
#include "platform/http_client.h"
#include "platform/llm_upstream.h"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <system_error>
#include <tuple>
#include <vector>

namespace {

// 捕获一次请求并回固定响应；calls 计数供「一个包都不发」类断言
struct Capture {
    platform::http::Request req;
    int calls = 0;
    int status = 200;
    std::string body =
        R"({"id":"m1","stop_reason":"end_turn","content":[{"type":"text","text":"hi"}],)"
        R"("usage":{"input_tokens":11,"output_tokens":7}})";

    module::agent::DirectLlmClient::HttpFn fn() {
        return [this](const platform::http::Request& r) {
            ++calls;
            req = r;
            platform::http::Response res;
            res.statusCode = status;
            res.body = body;
            return core::Result<platform::http::Response>::ok(res);
        };
    }
};

const char* const kModelsJson = R"({"sonnet":{"model":"claude-sonnet-4-5"}})";

// 造坏配置后发一次（注入假发送），回「配置不可用」类错误文案；成功 = 空串。
// sentOut 供「一个包都不发」断言。只回数据不做断言：断言须平铺在用例体
std::string configErrorTextFor(
    const std::function<void(test_support::FakeProfileSource&)>& mutate, bool* sentOut) {
    test_support::FakeProfileSource profile;
    mutate(profile);
    Capture cap;
    module::agent::DirectLlmClient client(profile, cap.fn());
    auto r = client.send({{"user", "[]"}}, "[]", "", "default");
    *sentOut = cap.calls > 0;
    return r.isOk() ? std::string() : r.errorMessage();
}

// src/module_agent 下全部 .h/.cpp 原文（递归；无权限目录跳过）。只回数据，
// 断言由调用方平铺——本函数不是用例体，不能用 DOCTEST_*。
struct AgentSourceFile {
    std::string name;
    std::string text;
};

std::vector<AgentSourceFile> readAgentSources(const std::filesystem::path& srcDir) {
    std::vector<AgentSourceFile> out;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(
        srcDir, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    while (!ec && it != end) {
        std::error_code entryEc;
        if (it->is_regular_file(entryEc)) {
            const std::string name = it->path().filename().string();
            const bool sourceLike =
                (name.size() > 4 && name.substr(name.size() - 4) == ".cpp") ||
                (name.size() > 2 && name.substr(name.size() - 2) == ".h");
            if (sourceLike) {
                std::ifstream in(it->path(), std::ios::binary);
                if (in.good()) {
                    out.push_back(
                        {it->path().string(),
                         std::string((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>())});
                }
            }
        }
        it.increment(ec);
    }
    return out;
}

} // namespace

REGISTER_TEST(direct_llm_client_posts_to_profile_upstream,
              "direct_llm_client: 直发 {baseUrl}/v1/messages（鉴权头 + 槽位解析 + 响应解析）", {
    test_support::FakeProfileSource profile;
    profile.profile.modelsConfigJson = kModelsJson;
    profile.profile.defaultModel = "claude-opus-4-1";
    Capture cap;
    module::agent::DirectLlmClient client(profile, cap.fn());

    std::vector<core::LlmMessage> msgs{{"user", R"([{"type":"text","text":"q"}])"}};
    auto r = client.send(msgs, R"([{"name":"t.a"}])", "sys-prompt", "sonnet");
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_EQ(cap.calls, 1);
    // 直连 = 上游 baseUrl 原样，绝不指向 127.0.0.1 本地代理
    DOCTEST_CHECK_EQ(cap.req.url, std::string("https://api.anthropic.com/v1/messages"));
    DOCTEST_CHECK_EQ(cap.req.method, std::string("POST"));
    DOCTEST_CHECK(cap.req.verifyTls);
    // 鉴权头与上游契约头由本客户端注入（代理路径里这活是代理干的）
    DOCTEST_CHECK_EQ(cap.req.headers["x-api-key"], std::string("sk-test-key"));
    DOCTEST_CHECK_EQ(cap.req.headers["Authorization"],
                     std::string("Bearer sk-test-key"));
    DOCTEST_CHECK_EQ(cap.req.headers["anthropic-version"],
                     std::string("2023-06-01"));
    DOCTEST_CHECK_EQ(cap.req.headers["content-type"], std::string("application/json"));
    DOCTEST_CHECK(cap.req.headers["User-Agent"].find("claude-cli") != std::string::npos);
    // body：model 是解析后的 id（不是槽位键名），其余字段按契约
    DOCTEST_CHECK(cap.req.body.find("\"model\":\"claude-sonnet-4-5\"") != std::string::npos);
    // body 里的 model 是解析后的 id：槽位键名不单独出现在 model 字段
    DOCTEST_CHECK(cap.req.body.find("\"model\":\"sonnet\"") == std::string::npos);
    DOCTEST_CHECK(cap.req.body.find("\"max_tokens\":4096") != std::string::npos);
    DOCTEST_CHECK(cap.req.body.find("\"system\":\"sys-prompt\"") != std::string::npos);
    DOCTEST_CHECK(cap.req.body.find("\"tools\":[{\"name\":\"t.a\"}]") != std::string::npos);
    // 响应解析
    DOCTEST_CHECK_EQ(r.value().stopReason, std::string("end_turn"));
    DOCTEST_CHECK_EQ(r.value().inputTokens, 11);
    DOCTEST_CHECK_EQ(r.value().outputTokens, 7);
    DOCTEST_CHECK(r.value().contentJson.find("\"text\":\"hi\"") != std::string::npos);
    return true;
})

REGISTER_TEST(direct_llm_client_slot_resolution,
              "direct_llm_client: 槽位解析（def≡default / default 回落 profile.model / 未配置→fail）", {
    test_support::FakeProfileSource profile;
    profile.profile.modelsConfigJson = kModelsJson;
    profile.profile.defaultModel = "claude-opus-4-1";

    // def ≡ default；models_config 缺 default 槽 → 回落 profile.model
    for (const char* slot : {"default", "def"}) {
        Capture cap;
        module::agent::DirectLlmClient client(profile, cap.fn());
        auto r = client.send({{"user", "[]"}}, "[]", "", slot);
        DOCTEST_REQUIRE(r.isOk());
        DOCTEST_CHECK(cap.req.body.find("\"model\":\"claude-opus-4-1\"") !=
                      std::string::npos);
    }
    // 已配置槽位取 models_config 里的 id
    {
        Capture cap;
        module::agent::DirectLlmClient client(profile, cap.fn());
        DOCTEST_REQUIRE(client.send({{"user", "[]"}}, "[]", "", "sonnet").isOk());
        DOCTEST_CHECK(cap.req.body.find("\"model\":\"claude-sonnet-4-5\"") !=
                      std::string::npos);
    }
    // 未配置槽位 / 未知槽位键 → fail 且不发包
    for (const char* slot : {"haiku", "bogus"}) {
        Capture cap;
        module::agent::DirectLlmClient client(profile, cap.fn());
        auto r = client.send({{"user", "[]"}}, "[]", "", slot);
        DOCTEST_CHECK(r.isFail());
        DOCTEST_CHECK_EQ(cap.calls, 0);
    }
    // models_config 空串：default 仍回落 profile.model，其余槽位无解析
    {
        profile.profile.modelsConfigJson.clear();
        Capture cap;
        module::agent::DirectLlmClient client(profile, cap.fn());
        DOCTEST_REQUIRE(client.send({{"user", "[]"}}, "[]", "", "default").isOk());
        DOCTEST_CHECK(cap.req.body.find("\"model\":\"claude-opus-4-1\"") !=
                      std::string::npos);
        auto sonnet = client.send({{"user", "[]"}}, "[]", "", "sonnet");
        DOCTEST_CHECK(sonnet.isFail());
    }
    return true;
})

REGISTER_TEST(direct_llm_client_auth_field_three_states,
              "direct_llm_client: authField 三态（both 双发 / bearer 只 Bearer / api_key 只 x-api-key）", {
    for (const auto& [field, wantApiKey, wantBearer] :
         std::vector<std::tuple<std::string, bool, bool>>{
             {"both", true, true}, {"bearer", false, true}, {"api_key", true, false}}) {
        test_support::FakeProfileSource profile;
        profile.profile.authField = field;
        Capture cap;
        module::agent::DirectLlmClient client(profile, cap.fn());
        DOCTEST_REQUIRE(client.send({{"user", "[]"}}, "[]", "", "default").isOk());
        DOCTEST_CHECK_EQ(cap.req.headers.count("x-api-key") != 0, wantApiKey);
        DOCTEST_CHECK_EQ(cap.req.headers.count("Authorization") != 0, wantBearer);
    }
    return true;
})

REGISTER_TEST(direct_llm_client_config_errors_do_not_send,
              "direct_llm_client: 四类配置不可用 → fail 且一个包都不发（前缀供「去 Claude 页」引导）", {
    // ① 无激活 profile（来源自身失败，文案原样带出）
    {
        test_support::FakeProfileSource profile;
        profile.failWith = "没有激活的 Claude profile，请在 DevDesk 的 Claude 页选中 "
                           "Profile 并点击「启用」";
        Capture cap;
        module::agent::DirectLlmClient client(profile, cap.fn());
        auto r = client.send({{"user", "[]"}}, "[]", "", "default");
        DOCTEST_REQUIRE(r.isFail());
        DOCTEST_CHECK(r.errorCode() == core::ErrorCode::ValidationError);
        DOCTEST_CHECK(r.errorMessage().rfind("LLM 配置不可用", 0) == 0);
        DOCTEST_CHECK(r.errorMessage().find("没有激活的 Claude profile") !=
                      std::string::npos);
        DOCTEST_CHECK_EQ(cap.calls, 0);
    }
    // ② 未配 Base URL ③ 未配 API Key ④ 槽位未配置。断言平铺（本框架 DOCTEST_CHECK
    // 失败展开为 return false，进 lambda 会退成「lambda 内绿」，故只回传数据）
    bool sent = true;   // 起点 true：任何一次误发包都会把下方断言打红
    const std::string noBaseUrl = configErrorTextFor(
        [](test_support::FakeProfileSource& p) { p.profile.baseUrl.clear(); }, &sent);
    DOCTEST_REQUIRE(noBaseUrl.size() > 0);
    DOCTEST_CHECK(noBaseUrl.find("Base URL") != std::string::npos);
    DOCTEST_CHECK_FALSE(sent);
    sent = true;
    const std::string noKey = configErrorTextFor(
        [](test_support::FakeProfileSource& p) { p.profile.apiKeyPlain.clear(); }, &sent);
    DOCTEST_REQUIRE(noKey.size() > 0);
    DOCTEST_CHECK(noKey.find("API Key") != std::string::npos);
    DOCTEST_CHECK_FALSE(sent);
    sent = true;
    const std::string noSlot = configErrorTextFor(
        [](test_support::FakeProfileSource& p) { p.profile.defaultModel.clear(); }, &sent);
    DOCTEST_REQUIRE(noSlot.size() > 0);
    DOCTEST_CHECK(noSlot.find("无法解析模型槽位") != std::string::npos);
    DOCTEST_CHECK_FALSE(sent);
    return true;
})

REGISTER_TEST(direct_llm_client_upstream_status_and_network_errors,
              "direct_llm_client: 上游 401 → HttpError（带状态码）；网络失败 → 原样透传错误码", {
    {
        test_support::FakeProfileSource profile;
        Capture cap;
        cap.status = 401;
        cap.body = R"({"error":{"type":"authentication_error"}})";
        module::agent::DirectLlmClient client(profile, cap.fn());
        auto r = client.send({{"user", "[]"}}, "[]", "", "default");
        DOCTEST_REQUIRE(r.isFail());
        DOCTEST_CHECK(r.errorCode() == core::ErrorCode::HttpError);
        DOCTEST_CHECK(r.errorMessage().find("401") != std::string::npos);
    }
    {
        test_support::FakeProfileSource profile;
        module::agent::DirectLlmClient client(
            profile, [](const platform::http::Request&) {
                return core::Result<platform::http::Response>::fail(
                    core::ErrorCode::NetworkUnreachable, "connection refused");
            });
        auto r = client.send({{"user", "[]"}}, "[]", "", "default");
        DOCTEST_REQUIRE(r.isFail());
        DOCTEST_CHECK(r.errorCode() == core::ErrorCode::NetworkUnreachable);
        DOCTEST_CHECK(r.errorMessage().find("connection refused") != std::string::npos);
    }
    return true;
})

REGISTER_TEST(direct_llm_client_base_url_with_v1,
              "direct_llm_client: base 自带 /v1（OpenCode Go）不重复拼 /v1/v1/messages", {
    test_support::FakeProfileSource profile;
    profile.profile.baseUrl = "https://opencode.ai/zen/go/v1";
    Capture cap;
    module::agent::DirectLlmClient client(profile, cap.fn());
    DOCTEST_REQUIRE(client.send({{"user", "[]"}}, "[]", "", "default").isOk());
    DOCTEST_CHECK_EQ(cap.req.url, std::string("https://opencode.ai/zen/go/v1/messages"));
    DOCTEST_CHECK_EQ(cap.req.headers.count("x-opencode-session"), size_t(1));
    return true;
})

REGISTER_TEST(direct_llm_client_opencode_dialect,
              "direct_llm_client: opencode 方言 host 推断（x-opencode-session）+ [1M] 全网关剥", {
    const auto sendOnce = [](test_support::FakeProfileSource& profile,
                             Capture& cap) {
        module::agent::DirectLlmClient client(profile, cap.fn());
        return client.send({{"user", "[]"}}, "[]", "", "default");
    };
    // host 推断：zen.opencode.ai → 会话头 + 模型名剥 [1M]
    {
        test_support::FakeProfileSource profile;
        profile.profile.baseUrl = "https://zen.opencode.ai";
        profile.profile.defaultModel = "claude-sonnet-4-5[1M]";
        Capture cap;
        DOCTEST_REQUIRE(sendOnce(profile, cap).isOk());
        DOCTEST_CHECK_EQ(cap.req.headers.count("x-opencode-session"), size_t(1));
        DOCTEST_CHECK(cap.req.headers["x-opencode-session"].size() == 32);
        DOCTEST_CHECK(cap.req.body.find("\"model\":\"claude-sonnet-4-5\"") !=
                      std::string::npos);
    }
    // 非 opencode 的通用网关：无会话头，但 [1M] 网关一律剥
    {
        test_support::FakeProfileSource profile;
        profile.profile.defaultModel = "claude-sonnet-4-5[1M]";
        Capture cap;
        DOCTEST_REQUIRE(sendOnce(profile, cap).isOk());
        DOCTEST_CHECK_EQ(cap.req.headers.count("x-opencode-session"), size_t(0));
        DOCTEST_CHECK(cap.req.body.find("[1M]") == std::string::npos);
    }
    // 非 opencode profile + 槽位值带 [1M] → 发出的请求体 model 不含 [1M] 且前缀完整
    {
        test_support::FakeProfileSource profile;
        profile.profile.baseUrl = "https://codingxrui.geely-test.com/bailian/anthropic";
        profile.profile.defaultModel = "bailian/qwen3.8-max[1M]";
        Capture cap;
        DOCTEST_REQUIRE(sendOnce(profile, cap).isOk());
        DOCTEST_CHECK_EQ(cap.req.headers.count("x-opencode-session"), size_t(0));
        DOCTEST_CHECK(cap.req.body.find("[1M]") == std::string::npos);
        DOCTEST_CHECK(cap.req.body.find(
            "\"model\":\"bailian/qwen3.8-max\"") != std::string::npos);
    }
    // 标记家族全量回归（UAT5：旧「尾部恰为 [1M]」匹配漏掉的变体逐个钉住——
    // 模型名含「[1M]」/任何「[」标记时，发出的请求 model 必须已截断）：
    //   ① 小写 [1m]（cc-switch 大小写不定）② [200K]（非 1M 家族标记）
    //   ③ 标记后还挂尾巴 ④ 标记前带空格 ⑤ 无标记纯 trim
    {
        struct MarkerCase {
            const char* model;
            const char* expect;
        };
        const MarkerCase cases[] = {
            {"fangzhou/glm-5.3[1m]", "fangzhou/glm-5.3"},
            {"glm-5.3[200K]", "glm-5.3"},
            {"glm-5.3[1M]-preview", "glm-5.3"},
            {"glm-5.3 [1M]", "glm-5.3"},
            {"glm-5.3  ", "glm-5.3"},
        };
        for (const auto& c : cases) {
            test_support::FakeProfileSource profile;
            profile.profile.defaultModel = c.model;
            Capture cap;
            DOCTEST_REQUIRE(sendOnce(profile, cap).isOk());
            const std::string expectModel = "\"model\":\"" + std::string(c.expect) + "\"";
            DOCTEST_CHECK_MESSAGE(
                cap.req.body.find(expectModel) != std::string::npos,
                "模型名「" + std::string(c.model) + "」截断后应发出 " + expectModel +
                    "，实测 body: " + cap.req.body.substr(0, 160));
        }
    }
    return true;
})

// 解耦硬证据：代理「未运行」的最强形态 = 进程内连服务对象都不存在
// （ClaudeService 单例 null，test_main 每用例复位）+ ServiceLocator 未注册
// IClaudeProxyService。此状态下直连端点仍能组出完整请求并走到 HTTP 发送缝。
REGISTER_TEST(direct_llm_client_sends_without_any_proxy_service,
              "direct_llm_client: 无 ClaudeService 单例 / 无 IClaudeProxyService 注册时仍能组请求并走到发送缝", {
    DOCTEST_REQUIRE_MESSAGE(::module::claude::ClaudeService::global() == nullptr,
                            "前提不成立：进程内存在 ClaudeService 单例（代理服务对象在）");
    DOCTEST_REQUIRE_MESSAGE(
        ::core::ServiceLocator::requireService<::core::IClaudeProxyService>().isFail(),
        "前提不成立：IClaudeProxyService 已注册（代理服务可达）");

    test_support::FakeProfileSource profile;
    Capture cap;
    module::agent::DirectLlmClient client(profile, cap.fn());
    auto r = client.send({{"user", R"([{"type":"text","text":"q"}])"}}, "[]", "",
                         "default");
    DOCTEST_REQUIRE_MESSAGE(r.isOk(), "代理缺席时直连端点失败: " + r.errorMessage());
    DOCTEST_CHECK_EQ(cap.calls, 1);
    DOCTEST_CHECK_EQ(cap.req.url, std::string("https://api.anthropic.com/v1/messages"));
    DOCTEST_CHECK(cap.req.headers.count("x-api-key") == 1);
    return true;
})

// F1-1 静态守卫：src/module_agent（递归，含子目录）不得再出现 LLM 协议实现（URL 拼接 /
// 方言 / 标记剥离 / 会话头 / UA）与 Claude 接管面符号。协议唯一实现在 platform/llm_upstream，
// 智能体侧只许调用；接管归 claude_proxy 模块。
REGISTER_TEST(direct_llm_client_no_protocol_code_in_agent_module,
              "direct_llm_client: module_agent 零协议字面量/接管符号（F1-1 静态守卫）", {
    const std::filesystem::path srcDir =
        std::filesystem::path(DEVDESK_SOURCE_DIR) / "src" / "module_agent";
    std::error_code ec;
    DOCTEST_REQUIRE_MESSAGE(std::filesystem::is_directory(srcDir, ec),
                            "找不到 src/module_agent：" + srcDir.string());
    // 精确符号/字面量：会误伤无关代码的形态（find('[') / "[1M]" 等）刻意不在此列
    const char* const banned[] = {
        "joinLlmUpstreamUrl", "/v1/messages", "opencode.ai",
        "x-opencode-session", "claude-cli/2.1.0", "stripOneMSuffix",
        "isOpencodeHost", "isOpencodeZen",
        // 接管面：智能体不得触碰 Claude Code 配置接管（F2-1 静态面）
        "settings_sync", "takeOver", "syncTakeOver", "setSettingsSyncPaths",
    };
    const std::vector<AgentSourceFile> files = readAgentSources(srcDir);
    int filesCovered = 0;
    for (const auto& f : files) {
        ++filesCovered;
        for (const char* pat : banned) {
            DOCTEST_CHECK_MESSAGE(f.text.find(pat) == std::string::npos,
                                  f.name + " 仍含禁用符号「" + pat + "」");
        }
    }
    DOCTEST_CHECK_MESSAGE(filesCovered > 10,
                          "扫描文件数过少（" + std::to_string(filesCovered) + "），守卫可能失效");
    return true;
})

// F1-2 协议函数入参形态同源：代理三处传给平台协议层的 URL 入参形态（探测常量 / 缓冲
// 客户端 path / 流式外层 trim）与智能体真实产出，经同一平台函数得到逐字相同的上游 URL；
// base 自带 /v1 时不出现 /v1/v1/（bug#544 回归）。本用例钉的是「入参形态同源」；
// 探测 / 缓冲 / 流式三处真入口的接线同源由 test_claude_service / test_proxy_router 承接。
REGISTER_TEST(direct_llm_client_same_upstream_url_across_channels,
              "direct_llm_client: 各通道 URL 入参形态经同一协议函数产出同一上游 URL（F1-2）", {
    // 智能体侧真实产出
    test_support::FakeProfileSource profile;
    profile.profile.baseUrl = "https://opencode.ai/zen/go/v1";
    Capture cap;
    module::agent::DirectLlmClient client(profile, cap.fn());
    DOCTEST_REQUIRE(client.send({{"user", "[]"}}, "[]", "", "default").isOk());

    // 代理三处的输入形态：探测传 /v1/messages 常量；缓冲传客户端 path；流式同名 path。
    // 注意本框架断言失败展开为 return false——不能进 lambda（只退出 lambda），
    // 所以 lambda 只回数据，断言平铺在外面。
    struct UrlProbe {
        bool ok = false;
        std::string url;
    };
    const auto runProxyShape = [&](const std::string& pathOrUrl) {
        platform::http::Request req;
        req.method = "POST";
        req.url = pathOrUrl;
        req.body = R"({"model":"m","max_tokens":1})";
        auto applied = platform::llm::applyUpstreamProtocol(
            req, profile.profile.baseUrl, profile.profile.apiKeyPlain,
            platform::llm::AuthField::Both, "0123456789abcdef0123456789abcdef");
        UrlProbe out;
        out.ok = applied.isOk();
        out.url = req.url;
        return out;
    };
    const UrlProbe probeUrl = runProxyShape(platform::llm::kMessagesPath);
    const UrlProbe bufferUrl = runProxyShape("/v1/messages");
    const UrlProbe streamUrl = runProxyShape("  /v1/messages  ");   // 流式路径外层 trim

    DOCTEST_REQUIRE(probeUrl.ok);
    DOCTEST_REQUIRE(bufferUrl.ok);
    DOCTEST_REQUIRE(streamUrl.ok);
    DOCTEST_CHECK_EQ(cap.req.url, probeUrl.url);
    DOCTEST_CHECK_EQ(cap.req.url, bufferUrl.url);
    DOCTEST_CHECK_EQ(cap.req.url, streamUrl.url);
    DOCTEST_CHECK_EQ(cap.req.url,
                     std::string("https://opencode.ai/zen/go/v1/messages"));
    DOCTEST_CHECK(cap.req.url.find("/v1/v1/") == std::string::npos);
    // 鉴权头现场与代理侧同源函数一致（provider 侧注入的键集合）
    DOCTEST_CHECK_EQ(cap.req.headers.count("x-api-key"), size_t(1));
    DOCTEST_CHECK_EQ(cap.req.headers.count("Authorization"), size_t(1));
    DOCTEST_CHECK_EQ(cap.req.headers["anthropic-version"],
                     std::string("2023-06-01"));
    return true;
})

// F2-1 代理关：智能体可跑，且接管替身文件一字节不动、mtime 不变。审查要求「非恒真」：
// 进程内放一个能解析到接管路径的真实 ClaudeService（代理不启动），先断言前提成立，
// 再分别以任务形态与草稿形态各发一次——若客户端任一环节碰了接管文件，断言即红。
REGISTER_TEST(direct_llm_client_runs_with_proxy_off_without_touching_settings_file,
              "direct_llm_client: 代理关时智能体可跑且 settings 替身零改动（F2-1）", {
    test_support::TempDir dir("agent_proxy_off");
    const std::filesystem::path settingsFile = dir.file("settings.json");
    const std::string original = R"({"env":{"FOO":"bar"}})";
    dir.write(settingsFile, original);
    const auto mtimeBefore = std::filesystem::last_write_time(settingsFile);

    // 真实服务对象 + 接管路径注入（不 startProxy：接管触发点不参与本用例）
    test_support::TestDb tdb("devdesk_test_agent_", "proxyoff");
    ::module::claude::ClaudeService svc(tdb.handle());
    ::module::claude::settings_sync::Paths paths;
    paths.settingsFile = settingsFile;
    paths.db = &tdb.handle();
    svc.setSettingsSyncPaths(paths);
    // test_main 每用例后把单例拉回 nullptr，故此处直接登记即可（不引入新守卫类型）
    ::module::claude::ClaudeService::setGlobal(&svc);

    // 前提：服务在（单例可达）且其同步路径确为该临时文件
    DOCTEST_REQUIRE(::module::claude::ClaudeService::global() == &svc);
    DOCTEST_REQUIRE(svc.settingsSyncPaths().settingsFile == settingsFile);

    test_support::FakeProfileSource profile;
    Capture cap;
    module::agent::DirectLlmClient client(profile, cap.fn());
    // 任务形态（带 tools + system prompt）
    auto taskR = client.send({{"user", R"([{"type":"text","text":"q"}])"}},
                             R"([{"name":"t.a"}])", "sys", "default");
    DOCTEST_REQUIRE_MESSAGE(taskR.isOk(), "任务形态请求失败: " + taskR.errorMessage());
    // 草稿形态（无 tools 的纯文本补全）
    auto draftR = client.send({{"user", R"([{"type":"text","text":"d"}])"}}, "", "sys",
                              "default");
    DOCTEST_REQUIRE_MESSAGE(draftR.isOk(), "草稿形态请求失败: " + draftR.errorMessage());
    DOCTEST_CHECK_EQ(cap.calls, 2);

    DOCTEST_CHECK_EQ(dir.read(settingsFile), original);
    DOCTEST_CHECK(std::filesystem::last_write_time(settingsFile) == mtimeBefore);
    return true;
})

// F3-2 解耦守卫（本用例名按审查结论改为「不依赖代理运行面」）：DirectLlmClient 全文不读
// IClaudeProxyService，故「代理关」与「适配器登记进定位器」两态请求必然逐项相同——这本身
// 就是客户端与代理运行面解耦的证据，而非「两态各走一条路」。适配器绑的是 global() 空单例，
// 客户端即便误读也只会拿到 fail/no-op，仍不改变产出。
REGISTER_TEST(direct_llm_client_request_identical_proxy_on_and_off,
              "direct_llm_client: 客户端不依赖代理运行面——定位器登记前后请求逐项相同（F3-2 解耦守卫）", {
    test_support::FakeProfileSource profile;
    profile.profile.baseUrl = "https://zen.opencode.ai";

    Capture offCap;
    module::agent::DirectLlmClient offClient(profile, offCap.fn());
    DOCTEST_REQUIRE(offClient.send({{"user", "[]"}}, "[]", "sys", "default").isOk());

    ::core::GlobalClaudeProxyService<::module::claude::ClaudeService> adapter;
    ::core::ScopedService<::core::IClaudeProxyService> registered{&adapter};
    Capture onCap;
    module::agent::DirectLlmClient onClient(profile, onCap.fn());
    DOCTEST_REQUIRE(onClient.send({{"user", "[]"}}, "[]", "sys", "default").isOk());

    DOCTEST_CHECK_EQ(offCap.req.url, onCap.req.url);
    DOCTEST_CHECK_EQ(offCap.req.method, onCap.req.method);
    DOCTEST_CHECK_EQ(offCap.req.body, onCap.req.body);
    DOCTEST_CHECK_EQ(offCap.req.timeoutMs, onCap.req.timeoutMs);
    DOCTEST_CHECK_EQ(offCap.req.verifyTls, onCap.req.verifyTls);
    // 头集逐项相同（会话 id 在智能体侧是进程级稳定一份，两态同值）
    DOCTEST_CHECK_EQ(offCap.req.headers.size(), onCap.req.headers.size());
    for (const auto& kv : offCap.req.headers) {
        DOCTEST_CHECK_MESSAGE(onCap.req.headers.count(kv.first) == 1,
                             "代理开后缺头 " + kv.first);
        DOCTEST_CHECK_EQ(onCap.req.headers.at(kv.first), kv.second);
    }
    return true;
})
