#include "doctest.h"
#include "platform/http_server.h"

#include <algorithm>
#include <chrono>
#include <thread>

#include <curl/curl.h>

namespace {

// libcurl write callback：把所有响应字节追加到 out
size_t curlWriteCb(void* contents, size_t size, size_t nmemb, void* userp) {
    auto* out = static_cast<std::string*>(userp);
    size_t total = size * nmemb;
    out->append(static_cast<const char*>(contents), total);
    return total;
}

struct CurlGlobalInit {
    CurlGlobalInit() { curl_global_init(CURL_GLOBAL_DEFAULT); }
    ~CurlGlobalInit() { curl_global_cleanup(); }
};

// 在测试进程内做一次全局 init（每个测试共享）
const CurlGlobalInit& curlInit() {
    static CurlGlobalInit g;
    return g;
}

// 本文件所有客户端请求都打 127.0.0.1（本用例自己起的 server）：必须设 NOPROXY，
// 否则环境里存在 http_proxy 时请求会被送到代理（验收要求在 HTTP_PROXY=… 的 shell
// 下同样全绿）。
void setNoProxy(CURL* curl) {
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "localhost,127.0.0.1,::1");
}

// 同步 GET，返回 statusCode（输出参数：body）
long httpGet(const std::string& url, std::string& body,
             const std::string& bearerToken = "") {
    curlInit();
    CURL* curl = curl_easy_init();
    if (!curl) return 0;
    body.clear();
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 5000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    setNoProxy(curl);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);

    struct curl_slist* headers = nullptr;
    if (!bearerToken.empty()) {
        std::string h = "Authorization: Bearer " + bearerToken;
        headers = curl_slist_append(headers, h.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }

    CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    if (rc == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    }
    if (headers) curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return status;
}

// 同步 POST，返回 statusCode（输出参数：body）
long httpPost(const std::string& url, const std::string& payload,
              std::string& body, const std::string& bearerToken = "") {
    curlInit();
    CURL* curl = curl_easy_init();
    if (!curl) return 0;
    body.clear();
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 5000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    setNoProxy(curl);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE,
                     static_cast<long>(payload.size()));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);

    struct curl_slist* headers = nullptr;
    std::string ctype = "Content-Type: application/json";
    headers = curl_slist_append(headers, ctype.c_str());
    if (!bearerToken.empty()) {
        std::string h = "Authorization: Bearer " + bearerToken;
        headers = curl_slist_append(headers, h.c_str());
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    if (rc == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return status;
}

// libcurl header callback：把响应头原始行追加到 out（含状态行）
size_t curlHeaderCb(char* buffer, size_t size, size_t nitems, void* userp) {
    auto* out = static_cast<std::string*>(userp);
    out->append(buffer, size * nitems);
    return size * nitems;
}

// 同步 GET：可带多份自定义请求头（同名不同拼写也照发），并抓取原始响应头文本
long httpGetFull(const std::string& url,
                 const std::vector<std::string>& reqHeaders,
                 std::string& respBody, std::string& rawRespHeaders) {
    curlInit();
    CURL* curl = curl_easy_init();
    if (!curl) return 0;
    respBody.clear();
    rawRespHeaders.clear();
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 5000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    setNoProxy(curl);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &respBody);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curlHeaderCb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &rawRespHeaders);

    struct curl_slist* headers = nullptr;
    for (const auto& h : reqHeaders) {
        headers = curl_slist_append(headers, h.c_str());
    }
    if (headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    if (rc == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    }
    if (headers) curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return status;
}

// 等待服务最多 maxMs 启动可连接
bool waitForReady(int port, int maxMs = 2000) {
    auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start <
           std::chrono::milliseconds(maxMs)) {
        std::string body;
        long status = httpGet("http://127.0.0.1:" + std::to_string(port) +
                              "/__ping__", body);
        if (status != 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

}  // namespace

REGISTER_TEST(http_server_basic_get, "http_server: GET handler responds", {
    platform::http::Server srv("127.0.0.1", 0);
    int capturedStatus = 0;
    std::string capturedPath;
    srv.route("GET", "/hello", [&](const platform::http::RequestCtx& ctx,
                                  platform::http::ResponseWriter& w) {
        capturedStatus = (ctx.method == "GET") ? 1 : 0;
        capturedPath = ctx.path;
        w.setStatus(200);
        w.setHeader("Content-Type", "text/plain");
        w.write("OK");
        w.end();
    });
    DOCTEST_CHECK(srv.start());
    DOCTEST_CHECK(srv.isRunning());
    int port = srv.actualPort();
    DOCTEST_CHECK(port > 0);
    DOCTEST_CHECK(waitForReady(port));

    std::string body;
    long status = httpGet("http://127.0.0.1:" + std::to_string(port) +
                          "/hello", body);
    DOCTEST_CHECK_EQ(status, 200L);
    DOCTEST_CHECK_EQ(body, std::string("OK"));
    DOCTEST_CHECK_EQ(capturedStatus, 1);
    DOCTEST_CHECK_EQ(capturedPath, std::string("/hello"));

    srv.stop();
    DOCTEST_CHECK_FALSE(srv.isRunning());
    return true;
})

REGISTER_TEST(http_server_post_body, "http_server: POST handler reads body", {
    platform::http::Server srv("127.0.0.1", 0);
    std::string receivedBody;
    srv.route("POST", "/echo", [&](const platform::http::RequestCtx& ctx,
                                   platform::http::ResponseWriter& w) {
        receivedBody = ctx.body;
        w.setStatus(201);
        w.write("got:" + ctx.body);
        w.end();
    });
    DOCTEST_CHECK(srv.start());
    int port = srv.actualPort();
    DOCTEST_CHECK(waitForReady(port));

    std::string body;
    long status = httpPost("http://127.0.0.1:" + std::to_string(port) +
                           "/echo", "ping", body, "");
    DOCTEST_CHECK_EQ(status, 201L);
    DOCTEST_CHECK_EQ(body, std::string("got:ping"));
    DOCTEST_CHECK_EQ(receivedBody, std::string("ping"));

    srv.stop();
    return true;
})

// 路由表本身的两条判定：未命中路径回 404；handler 内的自定义状态码与头被原样回写。
// 两者骨架相同（起服 → 单次 GET → 断言），逐行只换路由、期望状态与 body。
REGISTER_TEST(http_server_routing_table,
              "http_server: 未命中路径 404 / handler 自定义状态码与头", {
    struct Case {
        const char* routePath;
        int handlerStatus;
        const char* handlerBody;
        bool customHeaders;   // true = handler 里写 X-Custom + Content-Type
        const char* reqPath;
        long expectStatus;
        const char* expectBody;   // nullptr = 原用例不断言 body
    };
    const Case cases[] = {
        // 未命中路径：handler 挂在 /known，请求 /unknown → 404（原用例只断言状态码）
        {"/known", 200, "known", false, "/unknown", 404L, nullptr},
        // 自定义状态码 418 与头（X-Custom / Content-Type）被原样回写
        {"/x", 418, "teapot", true, "/x", 418L, "teapot"},
    };
    for (const Case& c : cases) {
        platform::http::Server srv("127.0.0.1", 0);
        const int handlerStatus = c.handlerStatus;
        const std::string handlerBody = c.handlerBody;
        const bool customHeaders = c.customHeaders;
        srv.route("GET", c.routePath, [handlerStatus, handlerBody, customHeaders](
                                          const platform::http::RequestCtx&,
                                          platform::http::ResponseWriter& w) {
            w.setStatus(handlerStatus);
            if (customHeaders) {
                w.setHeader("X-Custom", "yes");
                w.setHeader("Content-Type", "text/plain");
            }
            w.write(handlerBody.c_str());
            w.end();
        });
        DOCTEST_CHECK(srv.start());
        int port = srv.actualPort();
        DOCTEST_CHECK(waitForReady(port));

        std::string body;
        long status = httpGet("http://127.0.0.1:" + std::to_string(port) +
                              c.reqPath, body);
        DOCTEST_CHECK_EQ(status, c.expectStatus);
        if (c.expectBody) DOCTEST_CHECK_EQ(body, std::string(c.expectBody));

        srv.stop();
    }
    return true;
})

// 无鉴权是**有前提**的：Server 只 bind 127.0.0.1（代理仅本机访问）。若哪天改成
// bind 0.0.0.0，「带不带 Authorization 都放行」就从设计变成漏洞——改 bind 时必须
// 同时给这个服务端加鉴权。

REGISTER_TEST(http_server_no_auth_required,
              "http_server: no auth required, any request passes through", {
    platform::http::Server srv("127.0.0.1", 0);

    int handledCount = 0;
    srv.route("GET", "/v1/chat",
              [&](const platform::http::RequestCtx&,
                  platform::http::ResponseWriter& w) {
                  ++handledCount;
                  w.setStatus(200);
                  w.write("ok");
                  w.end();
              });
    DOCTEST_CHECK(srv.start());
    int port = srv.actualPort();
    DOCTEST_CHECK(waitForReady(port));

    // 不带 Authorization：放行
    std::string body;
    long statusNoToken = httpGet("http://127.0.0.1:" +
                                 std::to_string(port) + "/v1/chat", body);
    DOCTEST_CHECK_EQ(statusNoToken, 200L);
    DOCTEST_CHECK_EQ(body, std::string("ok"));

    // 带任意 Authorization：同样放行（代理不看该头）
    std::string bodyAny;
    long statusAnyToken = httpGet(
        "http://127.0.0.1:" + std::to_string(port) + "/v1/chat", bodyAny,
        "whatever-token");
    DOCTEST_CHECK_EQ(statusAnyToken, 200L);
    DOCTEST_CHECK_EQ(bodyAny, std::string("ok"));
    DOCTEST_CHECK_EQ(handledCount, 2);

    srv.stop();
    return true;
})

REGISTER_TEST(http_server_stop_restart, "http_server: stop and start cycles", {
    platform::http::Server srv("127.0.0.1", 0);
    srv.route("GET", "/ping", [](const platform::http::RequestCtx&,
                                 platform::http::ResponseWriter& w) {
        w.write("pong");
        w.end();
    });

    for (int i = 0; i < 3; ++i) {
        DOCTEST_CHECK(srv.start());
        int port = srv.actualPort();
        DOCTEST_CHECK(waitForReady(port));
        std::string body;
        long status =
            httpGet("http://127.0.0.1:" + std::to_string(port) + "/ping", body);
        DOCTEST_CHECK_EQ(status, 200L);
        DOCTEST_CHECK_EQ(body, std::string("pong"));
        srv.stop();
        DOCTEST_CHECK_FALSE(srv.isRunning());
    }
    return true;
})

REGISTER_TEST(http_server_body_size_limit,
              "http_server: 请求体 >10MB 拒绝（413），边界 10MB 通过", {
    platform::http::Server srv("127.0.0.1", 0);
    int handlerCalls = 0;
    srv.route("POST", "/echo",
              [&](const platform::http::RequestCtx& ctx,
                  platform::http::ResponseWriter& w) {
                  ++handlerCalls;
                  w.setStatus(200);
                  w.write("len:" + std::to_string(ctx.body.size()));
                  w.end();
              });
    DOCTEST_CHECK(srv.start());
    int port = srv.actualPort();
    DOCTEST_CHECK(waitForReady(port));

    // 边界语义是**含** kMaxBodyBytes：恰好等于上限通过，超一字节 413 且 handler
    // 不执行（413 由 server 层在读 body 前判掉，不靠 handler 自觉拒绝）。
    const std::string exact(platform::http::kMaxBodyBytes, 'x');
    std::string body;
    long statusExact = httpPost(
        "http://127.0.0.1:" + std::to_string(port) + "/echo", exact, body);
    DOCTEST_CHECK_EQ(statusExact, 200L);
    DOCTEST_CHECK_EQ(body,
                     std::string("len:") + std::to_string(exact.size()));

    // 超限 → 413，handler 不执行（handlerCalls 不变才是「没进 handler」的证据）
    const std::string over(platform::http::kMaxBodyBytes + 1, 'x');
    const int callsBefore = handlerCalls;
    long statusOver = httpPost(
        "http://127.0.0.1:" + std::to_string(port) + "/echo", over, body);
    DOCTEST_CHECK_EQ(statusOver, 413L);
    DOCTEST_CHECK_EQ(handlerCalls, callsBefore);

    srv.stop();
    return true;
})

REGISTER_TEST(http_server_header_case_insensitive_dedup,
              "http_server: 头名大小写不敏感（请求去重 + 响应 Content-Type 命中）", {
    platform::http::Server srv("127.0.0.1", 0);
    std::size_t authCount = 0;
    bool anyUpperKey = false;
    srv.route("GET", "/hdr", [&](const platform::http::RequestCtx& ctx,
                                 platform::http::ResponseWriter& w) {
        authCount = ctx.headers.count("authorization");
        for (const auto& kv : ctx.headers) {
            for (char c : kv.first) {
                if (c >= 'A' && c <= 'Z') { anyUpperKey = true; break; }
            }
        }
        // 故意用小写拼写写响应头：响应侧必须大小写不敏感地命中它，否则会退化成
        // 两个同名头，客户端读到 text/plain。
        w.setStatus(200);
        w.setHeader("content-type", "application/json");
        w.write("{}");
        w.end();
    });
    DOCTEST_CHECK(srv.start());
    const int port = srv.actualPort();
    DOCTEST_CHECK(waitForReady(port));

    std::string body;
    std::string rawRespHeaders;
    const long status = httpGetFull(
        "http://127.0.0.1:" + std::to_string(port) + "/hdr",
        {"Authorization: Bearer first", "authorization: Bearer second"}, body,
        rawRespHeaders);
    DOCTEST_CHECK_EQ(status, 200L);
    // 请求侧：同名不同拼写降级后归一到 1 条。httplib 原生是 2 条——若归一逻辑被摘掉，
    // 后面的 `count("authorization")` 仍是 1（只命中小写那条），所以这条必须独立断言。
    DOCTEST_CHECK_EQ(authCount, 1u);
    // 请求侧：map 里不再有大写键（httplib 注入的 REMOTE_ADDR 等也已归一）
    DOCTEST_CHECK_FALSE(anyUpperKey);
    // 响应侧：Content-Type 被认出 → 不得回退成 text/plain
    DOCTEST_CHECK(rawRespHeaders.find("text/plain") == std::string::npos);
    DOCTEST_CHECK(rawRespHeaders.find("application/json") != std::string::npos);

    srv.stop();
    return true;
})

// ---- Host 头白名单（02-proxy-host-validation）----
// 口子背景：本地服务此前不看 Host，本机其它页面（浏览器里的恶意网页）可伪造
// Host 借道访问。白名单配置后：host 部分（剥可选端口、大小写不敏感）命中才放行，
// 其余 403 且不进路由 handler。所有用例连接仍打 127.0.0.1——只改 Host 头拼写，
// 证明的是应用层 Host 校验与连接目标无关。

REGISTER_TEST(http_server_host_whitelist_reject_forged,
              "http_server: Host 白名单（host-allowlist）——伪造 Host 一律 403 且不进 handler", {
    platform::http::Server srv("127.0.0.1", 0);
    srv.setAllowedHosts({"127.0.0.1", "localhost", "[::1]"});
    int handlerCalls = 0;
    srv.route("GET", "/v1/chat",
              [&](const platform::http::RequestCtx&,
                  platform::http::ResponseWriter& w) {
                  ++handlerCalls;
                  w.setStatus(200);
                  w.write("ok");
                  w.end();
              });
    DOCTEST_CHECK(srv.start());
    const int port = srv.actualPort();
    DOCTEST_CHECK(waitForReady(port));

    const std::string url = "http://127.0.0.1:" + std::to_string(port) +
                            "/v1/chat";
    // 伪造形态：外域 / 回环前后缀拼接（127.0.0.1.evil.com 是另一个域名，不是
    // 127.0.0.1 的拼写变体）/ 外域带端口
    const char* forgedHosts[] = {
        "Host: evil.com",
        "Host: 127.0.0.1.evil.com",
        "Host: attacker.com:8080",
    };
    for (const char* forged : forgedHosts) {
        std::string body;
        std::string rawRespHeaders;
        const long status = httpGetFull(url, {forged}, body, rawRespHeaders);
        DOCTEST_CHECK_EQ(status, 403L);
    }
    // 403 必须发生在路由前：handler 一次都没被调（若只靠 handler 内自查拒，
    // 这里就不再是 0）
    DOCTEST_CHECK_EQ(handlerCalls, 0);

    srv.stop();
    return true;
})

REGISTER_TEST(http_server_host_whitelist_allows_loopback,
              "http_server: Host 白名单（host-allowlist）——回环三形态放行（不带端口/带端口/大小写混合）", {
    platform::http::Server srv("127.0.0.1", 0);
    srv.setAllowedHosts({"127.0.0.1", "localhost", "[::1]"});
    srv.route("GET", "/ok", [](const platform::http::RequestCtx&,
                               platform::http::ResponseWriter& w) {
        w.setStatus(200);
        w.write("ok");
        w.end();
    });
    DOCTEST_CHECK(srv.start());
    const int port = srv.actualPort();
    DOCTEST_CHECK(waitForReady(port));

    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/ok";
    const std::string portSuffix = std::to_string(port);
    // 合法形态：三形态 ×（不带端口 / 带真实端口）×（小写 / 大小写混合）
    const std::vector<std::string> legalHosts = {
        "Host: 127.0.0.1",
        "Host: 127.0.0.1:" + portSuffix,
        "Host: localhost",
        "Host: localhost:" + portSuffix,
        "Host: LOCALhost:" + portSuffix,
        "Host: [::1]",
        "Host: [::1]:" + portSuffix,
    };
    for (const std::string& host : legalHosts) {
        std::string body;
        std::string rawRespHeaders;
        const long status = httpGetFull(url, {host}, body, rawRespHeaders);
        DOCTEST_CHECK_EQ(status, 200L);
        DOCTEST_CHECK_EQ(body, std::string("ok"));
    }

    srv.stop();
    return true;
})

REGISTER_TEST(http_server_host_whitelist_unset_allows_all,
              "http_server: Host 白名单（host-allowlist）未配置=放行所有 Host（向后兼容）", {
    // 不调 setAllowedHosts：既有调用方（含本文件历史用例）行为不变，伪造 Host 也放行
    platform::http::Server srv("127.0.0.1", 0);
    srv.route("GET", "/ok", [](const platform::http::RequestCtx&,
                               platform::http::ResponseWriter& w) {
        w.setStatus(200);
        w.write("ok");
        w.end();
    });
    DOCTEST_CHECK(srv.start());
    const int port = srv.actualPort();
    DOCTEST_CHECK(waitForReady(port));

    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/ok";
    std::string body;
    std::string rawRespHeaders;
    const long status =
        httpGetFull(url, {"Host: evil.com"}, body, rawRespHeaders);
    DOCTEST_CHECK_EQ(status, 200L);
    DOCTEST_CHECK_EQ(body, std::string("ok"));

    srv.stop();
    return true;
})

REGISTER_TEST(http_server_host_whitelist_for_bind,
              "http_server: host-allowlist hostWhitelistForBind 按绑定地址推导白名单", {
    namespace ph = platform::http;
    const auto has = [](const std::vector<std::string>& list,
                        const std::string& entry) {
        return std::find(list.begin(), list.end(), entry) != list.end();
    };
    // 回环绑定（任一拼写、大小写不敏感）→ 三种回环形态都进白名单：本机客户端
    // 可能用 127.0.0.1 / localhost / [::1] 任一名字访问同一个监听
    for (const char* bind : {"127.0.0.1", "localhost", "LOCALHOST", "::1",
                             "[::1]"}) {
        const auto wl = ph::hostWhitelistForBind(bind);
        DOCTEST_CHECK(has(wl, "127.0.0.1"));
        DOCTEST_CHECK(has(wl, "localhost"));
        DOCTEST_CHECK(has(wl, "[::1]"));
    }
    // 非回环绑定 → 只放行监听地址本身（白名单跟着实际 bind 走，不写死回环集）
    const auto lan = ph::hostWhitelistForBind("192.168.1.5");
    DOCTEST_CHECK_EQ(lan.size(), 1u);
    DOCTEST_CHECK_EQ(lan[0], std::string("192.168.1.5"));
    return true;
})