// src/module_settings/web_access_card.h
// 「网页终端」设置卡（need#490 W6，need#2 整改，need#583 绑定面板重设计）：设置页
// 独立 tab 全宽卡。数据只经 core::IWebTerminalService 只读快照（SettingsCardsIn::
// webAccess），二维码矩阵由服务侧编码、按 rect 逐模块绘制（module_settings 不
// include module_terminal，模块隔离铁律）。
// need#583：面板状态机三槽（bindPanel/bindRemainingAttempts/bindLockUntil）由
// 本模块面板状态机（WebBindPanelState + 纯函数）每帧推导后覆写进快照，服务实现
// 不填（见 core/web_terminal_service.h 契约注释）。
#pragma once

#include "settings_ui_cards.h"

#include <core/web_terminal_service.h>
#include <eui/dsl_base.h>

#include <cstdint>
#include <functional>
#include <string>

namespace module::settings {

// 防爆破策略参数（服务侧同值：module_terminal/web kMaxConfirmFailures=5；模块
// 隔离不 include 其头，本常量为面板呈现口径）。锁定时长为本批 UI 呈现策略——
// 服务层不持锁（module_terminal/web 冻结），令牌作废即停输入，300s 倒计时归零
// 后由面板重新生成密钥回 S1（设计 §14：锁定阈值 5 次 / 时长 5 分钟）。
inline constexpr int kWebBindMaxAttempts = 5;
inline constexpr int kWebBindLockSec = 300;

// need#583 绑定面板会话态（settings 模块持有）。S1 展开/S4 收起/S3 锁定均为
// 面板状态；dismissed 持久化在 SettingsConfig::webBindDismissed，其余槽位
// 进程内即弃（令牌/计数都不跨会话）。
struct WebBindPanelState {
    bool dismissed = false;     // true = S4 收起（暂不绑定/解绑后落点）
    int remainingAttempts = kWebBindMaxAttempts;  // 错码剩余可试次数
    std::int64_t lockUntil = 0;  // unix 秒锁定截止；0 = 未锁定
    std::string code;            // 六位码草稿（sanitizeWebBindCode 口径）
    // bug#588：短码点击守卫的可见反馈位——确认时草稿非 6 位置真（键入即清），
    // 卡内在 S2 错误行同位渲染「请输入 6 位数字」。防「禁用态按钮零反馈」。
    bool codeIncomplete = false;
};

// 纯逻辑：六位码输入过滤——只收数字（粘贴滤净）、超 6 位截断（设计 §5）。
std::string sanitizeWebBindCode(const std::string& raw);

// 纯逻辑：面板状态分类（模块每帧采样后调它，结果覆写进快照 bindPanel 槽）。
// bound 优先（服务真值 bindTime）；锁定未到期 → Locked；未绑定按 dismissed 分
// 展开/收起。running=false 不属本枚举（卡内画 S0 单行，不经此分类）。
core::WebBindPanelState classifyWebBindPanel(const core::WebAccessSnapshot& s,
                                             const WebBindPanelState& panel,
                                             std::int64_t nowSec);

// 纯逻辑：confirmBinding 失败错误码 → 面板状态迁移（设计 §3）。
// bad_code：剩余次数减一（错误行由 remainingAttempts < 满值驱动，无独立错码
// 位——历史 codeWrong 字段已删，全库零写入的死字段）；bind_invalid（累计 5
// 次错码令牌作废）：进锁定（lockUntil = now + kWebBindLockSec）。其余错误码
// 不动面板（bad_token/no_token/persist_failed 由调用方走头区服务错误行 +
// 重新生成密钥）。remainingAttempts 是呈现层近似（本地数错码），终值以服务
// bind_invalid 到达为准（跨端并发会与显示偏 1-2 次，不破功能）。
void applyWebBindConfirmError(WebBindPanelState& panel,
                              const std::string& errorCode, std::int64_t nowSec);

// 卡高单一来源：compose 侧算卡高与卡片绘制共用。cardW = 卡实际宽（tab 全宽）：
// 并排带分支（need#583 设计 §4.2）按 innerW=cardW−56 派生，<672 回落上下堆叠、
// 卡高随之变化——高度与绘制必须同宽同源。S1/S3 含错误行时行高进卡高。
// 返回已按生效字号档缩放的值（roundFs 口径与其余卡一致）。
float webAccessCardHeight(const core::WebAccessSnapshot& snapshot, float cardW);

void drawWebAccessCard(const CardDrawArgs& args);

// need#583 D1 解绑二次确认弹窗（ui_kit 标准壳 Compact 420×240，设计 §4.8）。
// open=false 零渲染；Esc/遮罩/取消三路径同效（均走 onCancel）。节点 id 契约 =
// settings.web.unbind.title/.cancel/.confirm/.body1/.body2。
void drawWebUnbindConfirmDialog(eui::Ui& ui, const eui::Screen& screen,
                                const core::theme::Tokens& t, bool open,
                                const std::function<void()>& onConfirm,
                                const std::function<void()>& onCancel);

} // namespace module::settings
