// S6a 平台代理扩展：Request.proxyMode → CURLOPT_PROXY/CURLOPT_NOPROXY 三模式映射。
// 全部用例只打纯函数缝 resolveProxy()（无 curl 句柄、无网络），每条注明防什么事故。
#include "doctest.h"
#include "test_support.h"
#include "platform/http_client.h"


namespace {

using platform::http::ProxyDecision;
using platform::http::ProxyMode;

int kindAsInt(ProxyDecision::Kind k) { return static_cast<int>(k); }

} // namespace

// 防：默认构造的 Request 代理行为漂移——不传 proxy_mode/proxy 的既有消费方
//（claude_proxy 等）必须与现状逐字节一致（吃环境变量代理 + 回环排除）。
REGISTER_TEST(proxy_mode_default_is_follow_system, "S6a: Request 默认 proxyMode = FollowSystem", {
    const platform::http::Request req;
    DOCTEST_CHECK_EQ(static_cast<int>(req.proxyMode),
                     static_cast<int>(ProxyMode::FollowSystem));
    DOCTEST_CHECK(req.proxy.empty());
    return true;
})

// 三模式 × proxy 空/非空的映射表，每行一条防事故口径：
//  * FollowSystem+空 → UseSystem：误接线成「显式空 PROXY」会整体杀掉环境变量代理（变直连）；
//  * FollowSystem+非空 → Custom：历史语义「proxy 非空即显式代理」必须保留（claude_proxy
//    设 proxy 不设 mode，忽略该字段即断本地代理链）；
//  * Disabled → Disabled 且忽略 proxy 字段：映射错则公司代理环境下直连请求被劫持；
//  * Custom → Custom：映射错成 UseSystem 则环境代理抢先、渠道级配置静默失效。
REGISTER_TEST(proxy_mode_matrix, "S6a: resolveProxy 三模式映射（空/非空 proxy）", {
    struct Case {
        ProxyMode mode;
        const char* proxy;
        ProxyDecision::Kind expectKind;
        const char* expectUrl;   // nullptr = 断言 proxyUrl 为空
    };
    const std::vector<Case> cases = {
        {ProxyMode::FollowSystem, "", ProxyDecision::Kind::UseSystem, nullptr},
        {ProxyMode::FollowSystem, "127.0.0.1:7890", ProxyDecision::Kind::Custom,
         "http://127.0.0.1:7890"},
        // Disabled 忽略 proxy 字段：带上代理地址也必须是直连口径
        {ProxyMode::Disabled, "127.0.0.1:7890", ProxyDecision::Kind::Disabled, nullptr},
        {ProxyMode::Custom, "proxy.corp:8080", ProxyDecision::Kind::Custom,
         "http://proxy.corp:8080"},
    };

    for (const Case& c : cases) {
        const auto d = platform::http::resolveProxy(c.mode, c.proxy);
        DOCTEST_CHECK(d.isOk());
        DOCTEST_CHECK_EQ(kindAsInt(d.value().kind), kindAsInt(c.expectKind));
        if (c.expectUrl) {
            DOCTEST_CHECK_EQ(d.value().proxyUrl, std::string(c.expectUrl));
        } else {
            DOCTEST_CHECK(d.value().proxyUrl.empty());
        }
    }
    return true;
})

// 防：Custom 空 URL 静默直连/吃环境——渠道配了 Custom 却忘填地址时，请求要么
// 静默直连要么被环境代理劫持，都不符合「自定义代理」的显式意图；必须在发起前报错。
REGISTER_TEST(proxy_custom_empty_url_fails, "S6a: Custom + 空 proxy URL → ValidationError", {
    const auto d = platform::http::resolveProxy(ProxyMode::Custom, "");
    DOCTEST_CHECK(d.isFail());
    DOCTEST_CHECK_EQ(static_cast<int>(d.errorCode()),
                     static_cast<int>(core::ErrorCode::ValidationError));
    return true;
})
