// src/module_schedule/channels/fullscreen_channel.cpp
// 全屏提醒渠道（内置渠道 "fullscreen"）。
//
// 契约（与 release_reminder 同源，独立最小实现）：
//   * 聚合：多条待投 Delivery 合并进同一个独立提醒窗，不逐条开窗。
//   * 冷却：窗被用户关闭后 5 分钟内不再开窗（期间新投递继续入队，不丢）。
//   * 重启首 tick 补弹：deliver 只入队、开窗延迟到 flushToMainThread 聚合——
//     启动初期（宿主首 tick 之前）到达的投递由首次 flush 补弹，不吞。
//     跨进程重启的补弹依赖宿主在启动时把未完成的投递重新投递（store 层职责，
//     本渠道不写库）。
//   * 去重：同 dedupeKey 的投递在队列中合并为一条（同 (rule, planned_at)
//     不重复弹）；dedupeKey 为空 = 不参与合并，逐条独立。
//   * 并发：deliver 任意线程（互斥量保护队列）；flushToMainThread 与
//     notifyWindowClosed 仅主线程（触 UI）。开窗回调在锁外调用——回调可能
//     同步触发 notifyWindowClosed，锁内调用会自锁。
//   * 关窗判定：点击窗内任意位置 / Esc / Alt+F4 等一切窗口销毁路径统一走
//     onWindowDestroyed → notifyWindowClosed，冷却口径一致。
//   * 弹窗总开关（默认关）：respectGlobalGate=true（生产工厂）时 deliver 读
//     fullscreenPopupEnabled()，关 = 抑制投递（日志 + ok Receipt，不入队）。
//   * 呈现（bug555）：主屏工作区铺满 + 无边框 + 不可缩放 + 置顶；文本显式取主题色。
#include "module_schedule/channel_registry.h"

#include <core/window/window_backend.h>
#include <eui/dsl_app.h>
#include <eui/dsl_layout.h>
#include <eui/dsl_shapes.h>
#include <eui/dsl_text.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/logging.h"
#include "core/render/text.h"  // TextPrimitive::measureTextSize（正文显式高）
#include "core/theme.h"
#include "core/time.h"

namespace module::schedule {

namespace {
// 全屏渠道弹窗总开关（默认关）：进程级状态，deliver 每次读。默认关是拍板
// 口径——全屏置顶窗不允许无入口自动弹出；未来接设置项时经 setter 打开。
bool g_popupEnabled = false;

constexpr std::int64_t kCooldownSeconds = 300;  // 关闭后冷却 5 分钟（§4.9）
constexpr int kFallbackWorkWidth = 1280;
constexpr int kFallbackWorkHeight = 800;
constexpr float kMaxContentWidth = 760.0f;  // 正文限宽：宽屏下不拉成一整行
constexpr float kContentPadding = 48.0f;

// 主线程帧共享态：compose 每帧读 items 渲染；开窗/刷新/关窗只写 handle。
struct FrameState {
    std::vector<Delivery> items;
    core::window::Handle handle = nullptr;
    std::function<void()> onClosed;  // 最近一次开窗接线；窗口销毁时调用
    // 置顶降层状态机：开窗抢注意置顶，8 秒后让位回普通层。判定与置顶切换
    // 都必须在 compose（主线程）里做——GLFW 窗口操作跨线程未定义。
    std::chrono::steady_clock::time_point openedAt{std::chrono::steady_clock::now()};
    bool topDemoted = false;
};

}  // namespace

// 工作区 → 开窗配置（可测纯函数）：无效工作区退回固定尺寸。
app::DslWindowConfig fullscreenWindowConfig(int workX, int workY, int workW,
                                            int workH, const eui::Color& background) {
    eui::Color fill = background;
    fill.a = 1.0f;  // 不透明底：不叠窗口材质、不漏桌面
    app::DslWindowConfig config;
    if (workW > 0 && workH > 0) {
        config.windowPosition(workX, workY).windowSize(workW, workH);
    } else {
        config.windowPosition(0, 0).windowSize(kFallbackWorkWidth, kFallbackWorkHeight);
    }
    config.decorated(false)
        .resizable(false)
        .alwaysOnTop(true)
        .focusOnShow(true)
        .clearColor(fill)
        .ignoreClearColorOverride()
        .windowEffect(core::platform::WindowEffect::None);
    return config;
}

bool fullscreenKeyRequestsClose(const eui::KeyEvent& key) {
    return key.isDown() && key.key == eui::InputKey::Escape;
}

// 可测缝：按键 → 关窗动作（生产传真窗口的 requestWindowClose；测试传计数）。
void fullscreenHandleKey(const eui::KeyEvent& key,
                         const std::function<void()>& requestClose) {
    if (fullscreenKeyRequestsClose(key) && requestClose) requestClose();
}

// 可测缝：compose 只依赖 items 与关窗动作。
void composeReminderContent(eui::Ui& ui, const eui::Screen& screen,
                            const std::vector<Delivery>& items,
                            const std::function<void()>& requestClose) {
    eui::Color background = core::theme::current().colors.background;
    background.a = 1.0f;  // 不透明底：不叠窗口材质、不漏桌面
    const float width = screen.width;
    const float height = screen.height;
    const float maxWidth =
        std::max(240.0f, std::min(width - kContentPadding * 2.0f, kMaxContentWidth));
    const auto& t = core::theme::current();
    // 显式宽高（bug555 根因）：只设 maxWidth+wrap 时测量取固有宽、渲染又拿 frame
    // 宽当折行界——两界不一致即误折行，列布局按单行记账、第二行压到提示行。改为
    // 显式宽 = maxWidth（两界同源）、显式高 = 同引擎测量行数 × 行高。
    const auto addLine = [&](const std::string& id, const std::string& text,
                             core::theme::ScaledText st, int weight,
                             const eui::Color& color) {
        // 与渲染同引擎量行数；字体不可用（测高 0）按 1 行退行。
        core::TextStyle style;
        style.text = text;
        style.fontSize = st.fontSize;
        style.lineHeight = st.lineHeight;
        style.maxWidth = maxWidth;
        style.wrap = true;
        const float h = core::TextPrimitive::measureTextSize(style).y;
        const float lines =
            h > 0.0f ? std::max(1.0f, std::round(h / st.lineHeight)) : 1.0f;
        ui.text(id)
            .text(text)
            .size(maxWidth, st.lineHeight * lines)
            .fontSize(st.fontSize)
            .lineHeight(st.lineHeight)
            .fontWeight(weight)
            .color(color)
            .wrap(true)
            .horizontalAlign(eui::HorizontalAlign::Center)
            .build();
    };
    ui.stack("reminder.root")
        .size(width, height)
        .onClick([requestClose] {
            if (requestClose) requestClose();
        })
        .content([&] {
            ui.rect("reminder.bg").size(width, height).color(background).build();
            ui.column("reminder.content")
                .size(width, height)
                .padding(kContentPadding)
                .justifyContent(eui::Align::CENTER)
                .alignItems(eui::Align::CENTER)
                .gap(12.0f)
                .content([&] {
                    int row = 0;
                    for (const Delivery& item : items) {
                        const std::string prefix =
                            "reminder.item." + std::to_string(row);
                        addLine(prefix + ".title", item.title,
                                ::core::theme::scaledText(30.0f, 40.0f), 600,
                                t.colors.textPrimary);
                        addLine(prefix + ".body", item.body,
                                ::core::theme::scaledText(17.0f, 26.0f), 400,
                                t.colors.textSecondary);
                        ++row;
                    }
                    addLine("reminder.hint", "点击任意位置或按 Esc 关闭",
                            ::core::theme::scaledText(13.0f, 20.0f), 400,
                            t.colors.textTertiary);
                })
                .build();
        })
        .build();
}

namespace {
// 8 秒足够读完提醒标题；超时走这一个出口，幂等（topDemoted 单向闩）。
void demoteReminderWindow(const std::shared_ptr<FrameState>& frame) {
    if (frame->topDemoted) return;
    frame->topDemoted = true;
    if (frame->handle != nullptr) {
        core::window::setWindowAlwaysOnTop(frame->handle, false);
    }
}

void composeReminderWindow(eui::Ui& ui, const eui::Screen& screen,
                           const std::shared_ptr<FrameState>& frame) {
    if (std::chrono::steady_clock::now() - frame->openedAt > std::chrono::seconds(8)) {
        demoteReminderWindow(frame);
    }
    composeReminderContent(ui, screen, frame->items, [frame] {
        if (frame->handle != nullptr) {
            core::window::requestWindowClose(frame->handle);
        }
    });
}
}  // namespace

void setFullscreenPopupEnabled(bool on) { g_popupEnabled = on; }
bool fullscreenPopupEnabled() { return g_popupEnabled; }

class FullscreenChannel final : public Channel {
public:
    // updater 为空 = 生产默认（工厂随后用 setWindowUpdater 装真窗口接线）。
    // now 为空 = core::time::nowUnix()。respectGlobalGate=false = 测试工厂
    // 直通（不读总开关，历史行为）；生产工厂传 true。
    explicit FullscreenChannel(ChannelWindowUpdater updater, ChannelNowFn now,
                               bool respectGlobalGate)
        : updater_(std::move(updater)),
          now_(now ? std::move(now)
                   : [] { return static_cast<std::int64_t>(core::time::nowUnix()); }),
          respectGlobalGate_(respectGlobalGate) {}

    // 替换开窗/刷新回调。工厂在构造后用它装生产接线；测试注入假回调。
    void setWindowUpdater(ChannelWindowUpdater updater) {
        std::lock_guard<std::mutex> lock(mutex_);
        updater_ = std::move(updater);
    }

    std::string id() const override { return kChannelFullscreen; }

    core::Result<Receipt> deliver(const Delivery& d) override {
        std::lock_guard<std::mutex> lock(mutex_);
        // 弹窗总开关门（默认关）：关 = 记日志、不入队、回执 ok（与 OS 通知被禁
        // 同口径：环境类抑制归 Receipt，不算投递失败）。
        if (respectGlobalGate_ && !fullscreenPopupEnabled()) {
            LOG_INFO("fullscreen 渠道投递被弹窗开关抑制，丢弃 1 条: " + d.title);
            return core::Result<Receipt>::ok(
                Receipt{"suppressed", "全屏弹窗开关关闭，未投递"});
        }
        if (!d.dedupeKey.empty()) {
            for (auto& pending : pending_) {
                if (pending.dedupeKey == d.dedupeKey) {
                    pending = d;  // 同键合并：后到覆盖（含 level/body 更新）
                    if (windowOpen_) dirty_ = true;
                    return core::Result<Receipt>::ok(
                        Receipt{"queued", "与既有待弹条目按 dedupeKey 合并"});
                }
            }
        }
        pending_.push_back(d);
        if (windowOpen_) dirty_ = true;
        return core::Result<Receipt>::ok(Receipt{"queued", "已入聚合队列"});
    }

    // 仅主线程：聚合开窗 / 窗已开时刷新 / 冷却期保持入队。
    // 开窗回调在锁外调用（回调可能同步触发 notifyWindowClosed）。
    void flushToMainThread() override {
        std::vector<Delivery> snapshot;
        bool callUpdater = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!updater_) {
                if (!pending_.empty()) {
                    LOG_WARN("fullscreen 渠道无开窗回调，待弹 " +
                             std::to_string(pending_.size()) + " 条保持入队");
                }
                return;
            }
            if (windowOpen_) {
                // 刷新已开窗内容：仅 dirty_ 时回调（内容没变不重绘）。
                // 不能在此 return——回调统一走锁外的 callUpdater 段，提前
                // return 会让刷新回调永不执行（窗开着内容不更新）。
                if (dirty_) {
                    snapshot = pending_;
                    dirty_ = false;
                    callUpdater = true;
                }
            } else {
                if (pending_.empty()) return;
                const std::int64_t now = now_();
                if (now < cooldownUntil_) return;  // 冷却中：保持入队，到期后补弹
                windowOpen_ = true;
                cooldownUntil_ = 0;
                snapshot = pending_;
                callUpdater = true;
            }
        }
        if (callUpdater) {
            updater_(snapshot, [this] { notifyWindowClosed(); });
        }
    }

    // 仅主线程：窗口销毁（用户关闭）后调用——清已读、进 5 分钟冷却
    void notifyWindowClosed() {
        std::lock_guard<std::mutex> lock(mutex_);
        windowOpen_ = false;
        pending_.clear();
        cooldownUntil_ = now_() + kCooldownSeconds;
    }

private:
    mutable std::mutex mutex_;
    std::vector<Delivery> pending_;
    bool windowOpen_ = false;
    bool dirty_ = false;  // 窗打开期间新投递 → 下次 flush 刷新窗内容
    std::int64_t cooldownUntil_ = 0;
    ChannelWindowUpdater updater_;
    ChannelNowFn now_;
    bool respectGlobalGate_ = false;  // 生产工厂 true；测试默认 false 直通
};

std::unique_ptr<Channel> makeFullscreenChannel() {
    auto channel = std::make_unique<FullscreenChannel>(nullptr, nullptr,
                                                       /*respectGlobalGate=*/true);
    const auto frame = std::make_shared<FrameState>();
    channel->setWindowUpdater(
        [frame](const std::vector<Delivery>& items,
                const std::function<void()>& notifyClosed) {
            frame->items = items;
            frame->onClosed = notifyClosed;
            if (frame->handle != nullptr) return;  // 已开窗：compose 每帧读 items 即刷新
            int wx = 0;
            int wy = 0;
            int ww = 0;
            int wh = 0;
            core::window::getPrimaryMonitorWorkArea(wx, wy, ww, wh);
            app::DslWindowConfig config = fullscreenWindowConfig(
                wx, wy, ww, wh, core::theme::current().colors.background);
            config.title("定时提醒")
                .pageId("schedule.reminder")
                .onWindowCreated([frame](core::window::Handle handle) {
                    frame->handle = handle;
                    frame->openedAt = std::chrono::steady_clock::now();
                    frame->topDemoted = false;
                })
                .onWindowDestroyed([frame](core::window::Handle handle) {
                    if (frame->handle == handle) frame->handle = nullptr;
                    if (frame->onClosed) frame->onClosed();
                })
                .onKeyEvent([frame](const eui::KeyEvent& key) {
                    fullscreenHandleKey(key, [frame] {
                        if (frame->handle != nullptr) {
                            core::window::requestWindowClose(frame->handle);
                        }
                    });
                });
            app::openWindow(config, [frame](eui::Ui& ui, const eui::Screen& screen) {
                composeReminderWindow(ui, screen, frame);
            });
        });
    return channel;
}

std::unique_ptr<Channel> makeFullscreenChannelForTest(ChannelWindowUpdater updater,
                                                      ChannelNowFn now,
                                                      bool respectGlobalGate) {
    return std::make_unique<FullscreenChannel>(std::move(updater), std::move(now),
                                               respectGlobalGate);
}

}  // namespace module::schedule
