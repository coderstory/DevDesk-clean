// 网页终端服务级用例（need#490 W3；need#661 剥除验证链）：明文通道 / Host 拒绝 /
// 设置保存不校验目录 / 启动目录三态 / tick 排空 / tab 快照 / debug 启动入口 /
// 切 tab 首帧 full。原握手/信封/票据/限流/绑定用例随验证链保删，不恢复。
#include "doctest.h"
#include "test_support.h"

#include "platform/http_client.h"
#include "platform/json.h"
#include "platform/net_interfaces.h"

#include "module_terminal/web/web_bridge.h"
#include "module_terminal/web/web_dev_entry.h"
#include "module_terminal/web/web_grid.h"
#include "module_terminal/web/web_session_bridge.h"
#include "module_terminal/web/web_terminal_service.h"
#include "module_terminal/terminal_session_controller.h"
#include "module_terminal/terminal_settings.h"
#include "core/theme.h"

#include <cstring>
#include <fstream>

namespace {

// 调用全在 #ifndef NDEBUG 的 debug-only 用例段：定义同门——Release（CI）下调用消失，
// 不门住定义会 -Werror unused-function 红（CI 才红、本机 Debug 绿的根因）。
#ifndef NDEBUG
void setEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    ::setenv(name, value, 1);
#endif
}
#endif

void clearEnv(const char* name) {
#ifdef _WIN32
    _putenv_s(name, "");
#else
    ::unsetenv(name);
#endif
}

using namespace module::terminal::web;

} // namespace

REGISTER_TEST(web_bridge_seq_and_control, "web: seq 单调；数据队列满丢最旧，控制事件不丢", {
    WebBridge bridge;
    auto sub = bridge.subscribe([](const std::string& text) { return text; });
    DOCTEST_CHECK(sub != nullptr);
    for (int i = 0; i < 10; ++i) bridge.publish("rows", "{}");
    std::uint64_t seqAfterData = 0;
    {
        std::lock_guard<std::mutex> lock(sub->mutex);
        DOCTEST_CHECK_EQ(sub->data.size(), kMaxQueuedFrames);
        DOCTEST_CHECK(sub->control.empty());
    }
    seqAfterData = bridge.lastSeq();
    DOCTEST_CHECK_EQ(seqAfterData, 10u);
    bridge.publish("revoke", "{}", /*control=*/true);
    {
        std::lock_guard<std::mutex> lock(sub->mutex);
        DOCTEST_CHECK_EQ(sub->control.size(), 1u);
        DOCTEST_CHECK_EQ(sub->data.size(), kMaxQueuedFrames);
    }
    DOCTEST_CHECK_EQ(bridge.lastSeq(), 11u);
    bridge.unsubscribe(sub);
    DOCTEST_CHECK_EQ(bridge.subscriberCount(), 0u);
    return true;
})

REGISTER_TEST(web_bridge_subscriber_cap, "web: SSE 订阅者 8 上限，第 9 个返回空（池 9 留 1 给 API）", {
    WebBridge bridge;
    std::vector<std::shared_ptr<StreamSubscriber>> subs;
    for (std::size_t i = 0; i < kMaxSubscribers; ++i) {
        auto sub = bridge.subscribe([](const std::string& text) { return text; });
        DOCTEST_CHECK(sub != nullptr);
        subs.push_back(sub);
    }
    DOCTEST_CHECK(bridge.subscribe([](const std::string& text) { return text; }) == nullptr);
    for (auto& sub : subs) bridge.unsubscribe(sub);
    return true;
})

REGISTER_TEST(web_bridge_write_failure_ends, "web: 写失败立即结束流并标记死亡", {
    WebBridge bridge;
    auto sub = bridge.subscribe([](const std::string& text) { return text; });
    bridge.publish("full", "{}");
    bool ok = bridge.runStream(
        sub, [](const char*, std::size_t) { return false; }, []() { return true; });
    DOCTEST_CHECK_FALSE(ok);
    std::lock_guard<std::mutex> lock(sub->mutex);
    DOCTEST_CHECK(sub->dead);
    return true;
})

REGISTER_TEST(web_origin_host_rejected, "web: 伪造 Host/Origin 被判定拒绝", {
    WebTerminalService service;
    DOCTEST_CHECK(service.isAllowedHost("127.0.0.1:7878"));
    DOCTEST_CHECK(service.isAllowedHost("localhost"));
    DOCTEST_CHECK_FALSE(service.isAllowedHost("evil.example.com:7878"));
    DOCTEST_CHECK(service.isAllowedOrigin("http://127.0.0.1:7878"));
    DOCTEST_CHECK_FALSE(service.isAllowedOrigin("https://127.0.0.1:7878"));
    DOCTEST_CHECK_FALSE(service.isAllowedOrigin("null"));
    return true;
})

REGISTER_TEST(web_snapshot_lan_addresses_and_hosts,
              "web: 快照访问地址只给局域网 IPv4（无回环），本机局域网 IP 可作 Host", {
    WebTerminalService service;
    const core::WebAccessSnapshot snap = service.snapshot();
    for (const std::string& addr : snap.addresses) {
        DOCTEST_CHECK_FALSE(platform::isLoopbackAddress(addr));
    }
    // 本机枚举到的每个局域网 IPv4 都必须是合法 Host（网页按该地址访问时 Host=本机 IP）
    for (const std::string& addr : platform::localIpv4Addresses()) {
        if (platform::isLoopbackAddress(addr)) continue;
        DOCTEST_CHECK(service.isAllowedHost(addr + ":7878"));
        DOCTEST_CHECK(service.isAllowedOrigin("http://" + addr + ":7878"));
    }
    DOCTEST_CHECK_FALSE(service.isAllowedHost("evil.example.com:7878"));
    return true;
})

REGISTER_TEST(web_settings_startup_dir_save_unblocked,
              "web: 保存不校验启动目录（不可用照存成功）+ 持久化失败回滚", {
    WebTerminalService service;
    auto sub = service.bridgeForTest().subscribe([](const std::string& text) { return text; });
    DOCTEST_CHECK(sub != nullptr);
    auto lastSettingsEvent = [&]() {
        std::lock_guard<std::mutex> lock(sub->mutex);
        return sub->data.empty() ? std::string() : sub->data.back();
    };

    // need#452 契约（设计 §9）：保存不拦截——目录是快捷方式不是承诺，不存在/不可进入照存
    // 成功，不报 ValidationError；可用性由启动侧严格校验（spawn 语义不变）。
    core::TerminalSettingsPatch bad;
    bad.startupDir = std::string("/definitely/not/a/dir/need490");
    auto saved = service.writeSettings(bad);
    DOCTEST_CHECK(saved.isOk());
    const auto firstEvent = platform::json::parse(lastSettingsEvent());
    DOCTEST_CHECK(firstEvent.isOk());
    const auto firstObj = firstEvent.value().asObject();
    DOCTEST_CHECK_EQ(firstObj.get("ev").asString(), std::string("settings"));
    DOCTEST_CHECK_EQ(firstObj.get("d").asObject().get("startupDir").asString(), bad.startupDir);

    // 持久化失败：错误通道保留（FileWriteFailed），内存回滚到上一值。
    service.setSettingsPersist([](const core::TerminalSettingsPatch&) {
        return core::Result<void>::fail(core::ErrorCode::FileWriteFailed, "persist failed");
    });
    core::TerminalSettingsPatch bad2;
    bad2.startupDir = std::string("Z:/definitely/not/exist/need490b");
    auto failed = service.writeSettings(bad2);
    DOCTEST_CHECK(failed.isFail());
    DOCTEST_CHECK(failed.errorCode() == core::ErrorCode::FileWriteFailed);

    service.setSettingsPersist({});
    DOCTEST_CHECK(service.writeSettings(core::TerminalSettingsPatch{}).isOk());
    const auto rolledBack = platform::json::parse(lastSettingsEvent());
    DOCTEST_CHECK(rolledBack.isOk());
    DOCTEST_CHECK_EQ(rolledBack.value().asObject().get("d").asObject().get("startupDir").asString(),
                     bad.startupDir);  // 失败的 bad2 未落内存

    core::TerminalSettingsPatch good;
    good.startupDir = std::filesystem::temp_directory_path().string();
    DOCTEST_CHECK(service.writeSettings(good).isOk());
    service.bridgeForTest().unsubscribe(sub);
    return true;
})

REGISTER_TEST(web_settings_error_tristate, "web: 启动目录三态 not_exist/not_dir/cannot_enter", {
    DOCTEST_CHECK_EQ(WebTerminalService::settingsErrorReasonForTest(
                         "/definitely/not/here/need490"),
                     std::string("not_exist"));
    const auto file = std::filesystem::temp_directory_path() / "need490_not_dir_probe";
    {
        std::ofstream out(file);
        out << "x";
    }
    DOCTEST_CHECK_EQ(WebTerminalService::settingsErrorReasonForTest(file.string()),
                     std::string("not_dir"));
    std::filesystem::remove(file);
    DOCTEST_CHECK_EQ(WebTerminalService::settingsErrorReasonForTest(
                         std::filesystem::temp_directory_path().string()),
                     std::string());
    return true;
})

// 本地 base64url 解码（验证链剥除后测试侧不再引 platform::web_crypto）
std::string b64urlDecodeLocal(const std::string& text) {
    static const char* kTable =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string s = text;
    while (s.size() % 4) s.push_back('=');
    std::string out;
    for (std::size_t i = 0; i < s.size(); i += 4) {
        int n[4];
        for (int k = 0; k < 4; ++k) {
            const char c = s[i + k];
            if (c == '=') n[k] = 0;
            else {
                const char* pos = std::strchr(kTable, c);
                n[k] = pos ? static_cast<int>(pos - kTable) : 0;
            }
        }
        out.push_back(static_cast<char>(((n[0] << 2) | (n[1] >> 4)) & 0xFF));
        if (s[i + 2] != '=') out.push_back(static_cast<char>(((n[1] << 4) | (n[2] >> 2)) & 0xFF));
        if (s[i + 3] != '=') out.push_back(static_cast<char>(((n[2] << 6) | n[3]) & 0xFF));
    }
    return out;
}

REGISTER_TEST(web_input_command_contract, "web: /api/input 契约 b.text/b.keys/b.bp", {
    WebTerminalService service;
    auto parsed = platform::json::parse(service.makeInputCommandForTest("ab", true));
    DOCTEST_CHECK(parsed.isOk());
    const auto obj = parsed.value().asObject();
    DOCTEST_CHECK_EQ(obj.get("op").asString(), std::string("input"));
    DOCTEST_CHECK(obj.get("bp").asBool());
    DOCTEST_CHECK_EQ(b64urlDecodeLocal(obj.get("data").asString()), std::string("ab"));
    return true;
})

REGISTER_TEST(web_tab_snapshot_default, "web: 无会话桥时 tab 快照为空且 activeId=null", {
    WebTerminalService service;
    auto parsed = platform::json::parse(service.tabSnapshotJsonForTest());
    DOCTEST_CHECK(parsed.isOk());
    const auto obj = parsed.value().asObject();
    DOCTEST_CHECK(obj.get("tabs").isArray());
    DOCTEST_CHECK_EQ(obj.get("tabs").size(), 0);
    DOCTEST_CHECK(obj.get("activeId").isNull());
    return true;
})

#ifndef NDEBUG
REGISTER_TEST(web_dev_entry_available_debug, "web: 开发测试入口仅 Debug 可用", {
    DOCTEST_CHECK(devEntryAvailable());
    return true;
})

REGISTER_TEST(web_dev_entry_autostart, "web: DEVDESK_WEB_AUTOSTART/PORT 构造即开服（debug）", {
    setEnv("DEVDESK_WEB_AUTOSTART", "1");
    setEnv("DEVDESK_WEB_PORT", "47883");
    {
        WebTerminalService service;
        DOCTEST_CHECK(service.snapshot().running);
        DOCTEST_CHECK_EQ(service.actualPortForTest(), 47883);
        (void)service.stop();
        DOCTEST_CHECK_FALSE(service.snapshot().running);
    }
    clearEnv("DEVDESK_WEB_AUTOSTART");
    clearEnv("DEVDESK_WEB_PORT");
    return true;
})
#else
REGISTER_TEST(web_dev_entry_absent_release, "web: 开发测试入口在 Release 编译期不可用", {
    DOCTEST_CHECK_FALSE(devEntryAvailable());
    return true;
})
#endif

// need#490 W6 接线判据：网页输入/resize/tab 命令进服务端队列后，只有主循环每帧
// tick() 才排空；未接会话上下文或未 tick 时命令滞留（防「接上了但静默不工作」）。
REGISTER_TEST(web_terminal_service_tick_drains_commands,
              "web: tick 未调用命令滞留 / 调用后消费（主循环队列执行依赖）", {
    clearEnv("DEVDESK_WEB_AUTOSTART");
    clearEnv("DEVDESK_WEB_PORT");
    WebTerminalService svc;
    terminal::TerminalSettings settings;
    terminal::SessionController controller;
    terminal::web::WebSessionBridge bridge(
        controller, &settings,
        [](const terminal::TerminalSettings&) {
            return core::Result<void>::ok();
        });
    std::vector<std::string> handled;
    svc.setCommandHandler(
        [&handled](const std::string& c) { handled.push_back(c); });

    svc.enqueueCommandForTest("{\"op\":\"new\"}");
    DOCTEST_CHECK_EQ(svc.pendingCommandCountForTest(), std::size_t{1});
    // 未接会话上下文时 tick 是 no-op：命令必须滞留（不能假装消费）
    svc.tick();
    DOCTEST_CHECK_EQ(svc.pendingCommandCountForTest(), std::size_t{1});
    DOCTEST_CHECK(handled.empty());

    // 接上下文后 tick 排空并交给命令处理器
    svc.setSessionContext(&controller, &bridge);
    svc.tick();
    DOCTEST_CHECK_EQ(svc.pendingCommandCountForTest(), std::size_t{0});
    DOCTEST_CHECK_EQ(handled.size(), std::size_t{1});
    return true;
})


namespace {

// 切 tab 用例的最小后端：每个会话一块空白可视网格，尺寸随 resize 更新。
class SwitchFakeHandle : public platform::TerminalSessionHandle {
public:
    platform::TerminalFrame frame;
    int generation = 0;

    core::Result<void> write(const uint8_t*, int32_t, bool) override {
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const platform::TerminalSize& size) override {
        frame.rows = size.rows;
        frame.cols = size.cols;
        return core::Result<void>::ok();
    }
    void terminate() override {}
    bool exited(int32_t*) override { return false; }
    platform::TerminalFrame poll() override { return frame; }
    int pendingGeneration() override { return generation; }
    int scrollbackCount() override { return 0; }
    bool scrollbackLine(int, std::string&) override { return false; }
    bool selectionText(int, int, int, int, std::string&) override { return false; }
};

class SwitchFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize& size, const std::string&) override {
        auto handle = std::make_unique<SwitchFakeHandle>();
        handle->frame.rows = size.rows;
        handle->frame.cols = size.cols;
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(handle));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return ""; }
};

struct FrameProbe {
    bool hasFrame = false;
    bool full = false;
    bool dark = false;
};

// 排空订阅队列，取最后一个 full/rows 事件解帧（队列满 8 丢最旧，逐个看）。
FrameProbe drainFrameEvents(const std::shared_ptr<StreamSubscriber>& sub) {
    FrameProbe probe;
    std::lock_guard<std::mutex> lock(sub->mutex);
    for (const auto& event : sub->data) {
        auto parsed = platform::json::parse(event);
        if (!parsed.isOk() || !parsed.value().isObject()) continue;
        const auto obj = parsed.value().asObject();
        const auto ev = obj.get("ev");
        if (!ev.isString() || (ev.asString() != "full" && ev.asString() != "rows")) continue;
        const auto payload = obj.get("d");
        if (!payload.isObject()) continue;
        const auto frameText = payload.asObject().get("f");
        if (!frameText.isString()) continue;
        const std::string decodedBytes = b64urlDecodeLocal(frameText.asString());
        terminal::web::WebFrame frame;
        if (!terminal::web::decodeWebFrame(
                std::vector<std::uint8_t>(decodedBytes.begin(), decodedBytes.end()), frame)) continue;
        probe.hasFrame = true;
        probe.full = frame.header.full;
        const auto darkValue = payload.asObject().get("d");
        if (darkValue.isNumber()) probe.dark = darkValue.asInt() != 0;
    }
    sub->data.clear();
    return probe;
}

} // namespace

REGISTER_TEST(web_service_tab_switch_first_frame_full,
              "web: 切 tab 后首帧必须 full（增量编码器基准随会话重置），dark 随帧下发", {
    clearEnv("DEVDESK_WEB_AUTOSTART");
    clearEnv("DEVDESK_WEB_PORT");
    WebTerminalService svc;
    SwitchFakeBackend backend;
    terminal::TerminalSettings settings;
    terminal::SessionController controller;
    controller.setBackend(&backend);
    terminal::web::WebSessionBridge bridge(
        controller, &settings,
        [](const terminal::TerminalSettings&) { return core::Result<void>::ok(); });
    svc.setSessionContext(&controller, &bridge);
    auto sub = svc.bridgeForTest().subscribe([](const std::string& text) { return text; });
    DOCTEST_CHECK(sub != nullptr);

    bridge.createTab();
    svc.tick();
    const FrameProbe first = drainFrameEvents(sub);
    DOCTEST_CHECK(first.hasFrame);
    DOCTEST_CHECK(first.full);

    // 第二个 tab 成为激活会话：同尺寸同内容，只有会话身份变了。
    bridge.createTab();
    svc.tick();
    const FrameProbe switched = drainFrameEvents(sub);
    DOCTEST_CHECK(switched.hasFrame);
    DOCTEST_CHECK(switched.full);
    const bool expectedDark = terminal::gridPaletteDark(
        core::theme::current().isDark, terminal::TerminalColorMode::FollowApp,
        terminal::TerminalColorPalette::Light);
    DOCTEST_CHECK_EQ(switched.dark, expectedDark);
    return true;
})
