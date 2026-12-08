// MCP 协议分发的纯逻辑用例（不碰 socket）：判序、版本协商、会话、通知、错误码、
// JSON 转义与 id 回显。传输层（415/403/405）由服务级用例（B3）覆盖。
#include "doctest.h"
#include "test_support.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
#include <thread>

#include "module_agent/agent_store.h"
#include "module_agent/agent_task_tools.h"
#include "module_mcp/mcp_protocol.h"
#include "module_mcp/mcp_session_store.h"
#include "platform/json.h"

namespace {

class StubTool : public core::mcp::IMcpTool {
public:
    StubTool(std::string name, std::string text, bool isError = false,
             bool destructive = false)
        : name_(std::move(name)), text_(std::move(text)),
          isError_(isError), destructive_(destructive) {}

    void setDescription(std::string description) {
        description_ = std::move(description);
    }
    void setSchema(std::string schema) { schema_ = std::move(schema); }

    std::string name() const override { return name_; }
    std::string description() const override { return description_; }
    std::string inputSchemaJson() const override { return schema_; }
    bool isDestructive() const override { return destructive_; }
    core::Result<core::mcp::ToolResult> execute(
        const std::string& argumentsJson) override {
        lastArgs = argumentsJson;
        ++calls;
        return core::Result<core::mcp::ToolResult>::ok(
            core::mcp::ToolResult{isError_, text_});
    }

    std::string lastArgs;
    int calls = 0;

private:
    std::string name_;
    std::string text_;
    bool isError_ = false;
    bool destructive_ = false;
    std::string description_ = "stub mcp tool";
    std::string schema_ = R"({"type":"object","properties":{}})";
};

class FailingMcpTool : public core::mcp::IMcpTool {
public:
    std::string name() const override { return "fail_tool"; }
    std::string description() const override { return "always fails"; }
    std::string inputSchemaJson() const override {
        return R"({"type":"object","properties":{}})";
    }
    core::Result<core::mcp::ToolResult> execute(
        const std::string&) override {
        return core::Result<core::mcp::ToolResult>::fail(
            core::ErrorCode::Internal, "boom: 工具内部错误");
    }
};

// 挂死工具：睡眠 1.5s 才返回（配合 env 把总闸调到 1s 触发外层超时）
class SlowTool : public core::mcp::IMcpTool {
public:
    std::string name() const override { return "slow_tool"; }
    std::string description() const override { return "sleeps past the gate"; }
    std::string inputSchemaJson() const override {
        return R"({"type":"object","properties":{}})";
    }
    core::Result<core::mcp::ToolResult> execute(
        const std::string&) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        return core::Result<core::mcp::ToolResult>::ok(
            core::mcp::ToolResult{false, "slow finished"});
    }
};

struct Fixture {
    module::mcp::McpSessionStore sessions;
    core::mcp::McpToolRegistry tools;
    module::mcp::McpProtocol protocol;

    Fixture() : protocol(sessions, tools, "9.9.9-test") {}

    // initialize 并返回新 session id（调用方自行断言非空）
    std::string openSession() {
        std::string id;
        protocol.handlePost(
            R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{}})",
            "", "", id);
        return id;
    }
};

platform::json::JsonValue parseBody(const std::string& body) {
    auto parsed = platform::json::parse(body);
    if (parsed.isFail()) return platform::json::JsonValue();
    return parsed.value();
}

std::int64_t errorCodeOf(const std::string& body) {
    const auto root = parseBody(body);
    if (!root.isObject()) return 1;
    const auto error = root.asObject().get("error");
    if (!error.isObject()) return 2;
    const auto code = error.asObject().get("code");
    return code.isNumber() ? code.asInt() : 3;
}

std::string strField(const platform::json::JsonObject& obj, const char* key) {
    const auto value = obj.get(key);
    return value.isString() ? value.asString() : std::string();
}

bool boolField(const platform::json::JsonObject& obj, const char* key) {
    const auto value = obj.get(key);
    return value.isBool() ? value.asBool() : false;
}

// 阻塞工具：进 execute 后阻塞直到 release()，用于确定性占住并发槽位
class BlockingTool : public core::mcp::IMcpTool {
public:
    std::string name() const override { return "block_tool"; }
    std::string description() const override { return "blocks until released"; }
    std::string inputSchemaJson() const override {
        return R"({"type":"object","properties":{}})";
    }
    core::Result<core::mcp::ToolResult> execute(const std::string&) override {
        ++calls;
        entered_.set_value();
        gate_.wait();
        return core::Result<core::mcp::ToolResult>::ok(
            core::mcp::ToolResult{false, "released"});
    }
    bool waitEntered() {
        return enteredFuture_.wait_for(std::chrono::seconds(2)) ==
               std::future_status::ready;
    }
    void release() { releaseOnce(); }
    // 幂等：fail-fast 路径与正常路径都可能调用，二次 set_value 抛 future_error
    void releaseOnce() {
        if (!released_.exchange(true)) release_.set_value();
    }
    std::atomic<int> calls{0};

private:
    std::atomic<bool> released_{false};
    std::promise<void> entered_;
    std::shared_future<void> enteredFuture_ = entered_.get_future();
    std::promise<void> release_;
    std::shared_future<void> gate_ = release_.get_future();
};

// 断言失败提前 return 时也要放行阻塞 worker / join 线程，
// 避免 std::terminate 或槽位永久占用
struct BlockingReleaseGuard {
    BlockingTool& tool;
    ~BlockingReleaseGuard() { tool.releaseOnce(); }
};
struct ThreadJoinGuard {
    std::thread& thread;
    ~ThreadJoinGuard() {
        if (thread.joinable()) thread.join();
    }
};

// 进程级计数可能被前序超时用例 detach 的 worker 占用；用例开头统一排空
bool waitInflightDrained(int seconds) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (module::mcp::inflightToolCalls() != 0 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return module::mcp::inflightToolCalls() == 0;
}

} // namespace

REGISTER_TEST(mcp_protocol_initialize_version_negotiation,
              "mcp protocol: initialize 版本协商（支持/不支持/缺失/非字符串）", {
    Fixture fixture;
    std::string newId;

    // 支持列表内的版本原样回显
    auto supported = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-03-26"}})",
        "", "", newId);
    DOCTEST_REQUIRE_EQ(supported.status, 200);
    DOCTEST_CHECK_FALSE(supported.notificationOnly);
    DOCTEST_CHECK_FALSE(newId.empty());
    {
        const auto root = parseBody(supported.body);
        DOCTEST_REQUIRE(root.isObject());
        const auto result = root.asObject().get("result");
        DOCTEST_REQUIRE(result.isObject());
        const auto resultObj = result.asObject();
        DOCTEST_CHECK_EQ(strField(resultObj, "protocolVersion"),
                         std::string("2025-03-26"));
        const auto serverInfo = resultObj.get("serverInfo");
        DOCTEST_REQUIRE(serverInfo.isObject());
        DOCTEST_CHECK_EQ(strField(serverInfo.asObject(), "name"),
                         std::string("devdesk"));
        DOCTEST_CHECK_EQ(strField(serverInfo.asObject(), "version"),
                         std::string("9.9.9-test"));
        const auto capabilities = resultObj.get("capabilities");
        DOCTEST_REQUIRE(capabilities.isObject());
        const auto toolsCap = capabilities.asObject().get("tools");
        DOCTEST_REQUIRE(toolsCap.isObject());
        DOCTEST_CHECK_FALSE(boolField(toolsCap.asObject(), "listChanged"));
        DOCTEST_CHECK_FALSE(strField(resultObj, "instructions").empty());
    }

    // 不支持的版本 / 缺失 params / 非字符串 → 回主版本
    const char* fallbackBodies[] = {
        R"({"jsonrpc":"2.0","id":2,"method":"initialize","params":{"protocolVersion":"2099-01-01"}})",
        R"({"jsonrpc":"2.0","id":3,"method":"initialize"})",
        R"({"jsonrpc":"2.0","id":4,"method":"initialize","params":{"protocolVersion":42}})",
    };
    for (const char* body : fallbackBodies) {
        auto outcome = fixture.protocol.handlePost(body, "", "", newId);
        DOCTEST_REQUIRE_EQ(outcome.status, 200);
        const auto root = parseBody(outcome.body);
        DOCTEST_REQUIRE(root.isObject());
        const auto result = root.asObject().get("result");
        DOCTEST_REQUIRE(result.isObject());
        DOCTEST_CHECK_EQ(strField(result.asObject(), "protocolVersion"),
                         std::string("2025-06-18"));
    }
    return true;
})

REGISTER_TEST(mcp_protocol_initialize_notification_no_session,
              "mcp protocol: initialize 作为通知（无 id）→ 202 且不建会话", {
    Fixture fixture;
    std::string newId = "stale";
    auto outcome = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","method":"initialize","params":{}})", "", "",
        newId);
    DOCTEST_CHECK_EQ(outcome.status, 202);
    DOCTEST_CHECK(outcome.notificationOnly);
    DOCTEST_CHECK_EQ(outcome.body, std::string());
    DOCTEST_CHECK_EQ(newId, std::string());
    DOCTEST_CHECK_EQ(fixture.sessions.size(), std::size_t{0});
    return true;
})

// 防：会话门禁三处口径漂移——未知 session 未先于 JSON 解析判 404、缺 session 头的
// 非 initialize 请求被放行（会话记账被绕过）、任何非 initialize 方法误产出新 session
// id。三族同一个调用形状（handlePost + session 头 + 期望 status），合成一张矩阵：
// 每行各起独立 Fixture（会话数断言才可确定），sessionMode 0=无头 / 1=伪造 / 2=真会话。
REGISTER_TEST(mcp_protocol_session_gate_matrix,
              "mcp protocol: session 门禁矩阵（未知 404 / 缺头 400 / initialize 豁免且唯一建会话）", {
    struct Case {
        const char* desc;
        int sessionMode;           // 0 无头, 1 伪造, 2 先开真会话
        const char* body;
        int expectStatus;
        bool expectBodyEmpty;
        bool expectNotificationOnly;
        bool expectNewSession;      // true = 本行应产出新 session（仅 initialize）
    };
    const char* kPing = R"({"jsonrpc":"2.0","id":1,"method":"ping"})";
    const char* kNote = R"({"jsonrpc":"2.0","method":"notifications/initialized"})";
    const char* kInit = R"({"jsonrpc":"2.0","id":2,"method":"initialize","params":{}})";
    const Case cases[] = {
        // 未知 session 先于任何 JSON 解析判掉（body 故意用合法 ping）
        {"unknown-session-404", 1, kPing, 404, true, false, false},
        // 不带 session 的非 initialize：400（收口批，原「无状态放行」口径废止）
        {"missing-session-ping-400", 0, kPing, 400, true, false, false},
        // 通知同样须带会话：门禁不因无 id 放行
        {"missing-session-notification-400", 0, kNote, 400, true, false, false},
        // initialize 豁免：无头照常协商并建会话（唯一产出新 id 的方法）
        {"initialize-exempt-creates-session", 0, kInit, 200, false, false, true},
        // 已知 session 的非 initialize：200、不另产新 id、会话保持
        {"known-session-ping-200", 2, kPing, 200, false, false, false},
    };
    for (const auto& c : cases) {
        Fixture fixture;
        std::string newId = "stale";
        std::string header;
        if (c.sessionMode == 1) header = "no-such-session";
        if (c.sessionMode == 2) {
            header = fixture.openSession();
            DOCTEST_REQUIRE(!header.empty());
        }
        auto outcome = fixture.protocol.handlePost(c.body, header, "", newId);

        DOCTEST_CHECK_MESSAGE(outcome.status == c.expectStatus, c.desc);
        DOCTEST_CHECK_EQ(outcome.notificationOnly, c.expectNotificationOnly);
        if (c.expectBodyEmpty) DOCTEST_CHECK_EQ(outcome.body, std::string());
        if (c.expectNewSession) {
            DOCTEST_CHECK_FALSE(newId.empty());
            DOCTEST_CHECK(fixture.sessions.has(newId));
            DOCTEST_CHECK_EQ(fixture.sessions.size(), std::size_t{1});
        } else {
            // out 是草稿槽,入口即清——失败行与已知会话行都不许回填
            DOCTEST_CHECK_EQ(newId, std::string());
            DOCTEST_CHECK_EQ(fixture.sessions.size(),
                             static_cast<std::size_t>(c.sessionMode == 2 ? 1 : 0));
        }
    }
    return true;
})

REGISTER_TEST(mcp_protocol_version_header_gate,
              "mcp protocol: 协议版本头不受支持 → 400 空 body；支持/缺失放行；initialize 豁免", {
    Fixture fixture;
    std::string newId;
    const std::string pingBody =
        R"({"jsonrpc":"2.0","id":1,"method":"ping"})";
    // 收口批起非 initialize 须带会话头（本用例测版本门禁,统一带合法会话）
    const std::string session = fixture.openSession();
    DOCTEST_REQUIRE(!session.empty());

    auto rejected =
        fixture.protocol.handlePost(pingBody, session, "2024-11-05", newId);
    DOCTEST_CHECK_EQ(rejected.status, 400);
    DOCTEST_CHECK_EQ(rejected.body, std::string());

    auto legacy =
        fixture.protocol.handlePost(pingBody, session, "2025-03-26", newId);
    DOCTEST_CHECK_EQ(legacy.status, 200);

    auto primary =
        fixture.protocol.handlePost(pingBody, session, "2025-06-18", newId);
    DOCTEST_CHECK_EQ(primary.status, 200);

    auto missing = fixture.protocol.handlePost(pingBody, session, "", newId);
    DOCTEST_CHECK_EQ(missing.status, 200);

    // initialize 的版本由 params.protocolVersion 协商，不受请求头限制
    auto init = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":2,"method":"initialize","params":{}})", "",
        "bogus-version", newId);
    DOCTEST_CHECK_EQ(init.status, 200);
    DOCTEST_CHECK_FALSE(newId.empty());
    return true;
})

REGISTER_TEST(mcp_protocol_notifications_are_202,
              "mcp protocol: 通知与未知通知（带合法会话）一律 202、空 body、无会话副作用", {
    Fixture fixture;
    std::string newId = "stale";
    const std::string session = fixture.openSession();
    DOCTEST_REQUIRE(!session.empty());
    const char* notifications[] = {
        R"({"jsonrpc":"2.0","method":"notifications/initialized"})",
        R"({"jsonrpc":"2.0","method":"notifications/unknown"})",
    };
    for (const char* body : notifications) {
        auto outcome = fixture.protocol.handlePost(body, session, "", newId);
        DOCTEST_CHECK_EQ(outcome.status, 202);
        DOCTEST_CHECK(outcome.notificationOnly);
        DOCTEST_CHECK_EQ(outcome.body, std::string());
        DOCTEST_CHECK_EQ(newId, std::string());
    }
    DOCTEST_CHECK_EQ(fixture.sessions.size(), std::size_t{1});
    return true;
})

// 防：请求层解析/校验三档拒绝口径漂移——批处理数组（-32600）、非法 JSON（-32700）、
// 合法 JSON 但非 JSON-RPC 请求（-32600）。三类同一调用形状（无会话 handlePost →
// 400 空 body + error.code + id=null），合成一张拒绝矩阵；每行注明错因。
REGISTER_TEST(mcp_protocol_parse_rejection_matrix,
              "mcp protocol: 请求解析拒绝矩阵（批处理/非法 JSON/非请求对象 → 400 + 错误码 + id null）", {
    struct Case {
        const char* desc;
        const char* body;
        std::int64_t code;
    };
    const Case cases[] = {
        {"batch-array", R"([{"jsonrpc":"2.0","id":1,"method":"ping"}])", -32600},
        {"invalid-json", "{not json", -32700},
        {"no-method", R"({"jsonrpc":"2.0","id":1})", -32600},
        {"response-object", R"({"jsonrpc":"2.0","id":1,"result":{}})", -32600},
        {"non-object", R"("just a string")", -32600},
        {"method-not-string", R"({"jsonrpc":"2.0","id":1,"method":42})", -32600},
    };
    for (const auto& c : cases) {
        Fixture fixture;
        std::string newId;
        auto outcome = fixture.protocol.handlePost(c.body, "", "", newId);
        DOCTEST_CHECK_MESSAGE(outcome.status == 400, c.desc);
        DOCTEST_CHECK_MESSAGE(!outcome.notificationOnly, c.desc);
        DOCTEST_CHECK_MESSAGE(errorCodeOf(outcome.body) == c.code, c.desc);
        const auto root = parseBody(outcome.body);
        DOCTEST_CHECK_MESSAGE(root.isObject(), c.desc);
        DOCTEST_CHECK_MESSAGE(root.asObject().get("id").isNull(), c.desc);
    }
    return true;
})

// 防：请求/响应回显两档——未知方法须 200 -32601 且数字 id 原样带回；ping 须
// result 为空对象且字符串 id 原样带回。形状同为「带合法会话 handlePost → 200 →
// 校验 id 回显 + 结果体」，仅期望结果体不同。
REGISTER_TEST(mcp_protocol_response_echo_matrix,
              "mcp protocol: 响应回显矩阵（未知方法 32601 + id / ping 空 result + id）", {
    struct Case {
        const char* desc;
        const char* body;
        bool expectError;     // true = 断言 error -32601；false = 断言空 result
        bool idIsString;
        const char* idString;
        std::int64_t idNumber;
    };
    const Case cases[] = {
        {"unknown-method-32601", R"({"jsonrpc":"2.0","id":7,"method":"tools/unknown"})",
         true, false, "", 7},
        {"ping-empty-result", R"({"jsonrpc":"2.0","id":"ping-1","method":"ping"})", false,
         true, "ping-1", 0},
    };
    for (const auto& c : cases) {
        Fixture fixture;
        std::string newId;
        auto outcome = fixture.protocol.handlePost(c.body, fixture.openSession(), "", newId);
        DOCTEST_REQUIRE_MESSAGE(outcome.status == 200, c.desc);
        const auto root = parseBody(outcome.body);
        DOCTEST_REQUIRE_MESSAGE(root.isObject(), c.desc);
        const auto id = root.asObject().get("id");
        if (c.idIsString) {
            DOCTEST_CHECK_MESSAGE(id.isString(), c.desc);
            DOCTEST_CHECK_MESSAGE(id.asString() == c.idString, c.desc);
        } else {
            DOCTEST_CHECK_MESSAGE(id.isNumber(), c.desc);
            DOCTEST_CHECK_MESSAGE(id.asInt() == c.idNumber, c.desc);
        }
        if (c.expectError) {
            DOCTEST_CHECK_MESSAGE(errorCodeOf(outcome.body) == std::int64_t{-32601}, c.desc);
        } else {
            const auto result = root.asObject().get("result");
            DOCTEST_REQUIRE_MESSAGE(result.isObject(), c.desc);
            DOCTEST_CHECK_MESSAGE(result.asObject().keys().empty(), c.desc);
        }
    }
    return true;
})

// 防：tools/list 四个通道口径漂移——排序（name 字典序 + inputSchema 透传）、
// 单个坏 schema 只跳过自己不拖垮整表、空注册表返回空数组、特殊字符转义后回读一致。
// 四分支同一调用形状（注册若干工具 → tools/list → 校验 tools 数组），当前分支判定。
REGISTER_TEST(mcp_protocol_tools_list_matrix,
              "mcp protocol: tools/list 矩阵（排序/坏 schema 跳过/空表/转义回读）", {
    enum class Kind { Sorted, SkipInvalid, Empty, Escape };
    struct Case {
        const char* desc;
        Kind kind;
    };
    const Case cases[] = {
        {"sorted", Kind::Sorted},
        {"skip-invalid-schema", Kind::SkipInvalid},
        {"empty-registry", Kind::Empty},
        {"escape-roundtrip", Kind::Escape},
    };
    for (const auto& c : cases) {
        Fixture fixture;
        switch (c.kind) {
        case Kind::Sorted: {
            auto zeta = std::make_shared<StubTool>("zeta_tool", "z");
            auto alpha = std::make_shared<StubTool>("alpha_tool", "a");
            auto mid = std::make_shared<StubTool>("mid_tool", "m");
            zeta->setSchema(R"({"type":"object","properties":{"x":{"type":"string"}}})");
            DOCTEST_REQUIRE(fixture.tools.registerTool(zeta).isOk());
            DOCTEST_REQUIRE(fixture.tools.registerTool(alpha).isOk());
            DOCTEST_REQUIRE(fixture.tools.registerTool(mid).isOk());
            break;
        }
        case Kind::SkipInvalid: {
            auto good = std::make_shared<StubTool>("good_tool", "ok");
            auto badJson = std::make_shared<StubTool>("bad_json_tool", "x");
            badJson->setSchema("not-json");
            auto badArray = std::make_shared<StubTool>("bad_array_tool", "x");
            badArray->setSchema("[]");
            DOCTEST_REQUIRE(fixture.tools.registerTool(good).isOk());
            DOCTEST_REQUIRE(fixture.tools.registerTool(badJson).isOk());
            DOCTEST_REQUIRE(fixture.tools.registerTool(badArray).isOk());
            break;
        }
        case Kind::Empty:
            break;
        case Kind::Escape: {
            auto tool = std::make_shared<StubTool>("escape_tool", "x");
            tool->setDescription("他说\"hi\"\\路径\n第二行\t制表");
            DOCTEST_REQUIRE(fixture.tools.registerTool(tool).isOk());
            break;
        }
        }

        std::string newId;
        auto outcome = fixture.protocol.handlePost(
            R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})", fixture.openSession(),
            "", newId);
        DOCTEST_CHECK_MESSAGE(outcome.status == 200, c.desc);
        const auto root = parseBody(outcome.body);
        DOCTEST_REQUIRE_MESSAGE(root.isObject(), c.desc);
        const auto result = root.asObject().get("result");
        DOCTEST_REQUIRE_MESSAGE(result.isObject(), c.desc);
        const auto tools = result.asObject().get("tools");
        DOCTEST_REQUIRE_MESSAGE(tools.isArray(), c.desc);

        switch (c.kind) {
        case Kind::Sorted:
            DOCTEST_REQUIRE_EQ(tools.size(), 3);
            DOCTEST_CHECK_EQ(strField(tools[0].asObject(), "name"),
                             std::string("alpha_tool"));
            DOCTEST_CHECK_EQ(strField(tools[1].asObject(), "name"),
                             std::string("mid_tool"));
            DOCTEST_CHECK_EQ(strField(tools[2].asObject(), "name"),
                             std::string("zeta_tool"));
            {
                const auto schema = tools[2].asObject().get("inputSchema");
                DOCTEST_REQUIRE(schema.isObject());
                DOCTEST_CHECK_EQ(strField(schema.asObject(), "type"), std::string("object"));
            }
            break;
        case Kind::SkipInvalid:
            DOCTEST_REQUIRE_EQ(tools.size(), 1);
            DOCTEST_CHECK_EQ(strField(tools[0].asObject(), "name"),
                             std::string("good_tool"));
            break;
        case Kind::Empty:
            DOCTEST_CHECK_EQ(tools.size(), 0);
            break;
        case Kind::Escape:
            DOCTEST_REQUIRE_EQ(tools.size(), 1);
            DOCTEST_CHECK_EQ(strField(tools[0].asObject(), "description"),
                             std::string("他说\"hi\"\\路径\n第二行\t制表"));
            break;
        }
    }
    return true;
})

REGISTER_TEST(mcp_protocol_tools_call_success_and_escaping,
              "mcp protocol: tools/call 成功返回 content 文本且无 isError；正文转义回读一致", {
    Fixture fixture;
    const std::string text = "结果：\"引号\"\\反斜杠\n换行\t制表\x01控制";
    auto tool = std::make_shared<StubTool>("echo_tool", text);
    DOCTEST_REQUIRE(fixture.tools.registerTool(tool).isOk());

    std::string newId;
    auto outcome = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"echo_tool","arguments":{"a":1}}})",
        fixture.openSession(), "", newId);
    DOCTEST_CHECK_EQ(outcome.status, 200);
    const auto root = parseBody(outcome.body);
    DOCTEST_REQUIRE(root.isObject());
    const auto result = root.asObject().get("result");
    DOCTEST_REQUIRE(result.isObject());
    const auto resultObj = result.asObject();
    DOCTEST_CHECK_FALSE(resultObj.has("isError"));
    const auto content = resultObj.get("content");
    DOCTEST_REQUIRE(content.isArray());
    DOCTEST_REQUIRE_EQ(content.size(), 1);
    const auto block = content[0].asObject();
    DOCTEST_CHECK_EQ(strField(block, "type"), std::string("text"));
    DOCTEST_CHECK_EQ(strField(block, "text"), text);
    DOCTEST_CHECK_EQ(tool->lastArgs, std::string(R"({"a":1})"));
    DOCTEST_CHECK_EQ(tool->calls, 1);
    return true;
})

REGISTER_TEST(mcp_protocol_tools_call_outer_timeout_gate,
              "mcp protocol: 慢工具超过外层总闸 → 200 -32603 且提示超时；快工具不受总闸影响", {
    Fixture fixture;
    auto slow = std::make_shared<SlowTool>();
    auto fast = std::make_shared<StubTool>("fast_tool", "quick result");
    DOCTEST_CHECK(fixture.tools.registerTool(slow).isOk());
    DOCTEST_CHECK(fixture.tools.registerTool(fast).isOk());

    // env 覆盖总闸到 1s（用完恢复，防泄漏到其它用例；走 test_support
    // 可移植封装——MinGW 无 setenv 声明，守卫链红过一次）
    const char* saved = std::getenv("MCP_TOOL_TIMEOUT_SECONDS");
    test_support::setEnvVar("MCP_TOOL_TIMEOUT_SECONDS", "1");

    std::string newId;
    const std::string sessionId = fixture.openSession();
    auto slowOutcome = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":21,"method":"tools/call","params":{"name":"slow_tool"}})",
        sessionId, "", newId);
    const int slowCode = errorCodeOf(slowOutcome.body);
    std::string slowMsg;
    const auto slowRoot = parseBody(slowOutcome.body);
    if (slowRoot.isObject() &&
        slowRoot.asObject().get("error").isObject()) {
        slowMsg = strField(slowRoot.asObject().get("error").asObject(),
                           "message");
    }
    // 快工具在同一总闸配置下正常返回（总闸不误伤）
    auto fastOutcome = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":22,"method":"tools/call","params":{"name":"fast_tool"}})",
        sessionId, "", newId);
    test_support::setEnvVar("MCP_TOOL_TIMEOUT_SECONDS",
                            saved != nullptr ? saved : "");

    DOCTEST_CHECK_EQ(slowOutcome.status, 200);
    DOCTEST_CHECK_EQ(slowCode, -32603);
    DOCTEST_CHECK_EQ(slowMsg.find("超时") != std::string::npos, true);
    DOCTEST_CHECK_EQ(fastOutcome.status, 200);
    const auto fastRoot = parseBody(fastOutcome.body);
    DOCTEST_REQUIRE(fastRoot.isObject());
    const auto fastResult = fastRoot.asObject().get("result");
    DOCTEST_REQUIRE(fastResult.isObject());
    const auto fastContent = fastResult.asObject().get("content");
    DOCTEST_REQUIRE(fastContent.isArray());
    DOCTEST_CHECK_EQ(strField(fastContent[0].asObject(), "text"),
                     std::string("quick result"));
    return true;
})

REGISTER_TEST(mcp_protocol_tools_call_gate_passthrough,
              "mcp protocol: 总闸 2s > 工具耗时 1.5s → 放行路径 200 + result 正文（总闸放行态锁死，need290 审计红相补证）", {
    Fixture fixture;
    auto slow = std::make_shared<SlowTool>();
    DOCTEST_CHECK(fixture.tools.registerTool(slow).isOk());

    // 总闸 2s：慢工具 1.5s 先完成 → future ready → 正常 result（不触发超时）
    const char* saved = std::getenv("MCP_TOOL_TIMEOUT_SECONDS");
    test_support::setEnvVar("MCP_TOOL_TIMEOUT_SECONDS", "2");

    std::string newId;
    const std::string sessionId = fixture.openSession();
    auto outcome = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":23,"method":"tools/call","params":{"name":"slow_tool"}})",
        sessionId, "", newId);
    test_support::setEnvVar("MCP_TOOL_TIMEOUT_SECONDS",
                            saved != nullptr ? saved : "");

    DOCTEST_CHECK_EQ(outcome.status, 200);
    const auto root = parseBody(outcome.body);
    DOCTEST_REQUIRE(root.isObject());
    const auto result = root.asObject().get("result");
    DOCTEST_REQUIRE(result.isObject());
    const auto content = result.asObject().get("content");
    DOCTEST_REQUIRE(content.isArray());
    DOCTEST_CHECK_EQ(strField(content[0].asObject(), "text"),
                     std::string("slow finished"));
    return true;
})

REGISTER_TEST(mcp_protocol_abandoned_worker_counter,
              "mcp protocol: 两连慢工具超外层总闸 → 弃置 worker 计数增量=2（need301② 观测口径）", {
    Fixture fixture;
    auto slow = std::make_shared<SlowTool>();
    DOCTEST_CHECK(fixture.tools.registerTool(slow).isOk());

    // 基线取快照（进程级累计量；同二进制内其它用例可能已触发过弃置）
    const int before = module::mcp::abandonedToolWorkers();
    const char* saved = std::getenv("MCP_TOOL_TIMEOUT_SECONDS");
    test_support::setEnvVar("MCP_TOOL_TIMEOUT_SECONDS", "1");

    std::string newId;
    const std::string sessionId = fixture.openSession();
    auto first = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":31,"method":"tools/call","params":{"name":"slow_tool"}})",
        sessionId, "", newId);
    auto second = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":32,"method":"tools/call","params":{"name":"slow_tool"}})",
        sessionId, "", newId);
    test_support::setEnvVar("MCP_TOOL_TIMEOUT_SECONDS",
                            saved != nullptr ? saved : "");

    DOCTEST_CHECK_EQ(first.status, 200);
    DOCTEST_CHECK_EQ(second.status, 200);
    DOCTEST_CHECK_EQ(module::mcp::abandonedToolWorkers(), before + 2);
    return true;
})

REGISTER_TEST(mcp_protocol_concurrency_cap_rejects_and_recovers,
              "mcp protocol: 并发上限=1 时第二个 call 立刻 -32603，释放后计数归零", {
    test_support::ScopedEnv env("MCP_MAX_CONCURRENT_CALLS", "1");
    DOCTEST_REQUIRE(waitInflightDrained(3));  // 前序超时用例的 detach worker 先排空

    Fixture fixture;
    auto tool = std::make_shared<BlockingTool>();
    DOCTEST_REQUIRE(fixture.tools.registerTool(tool).isOk());
    const std::string sid = fixture.openSession();
    const std::string call =
        R"({"jsonrpc":"2.0","id":12,"method":"tools/call","params":{"name":"block_tool","arguments":{}}})";

    std::string ignoredFirst;
    std::string ignoredSecond;
    std::thread first(
        [&] { fixture.protocol.handlePost(call, sid, "", ignoredFirst); });
    ThreadJoinGuard join{first};          // REQUIRE 失败也 join，避免 terminate
    BlockingReleaseGuard release{*tool};  // 提前 return 也放行 worker
    DOCTEST_REQUIRE(tool->waitEntered());
    DOCTEST_CHECK_EQ(module::mcp::inflightToolCalls(), 1);

    auto second = fixture.protocol.handlePost(call, sid, "", ignoredSecond);
    DOCTEST_CHECK_EQ(errorCodeOf(second.body), -32603);
    DOCTEST_CHECK(second.body.find("并发已达上限") != std::string::npos);
    DOCTEST_CHECK_EQ(tool->calls.load(), 1);  // 第二个没有执行

    tool->releaseOnce();  // 先放行，再断言计数（断言前不得占着槽位）
    first.join();
    DOCTEST_CHECK_EQ(module::mcp::inflightToolCalls(), 0);
    DOCTEST_CHECK_EQ(tool->calls.load(), 1);
    return true;
})

REGISTER_TEST(mcp_protocol_slot_held_until_detached_worker_exits,
              "mcp protocol: 超时 detach 后槽位仍被占，worker 真正退出才归零", {
    test_support::ScopedEnv env("MCP_TOOL_TIMEOUT_SECONDS", "1");
    DOCTEST_REQUIRE(waitInflightDrained(3));

    Fixture fixture;
    auto tool = std::make_shared<BlockingTool>();
    DOCTEST_REQUIRE(fixture.tools.registerTool(tool).isOk());
    const std::string sid = fixture.openSession();
    std::string ignored;
    auto outcome = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":13,"method":"tools/call","params":{"name":"block_tool","arguments":{}}})",
        sid, "", ignored);
    DOCTEST_CHECK_EQ(errorCodeOf(outcome.body), -32603);  // 外层总闸超时

    // 先记快照，再放行：若在请求线程提前归还，快照会是 0（红灯）
    const int heldWhileDetached = module::mcp::inflightToolCalls();
    tool->releaseOnce();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (module::mcp::inflightToolCalls() != 0 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_CHECK_EQ(heldWhileDetached, 1);
    DOCTEST_CHECK_EQ(module::mcp::inflightToolCalls(), 0);
    return true;
})

REGISTER_TEST(mcp_protocol_tools_call_is_error,
              "mcp protocol: 工具业务失败（isError=true）仍 200，result 带 isError=true", {
    Fixture fixture;
    auto tool = std::make_shared<StubTool>("failing_business_tool", "业务失败",
                                           true);
    DOCTEST_REQUIRE(fixture.tools.registerTool(tool).isOk());

    std::string newId;
    auto outcome = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"failing_business_tool"}})",
        fixture.openSession(), "", newId);
    DOCTEST_CHECK_EQ(outcome.status, 200);
    const auto root = parseBody(outcome.body);
    DOCTEST_REQUIRE(root.isObject());
    const auto result = root.asObject().get("result");
    DOCTEST_REQUIRE(result.isObject());
    DOCTEST_CHECK(boolField(result.asObject(), "isError"));
    const auto content = result.asObject().get("content");
    DOCTEST_REQUIRE(content.isArray());
    DOCTEST_REQUIRE_EQ(content.size(), 1);
    DOCTEST_CHECK_EQ(strField(content[0].asObject(), "text"),
                     std::string("业务失败"));
    return true;
})

REGISTER_TEST(mcp_protocol_tools_call_arguments_default_empty_object,
              "mcp protocol: arguments 缺失或 null 按 {} 传给工具", {
    Fixture fixture;
    auto tool = std::make_shared<StubTool>("args_tool", "ok");
    DOCTEST_REQUIRE(fixture.tools.registerTool(tool).isOk());

    std::string newId;
    auto missing = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"args_tool"}})",
        fixture.openSession(), "", newId);
    DOCTEST_CHECK_EQ(missing.status, 200);
    DOCTEST_CHECK_EQ(tool->lastArgs, std::string("{}"));

    auto nullArgs = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"args_tool","arguments":null}})",
        fixture.openSession(), "", newId);
    DOCTEST_CHECK_EQ(nullArgs.status, 200);
    DOCTEST_CHECK_EQ(tool->lastArgs, std::string("{}"));
    return true;
})

REGISTER_TEST(mcp_protocol_tools_call_param_errors_32602,
              "mcp protocol: params 缺失/name 非法/arguments 非对象/未知工具 → -32602", {
    Fixture fixture;
    auto tool = std::make_shared<StubTool>("args_tool", "ok");
    DOCTEST_REQUIRE(fixture.tools.registerTool(tool).isOk());
    std::string newId;

    const char* badBodies[] = {
        R"({"jsonrpc":"2.0","id":1,"method":"tools/call"})",  // 无 params
        R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{}})",  // 无 name
        R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":""}})",  // 空 name
        R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":7}})",  // name 非字符串
        R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"args_tool","arguments":"x"}})",  // arguments 非对象
    };
    for (const char* body : badBodies) {
        auto outcome = fixture.protocol.handlePost(body, fixture.openSession(), "", newId);
        DOCTEST_CHECK_EQ(outcome.status, 200);
        DOCTEST_CHECK_EQ(errorCodeOf(outcome.body), std::int64_t{-32602});
    }
    DOCTEST_CHECK_EQ(tool->calls, 0);  // 参数非法不触达工具

    auto unknown = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"ghost_tool"}})",
        fixture.openSession(), "", newId);
    DOCTEST_CHECK_EQ(unknown.status, 200);
    DOCTEST_CHECK_EQ(errorCodeOf(unknown.body), std::int64_t{-32602});
    const auto root = parseBody(unknown.body);
    DOCTEST_REQUIRE(root.isObject());
    const auto error = root.asObject().get("error");
    DOCTEST_REQUIRE(error.isObject());
    DOCTEST_CHECK(strField(error.asObject(), "message").find("ghost_tool") !=
                  std::string::npos);
    return true;
})

REGISTER_TEST(mcp_protocol_tools_call_internal_error_32603,
              "mcp protocol: 工具 execute 返回 fail → 200 -32603（业务失败必须用 isError）", {
    Fixture fixture;
    DOCTEST_REQUIRE(
        fixture.tools.registerTool(std::make_shared<FailingMcpTool>()).isOk());
    std::string newId;
    auto outcome = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"fail_tool"}})",
        fixture.openSession(), "", newId);
    DOCTEST_CHECK_EQ(outcome.status, 200);
    DOCTEST_CHECK_EQ(errorCodeOf(outcome.body), std::int64_t{-32603});
    const auto root = parseBody(outcome.body);
    DOCTEST_REQUIRE(root.isObject());
    const auto error = root.asObject().get("error");
    DOCTEST_REQUIRE(error.isObject());
    DOCTEST_CHECK(strField(error.asObject(), "message").find("boom") !=
                  std::string::npos);
    return true;
})

REGISTER_TEST(mcp_protocol_id_echo_raw,
              "mcp protocol: id 解析后原样回显（大整数/含引号反斜杠换行控制字符的字符串）", {
    Fixture fixture;

    // 大整数 id（超出 32 位范围）逐位回显
    std::string newId;
    auto numeric = fixture.protocol.handlePost(
        R"({"jsonrpc":"2.0","id":9007199254740993,"method":"ping"})", fixture.openSession(), "",
        newId);
    DOCTEST_CHECK_EQ(numeric.status, 200);
    {
        const auto root = parseBody(numeric.body);
        DOCTEST_REQUIRE(root.isObject());
        const auto id = root.asObject().get("id");
        DOCTEST_REQUIRE(id.isNumber());
        DOCTEST_CHECK_EQ(id.asInt(), std::int64_t{9007199254740993LL});
    }

    // 字符串 id 含转义字符：请求经 JSON 工厂构造，响应回读必须逐字符相等
    const std::string specialId = "id\"\\\n\t\x01 中文";
    platform::json::JsonObject request;
    request.set("jsonrpc", platform::json::makeString("2.0"));
    request.set("id", platform::json::makeString(specialId));
    request.set("method", platform::json::makeString("ping"));
    auto body = platform::json::stringify(request);
    DOCTEST_REQUIRE(body.isOk());
    auto stringIdOutcome =
        fixture.protocol.handlePost(body.value(), fixture.openSession(), "", newId);
    DOCTEST_CHECK_EQ(stringIdOutcome.status, 200);
    const auto root = parseBody(stringIdOutcome.body);
    DOCTEST_REQUIRE(root.isObject());
    const auto id = root.asObject().get("id");
    DOCTEST_REQUIRE(id.isString());
    DOCTEST_CHECK_EQ(id.asString(), specialId);
    return true;
})

REGISTER_TEST(mcp_protocol_delete_session_semantics,
              "mcp protocol: DELETE 带已知 session 移除并 200；未知 404；不带 200", {
    Fixture fixture;
    const std::string session = fixture.openSession();
    DOCTEST_REQUIRE(!session.empty());
    DOCTEST_REQUIRE(fixture.sessions.has(session));

    auto removed = fixture.protocol.handleDelete(session);
    DOCTEST_CHECK_EQ(removed.status, 200);
    DOCTEST_CHECK_FALSE(fixture.sessions.has(session));

    auto again = fixture.protocol.handleDelete(session);
    DOCTEST_CHECK_EQ(again.status, 404);

    auto unknown = fixture.protocol.handleDelete("never-created");
    DOCTEST_CHECK_EQ(unknown.status, 404);

    auto empty = fixture.protocol.handleDelete("");
    DOCTEST_CHECK_EQ(empty.status, 200);
    return true;
})

// 防：破坏性工具页头总开关三态口径漂移——默认关（isError=true、工具零执行、文案
// 含未授权）、显式打开（正常执行）、开关关但工具只读（不受影响）。三行同一调用
// 形状（注册工具 → 开会话 → tools/call → 断言 calls/isError/正文），仅开关与
// 工具破坏性属性不同。
REGISTER_TEST(mcp_protocol_destructive_gate_matrix,
              "mcp protocol: 破坏性门禁矩阵（默认拒 / 开关开后放行 / 只读不受影响）", {
    struct Case {
        const char* desc;
        bool destructive;      // 工具标记为破坏性
        bool allowDestructive; // 显式打开页头开关
        int expectCalls;
        bool expectIsError;
        const char* expectBodyFragment;  // 空 = 不断言正文；"!isError" = 断言无 isError
    };
    const Case cases[] = {
        {"destructive-denied-by-default", true, false, 0, true, "未授权"},
        {"destructive-allowed-when-enabled", true, true, 1, false, "ran"},
        {"readonly-unaffected-with-gate-off", false, false, 1, false, "!isError"},
    };
    for (const auto& c : cases) {
        Fixture fixture;
        auto tool = std::make_shared<StubTool>(c.destructive ? "danger_tool" : "safe_tool",
                                               "ran", false, c.destructive);
        DOCTEST_REQUIRE(fixture.tools.registerTool(tool).isOk());
        if (c.allowDestructive) fixture.protocol.setAllowDestructive(true);
        const std::string sid = fixture.openSession();
        std::string ignored;
        auto outcome = fixture.protocol.handlePost(
            std::string(R"({"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":")") +
                (c.destructive ? "danger_tool" : "safe_tool") + R"(","arguments":{}}})",
            sid, "", ignored);
        DOCTEST_REQUIRE_MESSAGE(outcome.status == 200, c.desc);
        DOCTEST_CHECK_MESSAGE(tool->calls == c.expectCalls, c.desc);

        if (std::string(c.expectBodyFragment) == "!isError") {
            DOCTEST_CHECK_MESSAGE(outcome.body.find("isError") == std::string::npos, c.desc);
            continue;
        }
        const auto root = parseBody(outcome.body);
        DOCTEST_REQUIRE_MESSAGE(root.isObject(), c.desc);
        const auto result = root.asObject().get("result");
        DOCTEST_REQUIRE_MESSAGE(result.isObject(), c.desc);
        DOCTEST_CHECK_MESSAGE(boolField(result.asObject(), "isError") == c.expectIsError,
                              c.desc);
        if (c.expectIsError) {
            const auto content = result.asObject().get("content");
            DOCTEST_REQUIRE_MESSAGE(content.isArray(), c.desc);
            DOCTEST_REQUIRE_EQ(content.size(), 1);
            const auto first = content[0];  // JsonValue 只有 operator[]，无 asArray/at
            DOCTEST_REQUIRE_MESSAGE(first.isObject(), c.desc);
            DOCTEST_CHECK_MESSAGE(
                strField(first.asObject(), "text").find(c.expectBodyFragment) !=
                    std::string::npos,
                c.desc);
        } else {
            DOCTEST_CHECK_MESSAGE(outcome.body.find(c.expectBodyFragment) != std::string::npos,
                                  c.desc);
        }
    }
    return true;
})

REGISTER_TEST(mcp_protocol_destructive_task_tool_double_gate,
              "mcp protocol: F-7 破坏性动态任务工具受页头总开关协议层先拒后不调", {
    test_support::TestDb tdb("mcpproto", "destrtask");
    module::agent::AgentStore store(tdb.handle());
    auto taskId = store.createTask("Cleanup", "删除临时文件", "manual", "default", 5, true);
    DOCTEST_REQUIRE(taskId.isOk());

    Fixture fixture;
    int execCalls = 0;
    module::agent::AgentTaskToolRegistry taskReg(
        store, fixture.tools,
        [&execCalls](int64_t, const std::string&) {
            ++execCalls;
            return core::Result<core::mcp::ToolResult>::ok(
                core::mcp::ToolResult{false, "started"});
        });
    taskReg.syncAll();

    const std::string toolName = "task_" + std::to_string(taskId.value()) + "_Cleanup";
    const std::string req =
        R"({"jsonrpc":"2.0","id":21,"method":"tools/call","params":{"name":")" +
        toolName + R"(","arguments":{}}})";
    const std::string sid = fixture.openSession();
    std::string ignored;

    // 开关关闭（默认）：协议层先拒后不调，execCalls 恒为 0
    fixture.protocol.setAllowDestructive(false);
    auto denied = fixture.protocol.handlePost(req, sid, "", ignored);
    DOCTEST_REQUIRE_EQ(denied.status, 200);
    DOCTEST_CHECK_EQ(execCalls, 0);
    DOCTEST_CHECK(denied.body.find("\"isError\":true") != std::string::npos);
    DOCTEST_CHECK(denied.body.find("未授权") != std::string::npos);

    // 开关开启：放行到执行链
    fixture.protocol.setAllowDestructive(true);
    auto allowed = fixture.protocol.handlePost(req, sid, "", ignored);
    DOCTEST_REQUIRE_EQ(allowed.status, 200);
    DOCTEST_CHECK_EQ(execCalls, 1);
    DOCTEST_CHECK(allowed.body.find("started") != std::string::npos);
    return true;
})