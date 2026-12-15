#include "web_terminal_service.h"

#include "web_grid.h"
#include "web_session_bridge.h"

#include "module_terminal/terminal_session_controller.h"
#include "module_terminal/terminal_settings.h"

#include "platform/http_server.h"
#include "platform/json.h"
#include "platform/net_interfaces.h"

#include "core/logging.h"
#include "core/theme.h"

#include "web_routes.h"

#include "core/paths.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <utility>

namespace module::terminal::web {

namespace {

using platform::json::JsonObject;
using platform::json::JsonValue;

std::int64_t nowSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string stringifyOr(const JsonValue& value, const char* fallback) {
    auto text = platform::json::stringify(value);
    return text.isOk() ? text.value() : std::string(fallback);
}

// RFC 4648 base64url（无填充）：帧与输入字节流的唯一编码；原实现复用 platform::web_crypto
// 同名函数，该块随 need#661 剥除后在此就地保留最小实现（不引回加密块）。
std::string base64UrlEncode(const std::vector<std::uint8_t>& data) {
    static const char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    std::size_t i = 0;
    for (; i + 3 <= data.size(); i += 3) {
        const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (static_cast<std::uint32_t>(data[i + 1]) << 8) |
                                static_cast<std::uint32_t>(data[i + 2]);
        out.push_back(kTable[(v >> 18) & 0x3Fu]);
        out.push_back(kTable[(v >> 12) & 0x3Fu]);
        out.push_back(kTable[(v >> 6) & 0x3Fu]);
        out.push_back(kTable[v & 0x3Fu]);
    }
    const std::size_t rest = data.size() - i;
    if (rest == 1) {
        const std::uint32_t v = static_cast<std::uint32_t>(data[i]) << 16;
        out.push_back(kTable[(v >> 18) & 0x3Fu]);
        out.push_back(kTable[(v >> 12) & 0x3Fu]);
    } else if (rest == 2) {
        const std::uint32_t v =
            (static_cast<std::uint32_t>(data[i]) << 16) |
            (static_cast<std::uint32_t>(data[i + 1]) << 8);
        out.push_back(kTable[(v >> 18) & 0x3Fu]);
        out.push_back(kTable[(v >> 12) & 0x3Fu]);
        out.push_back(kTable[(v >> 6) & 0x3Fu]);
    }
    return out;
}

core::Result<std::vector<std::uint8_t>> base64UrlDecode(const std::string& text) {
    auto nibble = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-' || c == '+') return 62;
        if (c == '_' || c == '/') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 4 * 3 + 3);
    std::uint32_t acc = 0;
    int bits = 0;
    for (const char c : text) {
        if (c == '=' ) break;
        const int n = nibble(c);
        if (n < 0) {
            return core::Result<std::vector<std::uint8_t>>::fail(
                core::ErrorCode::ValidationError, "base64url 非法字符");
        }
        acc = (acc << 6) | static_cast<std::uint32_t>(n);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((acc >> bits) & 0xFFu));
        }
    }
    return core::Result<std::vector<std::uint8_t>>::ok(std::move(out));
}

bool canEnterDirectory(const std::string& dir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec) || ec) return false;
    std::filesystem::directory_iterator it(dir, ec);
    return !ec;
}

// 服务端唯一 palette dark 判定（与桌面 terminal_page 同一函数）：前端不再自猜。
bool resolvePaletteDark(const std::string& colorMode, const std::string& palette) {
    const auto mode = colorMode == "independent" ? ::terminal::TerminalColorMode::Independent
                                                 : ::terminal::TerminalColorMode::FollowApp;
    const auto pal = palette == "dark" ? ::terminal::TerminalColorPalette::Dark
                                       : ::terminal::TerminalColorPalette::Light;
    return ::terminal::gridPaletteDark(core::theme::current().isDark, mode, pal);
}

// Host 白名单：回环四态 + 本机所有 IPv4（网页经局域网地址访问时 Host=本机 IP）。
std::vector<std::string> allowedHostList() {
    std::vector<std::string> hosts = {"127.0.0.1", "localhost", "[::1]", "::1"};
    for (const auto& addr : platform::localIpv4Addresses()) hosts.push_back(addr);
    return hosts;
}

// 按 UTF-8 字符数截断（tab 改名上限 32 字符，不切半字符）。
std::string clampUtf8Chars(const std::string& in, std::size_t maxChars) {
    std::size_t chars = 0;
    std::size_t i = 0;
    while (i < in.size() && chars < maxChars) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        std::size_t len = 1;
        if ((c >> 5) == 0x6) len = 2;
        else if ((c >> 4) == 0xE) len = 3;
        else if ((c >> 3) == 0x1E) len = 4;
        if (i + len > in.size()) break;  // 截断点落在多字节中间：丢弃残片
        i += len;
        ++chars;
    }
    return in.substr(0, i);
}

}  // namespace

std::string WebTerminalService::settingsErrorReasonForTest(const std::string& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || ec) return "not_exist";
    if (!std::filesystem::is_directory(dir, ec) || ec) return "not_dir";
    if (!canEnterDirectory(dir)) return "cannot_enter";
    return {};
}

WebTerminalService::WebTerminalService()
    : devConfig_(readDevEntryConfig()),
      gridEncoder_(std::make_unique<::terminal::web::WebGridEncoder>()) {
    paletteDark_ = ::terminal::gridPaletteDark(
        core::theme::current().isDark, ::terminal::TerminalColorMode::FollowApp,
        ::terminal::TerminalColorPalette::Light);
    if (devConfig_.autostart) {
        if (devConfig_.port > 0) port_ = devConfig_.port;
        // Debug 测试入口：构造即开服；失败保留 error_ 供 snapshot 读取
        (void)start();
    }
}

WebTerminalService::~WebTerminalService() { (void)stop(); }

core::Result<void> WebTerminalService::start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_) return core::Result<void>::ok();
    server_ = std::make_unique<platform::http::Server>(bindAddress_, port_);
    // Host 白名单：回环 + 本机局域网地址（网页按局域网地址访问时 Host 即本机 IP）。
    server_->setAllowedHosts(allowedHostList());
    registerWebRoutes(*server_, *this);
    if (!server_->start()) {
        bindState_ = core::WebBindState::Error;
        error_ = "端口被占用或无法监听";
        server_.reset();
        LOG_ERROR("网页终端服务启动失败: " + error_);
        return core::Result<void>::fail(core::ErrorCode::HttpError, error_);
    }
    port_ = server_->actualPort();
    running_ = true;
    bindState_ = core::WebBindState::Listening;
    error_.clear();
    return core::Result<void>::ok();
}

core::Result<void> WebTerminalService::stop() {
    std::unique_ptr<platform::http::Server> server;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // 锁序：mutex_ → server 生命周期。先把 server 摘出锁，再在外面 stop/join。
        // 若在 mutex_ 内调 server_->stop()，httplib 会 join 工作线程；在飞 handler
        // 正等 mutex_（如 state 分支）→ 互相等待，关服务/退出死锁。
        server = std::move(server_);
        running_ = false;
        bindState_ = core::WebBindState::Stopping;
    }
    if (server) server->stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) bindState_ = core::WebBindState::Stopped;  // 并发 start 已重开则不覆盖
    }
    return core::Result<void>::ok();
}

core::Result<void> WebTerminalService::writeSettings(const core::TerminalSettingsPatch& patch) {
    // need#452 契约（设计 §9）：保存不拦截——启动目录是快捷方式不是承诺，不存在/不可进入
    // 照存成功；可用性由启动侧严格校验（spawn 非空不可用 → 失败，不静默回退）。
    SettingsState before;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        before = settings_;
        if (patch.fontFamily) settings_.fontFamily = *patch.fontFamily;
        if (patch.fontSize) settings_.fontSize = *patch.fontSize;
        if (patch.colorMode) settings_.colorMode = *patch.colorMode;
        if (patch.palette) settings_.palette = *patch.palette;
        if (patch.shell) settings_.shell = *patch.shell;
        if (patch.startupDir) settings_.startupDir = *patch.startupDir;
        paletteDark_ = resolvePaletteDark(settings_.colorMode, settings_.palette);
    }
    if (settingsPersist_) {
        auto persisted = settingsPersist_(patch);
        if (!persisted.isOk()) {
            std::lock_guard<std::mutex> lock(mutex_);
            settings_ = before;  // 落库失败回滚内存值（单一真源不漂移）
            paletteDark_ = resolvePaletteDark(settings_.colorMode, settings_.palette);
            return core::Result<void>::fail(core::ErrorCode::FileWriteFailed, "persist failed");
        }
    }
    std::string json;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        json = settingsJsonLocked();
    }
    bridge_.publish("settings", json);
    return core::Result<void>::ok();
}

core::WebAccessSnapshot WebTerminalService::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshotLocked();
}

core::WebAccessSnapshot WebTerminalService::snapshotLocked() const {
    core::WebAccessSnapshot snap;
    snap.running = running_;
    snap.port = running_ && server_ ? server_->actualPort() : 0;
    snap.configuredPort = port_;  // W6 设置页：未运行时显示持久化配置端口
    // 展示地址 = 本机局域网 IPv4（过滤回环：本地回环地址不给用户看）。
    snap.addresses.clear();
    for (const std::string& addr : platform::localIpv4Addresses()) {
        if (!platform::isLoopbackAddress(addr)) snap.addresses.push_back(addr);
    }
    snap.bindState = bindState_;
    snap.error = error_;
    return snap;
}

platform::json::JsonObject WebTerminalService::settingsJsonObjectLocked() const {
    JsonObject obj;
    obj.set("fontFamily", JsonValue(settings_.fontFamily));
    obj.set("fontSize", JsonValue(settings_.fontSize));
    obj.set("colorMode", JsonValue(settings_.colorMode));
    obj.set("palette", JsonValue(settings_.palette));
    obj.set("shell", JsonValue(settings_.shell));
    obj.set("startupDir", JsonValue(settings_.startupDir));
    obj.set("dark", JsonValue(paletteDark_));
    return obj;
}

std::string WebTerminalService::settingsJsonLocked() const {
    return stringifyOr(JsonValue(settingsJsonObjectLocked()), "{}");
}

void WebTerminalService::replyJson(platform::http::ResponseWriter& rw, int status,
                                   const std::string& json) const {
    rw.setStatus(status);
    rw.setHeader("Content-Type", "application/json; charset=utf-8");
    rw.write(json);
}

void WebTerminalService::replyError(platform::http::ResponseWriter& rw, int status,
                                    const std::string& code) const {
    JsonObject obj;
    obj.set("e", JsonValue(code));
    replyJson(rw, status, stringifyOr(JsonValue(obj), "{\"e\":\"bad\"}"));
}

std::string WebTerminalService::clientAddressFor(const platform::http::RequestCtx& ctx) const {
    if (devConfig_.testHooks) {
        const auto it = ctx.headers.find("x-devdesk-test-addr");
        if (it != ctx.headers.end() && !it->second.empty()) return it->second;
    }
    return ctx.clientAddress;
}

bool WebTerminalService::isAllowedHost(const std::string& host) const {
    std::string key = host;
    while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) key.erase(key.begin());
    while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
    if (!key.empty() && key.front() == '[') {
        const auto end = key.find(']');
        if (end != std::string::npos) key = key.substr(0, end + 1);
    } else {
        const auto colon = key.find(':');
        if (colon != std::string::npos) key = key.substr(0, colon);
    }
    for (auto& c : key) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (key == "127.0.0.1" || key == "localhost" || key == "::1" || key == "[::1]") return true;
    for (const auto& addr : platform::localIpv4Addresses()) {
        if (addr == key) return true;
    }
    return false;
}

bool WebTerminalService::isAllowedOrigin(const std::string& origin) const {
    std::string value = origin;
    const auto scheme = value.find("://");
    if (scheme == std::string::npos) return false;
    if (value.compare(0, 7, "http://") != 0) return false;  // HTTP 明文传输，HTTPS 来源不可能合法
    return isAllowedHost(value.substr(7));
}

bool WebTerminalService::parsePlainBody(const platform::http::RequestCtx& ctx,
                                        JsonObject& out, platform::http::ResponseWriter& rw) {
    auto parsed = platform::json::parse(ctx.body);
    if (!parsed.isOk() || !parsed.value().isObject()) {
        replyError(rw, 400, "bad");
        return false;
    }
    out = parsed.value().asObject();
    return true;
}

void WebTerminalService::handleInput(const platform::http::RequestCtx& ctx,
                                     platform::http::ResponseWriter& rw) {
    JsonObject body;
    if (!parsePlainBody(ctx, body, rw)) return;
    // op 命令通道：tab 管理命令与 text/keys 输入语义不同，且 op=new 本身用于创建会话，
    // 故不受下方无会话 409 门约束（其余 op 由队列侧自判）。
    const auto opValue = body.get("op");
    if (opValue.isString()) {
        const std::string op = opValue.asString();
        if (op != "new" && op != "close" && op != "select" && op != "rename" &&
            op != "restart" && op != "resize" && op != "input") {
            replyError(rw, 400, "bad_op");
            return;
        }
        JsonObject cmd;
        cmd.set("op", JsonValue(op));
        if (body.has("id")) cmd.set("id", JsonValue(body.get("id")));
        if (body.has("index")) cmd.set("index", JsonValue(body.get("index")));
        if (body.has("title")) cmd.set("title", JsonValue(body.get("title")));
        if (body.has("rows")) cmd.set("rows", JsonValue(body.get("rows")));
        if (body.has("cols")) cmd.set("cols", JsonValue(body.get("cols")));
        if (body.has("bp")) cmd.set("bp", JsonValue(body.get("bp")));
        if (body.has("data")) {
            cmd.set("data", JsonValue(body.get("data")));
        } else if (op == "input" && body.has("text") && body.get("text").isString()) {
            // 前端 sendInput 走 {op:'input',text}；队列侧只认 base64url 的 data。
            const auto text = body.get("text").asString();
            cmd.set("data", JsonValue(base64UrlEncode(
                std::vector<std::uint8_t>(text.begin(), text.end()))));
        }
        if (!enqueueCommand(stringifyOr(JsonValue(cmd), "{}"))) {
            replyError(rw, 503, "queue_full");
            return;
        }
        replyJson(rw, 200, "{}");
        return;
    }
    // 跨线程契约（P0-A）：HTTP 线程绝不触碰 SessionController；只看 UI tick 同步的
    // activeSessions_（最多滞后一帧，可接受）。
    bool active = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        active = activeSessions_ > 0;
    }
    if (!active) {
        replyError(rw, 409, "no_active_session");
        return;
    }
    // 字段契约：b.text（必填，UTF-8）/ b.keys（可选，base64url 原始按键字节，优先）/
    // b.bp（可选 bool = bracketed paste，未自带 200~/201~ 包裹时服务端补）。
    std::string bytes;
    const auto keysValue = body.get("keys");
    const auto textValue = body.get("text");
    if (keysValue.isString()) {
        auto decoded = base64UrlDecode(keysValue.asString());
        if (!decoded.isOk()) {
            replyError(rw, 400, "bad_keys");
            return;
        }
        bytes.assign(decoded.value().begin(), decoded.value().end());
    } else if (textValue.isString()) {
        bytes = textValue.asString();
    } else {
        replyError(rw, 400, "bad_text");
        return;
    }
    const auto bpValue = body.get("bp");
    const bool bracketedPaste = bpValue.isBool() && bpValue.asBool();
    if (!enqueueCommand(makeInputCommandForTest(bytes, bracketedPaste))) {
        replyError(rw, 503, "queue_full");
        return;
    }
    replyJson(rw, 200, "{}");
}

void WebTerminalService::handleSettings(const platform::http::RequestCtx& ctx,
                                        platform::http::ResponseWriter& rw) {
    JsonObject body;
    if (!parsePlainBody(ctx, body, rw)) return;
    // 跨线程契约（P0-A）：目录校验是纯函数，可在 HTTP 线程做（给出同步错误回包）；
    // 真正的 settings_ 写入 + 持久化 + 新会话参数只经命令队列在 UI tick 执行。
    if (body.has("startupDir")) {
        const auto dirValue = body.get("startupDir");
        if (dirValue.isString() && !dirValue.asString().empty()) {
            const std::string reason = settingsErrorReasonForTest(dirValue.asString());
            if (!reason.empty()) {
                JsonObject err;
                err.set("e", JsonValue("settings_failed"));
                err.set("reason", JsonValue(reason));
                err.set("field", JsonValue("startupDir"));
                replyJson(rw, 400, stringifyOr(JsonValue(err),
                                               "{\"e\":\"settings_failed\"}"));
                return;
            }
        }
    }
    JsonObject cmd;
    cmd.set("op", JsonValue("settings.set"));
    if (body.has("fontFamily")) cmd.set("fontFamily", JsonValue(body.get("fontFamily").asString()));
    if (body.has("fontSize")) cmd.set("fontSize", JsonValue(body.get("fontSize").asInt()));
    if (body.has("colorMode")) cmd.set("colorMode", JsonValue(body.get("colorMode").asString()));
    if (body.has("palette")) cmd.set("palette", JsonValue(body.get("palette").asString()));
    if (body.has("shell")) cmd.set("shell", JsonValue(body.get("shell").asString()));
    if (body.has("startupDir")) cmd.set("startupDir", JsonValue(body.get("startupDir").asString()));
    if (!enqueueCommand(stringifyOr(JsonValue(cmd), "{}"))) {
        replyError(rw, 503, "queue_full");
        return;
    }
    replyJson(rw, 200, "{}");
}

void WebTerminalService::handleStream(const platform::http::RequestCtx& ctx,
                                      platform::http::ResponseWriter& rw) {
    if (bridge_.subscriberCount() >= kMaxSubscribers) {
        replyError(rw, 503, "too_many_streams");
        return;
    }
    auto sub = bridge_.subscribe([](const std::string& text) { return text; });
    if (!sub) {
        JsonObject out;
        out.set("e", JsonValue("too_many_streams"));
        out.set("m", JsonValue("同时查看的连接数已达上限"));
        replyJson(rw, 503, stringifyOr(JsonValue(out), "{\"e\":\"too_many_streams\"}"));
        return;
    }
    forceFull_.store(true);
    pushSessionSnapshot_.store(true);  // 晚连接补 tabs 快照（见头文件注释）
    if (sessionBridge_ != nullptr) sessionBridge_->addSubscriber();
    rw.setStatus(200);
    rw.setHeader("Content-Type", "text/event-stream");
    rw.setHeader("Cache-Control", "no-store");
    rw.setHeader("Connection", "keep-alive");
    rw.setChunkProvider(
        "text/event-stream",
        [this, sub](platform::http::ResponseWriter::ChunkWriter writeChunk,
                    platform::http::ResponseWriter::IsWritableFn isWritable) -> bool {
            return bridge_.runStream(
                sub,
                [&writeChunk](const char* data, std::size_t len) {
                    return writeChunk(data, len);
                },
                [&isWritable]() { return isWritable(); });
        },
        [this, sub](bool) {
            bridge_.unsubscribe(sub);
            if (sessionBridge_ != nullptr) sessionBridge_->removeSubscriber();
        });
}

void WebTerminalService::handleStatus(const platform::http::RequestCtx&,
                                      platform::http::ResponseWriter& rw) {
    replyJson(rw, 200, statusJsonForTest());
}

std::string WebTerminalService::statusJsonForTest() const {
    auto snap = snapshot();
    JsonObject obj;
    obj.set("running", JsonValue(snap.running));
    obj.set("port", JsonValue(snap.port));
    obj.set("bindState", JsonValue(static_cast<int>(snap.bindState)));
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (desktopRestarted_) obj.set("emptyReason", JsonValue("restart"));
    }
    return stringifyOr(JsonValue(obj), "{}");
}

bool WebTerminalService::enqueueCommand(const std::string& command) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (commands_.size() >= 256) return false;  // 有界队列，满 → HTTP 503
    commands_.push_back(command);
    return true;
}

void WebTerminalService::setSessionContext(::terminal::SessionController* controller,
                                           ::terminal::web::WebSessionBridge* bridge) {
    controller_ = controller;
    sessionBridge_ = bridge;
    if (sessionBridge_ != nullptr) {
        sessionBridge_->setListener([this](const ::terminal::web::WebEvent& ev) {
            switch (ev.type) {
                case ::terminal::web::WebEventType::Tabs: {
                    std::string snapshot;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        refreshTabSnapshotLocked();
                        snapshot = tabSnapshotJson_;
                    }
                    publishSessionEvent("session", snapshot, false);
                    break;
                }
                case ::terminal::web::WebEventType::Exit: {
                    JsonObject out;
                    out.set("tabIndex", JsonValue(ev.tabIndex));
                    out.set("exitCode", JsonValue(ev.exitCode));
                    publishSessionEvent("exit", stringifyOr(JsonValue(out), "{}"), true);
                    break;
                }
                case ::terminal::web::WebEventType::Failed: {
                    JsonObject out;
                    out.set("tabIndex", JsonValue(ev.tabIndex));
                    out.set("reason", JsonValue(ev.reason));
                    publishSessionEvent("exit", stringifyOr(JsonValue(out), "{}"), true);
                    break;
                }
                case ::terminal::web::WebEventType::Settings: {
                    std::string json;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        json = settingsJsonLocked();
                    }
                    publishSessionEvent("settings", json, false);
                    break;
                }
                case ::terminal::web::WebEventType::DesktopRestart: {
                    publishSessionEvent("desktop_restart", "{\"reason\":\"desktop_restart\"}", true);
                    break;
                }
            }
        });
    }
    forceFull_.store(true);
    publishSessionEvent("session", takeTabSnapshot(), false);
}

void WebTerminalService::tick() {
    if (sessionBridge_ == nullptr || controller_ == nullptr) return;
    sessionBridge_->pollStates();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // 跟随应用主题切换（followApp）：暗/亮只在 UI 线程判定，随帧与设置下发。
        paletteDark_ = resolvePaletteDark(settings_.colorMode, settings_.palette);
        if (desktopRestarted_ && controller_->count() > 0) desktopRestarted_ = false;
        if (nowSec() - lastHostRefresh_ > 30) {
            lastHostRefresh_ = nowSec();
            refreshAllowedHostsLocked();
        }
    }
    applyPendingCommands();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        refreshTabSnapshotLocked();
    }
    publishFrame();
}

void WebTerminalService::drainCommands() { applyPendingCommands(); }

void WebTerminalService::applyPendingCommands() {
    std::deque<std::string> pending;
    std::function<void(const std::string&)> handler;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending.swap(commands_);
        handler = commandHandler_;
    }
    bool tabsChanged = false;
    for (const auto& command : pending) {
        if (handler) {
            handler(command);
            continue;
        }
        auto parsed = platform::json::parse(command);
        if (!parsed.isOk() || !parsed.value().isObject()) continue;
        const auto obj = parsed.value().asObject();
        const auto opValue = obj.get("op");
        if (!opValue.isString()) continue;
        const std::string op = opValue.asString();
        // 前端用 id（= tab 下标的字符串）寻址；兼容数字 index（旧测试缝）。
        const auto idValue = obj.get("id");
        const auto indexValue = obj.get("index");
        int index = -1;
        if (indexValue.isNumber()) {
            index = static_cast<int>(indexValue.asInt());
        } else if (idValue.isNumber()) {
            index = static_cast<int>(idValue.asInt());
        } else if (idValue.isString()) {
            try {
                index = std::stoi(idValue.asString());
            } catch (...) {
                index = -1;
            }
        }
        if (op == "new" || op == "close" || op == "select" || op == "rename" ||
            op == "restart") {
            tabsChanged = true;
        }
        if (op == "input" && controller_ != nullptr) {
            const auto dataValue = obj.get("data");
            if (!dataValue.isString()) continue;
            auto bytes = base64UrlDecode(dataValue.asString());
            if (!bytes.isOk()) continue;
            const auto pasteValue = obj.get("bp");
            const bool paste = pasteValue.isBool() && pasteValue.asBool();
            if (!bytes.value().empty()) {
                controller_->writeToActive(bytes.value().data(),
                                           static_cast<int32_t>(bytes.value().size()), paste);
            }
        } else if (op == "resize" && sessionBridge_ != nullptr) {
            const auto rowsValue = obj.get("rows");
            const auto colsValue = obj.get("cols");
            sessionBridge_->webResize(rowsValue.isNumber() ? static_cast<int>(rowsValue.asInt()) : 0,
                                      colsValue.isNumber() ? static_cast<int>(colsValue.asInt()) : 0);
        } else if (op == "new" && sessionBridge_ != nullptr) {
            sessionBridge_->createTab();
            const auto rowsValue = obj.get("rows");
            const auto colsValue = obj.get("cols");
            if (rowsValue.isNumber() && colsValue.isNumber()) {
                sessionBridge_->webResize(static_cast<int>(rowsValue.asInt()),
                                          static_cast<int>(colsValue.asInt()));
            }
        } else if (op == "close" && sessionBridge_ != nullptr) {
            sessionBridge_->closeTab(index);
        } else if (op == "select" && sessionBridge_ != nullptr) {
            sessionBridge_->activateTab(index);
        } else if (op == "restart" && sessionBridge_ != nullptr) {
            sessionBridge_->restartTab(index);
        } else if (op == "rename") {
            const auto titleValue = obj.get("title");
            if (index >= 0 && titleValue.isString()) {
                tabTitles_[index] = clampUtf8Chars(titleValue.asString(), 32);
                // 同步到桌面会话（P1-4）：桌面 tab 与网页显示同一名字。
                if (sessionBridge_ != nullptr) {
                    sessionBridge_->renameTab(index, titleValue.asString());
                }
            }
        } else if (op == "settings.set") {
            core::TerminalSettingsPatch patch;
            if (obj.has("fontFamily")) patch.fontFamily = obj.get("fontFamily").asString();
            if (obj.has("fontSize")) patch.fontSize = static_cast<int>(obj.get("fontSize").asInt());
            if (obj.has("colorMode")) patch.colorMode = obj.get("colorMode").asString();
            if (obj.has("palette")) patch.palette = obj.get("palette").asString();
            if (obj.has("shell")) patch.shell = obj.get("shell").asString();
            if (obj.has("startupDir")) patch.startupDir = obj.get("startupDir").asString();
            (void)writeSettings(patch);  // UI 线程：持久化 + 广播
        }
    }
    std::string snapshot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        refreshTabSnapshotLocked();
        snapshot = tabSnapshotJson_;
    }
    // 命令回包是命令前快照（见 dispatchInner 的 queued 说明）；执行后再推一次
    // session 事件，客户端以此刷新 tab 列表/标题。
    if (tabsChanged) publishSessionEvent("session", snapshot, false);
}

void WebTerminalService::refreshTabSnapshotLocked() {
    tabSnapshotJson_ = takeTabSnapshot();
}

std::string WebTerminalService::takeTabSnapshot() const {
    std::vector<::terminal::web::WebTab> tabs;
    if (sessionBridge_ != nullptr) tabs = sessionBridge_->tabs();
    auto array = platform::json::makeArray();
    int activeIndex = -1;
    for (const auto& tab : tabs) {
        JsonObject item;
        item.set("id", JsonValue(std::to_string(tab.index)));
        item.set("index", JsonValue(tab.index));
        auto titleIt = tabTitles_.find(tab.index);
        item.set("title", JsonValue(titleIt != tabTitles_.end() ? titleIt->second : tab.title));
        item.set("active", JsonValue(tab.active));
        item.set("state", JsonValue(tab.state));
        item.set("exitCode", JsonValue(tab.exitCode));
        if (tab.active) activeIndex = tab.index;
        array.append(JsonValue(item));
    }
    JsonObject root;
    root.set("tabs", array);
    if (activeIndex >= 0) {
        root.set("activeId", JsonValue(std::to_string(activeIndex)));
    } else {
        root.set("activeId", JsonValue(nullptr));
    }
    return stringifyOr(JsonValue(root), "{\"tabs\":[],\"activeId\":null}");
}

void WebTerminalService::publishSessionEvent(const std::string& eventName,
                                             const std::string& payloadJson, bool control) {
    bridge_.publish(eventName, payloadJson, control);
}

void WebTerminalService::publishFrame() {
    if (sessionBridge_ == nullptr || controller_ == nullptr || gridEncoder_ == nullptr) return;
    if (bridge_.subscriberCount() == 0) return;
    // 晚连接补一次 tabs 快照（UI 线程读 controller，安全）
    if (pushSessionSnapshot_.exchange(false)) {
        publishSessionEvent("session", takeTabSnapshot(), false);
    }
    const ::terminal::Session* session = controller_->active();
    if (session == nullptr) return;
    // 切 tab = 换会话：编码器行哈希基准必须重置，否则增量 merge 会把旧会话内容混进来。
    const int activeIndex = controller_->activeIndex();
    if (session->titleNumber != lastActiveTitleNumber_ || activeIndex != lastActiveIndex_) {
        lastActiveTitleNumber_ = session->titleNumber;
        lastActiveIndex_ = activeIndex;
        forceFull_.store(true);
    }
    if (forceFull_.exchange(false)) {
        gridEncoder_->reset();
        gridCursorValid_ = false;
    }
    bool dark = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        dark = paletteDark_;
    }
    auto frame = gridEncoder_->encode(session->frame, session->lastGeneration,
                                      session->scrollOffset, controller_->activeScrollbackCount(),
                                      true, dark);
    const bool cursorMoved = !gridCursorValid_ ||
                             frame.header.cursorRow != gridLastCursorRow_ ||
                             frame.header.cursorCol != gridLastCursorCol_;
    if (frame.rows.empty() && !cursorMoved) return;
    gridCursorValid_ = true;
    gridLastCursorRow_ = frame.header.cursorRow;
    gridLastCursorCol_ = frame.header.cursorCol;
    const std::string b64 = base64UrlEncode(frame.bytes);
    // d = 服务端判定 dark：前端 setPalette 跟随，不再自己按 colorMode 猜。
    bridge_.publish(frame.header.full ? "full" : "rows",
                    "{\"f\":\"" + b64 + "\",\"d\":" + (dark ? "1" : "0") + "}");
}

void WebTerminalService::setCommandHandler(std::function<void(const std::string&)> handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    commandHandler_ = std::move(handler);
}

void WebTerminalService::setSettingsPersist(
    std::function<core::Result<void>(const core::TerminalSettingsPatch&)> handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    settingsPersist_ = std::move(handler);
}

void WebTerminalService::setActiveSessionCount(int count) {
    std::lock_guard<std::mutex> lock(mutex_);
    activeSessions_ = count < 0 ? 0 : count;
}

void WebTerminalService::setPortForTest(int port) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) port_ = port;
}

int WebTerminalService::actualPortForTest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return server_ ? server_->actualPort() : 0;
}

void WebTerminalService::setConfiguredPort(int port) {
    if (port < 1024 || port > 65535) {
        LOG_WARN("网页终端: 忽略非法端口 " + std::to_string(port) + "（允许 1024-65535）");
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) port_ = port;  // 运行中禁改：UI 端口行只读，重启后生效
}

void WebTerminalService::seedSettings(const std::string& fontFamily, int fontSize,
                                      const std::string& colorMode, const std::string& palette,
                                      const std::string& shell, const std::string& startupDir) {
    std::lock_guard<std::mutex> lock(mutex_);
    settings_.fontFamily = fontFamily;
    settings_.fontSize = fontSize;
    settings_.colorMode = colorMode;
    settings_.palette = palette;
    settings_.shell = shell;
    settings_.startupDir = startupDir;
    paletteDark_ = resolvePaletteDark(settings_.colorMode, settings_.palette);
    settingsSeeded_ = true;
}

void WebTerminalService::markDesktopRestart() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        desktopRestarted_ = true;
    }
    if (sessionBridge_ != nullptr) sessionBridge_->markDesktopRestart();
}

void WebTerminalService::refreshAllowedHostsLocked() {
    if (!server_) return;
    // 白名单每 30s 刷新：回环 + 当前本机 IPv4（换网/断网后地址变化）
    server_->setAllowedHosts(allowedHostList());
}

std::size_t WebTerminalService::pendingCommandCountForTest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return commands_.size();
}

std::vector<std::string> WebTerminalService::takeCommandsForTest() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out(commands_.begin(), commands_.end());
    commands_.clear();
    return out;
}

void WebTerminalService::enqueueCommandForTest(const std::string& command) {
    (void)enqueueCommand(command);
}

std::string WebTerminalService::makeInputCommandForTest(const std::string& bytes,
                                                       bool bracketedPaste) const {
    JsonObject command;
    command.set("op", JsonValue("input"));
    command.set("data", JsonValue(base64UrlEncode(
                            std::vector<std::uint8_t>(bytes.begin(), bytes.end()))));
    command.set("bp", JsonValue(bracketedPaste));
    return stringifyOr(JsonValue(command), "{}");
}

std::string WebTerminalService::tabSnapshotJsonForTest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return tabSnapshotJson_;
}

}  // namespace module::terminal::web
