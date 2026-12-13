// 网页终端跨模块窄接口（need#490 W1）：module_settings 的设置卡读取/写入网页终端状态，
// 但 module_settings 不能 include module_terminal 的头，故经 ServiceLocator 取本接口。
// 本头只含标准库类型——EUI 绘制留在模块内（不把 eui::Ui 塞进 core）。
// need#661：无鉴权形态——不设绑定 / 票据 / 加密，任何能访问端口的局域网设备均可操作终端，
// 风险与拍板理由见 ADR 0012。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/result.h"

namespace core {

// 服务运行态：Stopping = stop() 已摘服务器、正在等 httplib 工作线程 join（in-flight 请求可见）
enum class WebBindState {
    Stopped,
    Listening,
    Error,
    Stopping,
};

// 只读快照：实现侧在 UI 主线程采样，消费方按值取走后再画（不得持锁渲染）
struct WebAccessSnapshot {
    bool running = false;
    int port = 0;                        // 实际监听端口；未运行 = 0
    int configuredPort = 0;              // 持久化配置端口（未运行时的设置页显示源）
    std::vector<std::string> addresses;  // 可访问的本机地址（含回环）
    WebBindState bindState = WebBindState::Stopped;
    std::string error;                   // bindState == Error 时的人话原因
};

// 未设置的字段 = 保持原值（补丁语义，唯一写入入口 writeSettings 消费）
struct TerminalSettingsPatch {
    std::optional<std::string> fontFamily;
    std::optional<int> fontSize;
    std::optional<std::string> colorMode;
    std::optional<std::string> palette;
    std::optional<std::string> shell;
    std::optional<std::string> startupDir;
    std::optional<int> webPort;  // 网页服务监听端口（1024-65535）
};

class IWebTerminalService {
public:
    virtual ~IWebTerminalService() = default;

    virtual WebAccessSnapshot snapshot() const = 0;
    virtual core::Result<void> start() = 0;
    virtual core::Result<void> stop() = 0;
    // 设置单一写入入口：校验 → 写内存 → 落库（失败回滚）→ 广播；网页与桌面面板共用
    virtual core::Result<void> writeSettings(const TerminalSettingsPatch& patch) = 0;
};

} // namespace core
