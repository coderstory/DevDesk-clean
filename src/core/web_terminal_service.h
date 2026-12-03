// 网页终端跨模块窄接口（need#490 W1）：module_settings 的设置卡读取/写入网页终端状态，
// 但 module_settings 不能 include module_terminal 的头，故经 ServiceLocator 取本接口。
// 本头只含标准库类型——EUI 绘制留在模块内，二维码以模块矩阵跨层（不把 eui::Ui 塞进 core）。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/result.h"

namespace core {

enum class WebBindState {
    Stopped,
    Listening,
    Error,
    Stopping,  // stop() 已摘服务器、正在等 httplib 工作线程 join（in-flight 请求可见）
};

// need#583 绑定面板状态机（UI 会话态，与服务无关）：展开/收起/锁定/错码计数都是
// 面板状态，服务层只持 bound 与绑定令牌真值——快照三槽（bindPanel/
// bindRemainingAttempts/bindLockUntil）由 module_settings 面板状态机每帧推导后
// 覆写进采样副本（服务实现 snapshotLocked() 不填）。绑定真值一律读 bindTime/
// qrMatrix/tokenRemainingSec，不得以本枚举替代服务真值。
enum class WebBindPanelState {
    Unbound,           // S1 未绑定·展开（QR+步骤+确认行）
    UnboundCollapsed,  // S4 未绑定·收起（暂不绑定/解绑后落点）
    Bound,             // S5 已绑定
    Locked,            // S3 错码锁定（倒计时中）
};

// 只读快照：实现侧在 UI 主线程采样，消费方按值取走后再画（不得持锁渲染）
struct WebAccessSnapshot {
    bool running = false;
    int port = 0;                        // 实际监听端口；未运行 = 0
    int configuredPort = 0;              // 持久化配置端口（未运行时的设置页显示源）
    std::vector<std::string> addresses;  // 可扫码的本机 IPv4（含回环，不含 0.0.0.0）
    WebBindState bindState = WebBindState::Stopped;
    std::int64_t bindTime = 0;           // unix 秒；0 = 未绑定
    std::int64_t lastLogin = 0;          // unix 秒；0 = 从未登录
    int onlineCount = 0;                 // 当前在线网页会话数
    std::vector<std::uint8_t> qrMatrix;  // 行优先 0/1 模块矩阵，qrSize × qrSize
    int qrSize = 0;
    int tokenRemainingSec = 0;           // 绑定令牌剩余秒数；0 = 无有效令牌
    std::string error;                   // bindState == Error 时的人话原因
    // need#583 面板状态机三槽（module_settings 每帧覆写；默认值只在服务实现
    // 构造的快照里出现——未覆写直接消费时按收起/满次数/未锁处理）
    WebBindPanelState bindPanel = WebBindPanelState::UnboundCollapsed;
    int bindRemainingAttempts = 5;      // 错码剩余可试次数（5 = 服务防爆破策略上限）
    std::int64_t bindLockUntil = 0;     // unix 秒锁定截止；0 = 未锁定
    // bug#588 第四槽：短码点击守卫的可见反馈（同三槽口径，模块每帧覆写，
    // 服务实现不填——默认 false 即未触发）
    bool bindCodeIncomplete = false;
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
    // 旧令牌与 TOTP 密钥一并作废后重新生成（unclaimed）
    virtual core::Result<void> refreshToken() = 0;
    // 撤销验证器绑定：清空票据表，所有网页登录立即失效
    virtual core::Result<void> revokeBinding() = 0;
    // need#583：桌面六位码确认闭环（QR=otpauth 直扫后的验码收口，UI 待新设计接线）。
    // 错误码语义与网页 bind.confirm 同源：Ok；ValidationError("bad_code")＝码错可重试；
    // Conflict("bind_invalid")＝累计 5 次错码令牌作废；Conflict("bad_token"/"no_token")；
    // Internal("persist_failed")＝绑定落库失败已回滚（令牌已重生成，需重新绑定）。
    virtual core::Result<void> confirmBinding(const std::string& code) = 0;
    // 设置单一写入入口：校验 → 写内存 → 落库（失败回滚）→ 广播；网页与桌面面板共用
    virtual core::Result<void> writeSettings(const TerminalSettingsPatch& patch) = 0;
};

} // namespace core
