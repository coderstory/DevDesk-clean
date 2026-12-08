// net.fetch 行为契约。全程离线：本地 platform::http::Server（127.0.0.1 随机口）当
// 假上游，绝不真外网请求（公司网环境 + 测试稳定性红线）。
// 覆盖面（每条对应一个真实事故面）：
//   - 本地固定响应 → body 命中（含 http→JSON 字符串回喂形状）
//   - 超长响应按 32KB 截断（对齐 agent_loop kMaxToolResultBytes 的上下文护栏，
//     防「长页面烧爆上下文致上游 400」复发）
//   - 非 http/https scheme 直接拒绝且不触网（scheme 白名单在 fetcher 之前）
//   - 缺 url 参数 → 可读错误
//   - 超时路径：短超时注入 + 本地慢 handler → 可读中文超时文案（含 curl 原文）
//   - 非 2xx → 错误文本含状态码
//   - 二进制 Content-Type → 「二进制/非文本」前缀 + 32KB 预算截断
// 跨文件前提：
//   - tests/doctest.h 极简框架：DOCTEST_CHECK 失败展开为 return false，断言必须平铺
//     （不进 lambda）。
//   - Server::start 同步 bind 但 listen 线程异步起——首连可能撞上未就绪，用例内
//     以「重试窗口内反复 execute」宽限（同 test_http_server.cpp 的 waitForReady 动机）。
#include "doctest.h"

#include "core/tool.h"
#include "module_agent/net_fetch_tool.h"
#include "platform/http_client.h"
#include "platform/http_server.h"
#include "platform/json.h"


namespace {

// contentJson 是 JSON 字符串（toolResultText 对 JSON 字符串原样透传）——
// 解出字符串即 LLM 实际看到的文本
bool decodeText(const core::Result<core::ToolResult>& r, std::string& out) {
    if (r.isFail()) return false;
    auto parsed = platform::json::parse(r.value().contentJson);
    if (parsed.isFail() || !parsed.value().isString()) return false;
    out = parsed.value().asString();
    return true;
}

// 用 JSON 字符串字面量拼 {"url": "..."} 参数（url 内是纯 ASCII，无转义问题）
std::string urlArgs(const std::string& url) {
    return "{\"url\":\"" + url + "\"}";
}

// listen 就绪宽限：2s 窗口内反复 execute，直到 pred 成立（各例判据不同：
// 成功 / 超时文案 / 404 文案）。返回 false 时 r/text 保留最后一次观测值供报错。
template <typename Pred>
bool fetchWithRetry(module::agent::NetFetchTool& tool, const std::string& url,
                    Pred pred, core::Result<core::ToolResult>& r,
                    std::string& text) {
    bool ok = false;
    for (int i = 0; i < 40 && !ok; ++i) {
        r = tool.execute(core::ToolArgs{urlArgs(url)});
        ok = pred(r, text);
        if (!ok) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return ok;
}

bool fetchSucceeds(const core::Result<core::ToolResult>& r, std::string& text) {
    return r.isOk() && !r.value().isError && decodeText(r, text);
}

bool errorTextContains(const core::Result<core::ToolResult>& r,
                       std::string& text, const char* needle) {
    if (r.isOk() && r.value().isError && decodeText(r, text)) {
        return text.find(needle) != std::string::npos;
    }
    return false;
}

std::string lastFailureText(const core::Result<core::ToolResult>& r) {
    return r.isOk() ? r.value().contentJson : r.errorMessage();
}

} // namespace

// 成功路径族：本地固定响应 / 100KB 长文本截断 / 40KB 二进制前缀+截断。三例壳相同
//（Server + route + NetFetchTool + fetchWithRetry + decode），差异只有响应形态与期望
// → 表驱动；每行判据逐条保留（行内断言执行数与原例相等）。
REGISTER_TEST(net_fetch_success_paths,
              "net.fetch: 成功路径族——固定响应命中 / 长文本按 32KB 截断（含尾注）/ 二进制前缀+截断", {
    struct Case {
        const char* tag;
        const char* path;
        const char* contentType;
        const char* head;      // 填充体之前先写的头部字节
        size_t fillerBytes;    // 填充体长度（'x' / 'B'）
        char fillerChar;
        const char* prefix;    // 必须以它开头（nullptr = 不判）
        const char* mustContain;
        size_t truncateUnder;  // 截断判据上限（0 = 不判截断）
    };
    const Case cases[] = {
        {"hello", "/hello", "text/plain", "NETFETCH-MARKER-OK", 0, ' ',
         nullptr, "NETFETCH-MARKER-OK", 0},
        // 100KB 文本：截断后 ≤32KB 且含「已截断」尾注（防长页面烧爆上下文，
        // 对齐 agent_loop kMaxToolResultBytes 护栏）
        {"big", "/big", "text/plain", "HEAD-", 100u * 1024u, 'x',
         "HEAD-", "已截断", 100u * 1024u},
        // 40KB「二进制」（ASCII 字节即够断言）：spec 前缀「二进制/非文本，已截断」
        {"bin", "/bin", "application/octet-stream", "BIN-HEAD", 40u * 1024u, 'B',
         "二进制/非文本，已截断", "BIN-HEAD", 7u + 40u * 1024u},
    };

    for (const auto& c : cases) {
        const std::string filler(c.fillerBytes, c.fillerChar);
        const std::string head(c.head);
        const std::string body = head + filler;
        platform::http::Server srv("127.0.0.1", 0);
        const std::string path(c.path);
        const std::string ctype(c.contentType);
        srv.route("GET", path,
                  [&body, &ctype](const platform::http::RequestCtx&,
                                  platform::http::ResponseWriter& w) {
                      w.setHeader("Content-Type", ctype);
                      w.write(body);
                      w.end();
                  });
        DOCTEST_REQUIRE(srv.start());
        module::agent::NetFetchTool tool;
        const std::string url =
            "http://127.0.0.1:" + std::to_string(srv.actualPort()) + path;

        core::Result<core::ToolResult> r;
        std::string text;
        const bool ok = fetchWithRetry(tool, url, fetchSucceeds, r, text);
        srv.stop();
        DOCTEST_REQUIRE_MESSAGE(ok, "本地 fetch 2s 内未成功: " + lastFailureText(r));
        if (c.prefix != nullptr) {
            DOCTEST_CHECK_MESSAGE(text.find(c.prefix) == 0,
                                  std::string(c.tag) + " 前缀不符（实测开头: " +
                                      text.substr(0, 32) + "）");
        }
        DOCTEST_CHECK_MESSAGE(text.find(c.mustContain) != std::string::npos,
                              std::string(c.tag) + " 缺 " + c.mustContain);
        if (c.fillerBytes > 0) {
            // 预算含尾注：最终文本恰 ≤32KB，loop 侧不再二切
            DOCTEST_CHECK_MESSAGE(
                text.size() <= 32u * 1024u,
                std::string(c.tag) + " 截断后应 ≤32KB，实测 " +
                    std::to_string(text.size()));
            DOCTEST_CHECK(text.size() < c.truncateUnder);   // 确实截了
        }
    }
    return true;
})

REGISTER_TEST(net_fetch_rejects_non_http_scheme,
              "net.fetch: 非 http/https scheme 拒绝且不触网（fetcher 零调用）", {
    int fetcherCalls = 0;
    module::agent::NetFetchTool tool(
        [&fetcherCalls](const platform::http::Request&) {
            ++fetcherCalls;   // scheme 校验在前，走到这里 = 校验失效
            platform::http::Response res;
            res.statusCode = 200;
            return core::Result<platform::http::Response>::ok(res);
        });

    auto r = tool.execute(core::ToolArgs{urlArgs("ftp://example.com/file")});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK(r.value().isError);
    std::string text;
    DOCTEST_REQUIRE(decodeText(r, text));
    DOCTEST_CHECK(text.find("http/https") != std::string::npos);
    DOCTEST_CHECK_EQ(fetcherCalls, 0);   // 拒绝发生在网络层之前

    // 缺 url 参数同批：可读错误 + 不触网
    auto r2 = tool.execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r2.isOk());
    DOCTEST_CHECK(r2.value().isError);
    std::string text2;
    DOCTEST_REQUIRE(decodeText(r2, text2));
    DOCTEST_CHECK(text2.find("url") != std::string::npos);
    DOCTEST_CHECK_EQ(fetcherCalls, 0);
    return true;
})

// 错误文本族：超时（短超时对本地慢 handler → 可读中文 + net.fetch 失败 前缀）与非 2xx
// （404 → 错误文本含状态码与响应片段）。两例壳相同（本地 Server + 起动竞态重试 + decode），
// 差异 = 响应形态与期望错误文案 → 表驱动；每行判据逐条保留。
REGISTER_TEST(net_fetch_error_text_family,
              "net.fetch: 错误文本族——超时 → 可读中文错误 / 非 2xx → 状态码 + 响应片段", {
    struct Case {
        const char* tag;
        const char* path;
        long delayMs;          // handler 挂起时长（0 = 立即回）
        int status;            // 0 = 不显式设状态（200）
        const char* body;
        long timeoutMs;        // 0 = 生产默认
        const char* needle;    // 起动竞态重试的收敛判据（命中即收）
    };
    const Case cases[] = {
        // 1.5s 响应 > 300ms 超时：curl 必走 CURLE_OPERATION_TIMEDOUT
        {"timeout", "/slow", 1500, 0, "late", 300, "超时"},
        // 起动竞态期是「连接失败」而非 404，重试直到出现真正的 404 文本
        {"404", "/missing", 0, 404, "nope-here", 0, "404"},
    };

    for (const auto& c : cases) {
        platform::http::Server srv("127.0.0.1", 0);
        const long delayMs = c.delayMs;
        const int status = c.status;
        const std::string body(c.body);
        srv.route("GET", c.path,
                  [delayMs, status, &body](const platform::http::RequestCtx&,
                                           platform::http::ResponseWriter& w) {
                      if (delayMs > 0) {
                          std::this_thread::sleep_for(
                              std::chrono::milliseconds(delayMs));
                      }
                      if (status != 0) w.setStatus(status);
                      w.write(body);
                      w.end();
                  });
        DOCTEST_REQUIRE(srv.start());
        // 生产 fetcher + 注入短超时（生产默认 10s，见 kNetFetchDefaultTimeoutMs）
        module::agent::NetFetchTool tool =
            c.timeoutMs > 0
                ? module::agent::NetFetchTool(module::agent::defaultNetFetcher,
                                              static_cast<int>(c.timeoutMs))
                : module::agent::NetFetchTool();
        const std::string url =
            "http://127.0.0.1:" + std::to_string(srv.actualPort()) + c.path;

        core::Result<core::ToolResult> r;
        std::string text;
        const std::string needle(c.needle);
        const bool seen = fetchWithRetry(
            tool, url,
            [needle](const core::Result<core::ToolResult>& rr, std::string& t) {
                return errorTextContains(rr, t, needle.c_str());
            },
            r, text);
        srv.stop();
        DOCTEST_REQUIRE_MESSAGE(seen,
                                std::string(c.tag) + " 未观测到错误文本（" +
                                    c.needle + "），实测: " + text);
        DOCTEST_CHECK(r.isOk());
        DOCTEST_CHECK(r.value().isError);
        if (c.timeoutMs > 0) {
            DOCTEST_CHECK(text.find("net.fetch 失败") == 0);
        } else {
            DOCTEST_CHECK(text.find("非 2xx") != std::string::npos);
            DOCTEST_CHECK(text.find("nope-here") != std::string::npos);   // 原因线索
        }
    }
    return true;
})
