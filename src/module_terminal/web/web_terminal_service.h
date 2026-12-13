// 网页终端服务骨架（need#490 W3）。实现 core::IWebTerminalService：启停 HTTP、命令队列、
// SSE 广播、设置单一写入入口。线程契约：HTTP 线程只碰本类的加锁状态与命令队列；会话状态/
// PTY 操作由 UI 主线程通过 drainCommands() 排出（W4 接线）。
// need#661：无鉴权形态——无握手 / 票据 / 加密 / 绑定，路由只留明文 JSON 通道与 SSE 帧广播。
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/result.h"
#include "core/web_terminal_service.h"

#include "web_bridge.h"
#include "web_dev_entry.h"

namespace terminal {
class SessionController;
namespace web {
class WebSessionBridge;
class WebGridEncoder;
}  // namespace web
}  // namespace terminal

namespace platform::http {
class Server;
struct RequestCtx;
class ResponseWriter;
}  // namespace platform::http

namespace platform::json {
class JsonObject;
}  // namespace platform::json

namespace module::terminal::web {

class WebTerminalService : public core::IWebTerminalService {
public:
    WebTerminalService();
    ~WebTerminalService() override;

    // ---- core::IWebTerminalService ----
    core::WebAccessSnapshot snapshot() const override;
    core::Result<void> start() override;
    core::Result<void> stop() override;
    core::Result<void> writeSettings(const core::TerminalSettingsPatch& patch) override;

    // ---- 路由入口（web_routes.cpp 调用）----
    void handleInput(const platform::http::RequestCtx& ctx,
                     platform::http::ResponseWriter& rw);
    void handleSettings(const platform::http::RequestCtx& ctx,
                        platform::http::ResponseWriter& rw);
    void handleStream(const platform::http::RequestCtx& ctx,
                      platform::http::ResponseWriter& rw);
    void handleStatus(const platform::http::RequestCtx& ctx,
                      platform::http::ResponseWriter& rw);

    // Host / Origin 校验（web_routes.cpp 在进 handler 前调用）
    bool isAllowedHost(const std::string& host) const;
    bool isAllowedOrigin(const std::string& origin) const;
    std::string clientAddressFor(const platform::http::RequestCtx& ctx) const;

    // ---- W4 接线（module_terminal 在 UI 主线程注入；本类不拥有二者）----
    void setSessionContext(::terminal::SessionController* controller,
                           ::terminal::web::WebSessionBridge* bridge);
    // UI 主线程每帧调用：pollStates → 排空命令 → 刷新 tab 快照 → 推网格帧
    void tick();
    // W4 事件（Exit/DesktopRestart/Failed）走不可丢控制队列
    void drainCommands();
    void setCommandHandler(std::function<void(const std::string&)> handler);
    void setSettingsPersist(
        std::function<core::Result<void>(const core::TerminalSettingsPatch&)> handler);
    // 激活会话数由 UI 会话控制器同步；0 → input/paste 返回 409
    void setActiveSessionCount(int count);
    // 设置页端口编辑（need#490 W6）：仅未运行时改写配置端口（运行中 UI 只读）。
    void setConfiguredPort(int port);
    // 桌面设置播种：服务 settings_ 的唯一初始来源（否则网页配置页回显默认值、shell 丢失）。
    void seedSettings(const std::string& fontFamily, int fontSize, const std::string& colorMode,
                      const std::string& palette, const std::string& shell,
                      const std::string& startupDir);
    // 桌面启动/会话全灭：标记并广播「桌面端已重启」，前端据此显示空态文案。
    void markDesktopRestart();

    // ---- 测试缝 ----
    WebBridge& bridgeForTest() { return bridge_; }
    int actualPortForTest() const;
    std::size_t pendingCommandCountForTest() const;
    std::vector<std::string> takeCommandsForTest();
    void enqueueCommandForTest(const std::string& command);
    std::string statusJsonForTest() const;
    std::string tabSnapshotJsonForTest() const;
    std::string makeInputCommandForTest(const std::string& text, bool bracketedPaste) const;
    static std::string settingsErrorReasonForTest(const std::string& dir);
    // 测试缝：未运行时设监听端口；0 = 绑定任意空闲端口（测试免固定端口冲突）。
    void setPortForTest(int port);

private:
    core::WebAccessSnapshot snapshotLocked() const;
    void replyJson(platform::http::ResponseWriter& rw, int status, const std::string& json) const;
    void replyError(platform::http::ResponseWriter& rw, int status, const std::string& code) const;
    // 明文 JSON 请求体解析；失败已直接回 400，返回 false。
    bool parsePlainBody(const platform::http::RequestCtx& ctx, platform::json::JsonObject& out,
                        platform::http::ResponseWriter& rw);
    bool enqueueCommand(const std::string& command);
    void applyPendingCommands();
    void refreshTabSnapshotLocked();
    void publishFrame();
    void publishSessionEvent(const std::string& eventName, const std::string& payloadJson,
                             bool control);
    platform::json::JsonObject settingsJsonObjectLocked() const;
    std::string settingsJsonLocked() const;
    std::string takeTabSnapshot() const;
    void refreshAllowedHostsLocked();

    mutable std::mutex mutex_;
    std::unique_ptr<platform::http::Server> server_;
    bool running_ = false;
    int port_ = 7878;
    std::string bindAddress_ = "0.0.0.0";
    core::WebBindState bindState_ = core::WebBindState::Stopped;
    std::string error_;
    int activeSessions_ = 0;

    DevEntryConfig devConfig_;
    WebBridge bridge_;

    std::deque<std::string> commands_;
    std::function<void(const std::string&)> commandHandler_;
    ::terminal::SessionController* controller_ = nullptr;
    ::terminal::web::WebSessionBridge* sessionBridge_ = nullptr;
    std::unique_ptr<::terminal::web::WebGridEncoder> gridEncoder_;
    std::atomic<bool> forceFull_{true};
    // 晚连接补快照（2026-11-27）：新订阅者接入后，下一帧 UI tick 补推一次
    // 「session」事件（tabs+activeId），否则网页端直到用户点 tab 才拿到 tab 列表，
    // 空态遮罩会盖在活帧上（第二台设备打开网页端必现）。
    std::atomic<bool> pushSessionSnapshot_{false};
    bool gridCursorValid_ = false;
    int gridLastCursorRow_ = -1;
    int gridLastCursorCol_ = -1;
    // 当前激活会话身份（titleNumber 进程内不复用 + index）：切 tab 必须重置编码器，
    // 否则增量 merge 会把旧会话的行哈希当基准，混出旧内容。不存裸指针——会话
    // vector erase/insert 会重分配，跨帧比较即悬垂。
    int lastActiveTitleNumber_ = -1;
    int lastActiveIndex_ = -1;
    // 服务端唯一 palette dark 判定（gridPaletteDark），随设置 JSON 与帧下发；
    // 只在 UI 线程刷新（tick/writeSettings），HTTP 线程经 mutex_ 读。
    bool paletteDark_ = false;
    std::string tabSnapshotJson_ = "{\"tabs\":[],\"activeId\":null}";
    std::map<int, std::string> tabTitles_;
    bool desktopRestarted_ = false;
    bool settingsSeeded_ = false;
    std::int64_t lastHostRefresh_ = 0;
    std::function<core::Result<void>(const core::TerminalSettingsPatch&)> settingsPersist_;

    struct SettingsState {
        std::string fontFamily;
        int fontSize = 13;
        std::string colorMode = "followApp";
        std::string palette = "light";
        std::string shell;
        std::string startupDir;
    } settings_;
};

}  // namespace module::terminal::web
