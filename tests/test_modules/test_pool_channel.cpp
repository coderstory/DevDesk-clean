// 组 2 通道契约 UT-CHAN-01..31（拼包 / 协议分层 / 超时 / 目录发现 / 探测 / 串行化）。
#include "doctest.h"
#include "test_support.h"

#include "module_pool/pool_platform.h"
#include "module_pool/pool_tool_client.h"
#include "platform/git/git_paths.h"
#include "platform/json.h"
#include "platform/process_runner.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace module::pool;
using platform::ProcessResult;

namespace {

std::string u8(const fs::path& p) { return platform::git::pathToUtf8(p); }
bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }
platform::json::JsonValue argsWith(const std::string& key, const std::string& value) {
    platform::json::JsonObject obj;
    obj.set(key, platform::json::makeString(value));
    return platform::json::JsonValue(obj);
}

std::string escapeJsonString(const std::string& s) {
    auto r = platform::json::stringify(platform::json::makeString(s));
    return r.isOk() ? r.value() : "\\\"\\\"";
}

std::string initResp() {
    return "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2024-11-05\","
           "\"serverInfo\":{\"name\":\"pool\"}}}";
}

std::string callRespRaw(const std::string& payloadText, bool isError = false) {
    return std::string("{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":") +
           (isError ? "true" : "false") + ",\"content\":[{\"type\":\"text\",\"text\":" +
           escapeJsonString(payloadText) + "}]}}";
}

std::string okPayload(const std::string& body = "") {
    return body.empty() ? std::string("{\"ok\":true}") : ("{\"ok\":true," + body + "}");
}

ProcessResult proc(const std::string& stdoutText, int exitCode = 0, bool timedOut = false,
                   const std::string& stderrText = "") {
    ProcessResult r;
    r.exitCode = exitCode;
    r.stdoutText = stdoutText;
    r.stderrText = stderrText;
    r.timedOut = timedOut;
    return r;
}

struct Fake {
    struct Call {
        std::vector<std::string> argv;
        std::string stdinText;
        std::string cwd;
        long timeoutMs = 0;
    };
    std::vector<Call> calls;
    std::function<core::Result<ProcessResult>(const Call&)> handler;

    platform::ProcessRunner runner() {
        return [this](const std::vector<std::string>& argv, const std::string& stdinText,
                      const std::string& cwd, long timeoutMs) -> core::Result<ProcessResult> {
            Call c{argv, stdinText, cwd, timeoutMs};
            calls.push_back(c);
            return handler(calls.back());
        };
    }
};

PoolRuntime runtimeFor(const std::string& py = "py",
                       const std::string& script = "/abs/tools/pool_mcp.py") {
    PoolRuntime rt;
    rt.pythonArgv = {py};
    rt.mcpScriptAbs = script;
    return rt;
}

CallResult runOne(const std::string& stdoutText, const std::string& tool = "iteration_list",
                  TimeoutClass cls = TimeoutClass::Read, bool isError = false,
                  std::atomic<int>* counter = nullptr) {
    Fake f;
    f.handler = [&](const Fake::Call&) {
        return core::Result<ProcessResult>::ok(proc(initResp() + "\n" + stdoutText));
    };
    PoolToolClient client(f.runner(), "/abs/pool.db");
    client.setRuntime(runtimeFor());
    if (counter) ++(*counter);  // 仅作调用意图标记
    return client.call(tool, platform::json::makeObject(), cls);
}

std::vector<std::string> closureFiles() { return pluginClosureFiles(); }

void setDirOffsetHours(const fs::path& dir, int hours) {
    // Windows MinGW fs::last_write_time 对目录可能 Permission denied；兜底 python os.utime（相对偏移保持）
    const auto t = fs::file_time_type::clock::now() + std::chrono::hours(hours);
    std::error_code ec;
    fs::last_write_time(dir, t, ec);
    if (!ec) return;
    const double unixSec = 1700000000.0 + static_cast<double>(hours) * 3600.0;
    const std::string code =
        "import os,sys; os.utime(sys.argv[1], (float(sys.argv[2]), float(sys.argv[2])))";
    for (const char* py : {"python", "python3"}) {
        std::vector<std::string> argv = {py, "-c", code, u8(dir),
                                         std::to_string(unixSec)};
        const auto r = platform::systemProcessRunner()(argv, "", "", 10000);
        if (r.isOk() && r.value().exitCode == 0) return;
    }
}

void makePluginDir(const fs::path& dir, const std::vector<std::string>& excluded = {}) {
    for (const auto& rel : closureFiles()) {
        bool skip = false;
        for (const auto& ex : excluded) skip = skip || ex == rel;
        if (skip) continue;
        const fs::path f = dir / platform::git::utf8ToPath(rel);
        fs::create_directories(f.parent_path());
        std::ofstream o(f, std::ios::binary | std::ios::trunc);
        o << "# stub";
    }
}

std::string writeInstalled(const fs::path& home, const std::vector<std::pair<std::string, std::string>>& items) {
    const fs::path p = home / ".omp" / "plugins";
    fs::create_directories(p);
    std::string arr = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) arr += ",";
        arr += "{\"scope\":\"user\",\"installPath\":" + escapeJsonString(items[i].first) +
               ",\"lastUpdated\":" + escapeJsonString(items[i].second) + "}";
    }
    arr += "]";
    std::ofstream o(p / "installed_plugins.json", std::ios::binary | std::ios::trunc);
    o << "{\"plugins\":{\"devflow@dev-zcode-plugins\":" << arr << "}}";
    return u8(p / "installed_plugins.json");
}

} // namespace

REGISTER_TEST(ut_chan_01, "UT-CHAN-01 argv 形状（bootstrap + 绝对池库 + 绝对脚本）", {
    Fake f;
    f.handler = [](const Fake::Call& c) {
        return core::Result<ProcessResult>::ok(proc(initResp() + "\n" + callRespRaw(okPayload())));
    };
    PoolToolClient client(f.runner(), "/abs/pool.db");
    client.setRuntime(runtimeFor("py", "/abs/tools/pool_mcp.py"));
    const auto res = client.call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
    DOCTEST_REQUIRE(res.ok);
    DOCTEST_REQUIRE_EQ(f.calls.size(), static_cast<size_t>(1));
    const auto expect = PoolToolClient::buildArgv(runtimeFor("py", "/abs/tools/pool_mcp.py"), "/abs/pool.db");
    DOCTEST_CHECK(f.calls[0].argv == expect);
    DOCTEST_REQUIRE_EQ(f.calls[0].argv.size(), static_cast<size_t>(6));
    DOCTEST_CHECK_EQ(f.calls[0].argv[0], std::string("py"));
    DOCTEST_CHECK_EQ(f.calls[0].argv[1], std::string("-u"));
    DOCTEST_CHECK_EQ(f.calls[0].argv[2], std::string("-c"));
    DOCTEST_CHECK_EQ(f.calls[0].argv[3], PoolToolClient::bootstrapCode());
    DOCTEST_CHECK_EQ(f.calls[0].argv[4], std::string("/abs/pool.db"));
    DOCTEST_CHECK_EQ(f.calls[0].argv[5], std::string("/abs/tools/pool_mcp.py"));
    return true;
})

REGISTER_TEST(ut_chan_02, "UT-CHAN-02 空格路径原样作为 argv 元素", {
    Fake f;
    f.handler = [](const Fake::Call&) {
        return core::Result<ProcessResult>::ok(proc(initResp() + "\n" + callRespRaw(okPayload())));
    };
    PoolToolClient client(f.runner(), "C:/tmp/a b/pool.db");
    client.setRuntime(runtimeFor("py", "C:/tmp/a b/tools/pool_mcp.py"));
    const auto res = client.call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
    DOCTEST_REQUIRE(res.ok);
    DOCTEST_CHECK_EQ(f.calls[0].argv[4], std::string("C:/tmp/a b/pool.db"));
    DOCTEST_CHECK_EQ(f.calls[0].argv[5], std::string("C:/tmp/a b/tools/pool_mcp.py"));
    return true;
})

REGISTER_TEST(ut_chan_03, "UT-CHAN-03 中文路径原样作为 argv 元素", {
    Fake f;
    f.handler = [](const Fake::Call&) {
        return core::Result<ProcessResult>::ok(proc(initResp() + "\n" + callRespRaw(okPayload())));
    };
    PoolToolClient client(f.runner(), "C:/临时/项目/pool.db");
    client.setRuntime(runtimeFor("py", "C:/临时/插件/tools/pool_mcp.py"));
    const auto res = client.call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
    DOCTEST_REQUIRE(res.ok);
    DOCTEST_CHECK_EQ(f.calls[0].argv[4], std::string("C:/临时/项目/pool.db"));
    DOCTEST_CHECK_EQ(f.calls[0].argv[5], std::string("C:/临时/插件/tools/pool_mcp.py"));
    return true;
})

REGISTER_TEST(ut_chan_04, "UT-CHAN-04 双引号路径原样 + stdin 中文不转义", {
    Fake f;
    f.handler = [](const Fake::Call&) {
        return core::Result<ProcessResult>::ok(proc(initResp() + "\n" + callRespRaw(okPayload())));
    };
    PoolToolClient client(f.runner(), "C:/tmp/q\"x/pool.db");
    client.setRuntime(runtimeFor("py", "/abs/tools/pool_mcp.py"));
    const auto args = argsWith("keyword", "中文");
    const auto res = client.call("pool_search", args, TimeoutClass::Read);
    DOCTEST_REQUIRE(res.ok);
    DOCTEST_CHECK_EQ(f.calls[0].argv[4], std::string("C:/tmp/q\"x/pool.db"));
    DOCTEST_CHECK(f.calls[0].stdinText.find("中文") != std::string::npos);
    DOCTEST_CHECK(f.calls[0].stdinText.find("\\u") == std::string::npos);
    return true;
})

REGISTER_TEST(ut_chan_05, "UT-CHAN-05 stdin 两行精确内容 + 末尾换行", {
    Fake f;
    f.handler = [](const Fake::Call&) {
        return core::Result<ProcessResult>::ok(proc(initResp() + "\n" + callRespRaw(okPayload())));
    };
    PoolToolClient client(f.runner(), "/abs/pool.db");
    client.setRuntime(runtimeFor());
    const auto res = client.call("pool_search", platform::json::makeObject(), TimeoutClass::Read);
    DOCTEST_REQUIRE(res.ok);
    const std::string expect =
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2024-11-05\"}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"pool_search\",\"arguments\":{}}}\n";
    DOCTEST_CHECK_EQ(f.calls[0].stdinText, expect);
    DOCTEST_CHECK_EQ(f.calls[0].stdinText.back(), '\n');
    return true;
})

REGISTER_TEST(ut_chan_06, "UT-CHAN-06 中文参数序列化不转义", {
    const auto args = argsWith("keyword", "中文 标题");
    const std::string stdinText = PoolToolClient::buildStdin("pool_search", args);
    DOCTEST_CHECK(stdinText.find("中文 标题") != std::string::npos);
    DOCTEST_CHECK(stdinText.find("\\u") == std::string::npos);
    return true;
})

REGISTER_TEST(ut_chan_07, "UT-CHAN-07 路径注入方式（argv 末两段 / cwd 空串 / 无 env 参数）", {
    Fake f;
    f.handler = [](const Fake::Call&) {
        return core::Result<ProcessResult>::ok(proc(initResp() + "\n" + callRespRaw(okPayload())));
    };
    PoolToolClient client(f.runner(), "/abs/池/pool.db");
    client.setRuntime(runtimeFor("python", "/abs/插件/tools/pool_mcp.py"));
    const auto res = client.call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
    DOCTEST_REQUIRE(res.ok);
    DOCTEST_REQUIRE_EQ(f.calls[0].argv.size(), static_cast<size_t>(6));
    DOCTEST_CHECK_EQ(f.calls[0].argv[4], std::string("/abs/池/pool.db"));
    DOCTEST_CHECK_EQ(f.calls[0].argv[5], std::string("/abs/插件/tools/pool_mcp.py"));
    DOCTEST_CHECK_EQ(f.calls[0].cwd, std::string(""));
    return true;
})

REGISTER_TEST(ut_chan_08, "UT-CHAN-08 stdout 噪声行 + id=1/id=2 → 成功", {
    const auto res = runOne(std::string("hello\n") + callRespRaw(okPayload()));
    DOCTEST_CHECK(res.ok);
    return true;
})

REGISTER_TEST(ut_chan_09, "UT-CHAN-09 EOF 竞态 20 次（仅 id=1）→ 协议错误且每次 runner 调用 1", {
    int totalCalls = 0;
    for (int i = 0; i < 20; ++i) {
        Fake f;
        f.handler = [&](const Fake::Call&) {
            ++totalCalls;
            return core::Result<ProcessResult>::ok(proc(initResp() + "\n"));
        };
        PoolToolClient client(f.runner(), "/abs/pool.db");
        client.setRuntime(runtimeFor());
        const auto res = client.call("iteration_list", platform::json::makeObject(), TimeoutClass::Write);
        DOCTEST_CHECK(res.error.category == ErrorCategory::ProtocolError);
        DOCTEST_CHECK_EQ(f.calls.size(), static_cast<size_t>(1));
    }
    DOCTEST_CHECK_EQ(totalCalls, 20);
    return true;
})

REGISTER_TEST(ut_chan_10, "UT-CHAN-10 stdout 为空或无关行 → 协议/进程错误", {
    const auto r1 = runOne("");
    DOCTEST_CHECK(r1.error.category == ErrorCategory::ProtocolError);
    const auto r2 = runOne("not-json\nstill not json\n");
    DOCTEST_CHECK(r2.error.category == ErrorCategory::ProtocolError);
    return true;
})

REGISTER_TEST(ut_chan_11, "UT-CHAN-11 id=2 带 error 对象 → 协议错误（两例）", {
    for (const char* code : {"-32700", "-32601"}) {
        const std::string resp = std::string("{\"jsonrpc\":\"2.0\",\"id\":2,\"error\":{\"code\":") +
                                 code + ",\"message\":\"err\"}}";
        const auto res = runOne(resp);
        DOCTEST_CHECK(res.error.category == ErrorCategory::ProtocolError);
    }
    return true;
})

REGISTER_TEST(ut_chan_12, "UT-CHAN-12 initialize error 或缺 serverInfo → 工具启动失败", {
    {
        Fake f;
        f.handler = [](const Fake::Call&) {
            return core::Result<ProcessResult>::ok(
                proc("{\"jsonrpc\":\"2.0\",\"id\":1,\"error\":{\"code\":-32600}}\n" +
                     callRespRaw(okPayload())));
        };
        PoolToolClient client(f.runner(), "/abs/pool.db");
        client.setRuntime(runtimeFor());
        const auto res = client.call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
        DOCTEST_CHECK(res.error.category == ErrorCategory::ToolStartupFailed);
    }
    {
        Fake f;
        f.handler = [](const Fake::Call&) {
            return core::Result<ProcessResult>::ok(
                proc("{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}\n" + callRespRaw(okPayload())));
        };
        PoolToolClient client(f.runner(), "/abs/pool.db");
        client.setRuntime(runtimeFor());
        const auto res = client.call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
        DOCTEST_CHECK(res.error.category == ErrorCategory::ToolStartupFailed);
    }
    return true;
})

REGISTER_TEST(ut_chan_13, "UT-CHAN-13 未知 id / id:null -32700 行忽略", {
    const std::string noise =
        "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32700,\"message\":\"parse\"}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":9,\"result\":{}}\n";
    const auto res = runOne(noise + callRespRaw(okPayload()));
    DOCTEST_CHECK(res.ok);
    return true;
})

REGISTER_TEST(ut_chan_14, "UT-CHAN-14 content 空数组 → 协议错误", {
    const std::string resp =
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":false,\"content\":[]}}";
    const auto res = runOne(resp);
    DOCTEST_CHECK(res.error.category == ErrorCategory::ProtocolError);
    return true;
})

REGISTER_TEST(ut_chan_15, "UT-CHAN-15 content[0].text 空串 → 协议错误", {
    const auto res = runOne(callRespRaw(""));
    DOCTEST_CHECK(res.error.category == ErrorCategory::ProtocolError);
    return true;
})

REGISTER_TEST(ut_chan_16, "UT-CHAN-16 二次 JSON 非法 → 协议错误", {
    const auto res = runOne(callRespRaw("{not json"));
    DOCTEST_CHECK(res.error.category == ErrorCategory::ProtocolError);
    return true;
})

REGISTER_TEST(ut_chan_17, "UT-CHAN-17 写 readonly database → 只读拒绝", {
    const auto res = runOne(callRespRaw("sqlite3.OperationalError: attempt to write a readonly database", true),
                            "pool_add", TimeoutClass::Write);
    DOCTEST_CHECK(res.error.category == ErrorCategory::ReadonlyRejected);
    return true;
})

REGISTER_TEST(ut_chan_18, "UT-CHAN-18 写 unable to open database file → 只读拒绝", {
    const auto res = runOne(callRespRaw("sqlite3.OperationalError: unable to open database file", true),
                            "pool_add", TimeoutClass::Write);
    DOCTEST_CHECK(res.error.category == ErrorCategory::ReadonlyRejected);
    return true;
})

REGISTER_TEST(ut_chan_19, "UT-CHAN-19 读 unable to open database file → 池库缺失降级", {
    const auto res = runOne(callRespRaw("sqlite3.OperationalError: unable to open database file", true),
                            "pool_trace", TimeoutClass::Read);
    DOCTEST_CHECK(res.error.category == ErrorCategory::DbMissingDegraded);
    return true;
})

REGISTER_TEST(ut_chan_20, "UT-CHAN-20 业务载荷 code 优先", {
    const auto res = runOne(callRespRaw(
        "{\"ok\":false,\"code\":\"DB_VERSION_MISMATCH\",\"error\":\"raw\",\"hint\":\"h\"}"));
    DOCTEST_CHECK(res.error.category == ErrorCategory::DbVersionMismatch);
    return true;
})

REGISTER_TEST(ut_chan_21, "UT-CHAN-21 业务载荷回退序 error → hint → 兜底", {
    const auto r1 = runOne(callRespRaw("{\"ok\":false,\"error\":\"E\",\"hint\":\"H\"}"));
    DOCTEST_CHECK(r1.error.category == ErrorCategory::ToolResultError);
    DOCTEST_CHECK_EQ(r1.error.raw, std::string("E"));

    const auto r2 = runOne(callRespRaw("{\"ok\":false,\"hint\":\"H\"}"));
    DOCTEST_CHECK_EQ(r2.error.raw, std::string("H"));

    const auto r3 = runOne(callRespRaw("{\"ok\":false}"));
    DOCTEST_CHECK(r3.error.category == ErrorCategory::ToolResultError);
    DOCTEST_CHECK_FALSE(r3.error.raw.empty());
    DOCTEST_CHECK(contains(r3.error.raw, "ok") || r3.error.raw == "{\"ok\":false}");
    return true;
})

REGISTER_TEST(ut_chan_22, "UT-CHAN-22 warning 透传：写保留原文，读丢弃", {
    Fake f;
    f.handler = [&](const Fake::Call& c) {
        const bool write = c.stdinText.find("\"name\":\"pool_add\"") != std::string::npos;
        if (write) {
            return core::Result<ProcessResult>::ok(
                proc(initResp() + "\n" +
                     callRespRaw("{\"ok\":true,\"id\":42,\"warning\":\"同迭代有他人进行中\"}")));
        }
        return core::Result<ProcessResult>::ok(
            proc(initResp() + "\n" +
                 callRespRaw("{\"ok\":true,\"rows\":[],\"warning\":\"读时应丢弃\"}")));
    };
    PoolToolClient client(f.runner(), "/abs/pool.db");
    client.setRuntime(runtimeFor());
    const auto w = client.call("pool_add", platform::json::makeObject(), TimeoutClass::Write);
    DOCTEST_REQUIRE(w.ok);
    DOCTEST_CHECK_EQ(w.reply.warning, std::string("同迭代有他人进行中"));
    const auto r = client.call("pool_search", platform::json::makeObject(), TimeoutClass::Read);
    DOCTEST_REQUIRE(r.ok);
    DOCTEST_CHECK(r.reply.warning.empty());
    return true;
})

REGISTER_TEST(ut_chan_23, "UT-CHAN-23 超时分类与超时值（Probe/Read/Write）", {
    const TimeoutClass classes[] = {TimeoutClass::Probe, TimeoutClass::Read, TimeoutClass::Write};
    const long expTimeout[] = {2000, 5000, 10000};
    const ErrorCategory expCat[] = {ErrorCategory::ProbeTimeout, ErrorCategory::ReadTimeout,
                                    ErrorCategory::WriteTimeout};
    for (int i = 0; i < 3; ++i) {
        Fake f;
        f.handler = [](const Fake::Call&) {
            return core::Result<ProcessResult>::ok(proc("", -1, true));
        };
        PoolToolClient client(f.runner(), "/abs/pool.db");
        client.setRuntime(runtimeFor());
        const auto res = client.call("iteration_list", platform::json::makeObject(), classes[i]);
        DOCTEST_CHECK(res.error.category == expCat[i]);
        DOCTEST_CHECK_EQ(f.calls[0].timeoutMs, expTimeout[i]);
    }
    return true;
})

REGISTER_TEST(ut_chan_24, "UT-CHAN-24 timedOut 但 stdout 已含完整 id=2 → 以响应为准", {
    {
        Fake f;
        f.handler = [](const Fake::Call&) {
            return core::Result<ProcessResult>::ok(
                proc(initResp() + "\n" + callRespRaw("{\"ok\":false,\"error\":\"database is locked\"}"),
                     -1, true));
        };
        PoolToolClient client(f.runner(), "/abs/pool.db");
        client.setRuntime(runtimeFor());
        const auto res = client.call("pool_search", platform::json::makeObject(), TimeoutClass::Read);
        DOCTEST_CHECK(res.error.category == ErrorCategory::ToolResultError);
        DOCTEST_CHECK(contains(res.error.raw, "database is locked"));
        DOCTEST_CHECK_EQ(f.calls.size(), static_cast<size_t>(1));
    }
    {
        Fake f;
        f.handler = [](const Fake::Call&) {
            return core::Result<ProcessResult>::ok(
                proc(initResp() + "\n" + callRespRaw(okPayload("\"rows\":[]")), -1, true));
        };
        PoolToolClient client(f.runner(), "/abs/pool.db");
        client.setRuntime(runtimeFor());
        const auto res = client.call("pool_search", platform::json::makeObject(), TimeoutClass::Read);
        DOCTEST_CHECK(res.ok);
        DOCTEST_CHECK_EQ(f.calls.size(), static_cast<size_t>(1));
    }
    return true;
})

REGISTER_TEST(ut_chan_25, "UT-CHAN-25 进程层错误（runner fail / exit=1 / stdout 空）与写不重试", {
    {
        Fake f;
        f.handler = [](const Fake::Call&) {
            return core::Result<ProcessResult>::fail(core::ErrorCode::Internal, "spawn 失败");
        };
        PoolToolClient client(f.runner(), "/abs/pool.db");
        client.setRuntime(runtimeFor());
        const auto res = client.call("pool_search", platform::json::makeObject(), TimeoutClass::Read);
        DOCTEST_CHECK(res.error.category == ErrorCategory::ProcessError);
        DOCTEST_CHECK(contains(res.error.diagnostic, "spawn 失败"));
    }
    {
        Fake f;
        f.handler = [](const Fake::Call&) {
            return core::Result<ProcessResult>::ok(proc("", 1, false, "stderr 诊断"));
        };
        PoolToolClient client(f.runner(), "/abs/pool.db");
        client.setRuntime(runtimeFor());
        const auto res = client.call("pool_add", platform::json::makeObject(), TimeoutClass::Write);
        DOCTEST_CHECK(res.error.category == ErrorCategory::ProcessError);
        DOCTEST_CHECK(contains(res.error.diagnostic, "stderr 诊断"));
        DOCTEST_CHECK_EQ(f.calls.size(), static_cast<size_t>(1));
    }
    {
        Fake f;
        f.handler = [](const Fake::Call&) {
            return core::Result<ProcessResult>::ok(proc("", 0));
        };
        PoolToolClient client(f.runner(), "/abs/pool.db");
        client.setRuntime(runtimeFor());
        const auto res = client.call("pool_search", platform::json::makeObject(), TimeoutClass::Read);
        DOCTEST_CHECK(res.error.category == ErrorCategory::ProcessError);
    }
    return true;
})

REGISTER_TEST(ut_chan_26, "UT-CHAN-26 installed_plugins.json 数组形态取 lastUpdated 最新", {
    test_support::TempDir tmp("c26", "devdesk_pool_chan_");
    const fs::path home = tmp.path / "home";
    const fs::path p1 = tmp.path / "plugin_v1";
    const fs::path p2 = tmp.path / "plugin_v2";
    makePluginDir(p1);
    makePluginDir(p2);
    writeInstalled(home, {{u8(p1), "2026-01-01T00:00:00Z"}, {u8(p2), "2026-02-01T00:00:00Z"}});
    const auto res = discoverPluginDirIn(u8(home));
    DOCTEST_REQUIRE(res.ok);
    DOCTEST_CHECK_EQ(platform::git::pathToUtf8(fs::path(platform::git::utf8ToPath(res.pluginDir)).lexically_normal()),
                     u8(fs::absolute(p2).lexically_normal()));
    DOCTEST_CHECK(res.mcpScriptAbs.find("tools/pool_mcp.py") != std::string::npos);
    return true;
})

REGISTER_TEST(ut_chan_27, "UT-CHAN-27 缓存回退：last_write_time 最新，并列取字典序最大", {
    test_support::TempDir tmp("c27", "devdesk_pool_chan_");
    const fs::path home = tmp.path / "home";
    const fs::path cache = home / ".omp" / "plugins" / "cache" / "plugins";
    const std::string prefix = "dev-zcode-plugins___devflow___";
    const fs::path dA = cache / (prefix + "0.1.0");
    const fs::path dB = cache / (prefix + "0.2.0");
    const fs::path dC = cache / (prefix + "0.3.0");
    makePluginDir(dA);
    makePluginDir(dB);
    makePluginDir(dC);
    setDirOffsetHours(dA, 0);
    setDirOffsetHours(dB, 1);
    setDirOffsetHours(dC, 2);
    {
        const auto res = discoverPluginDirIn(u8(home));
        DOCTEST_REQUIRE(res.ok);
        DOCTEST_CHECK_EQ(fs::path(platform::git::utf8ToPath(res.pluginDir)).filename().string(),
                         std::string("dev-zcode-plugins___devflow___0.3.0"));
    }
    // 并列 → 字典序最大
    setDirOffsetHours(dC, 1);
    {
        const auto res = discoverPluginDirIn(u8(home));
        DOCTEST_REQUIRE(res.ok);
        DOCTEST_CHECK_EQ(fs::path(platform::git::utf8ToPath(res.pluginDir)).filename().string(),
                         std::string("dev-zcode-plugins___devflow___0.3.0"));
    }
    // 坏 installed_plugins.json 同样走回退
    fs::create_directories(home / ".omp" / "plugins");
    {
        std::ofstream o(home / ".omp" / "plugins" / "installed_plugins.json",
                        std::ios::binary | std::ios::trunc);
        o << "{broken";
    }
    const auto res = discoverPluginDirIn(u8(home));
    DOCTEST_CHECK(res.ok);
    return true;
})

REGISTER_TEST(ut_chan_28, "UT-CHAN-28 9 文件闭包逐一缺失 → ToolMissing；全在成功；变更后重探测", {
    test_support::TempDir tmp("c28", "devdesk_pool_chan_");
    const fs::path home = tmp.path / "home";
    const fs::path pA = tmp.path / "pluginA";
    const fs::path pB = tmp.path / "pluginB";
    makePluginDir(pA);
    makePluginDir(pB);
    DOCTEST_CHECK(hasPluginClosure(pA));
    for (const auto& rel : closureFiles()) {
        const fs::path f = pA / platform::git::utf8ToPath(rel);
        const std::string saved = u8(f);
        fs::remove(f);
        std::string missing;
        DOCTEST_CHECK_FALSE(hasPluginClosure(pA, &missing));
        DOCTEST_CHECK_EQ(missing, rel);
        {
            std::ofstream o(f, std::ios::binary | std::ios::trunc);
            o << "# stub";
        }
        DOCTEST_CHECK(hasPluginClosure(pA));
        (void)saved;
    }
    // 全缺 → ToolMissing 且写查找路径诊断
    fs::remove_all(pA);
    test_support::TempDir homeEmpty("h28", "devdesk_pool_chan_");
    const auto miss = discoverPluginDirIn(u8(homeEmpty.path));
    DOCTEST_CHECK_FALSE(miss.ok);
    DOCTEST_CHECK_FALSE(miss.diagnostic.empty());
    // 变更后重探测（不缓存旧路径）
    writeInstalled(home, {{u8(pA), "2026-01-01"}});
    makePluginDir(pA);
    const auto r1 = discoverPluginDirIn(u8(home));
    DOCTEST_REQUIRE(r1.ok);
    DOCTEST_CHECK_EQ(platform::git::pathToUtf8(fs::path(platform::git::utf8ToPath(r1.pluginDir)).lexically_normal()),
                     u8(fs::absolute(pA).lexically_normal()));
    writeInstalled(home, {{u8(pB), "2026-01-01"}});
    const auto r2 = discoverPluginDirIn(u8(home));
    DOCTEST_REQUIRE(r2.ok);
    DOCTEST_CHECK_EQ(platform::git::pathToUtf8(fs::path(platform::git::utf8ToPath(r2.pluginDir)).lexically_normal()),
                     u8(fs::absolute(pB).lexically_normal()));
    return true;
})

REGISTER_TEST(ut_chan_29, "UT-CHAN-29 Python 候选序：非零/spawn 失败换下一候选，退出 0 采用", {
    std::vector<std::string> tried;
    platform::ProcessRunner r = [&](const std::vector<std::string>& argv, const std::string&,
                                     const std::string&, long) -> core::Result<ProcessResult> {
        tried.push_back(argv.empty() ? "" : argv[0]);
        if (argv[0] == "cand1") return core::Result<ProcessResult>::fail(core::ErrorCode::Internal, "spawn fail");
        if (argv[0] == "cand2") return core::Result<ProcessResult>::ok(proc("", 1));
        return core::Result<ProcessResult>::ok(proc("", 0));
    };
    const auto out = probePython(r, {{"cand1"}, {"cand2"}, {"cand3"}});
    DOCTEST_REQUIRE(out.ok());
    DOCTEST_CHECK_EQ(out.pythonArgv.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(out.pythonArgv[0], std::string("cand3"));
    DOCTEST_CHECK_EQ(tried.size(), static_cast<size_t>(3));
    DOCTEST_CHECK_EQ(tried[0], std::string("cand1"));
    DOCTEST_CHECK_EQ(tried[1], std::string("cand2"));
    DOCTEST_CHECK_EQ(tried[2], std::string("cand3"));
    return true;
})

REGISTER_TEST(ut_chan_30, "UT-CHAN-30 探测超时 2s→同候选 4s 重试；全失败分 ProbeTimeout/PythonMissing", {
    // 4s 重试成功
    {
        std::vector<long> timeouts;
        int step = 0;
        platform::ProcessRunner r = [&](const std::vector<std::string>&, const std::string&,
                                         const std::string&, long ms) -> core::Result<ProcessResult> {
            timeouts.push_back(ms);
            ++step;
            if (step == 1) return core::Result<ProcessResult>::ok(proc("", -1, true));
            return core::Result<ProcessResult>::ok(proc("", 0));
        };
        const auto out = probePython(r, {{"py"}});
        DOCTEST_REQUIRE(out.ok());
        DOCTEST_REQUIRE_EQ(timeouts.size(), static_cast<size_t>(2));
        DOCTEST_CHECK_EQ(timeouts[0], 2000L);
        DOCTEST_CHECK_EQ(timeouts[1], 4000L);
    }
    // 重试仍超时 → 继续下一候选
    {
        std::vector<std::string> tried;
        platform::ProcessRunner r = [&](const std::vector<std::string>& argv, const std::string&,
                                         const std::string&, long) -> core::Result<ProcessResult> {
            tried.push_back(argv[0]);
            if (argv[0] == "c1") return core::Result<ProcessResult>::ok(proc("", -1, true));
            return core::Result<ProcessResult>::ok(proc("", 0));
        };
        const auto out = probePython(r, {{"c1"}, {"c2"}});
        DOCTEST_REQUIRE(out.ok());
        DOCTEST_CHECK_EQ(out.pythonArgv[0], std::string("c2"));
        DOCTEST_CHECK_EQ(tried.size(), static_cast<size_t>(3));  // c1×2 + c2
    }
    // 全超时 → ProbeTimeout
    {
        platform::ProcessRunner r = [](const std::vector<std::string>&, const std::string&,
                                        const std::string&, long) -> core::Result<ProcessResult> {
            return core::Result<ProcessResult>::ok(proc("", -1, true));
        };
        const auto out = probePython(r, {{"c1"}});
        DOCTEST_CHECK(out.category == ErrorCategory::ProbeTimeout);
    }
    // 全非零 → PythonMissing
    {
        platform::ProcessRunner r = [](const std::vector<std::string>&, const std::string&,
                                        const std::string&, long) -> core::Result<ProcessResult> {
            return core::Result<ProcessResult>::ok(proc("", 1));
        };
        const auto out = probePython(r, {{"c1"}, {"c2"}});
        DOCTEST_CHECK(out.category == ErrorCategory::PythonMissing);
    }
    return true;
})

REGISTER_TEST(ut_chan_31, "UT-CHAN-31 并发串行化：任意时刻至多 1 个子进程；写请求不丢弃", {
    std::atomic<int> active{0};
    std::atomic<int> maxActive{0};
    std::atomic<int> calls{0};
    platform::ProcessRunner r = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                                     const std::string&, long) -> core::Result<ProcessResult> {
        ++calls;
        const int now = ++active;
        int prev = maxActive.load();
        while (now > prev && !maxActive.compare_exchange_weak(prev, now)) {}
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        --active;
        (void)argv;
        (void)stdinText;
        return core::Result<ProcessResult>::ok(proc(initResp() + "\n" + callRespRaw(okPayload())));
    };
    PoolToolClient client(r, "/abs/pool.db");
    client.setRuntime(runtimeFor());
    std::vector<std::thread> threads;
    std::atomic<int> failures{0};
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&client, &failures, i] {
            const auto res = client.call("iteration_list", platform::json::makeObject(),
                                         i < 2 ? TimeoutClass::Read : TimeoutClass::Write);
            if (!res.ok) ++failures;
        });
    }
    for (auto& th : threads) th.join();
    DOCTEST_CHECK_EQ(failures.load(), 0);
    DOCTEST_CHECK_EQ(maxActive.load(), 1);
    DOCTEST_CHECK_EQ(calls.load(), 4);
    return true;
})