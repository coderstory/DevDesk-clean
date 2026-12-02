// src/module_schedule/channels/alarm_channel.cpp
// 闹钟渠道（内置渠道 "alarm"）：规则动作选「闹钟」时的唯一呈现面（PRD doc#36 F-03）。
//
// 契约：
//   * 置顶无焦点窗 + 铃铛摆动 + 提示文本 + 关闭按钮；不发声、不自动关闭，关闭按钮
//     与 Esc 是出口，窗口销毁统一走 onWindowDestroyed。
//   * 不读 fullscreenPopupEnabled()：全屏渠道是提醒的候选渠道之一，受总开关抑制；
//     闹钟是用户显式选定的动作，被开关吞掉等于闹钟不响。
//   * 队列：deliver 任意线程入队（互斥量保护），同 dedupeKey 合并（后到覆盖）；
//     flushToMainThread 仅主线程，是开窗唯一时机。窗一次只显示队首，关闭后弹出
//     队首、其余下次 flush 续弹——闹钟不设冷却，每条都必须响。
//   * 开窗失败：请求后 kCreateTimeoutSec 内窗口未创建（onWindowCreated 未回调）
//     → 放弃该条的开窗、降级投应用内 toast + LOG_WARN，队列不卡死。
#include "module_schedule/channel_registry.h"

#include <components/button.h>
#include <core/window/window_backend.h>
#include <eui/dsl_shapes.h>
#include <eui/dsl_text.h>
#include <eui/dsl_app.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/logging.h"
#include "core/theme.h"
#include "core/time.h"
#include "toast_notice_bridge.h"

namespace module::schedule {
namespace {

// 摆动参数（PRD doc#36 D-2）：±8° 绕图标顶部中心，每 0.4s 翻转一次相位。
constexpr float kSwingRadians = 0.1396f;
constexpr float kSwingHalfPeriodSec = 0.4f;
constexpr unsigned int kBellCodepoint = 0xF0F3;  // fa-bell
constexpr float kBellSize = 96.0f;
constexpr std::int64_t kCreateTimeoutSec = 3;

// 主线程帧共享态：compose 每帧读；开窗/关窗回调只写 handle。
struct AlarmFrame {
    std::vector<Delivery> items;  // 开窗时的队列快照；窗只显示 front（非空：只在队列非空时开窗）
    core::window::Handle handle = nullptr;
    bool swingRight = true;       // 摆动相位
    std::function<void()> onCreated;
    std::function<void()> onClosed;
};

// 行数估算（只用于给副文本/关闭钮让位，不是排版真值）：CJK 码点按 1em、其余按
// 0.6em 估宽，按 maxWidth 折行。
int estimateLines(const std::string& text, float fontSize, float maxWidth) {
    int lines = 0;
    float width = 0.0f;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const std::size_t len = (c < 0x80) ? 1 : ((c >> 5) == 0x6) ? 2 : ((c >> 4) == 0xE) ? 3 : 1;
        if (c == '\n') {
            ++lines;
            width = 0.0f;
        } else {
            const float advance = (len >= 3 ? 1.0f : 0.6f) * fontSize;
            if (width + advance > maxWidth) {
                ++lines;
                width = 0.0f;
            }
            width += advance;
        }
        i += len;
    }
    return lines + (width > 0.0f ? 1 : 0);
}

void composeAlarmWindow(eui::Ui& ui, const eui::Screen& screen,
                        const std::shared_ptr<AlarmFrame>& frame) {
    const auto& t = core::theme::current();
    const float w = screen.width;
    const float h = screen.height;
    const float cx = w * 0.5f;
    const float pad = 48.0f;
    const float textWidth = w - pad * 2.0f;
    const float lineHeight = core::theme::scaled(34.0f);
    const float subtitleHeight = 20.0f;
    const float closeTop = h - 64.0f - 40.0f;

    ui.rect("schedule.alarm.bg")
        .position(0.0f, 0.0f)
        .size(w, h)
        .color(t.colors.surface)
        .build();

    const Delivery& d = frame->items.front();
    const std::string body = d.body.empty() ? "到点提醒：" + d.title : d.body;
    const float bodyHeight =
        static_cast<float>(estimateLines(body, core::theme::scaled(24.0f), textWidth)) *
        lineHeight;
    const float groupHeight = kBellSize + 24.0f + bodyHeight + 8.0f + subtitleHeight;
    // 整组近似垂直居中并略上移，给底部关闭钮让位；超长正文以关闭钮上沿为下界
    float top = (h - groupHeight) * 0.5f - 40.0f;
    top = std::max(24.0f, std::min(top, closeTop - 24.0f - groupHeight));

    // 摆动 = 相位翻转 + Transform 过渡：compose 每帧按相位重设 rotate，目标变更时过渡
    // 从当前值起插值（相位边界连续）。EUI 无原生循环动画：onTimer 单次触发后元素仍
    // 声明定时器即自动重新计时，故每 0.4s 翻转一次。
    ui.text("schedule.alarm.bell")
        .position(cx - kBellSize * 0.5f, top)
        .size(kBellSize, kBellSize)
        .icon(kBellCodepoint)
        .fontSize(core::theme::scaled(kBellSize))
        .color(t.colors.textPrimary)
        .horizontalAlign(eui::HorizontalAlign::Center)
        .verticalAlign(eui::VerticalAlign::Center)
        .transformOrigin(0.5f, 0.0f)
        .rotate(frame->swingRight ? kSwingRadians : -kSwingRadians)
        .transition(kSwingHalfPeriodSec, core::Ease::InOutQuad)
        .animate(core::AnimProperty::Transform)
        .onTimer(kSwingHalfPeriodSec, [frame] { frame->swingRight = !frame->swingRight; })
        .build();

    const float bodyTop = top + kBellSize + 24.0f;
    ui.text("schedule.alarm.body")
        .position(pad, bodyTop)
        .size(textWidth, bodyHeight)
        .text(body)
        .fontSize(core::theme::scaled(24.0f))
        .fontWeight(600)
        .lineHeight(lineHeight)
        .color(t.colors.textPrimary)
        .horizontalAlign(eui::HorizontalAlign::Center)
        .maxWidth(textWidth)
        .wrap(true)
        .build();

    ui.text("schedule.alarm.subtitle")
        .position(pad, bodyTop + bodyHeight + 8.0f)
        .size(textWidth, subtitleHeight)
        .text(d.title)
        .fontSize(core::theme::scaled(14.0f))
        .color(t.colors.textSecondary)
        .horizontalAlign(eui::HorizontalAlign::Center)
        .build();

    components::button(ui, "schedule.alarm.close")
        .position(cx - 80.0f, closeTop)
        .size(160.0f, 40.0f)
        .text("关闭")
        .fontSize(t.sizes.fontSizeBody)
        .colors(t.colors.primary, t.colors.primaryHover, t.colors.primaryPressed)
        .textColor(t.colors.onPrimary)
        .radius(t.sizes.radius)
        .onClick([frame] {
            if (frame->handle != nullptr) core::window::requestWindowClose(frame->handle);
        })
        .build();
}

}  // namespace

class AlarmChannel final : public Channel {
public:
    // fallback = 开窗失败的降级落点（生产 = 应用内 toast）。now 为空 = core::time::nowUnix()。
    AlarmChannel(AlarmWindowUpdater updater, AlarmFallbackSink fallback, ChannelNowFn now)
        : updater_(std::move(updater)),
          fallback_(std::move(fallback)),
          now_(now ? std::move(now)
                   : [] { return static_cast<std::int64_t>(core::time::nowUnix()); }) {}

    std::string id() const override { return kChannelAlarm; }

    core::Result<Receipt> deliver(const Delivery& d) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!d.dedupeKey.empty()) {
            for (auto& pending : pending_) {
                if (pending.dedupeKey == d.dedupeKey) {
                    pending = d;  // 同键合并：后到覆盖
                    return core::Result<Receipt>::ok(
                        Receipt{"queued", "与既有闹钟按 dedupeKey 合并"});
                }
            }
        }
        pending_.push_back(d);
        return core::Result<Receipt>::ok(Receipt{"queued", "已入闹钟队列"});
    }

    // 仅主线程：开窗 / 开窗超时降级。开窗回调在锁外调用（回调可能同步触发
    // notifyWindowCreated / notifyWindowClosed）。
    void flushToMainThread() override {
        std::vector<Delivery> snapshot;
        bool callUpdater = false;
        Delivery abandoned;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!updater_) {
                if (!pending_.empty()) {
                    LOG_WARN("alarm 渠道无开窗回调，待响 " +
                             std::to_string(pending_.size()) + " 条保持入队");
                }
                return;
            }
            if (windowOpen_) {
                if (windowCreated_ || now_() - requestedAt_ < kCreateTimeoutSec) return;
                windowOpen_ = false;  // 超时：放弃本次开窗，该条降级 toast
                abandoned = pending_.front();
                pending_.erase(pending_.begin());
            } else {
                if (pending_.empty()) return;
                windowOpen_ = true;
                windowCreated_ = false;
                requestedAt_ = now_();
                snapshot = pending_;
                callUpdater = true;
            }
        }
        if (callUpdater) {
            updater_(snapshot, [this] { notifyWindowCreated(); },
                     [this] { notifyWindowClosed(); });
            return;
        }
        LOG_WARN("schedule.alarm: 闹钟窗 " + std::to_string(kCreateTimeoutSec) +
                 " 秒内未创建，降级应用内 toast: " + abandoned.title);
        if (fallback_) fallback_(abandoned.title, abandoned.body);
    }

private:
    void notifyWindowCreated() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (windowOpen_) windowCreated_ = true;
    }

    void notifyWindowClosed() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!windowOpen_) return;  // 已超时放弃的那次开窗迟到销毁
        windowOpen_ = false;
        windowCreated_ = false;
        pending_.erase(pending_.begin());  // 只弹出已展示的队首；其余下次 flush 续弹
    }

    mutable std::mutex mutex_;
    std::vector<Delivery> pending_;   // windowOpen_ 为真时必非空：只在非空时开窗，只在开窗态弹出队首
    bool windowOpen_ = false;         // 已发出开窗请求（未必已创建）
    bool windowCreated_ = false;      // onWindowCreated 已回调
    std::int64_t requestedAt_ = 0;
    AlarmWindowUpdater updater_;
    AlarmFallbackSink fallback_;
    ChannelNowFn now_;
};

std::unique_ptr<Channel> makeAlarmChannel() {
    const auto frame = std::make_shared<AlarmFrame>();
    AlarmWindowUpdater openWindow = [frame](const std::vector<Delivery>& items,
                                            const std::function<void()>& notifyCreated,
                                            const std::function<void()>& notifyClosed) {
        frame->items = items;
        frame->onCreated = notifyCreated;
        frame->onClosed = notifyClosed;
        // 窗占满主屏工作区；工作区取不到（后端降级返回 0 宽高）时退回固定尺寸——闹钟窗必须开得出来。
        int ax = 0, ay = 0, aw = 0, ah = 0;
        core::window::getPrimaryMonitorWorkArea(ax, ay, aw, ah);
        app::DslWindowConfig config{};
        config.title("闹钟")
            .pageId("schedule.alarm")
            .alwaysOnTop(true)
            .focusOnShow(false)  // 不可 modal / 不可抢焦点：抢焦点会打断用户当前输入
            .hideFromTaskbar(true);
        if (aw > 0 && ah > 0) {
            config.windowPosition(ax, ay).windowSize(aw, ah);
        } else {
            config.windowSize(760, 520);
        }
        config.onWindowCreated([frame](core::window::Handle handle) {
            frame->handle = handle;
            if (frame->onCreated) frame->onCreated();
        });
        config.onWindowDestroyed([frame](core::window::Handle handle) {
            if (frame->handle == handle) frame->handle = nullptr;
            if (frame->onClosed) frame->onClosed();
        });
        config.onKeyEvent([frame](const eui::KeyEvent& key) {
            if (key.key == eui::InputKey::Escape && frame->handle != nullptr) {
                core::window::requestWindowClose(frame->handle);
            }
        });
        app::openWindow(config, [frame](eui::Ui& ui, const eui::Screen& screen) {
            composeAlarmWindow(ui, screen, frame);
        });
    };
    AlarmFallbackSink fallback = [](const std::string& title, const std::string& body) {
        app::toast_notice::show(title, body);
    };
    return std::make_unique<AlarmChannel>(std::move(openWindow), std::move(fallback), nullptr);
}

std::unique_ptr<Channel> makeAlarmChannelForTest(AlarmWindowUpdater updater,
                                                 AlarmFallbackSink fallback,
                                                 ChannelNowFn now) {
    return std::make_unique<AlarmChannel>(std::move(updater), std::move(fallback),
                                          std::move(now));
}

}  // namespace module::schedule
