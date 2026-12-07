// tests/test_modules/test_channels.cpp
// 调度通知渠道层（波 S5）：注册表分发契约 + 四个内置渠道行为。
// 每条用例对应一个业务场景并注明防什么事故；不覆盖 platform::notify facade
// 内部的截断/限速（那是 test_platform/test_notification.cpp 的契约面）。
#include "doctest.h"

#include "module_schedule/channel_registry.h"
#include "module_schedule/channels/wecom.h"
#include "platform/notification.h"
#include "app_sidebar.h"
#include "toast_notice_bridge.h"
#include "quit_save_bridge.h"  // need:291 退出丢稿 guard 两路径用例
#include "app_assembly.h"  // need:291 迁移失败弹窗文案构造用例

#include <eui/dsl_app.h>   // DslWindowConfig（开窗配置纯函数断言面）
#include <eui/dsl_base.h>  // Ui/Screen（全屏窗 compose 断言）
#include <eui/types.h>     // KeyEvent / InputKey / Color

#include "core/theme.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// bug555：全屏渠道的开窗配置 / compose / 关窗缝（定义在
// fullscreen_channel.cpp，外部链接无头文件，测试侧按需声明）。
namespace module::schedule {
app::DslWindowConfig fullscreenWindowConfig(int workX, int workY, int workW,
                                            int workH, const eui::Color& background);
bool fullscreenKeyRequestsClose(const eui::KeyEvent& key);
void fullscreenHandleKey(const eui::KeyEvent& key,
                         const std::function<void()>& requestClose);
void composeReminderContent(eui::Ui& ui, const eui::Screen& screen,
                            const std::vector<Delivery>& items,
                            const std::function<void()>& requestClose);
}  // namespace module::schedule

namespace {

using module::schedule::Channel;
using module::schedule::Delivery;
using module::schedule::Receipt;

Delivery makeDelivery() {
    Delivery d;
    d.title = "提醒标题";
    d.body = "提醒正文";
    d.level = 2;
    d.deeplink = "schedule://home";
    d.runId = 42;
    d.dedupeKey = "rule:7@planned:1700000000";
    return d;
}

// 记录型假渠道：断言分发顺序/次数/载荷透传
class RecordingChannel final : public Channel {
public:
    explicit RecordingChannel(std::string id) : id_(std::move(id)) {}
    std::string id() const override { return id_; }
    core::Result<Receipt> deliver(const Delivery& d) override {
        received.push_back(d);
        return core::Result<Receipt>::ok(Receipt{"ok", "fake"});
    }
    std::vector<Delivery> received;

private:
    std::string id_;
};

// 可配置失败结果的假渠道
class FailingChannel final : public Channel {
public:
    std::string id() const override { return "failing"; }
    core::Result<Receipt> deliver(const Delivery&) override {
        return core::Result<Receipt>::fail(core::ErrorCode::Internal, "fake fail");
    }
};

// 假平台通知后端：拦截 facade 发往后端的载荷（facade 清洗/去重/限速仍生效）
class FakeNotifyBackend final : public platform::notify::Backend {
public:
    void initialize() override {}
    core::Result<platform::notify::Status> send(
        const platform::notify::Notification& n) override {
        sent.push_back(n);
        return core::Result<platform::notify::Status>::ok(status);
    }
    platform::notify::Authorization authorizationStatus() override {
        return platform::notify::Authorization::Authorized;
    }
    void requestAuthorization() override {}

    std::vector<platform::notify::Notification> sent;
    platform::notify::Status status = platform::notify::Status::Accepted;
};

}  // namespace

// 防：重复注册被静默覆盖——已上线的渠道实现被悄悄换成另一个，行为漂移
REGISTER_TEST(channelsRegistryRegisterFindAndDuplicate, "schedule 渠道注册表：注册/查找/重复 id 拒绝", {
    module::schedule::ChannelRegistry registry;
    registry.resetForTest();

    auto first = std::make_unique<RecordingChannel>("alpha");
    RecordingChannel* firstRaw = first.get();
    DOCTEST_CHECK(registry.registerChannel(std::move(first)).isOk());
    DOCTEST_CHECK_EQ(registry.find("alpha"), static_cast<const Channel*>(firstRaw));
    DOCTEST_CHECK_EQ(registry.find("ghost"), static_cast<const Channel*>(nullptr));

    auto dup = registry.registerChannel(std::make_unique<RecordingChannel>("alpha"));
    DOCTEST_CHECK(dup.isFail());
    DOCTEST_CHECK_EQ(dup.errorCode(), core::ErrorCode::AlreadyExists);
    DOCTEST_CHECK_EQ(registry.find("alpha"), static_cast<const Channel*>(firstRaw));
    registry.resetForTest();
    return true;
});

// 防：分发乱序 / 漏发 / 多发——多渠道时每条渠道都必须且只收到一份载荷
REGISTER_TEST(channelsRegistryDispatchOrderAndReach, "schedule 渠道注册表：按 channel_ids 顺序逐渠道分发", {
    module::schedule::ChannelRegistry registry;
    registry.resetForTest();
    auto a = std::make_unique<RecordingChannel>("a");
    auto b = std::make_unique<RecordingChannel>("b");
    auto c = std::make_unique<RecordingChannel>("c");
    RecordingChannel* aRaw = a.get();
    RecordingChannel* bRaw = b.get();
    RecordingChannel* cRaw = c.get();
    (void)registry.registerChannel(std::move(a));
    (void)registry.registerChannel(std::move(b));
    (void)registry.registerChannel(std::move(c));

    Delivery d = makeDelivery();
    auto report = registry.deliver({"c", "b", "a"}, d);
    DOCTEST_CHECK(report.isOk());
    const auto& entries = report.value().entries;
    DOCTEST_CHECK_EQ(entries.size(), 3u);
    DOCTEST_CHECK(entries[0].receipt.isOk());
    DOCTEST_CHECK_EQ(entries[0].channelId, std::string("c"));
    DOCTEST_CHECK_EQ(entries[1].channelId, std::string("b"));
    DOCTEST_CHECK_EQ(entries[2].channelId, std::string("a"));
    DOCTEST_CHECK_EQ(cRaw->received.size(), 1u);
    DOCTEST_CHECK_EQ(bRaw->received.size(), 1u);
    DOCTEST_CHECK_EQ(aRaw->received.size(), 1u);
    registry.resetForTest();
    return true;
});

// 防：空渠道列表被误报为失败（无渠道 = 无投递，静默动作的合法形态），
// 或被误触发了任何渠道
REGISTER_TEST(channelsRegistryEmptyIds, "schedule 渠道注册表：空 channel_ids = ok 且零分发", {
    module::schedule::ChannelRegistry registry;
    registry.resetForTest();
    auto a = std::make_unique<RecordingChannel>("a");
    RecordingChannel* aRaw = a.get();
    (void)registry.registerChannel(std::move(a));

    auto report = registry.deliver({}, makeDelivery());
    DOCTEST_CHECK(report.isOk());
    DOCTEST_CHECK(report.value().entries.empty());
    DOCTEST_CHECK_EQ(aRaw->received.size(), 0u);
    registry.resetForTest();
    return true;
});

// 防：一个未注册/已移除的渠道 id 阻断整条分发链（规则里残留旧渠道配置时
// 其余渠道必须照常投递）
REGISTER_TEST(channelsRegistryUnknownIdIsolated, "schedule 渠道注册表：未知 id 只影响自身 entry", {
    module::schedule::ChannelRegistry registry;
    registry.resetForTest();
    auto a = std::make_unique<RecordingChannel>("a");
    RecordingChannel* aRaw = a.get();
    (void)registry.registerChannel(std::move(a));

    auto report = registry.deliver({"ghost", "a"}, makeDelivery());
    DOCTEST_CHECK(report.isOk());
    const auto& entries = report.value().entries;
    DOCTEST_CHECK_EQ(entries.size(), 2u);
    DOCTEST_CHECK(entries[0].receipt.isFail());
    DOCTEST_CHECK_EQ(entries[0].receipt.errorCode(), core::ErrorCode::NotFound);
    DOCTEST_CHECK(entries[1].receipt.isOk());
    DOCTEST_CHECK_EQ(aRaw->received.size(), 1u);
    DOCTEST_CHECK(!report.value().allOk());
    registry.resetForTest();
    return true;
});

// 防：单个渠道失败被短路成"整体失败"从而掩盖其它渠道的成功投递
REGISTER_TEST(channelsRegistryPerChannelFailure, "schedule 渠道注册表：单渠道失败不短路分发链", {
    module::schedule::ChannelRegistry registry;
    registry.resetForTest();
    (void)registry.registerChannel(std::make_unique<FailingChannel>());
    auto a = std::make_unique<RecordingChannel>("a");
    RecordingChannel* aRaw = a.get();
    (void)registry.registerChannel(std::move(a));

    auto report = registry.deliver({"failing", "a"}, makeDelivery());
    DOCTEST_CHECK(report.isOk());
    DOCTEST_CHECK(report.value().entries[0].receipt.isFail());
    DOCTEST_CHECK(report.value().entries[1].receipt.isOk());
    DOCTEST_CHECK_EQ(aRaw->received.size(), 1u);
    registry.resetForTest();
    return true;
});

// 防：静默渠道被误加副作用/失败路径——静默执行类动作的"零打扰"承诺被破坏
REGISTER_TEST(channelsSilentAlwaysOk, "schedule 静默渠道：任意载荷恒成功零副作用", {
    auto channel = module::schedule::makeBuiltinChannel(module::schedule::kChannelSilent);
    DOCTEST_CHECK(channel != nullptr);
    DOCTEST_CHECK_EQ(channel->id(), std::string(module::schedule::kChannelSilent));
    Delivery d = makeDelivery();
    d.title.clear();
    d.body.clear();
    auto result = channel->deliver(d);
    DOCTEST_CHECK(result.isOk());
    DOCTEST_CHECK_EQ(result.value().status, std::string("ok"));
    return true;
});

// 防：分发时载荷字段截断/丢失/错位——记录层依赖 runId/dedupeKey 落
// schedule_delivery，渠道层收到什么必须与调用方发出的一致
REGISTER_TEST(channelsDeliveryFieldPassthrough, "schedule 分发：Delivery 全字段透传", {
    module::schedule::ChannelRegistry registry;
    registry.resetForTest();
    auto a = std::make_unique<RecordingChannel>("a");
    RecordingChannel* aRaw = a.get();
    (void)registry.registerChannel(std::move(a));

    Delivery d = makeDelivery();
    auto report = registry.deliver({"a"}, d);
    DOCTEST_CHECK(report.isOk());
    DOCTEST_CHECK_EQ(aRaw->received.size(), 1u);
    const Delivery& got = aRaw->received[0];
    DOCTEST_CHECK_EQ(got.title, std::string("提醒标题"));
    DOCTEST_CHECK_EQ(got.body, std::string("提醒正文"));
    DOCTEST_CHECK_EQ(got.level, 2);
    DOCTEST_CHECK(got.deeplink.has_value());
    DOCTEST_CHECK_EQ(*got.deeplink, std::string("schedule://home"));
    DOCTEST_CHECK_EQ(got.runId, 42);
    DOCTEST_CHECK_EQ(got.dedupeKey, std::string("rule:7@planned:1700000000"));
    registry.resetForTest();
    return true;
});

// 防：去重键丢失——OS 通知 2s 去重靠 id=dedupeKey，键不传则同 (rule, planned_at)
// 的重复投递穿透为重复系统通知；同时锁 level 映射与状态串回执
REGISTER_TEST(channelsOsDedupeKeyAndStatus, "schedule OS 渠道：dedupeKey 透传 + 状态映射", {
    platform::notify::resetForTest();
    FakeNotifyBackend fakeBackend;
    platform::notify::setBackendForTest(&fakeBackend);

    auto channel = module::schedule::makeBuiltinChannel(module::schedule::kChannelOs);
    Delivery d = makeDelivery();
    auto result = channel->deliver(d);
    DOCTEST_CHECK(result.isOk());
    DOCTEST_CHECK_EQ(result.value().status, std::string("accepted"));
    DOCTEST_CHECK_EQ(fakeBackend.sent.size(), 1u);
    DOCTEST_CHECK_EQ(fakeBackend.sent[0].id, std::string("rule:7@planned:1700000000"));
    DOCTEST_CHECK_EQ(fakeBackend.sent[0].title, std::string("提醒标题"));
    DOCTEST_CHECK_EQ(fakeBackend.sent[0].body, std::string("提醒正文"));
    DOCTEST_CHECK(fakeBackend.sent[0].level == platform::notify::Level::Warning);

    // 环境类失败 → 状态串，不是 Result::fail（换 dedupeKey：同键会命中
    // facade 2 秒去重窗口，测不到后端失败映射）
    fakeBackend.status = platform::notify::Status::PermissionDenied;
    Delivery deniedIn = makeDelivery();
    deniedIn.dedupeKey = "rule:7@planned:1700000001";
    auto denied = channel->deliver(deniedIn);
    DOCTEST_CHECK(denied.isOk());
    DOCTEST_CHECK_EQ(denied.value().status, std::string("permission_denied"));

    // level 越界钳制（防：非法 level 越界读取）
    Delivery bad = makeDelivery();
    bad.level = 99;
    bad.dedupeKey = "rule:7@planned:1700000002";
    fakeBackend.status = platform::notify::Status::Accepted;
    auto clamped = channel->deliver(bad);
    DOCTEST_CHECK(clamped.isOk());
    DOCTEST_CHECK(fakeBackend.sent.back().level == platform::notify::Level::Error);

    platform::notify::resetForTest();
    return true;
});

// 防：非主线程直触 UI——deliver 只入队、flush 才是唯一落 UI 时机；
// 防：toast 槽位膨胀——单实例语义下多次投递只弹最新一条
REGISTER_TEST(channelsToastMainThreadMarshaling, "schedule toast 渠道：deliver 入队 + flush 单实例落 UI", {
    std::vector<std::pair<std::string, std::string>> shown;
    auto sink = [&shown](const std::string& t, const std::string& b) {
        shown.emplace_back(t, b);
    };
    auto channel = module::schedule::makeToastChannelForTest(sink);
    module::schedule::ChannelRegistry registry;
    (void)registry.registerChannel(std::move(channel));

    Delivery first = makeDelivery();
    first.title = "第一条";
    Delivery second = makeDelivery();
    second.title = "第二条";

    auto r1 = registry.deliver({module::schedule::kChannelToast}, first);
    DOCTEST_CHECK(r1.isOk());
    DOCTEST_CHECK(shown.empty());  // 未 flush 不触 UI
    auto r2 = registry.deliver({module::schedule::kChannelToast}, second);
    DOCTEST_CHECK(r2.isOk());

    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(shown.size(), 1u);  // 单实例：只弹最新
    DOCTEST_CHECK_EQ(shown[0].first, std::string("第二条"));
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(shown.size(), 1u);  // 槽位已清，重复 flush 不重弹
    registry.resetForTest();
    return true;
});

// 防：启动期投递被吞 / 逐条开窗骚扰 / 关闭后立刻复弹 / 冷却到期不恢复
REGISTER_TEST(channelsFullscreenAggregateCooldownRepop, "schedule 全屏渠道：聚合开窗 + 5 分钟冷却 + 首 tick 补弹 + 窗开刷新", {
    struct Probe {
        int calls = 0;
        std::vector<std::vector<Delivery>> snapshots;
        std::function<void()> notifyClosed;
        void updater(const std::vector<Delivery>& items,
                     const std::function<void()>& onClosed) {
            ++calls;
            snapshots.push_back(items);
            notifyClosed = onClosed;
        }
    } probe;
    std::int64_t now = 1000;
    auto nowFn = [&now] { return now; };

    auto channel = module::schedule::makeFullscreenChannelForTest(
        [&probe](const std::vector<Delivery>& items,
                 const std::function<void()>& onClosed) { probe.updater(items, onClosed); },
        nowFn);
    module::schedule::ChannelRegistry registry;
    (void)registry.registerChannel(std::move(channel));

    // 首 tick 补弹 + 聚合：flush 前到达的两条投递合并为一次开窗
    Delivery a = makeDelivery();
    a.title = "A";
    a.dedupeKey = "k1";
    Delivery b = makeDelivery();
    b.title = "B";
    b.dedupeKey = "k2";
    // 投递结果由下方 probe 断言覆盖（need295）
    (void)registry.deliver({module::schedule::kChannelFullscreen}, a);
    (void)registry.deliver({module::schedule::kChannelFullscreen}, b);
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 1);
    DOCTEST_CHECK_EQ(probe.snapshots[0].size(), 2u);

    // 窗打开期间新投递 → 刷新（不重新开窗）
    Delivery c = makeDelivery();
    c.title = "C";
    c.dedupeKey = "k3";
    (void)registry.deliver({module::schedule::kChannelFullscreen}, c);
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 2);
    DOCTEST_CHECK_EQ(probe.snapshots[1].size(), 3u);

    // 用户关窗 → 5 分钟冷却：期间新投递保持入队、不开窗
    DOCTEST_CHECK(probe.notifyClosed != nullptr);
    probe.notifyClosed();
    Delivery d = makeDelivery();
    d.title = "D";
    d.dedupeKey = "k4";
    (void)registry.deliver({module::schedule::kChannelFullscreen}, d);
    now = 1100;  // 关窗后 100s，冷却中
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 2);

    // 冷却到期（>300s）→ 补弹入队条目
    now = 1401;
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 3);
    DOCTEST_CHECK_EQ(probe.snapshots[2].size(), 1u);
    DOCTEST_CHECK_EQ(probe.snapshots[2][0].title, std::string("D"));
    registry.resetForTest();
    return true;
});

// 防：同 (rule, planned_at) 重复投递被弹两次——dedupeKey 相同的条目必须合并
REGISTER_TEST(channelsFullscreenDedupeKeyMerge, "schedule 全屏渠道：同 dedupeKey 合并为一条", {
    struct Probe {
        int calls = 0;
        std::vector<Delivery> items;
        void updater(const std::vector<Delivery>& got,
                     const std::function<void()>&) {
            ++calls;
            items = got;
        }
    } probe;
    std::int64_t now = 1000;
    auto channel = module::schedule::makeFullscreenChannelForTest(
        [&probe](const std::vector<Delivery>& items,
                 const std::function<void()>& onClosed) { probe.updater(items, onClosed); },
        [&now] { return now; });
    module::schedule::ChannelRegistry registry;
    (void)registry.registerChannel(std::move(channel));

    Delivery a = makeDelivery();
    a.title = "第一版";
    a.dedupeKey = "k1";
    Delivery a2 = makeDelivery();
    a2.title = "第二版";
    a2.dedupeKey = "k1";  // 同键：后到覆盖
    // 投递结果由下方 probe 断言覆盖（need295）
    (void)registry.deliver({module::schedule::kChannelFullscreen}, a);
    (void)registry.deliver({module::schedule::kChannelFullscreen}, a2);
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 1);
    DOCTEST_CHECK_EQ(probe.items.size(), 1u);
    DOCTEST_CHECK_EQ(probe.items[0].title, std::string("第二版"));
    registry.resetForTest();
    return true;
});

// 防：全屏弹窗总开关（默认关）被改坏时——无入口自动弹全屏置顶窗（BUG 复盘
// 回归门）。respectGlobalGate=true 时开关关 = 投递被抑制（ok 回执 + updater
// 不被调）；开关开 = 投递恢复入队并在 flush 开窗。
REGISTER_TEST(channelsFullscreenPopupGate, "schedule 全屏渠道：弹窗总开关关 → 投递抑制不弹、开 → 恢复", {
    struct Probe {
        int calls = 0;
        void updater(const std::vector<Delivery>&, const std::function<void()>&) {
            ++calls;
        }
    } probe;
    std::int64_t now = 1000;
    auto nowFn = [&now] { return now; };
    module::schedule::setFullscreenPopupEnabled(false);  // 默认关（守卫口径锚定）

    auto channel = module::schedule::makeFullscreenChannelForTest(
        [&probe](const std::vector<Delivery>& items,
                 const std::function<void()>& onClosed) { probe.updater(items, onClosed); },
        nowFn, /*respectGlobalGate=*/true);
    module::schedule::ChannelRegistry registry;
    (void)registry.registerChannel(std::move(channel));

    // 关：deliver 回 ok（环境类抑制不回 fail）但 updater 不被调
    auto r = registry.deliver({module::schedule::kChannelFullscreen},
                              makeDelivery());
    DOCTEST_CHECK(r.isOk());
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 0);
    registry.resetForTest();

    // 开：同一投递恢复入队并开窗（开关门语义翻转，其余管线不变）
    module::schedule::setFullscreenPopupEnabled(true);
    auto channel2 = module::schedule::makeFullscreenChannelForTest(
        [&probe](const std::vector<Delivery>& items,
                 const std::function<void()>& onClosed) { probe.updater(items, onClosed); },
        nowFn, /*respectGlobalGate=*/true);
    module::schedule::ChannelRegistry registry2;
    (void)registry2.registerChannel(std::move(channel2));
    auto r2 = registry2.deliver({module::schedule::kChannelFullscreen},
                                makeDelivery());
    DOCTEST_CHECK(r2.isOk());
    registry2.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 1);
    module::schedule::setFullscreenPopupEnabled(false);  // 还原默认
    registry2.resetForTest();
    return true;
});

// 防：全屏提醒退回成 760×520 带边框可缩放小窗——开窗配置必须铺满主屏工作区、
// 无边框、不可缩放、置顶，且工作区取不到时有确定兜底。
REGISTER_TEST(schedule_fullscreen_window_covers_work_area,
              "schedule 全屏渠道：开窗配置铺满工作区 + 无边框不可缩放置顶", {
    eui::Color bg = core::theme::current().colors.background;
    const app::DslWindowConfig cfg =
        module::schedule::fullscreenWindowConfig(120, 40, 1600, 1000, bg);
    DOCTEST_CHECK_FALSE(cfg.decoratedValue);
    DOCTEST_CHECK_FALSE(cfg.resizableValue);
    DOCTEST_CHECK_TRUE(cfg.alwaysOnTopValue);
    DOCTEST_CHECK_TRUE(cfg.focusOnShowValue);
    DOCTEST_CHECK_TRUE(cfg.windowPositionSetValue);
    DOCTEST_CHECK_EQ(cfg.windowXValue, 120);
    DOCTEST_CHECK_EQ(cfg.windowYValue, 40);
    DOCTEST_CHECK_EQ(cfg.windowWidthValue, 1600);
    DOCTEST_CHECK_EQ(cfg.windowHeightValue, 1000);
    // 窗底色 = 主题背景且不透明（不叠材质/不漏桌面），且不吃全局清屏色广播
    DOCTEST_CHECK(std::fabs(cfg.clearColorValue.r - bg.r) < 0.001f);
    DOCTEST_CHECK(std::fabs(cfg.clearColorValue.a - 1.0f) < 0.001f);
    DOCTEST_CHECK_TRUE(cfg.ignoreClearColorOverrideValue);
    DOCTEST_CHECK(cfg.windowEffectOverrideValue.has_value());
    DOCTEST_CHECK(*cfg.windowEffectOverrideValue == core::platform::WindowEffect::None);

    // 工作区无效（后端降级 0 宽高）→ 确定兜底尺寸，仍是同一套视觉契约
    const app::DslWindowConfig fallback =
        module::schedule::fullscreenWindowConfig(0, 0, 0, 0, bg);
    DOCTEST_CHECK_EQ(fallback.windowWidthValue, 1280);
    DOCTEST_CHECK_EQ(fallback.windowHeightValue, 800);
    DOCTEST_CHECK_FALSE(fallback.decoratedValue);
    return true;
});

// 防：浅色主题下白字白底——标题/正文/提示行必须显式取主题色，且都落在窗内。
REGISTER_TEST(schedule_fullscreen_text_uses_theme_colors,
              "schedule 全屏渠道：标题/正文/提示行显式取主题色、居中落在窗内", {
    const core::theme::Tokens& t = core::theme::current();
    eui::Screen screen;
    screen.width = 1440.0f;
    screen.height = 900.0f;
    std::vector<Delivery> items;
    Delivery d = makeDelivery();
    d.title = "提醒标题";
    d.body = "提醒正文";
    items.push_back(d);

    eui::Ui ui;
    ui.begin("schedule.reminder.test");
    module::schedule::composeReminderContent(ui, screen, items,
                                             std::function<void()>{});
    ui.end();
    ui.layout(screen);

    const auto* title = ui.find("reminder.item.0.title");
    const auto* body = ui.find("reminder.item.0.body");
    const auto* hint = ui.find("reminder.hint");
    DOCTEST_REQUIRE(title != nullptr);
    DOCTEST_REQUIRE(body != nullptr);
    DOCTEST_REQUIRE(hint != nullptr);
    const auto same = [](const eui::Color& a, const eui::Color& b) {
        return std::fabs(a.r - b.r) < 0.001f && std::fabs(a.g - b.g) < 0.001f &&
               std::fabs(a.b - b.b) < 0.001f;
    };
    DOCTEST_CHECK(same(title->textColor, t.colors.textPrimary));
    DOCTEST_CHECK(same(body->textColor, t.colors.textSecondary));
    DOCTEST_CHECK(same(hint->textColor, t.colors.textTertiary));
    DOCTEST_CHECK_EQ(title->text, std::string("提醒标题"));
    DOCTEST_CHECK_EQ(body->text, std::string("提醒正文"));
    for (const auto* node : {title, body, hint}) {
        DOCTEST_CHECK(node->frame.x >= 0.0f);
        DOCTEST_CHECK(node->frame.y >= 0.0f);
        DOCTEST_CHECK(node->frame.x + node->frame.width <= screen.width + 0.5f);
        DOCTEST_CHECK(node->frame.y + node->frame.height <= screen.height + 0.5f);
    }
    // bug555 排版根因回归（非恒真：断言落在显式尺寸上，不依赖字体测量）：
    // 只设 maxWidth + wrap 时节点宽被收缩到文字固有宽，渲染折行界随之卡在固有
    // 宽，末字误折行压到提示行。显式宽 = 限宽后 frame 宽必须取到显式值。
    const float shortBodyLine = core::theme::scaled(26.0f);
    DOCTEST_CHECK(body->width.value >= screen.width * 0.4f);
    DOCTEST_CHECK(std::fabs(body->frame.width - body->width.value) < 0.5f);
    DOCTEST_CHECK(std::fabs(title->frame.width - title->width.value) < 0.5f);
    DOCTEST_CHECK(std::fabs(hint->frame.width - hint->width.value) < 0.5f);
    // 短正文单行：显式高 = 1 行行高（不随固有宽收缩）
    DOCTEST_CHECK(std::fabs(body->height.value - shortBodyLine) < 0.5f);
    // 纵向顺序：正文底边不越过提示行顶边（折行/重叠的几何事实）
    DOCTEST_CHECK(body->frame.y + body->frame.height <= hint->frame.y + 0.5f);
    return true;
});

// 防：长正文折行后与提示行重叠——显式高按测量行数，正文底边必须仍在提示行顶边
// 之上（字体不可用时退 1 行，断言同样成立；真实多行由探针在真字体下实证）。
REGISTER_TEST(schedule_fullscreen_long_body_no_overlap,
              "schedule 全屏渠道：长正文（折行）底边不压提示行", {
    eui::Screen screen;
    screen.width = 1440.0f;
    screen.height = 900.0f;
    std::vector<Delivery> items;
    Delivery d = makeDelivery();
    d.title = "长正文提醒";
    // 远超限宽（760）的正文：真实字体下必折成多行
    d.body = "这是一条很长的提醒正文，用来验证正文在多行折行之后依然不会和下方的"
             "提示行发生重叠，也不会因为限宽之外的内容把排版撑出窗口边界。"
             "再补一段同义内容：这是一条很长的提醒正文，用来验证正文在多行折行之后"
             "依然不会和下方的提示行发生重叠。";
    items.push_back(d);

    eui::Ui ui;
    ui.begin("schedule.reminder.long.test");
    module::schedule::composeReminderContent(ui, screen, items,
                                             std::function<void()>{});
    ui.end();
    ui.layout(screen);

    const auto* body = ui.find("reminder.item.0.body");
    const auto* hint = ui.find("reminder.hint");
    DOCTEST_REQUIRE(body != nullptr);
    DOCTEST_REQUIRE(hint != nullptr);
    const float bodyLine = core::theme::scaled(26.0f);
    // 显式宽生效（没被收缩回文字固有宽）
    DOCTEST_CHECK(body->width.value >= screen.width * 0.4f);
    DOCTEST_CHECK(std::fabs(body->frame.width - body->width.value) < 0.5f);
    // 高至少一行、且不超过窗内限高——行数 × 行高而非固有高
    DOCTEST_CHECK(body->height.value >= bodyLine - 0.5f);
    DOCTEST_CHECK(body->height.value <= screen.height * 0.8f);
    // 几何不重叠：正文底边不高于提示行顶边
    DOCTEST_CHECK(body->frame.y + body->frame.height <= hint->frame.y + 0.5f);
    // 且都在窗内
    DOCTEST_CHECK(body->frame.x >= 0.0f);
    DOCTEST_CHECK(body->frame.y + body->frame.height <= screen.height + 0.5f);
    return true;
});

// 防：Esc / 点击关不掉全屏提醒——按键缝与根节点 onClick 都必须触发关窗回调。
REGISTER_TEST(schedule_fullscreen_esc_and_click_close,
              "schedule 全屏渠道：Esc 按下与根点击都触发关窗", {
    int closeCalls = 0;
    const std::function<void()> close = [&closeCalls] { ++closeCalls; };

    eui::KeyEvent esc;
    esc.key = eui::InputKey::Escape;
    esc.action = eui::KeyAction::Press;
    DOCTEST_CHECK_TRUE(module::schedule::fullscreenKeyRequestsClose(esc));
    module::schedule::fullscreenHandleKey(esc, close);
    DOCTEST_CHECK_EQ(closeCalls, 1);

    // 其它键不触发
    eui::KeyEvent other;
    other.key = eui::InputKey::Enter;
    other.action = eui::KeyAction::Press;
    module::schedule::fullscreenHandleKey(other, close);
    DOCTEST_CHECK_EQ(closeCalls, 1);

    // 根节点点击 = 关窗（点任意位置）
    eui::Screen screen;
    screen.width = 800.0f;
    screen.height = 600.0f;
    eui::Ui ui;
    ui.begin("schedule.reminder.click");
    module::schedule::composeReminderContent(ui, screen, std::vector<Delivery>{}, close);
    ui.end();
    ui.layout(screen);
    const auto* root = ui.find("reminder.root");
    DOCTEST_REQUIRE(root != nullptr);
    DOCTEST_REQUIRE(root->onClick != nullptr);
    root->onClick();
    DOCTEST_CHECK_EQ(closeCalls, 2);
    return true;
});

// 防：闹钟入队后不开窗 / 关窗后吞掉后续闹钟——deliver 入队回 queued，flush 才调
// updater（主线程封送）；窗只显示队首，关闭弹出队首、余下续弹。
REGISTER_TEST(channelsAlarmQueueFlushAndClose, "schedule 闹钟渠道：deliver 入队 + flush 开窗 + 关闭弹出队首续弹", {
    struct Probe {
        int calls = 0;
        std::vector<Delivery> items;
        std::function<void()> created;
        std::function<void()> closed;
        int fallbacks = 0;
    } probe;
    std::int64_t now = 1000;
    auto channel = module::schedule::makeAlarmChannelForTest(
        [&probe](const std::vector<Delivery>& items, const std::function<void()>& notifyCreated,
                 const std::function<void()>& notifyClosed) {
            ++probe.calls;
            probe.items = items;
            probe.created = notifyCreated;
            probe.closed = notifyClosed;
        },
        [&probe](const std::string&, const std::string&) { ++probe.fallbacks; },
        [&now] { return now; });
    module::schedule::ChannelRegistry registry;
    (void)registry.registerChannel(std::move(channel));

    Delivery a = makeDelivery();
    a.title = "闹钟 A";
    a.dedupeKey = "rule:1:1700000000";  // 不同闹钟键不同；同键合并在 channelsAlarmIgnoresFullscreenGateAndDedupes 用例单独验
    auto r = registry.deliver({module::schedule::kChannelAlarm}, a);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_EQ(r.value().entries[0].receipt.value().status, std::string("queued"));
    DOCTEST_CHECK_EQ(probe.calls, 0);  // 入队不开窗

    Delivery b = makeDelivery();
    b.title = "闹钟 B";
    b.dedupeKey = "rule:2:1700000000";
    (void)registry.deliver({module::schedule::kChannelAlarm}, b);
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 1);  // 主线程 flush 才开窗
    DOCTEST_CHECK_EQ(probe.items.size(), 2u);
    DOCTEST_CHECK_EQ(probe.items[0].title, std::string("闹钟 A"));

    probe.created();
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 1);  // 窗开着不重复开窗
    probe.closed();                    // 用户关闭：弹出队首 A
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 2);  // B 续弹
    DOCTEST_CHECK_EQ(probe.items.size(), 1u);
    DOCTEST_CHECK_EQ(probe.items[0].title, std::string("闹钟 B"));
    DOCTEST_CHECK_EQ(probe.fallbacks, 0);
    registry.resetForTest();
    return true;
});

// 防：开窗请求发出后窗口始终不创建（宿主未装配 / 创建失败）→ 闹钟静默丢失（假成功
// 同族）。超时必须降级 toast 并放弃本次开窗，队列不卡死。
REGISTER_TEST(channelsAlarmOpenTimeoutDegradesToToast, "schedule 闹钟渠道：窗口创建超时 → 降级 toast + 队列继续", {
    struct Probe {
        int calls = 0;
        int fallbacks = 0;
        std::string fallbackTitle;
    } probe;
    std::int64_t now = 1000;
    auto channel = module::schedule::makeAlarmChannelForTest(
        [&probe](const std::vector<Delivery>&, const std::function<void()>&,
                 const std::function<void()>&) { ++probe.calls; },
        [&probe](const std::string& title, const std::string&) {
            ++probe.fallbacks;
            probe.fallbackTitle = title;
        },
        [&now] { return now; });
    module::schedule::ChannelRegistry registry;
    (void)registry.registerChannel(std::move(channel));

    Delivery a = makeDelivery();
    a.title = "超时闹钟";
    (void)registry.deliver({module::schedule::kChannelAlarm}, a);
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 1);
    now += 2;
    registry.flushAllToMainThread();  // 未到 3 秒上限：仍等创建回调
    DOCTEST_CHECK_EQ(probe.fallbacks, 0);
    now += 1;
    registry.flushAllToMainThread();  // 到上限：放弃开窗、降级 toast
    DOCTEST_CHECK_EQ(probe.fallbacks, 1);
    DOCTEST_CHECK_EQ(probe.fallbackTitle, std::string("超时闹钟"));
    DOCTEST_CHECK_EQ(probe.calls, 1);  // 不对同一条反复开窗

    Delivery b = makeDelivery();
    b.title = "下一条";
    (void)registry.deliver({module::schedule::kChannelAlarm}, b);
    registry.flushAllToMainThread();  // 队列未被卡死：下一条照常开窗
    DOCTEST_CHECK_EQ(probe.calls, 2);
    registry.resetForTest();
    return true;
});

// 防：闹钟被「调度全屏弹窗」总开关吞掉——闹钟是用户显式选的动作，开关关闭时也
// 必须入队开窗；同 dedupeKey 合并为一条；工厂 id 映射到位。
REGISTER_TEST(channelsAlarmIgnoresFullscreenGateAndDedupes, "schedule 闹钟渠道：不读全屏弹窗总开关 + 同 dedupeKey 合并 + 工厂 id", {
    struct Probe {
        int calls = 0;
        std::vector<Delivery> items;
    } probe;
    std::int64_t now = 1000;
    module::schedule::setFullscreenPopupEnabled(false);  // 默认关
    auto channel = module::schedule::makeAlarmChannelForTest(
        [&probe](const std::vector<Delivery>& items, const std::function<void()>&,
                 const std::function<void()>&) {
            ++probe.calls;
            probe.items = items;
        },
        [](const std::string&, const std::string&) {},
        [&now] { return now; });
    module::schedule::ChannelRegistry registry;
    (void)registry.registerChannel(std::move(channel));

    Delivery a = makeDelivery();
    a.title = "第一版";
    Delivery a2 = makeDelivery();
    a2.title = "第二版";  // 同 dedupeKey：后到覆盖
    auto r = registry.deliver({module::schedule::kChannelAlarm}, a);
    (void)registry.deliver({module::schedule::kChannelAlarm}, a2);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_EQ(r.value().entries[0].receipt.value().status, std::string("queued"));  // 非 suppressed
    registry.flushAllToMainThread();
    DOCTEST_CHECK_EQ(probe.calls, 1);
    DOCTEST_CHECK_EQ(probe.items.size(), 1u);
    DOCTEST_CHECK_EQ(probe.items[0].title, std::string("第二版"));

    auto builtin = module::schedule::makeBuiltinChannel(module::schedule::kChannelAlarm);
    DOCTEST_REQUIRE(builtin != nullptr);
    DOCTEST_CHECK_EQ(builtin->id(), std::string(module::schedule::kChannelAlarm));
    module::schedule::setFullscreenPopupEnabled(false);
    registry.resetForTest();
    return true;
});

// 防：工厂拼错 id 映射——内置渠道 id 与 kChannel* 常量脱节导致分发永远 NotFound；
// 防：渠道文件在、注册表零命中（wecom 注册接线欠账）——规则引用 wecom 时永远 NotFound
REGISTER_TEST(channelsFactoryKnownAndUnknownIds, "schedule 渠道工厂：五内置 id 就位 + 未知 id 空 + 标准装配全注册", {
    DOCTEST_CHECK(module::schedule::makeBuiltinChannel(module::schedule::kChannelFullscreen) != nullptr);
    DOCTEST_CHECK(module::schedule::makeBuiltinChannel(module::schedule::kChannelToast) != nullptr);
    DOCTEST_CHECK(module::schedule::makeBuiltinChannel(module::schedule::kChannelOs) != nullptr);
    DOCTEST_CHECK(module::schedule::makeBuiltinChannel(module::schedule::kChannelSilent) != nullptr);
    DOCTEST_CHECK(module::schedule::makeBuiltinChannel(module::schedule::kChannelWecom) != nullptr);
    DOCTEST_CHECK_EQ(module::schedule::makeBuiltinChannel("ghost"), nullptr);
    auto wecom = module::schedule::makeBuiltinChannel(module::schedule::kChannelWecom);
    DOCTEST_CHECK_EQ(wecom->id(), std::string(module::schedule::kChannelWecom));

    // 标准装配（宿主 onStart 路径）：五个内置渠道全部可查找
    module::schedule::ChannelRegistry registry;
    registry.resetForTest();
    module::schedule::registerBuiltinChannels(registry);
    for (const char* id : {module::schedule::kChannelFullscreen,
                           module::schedule::kChannelToast,
                           module::schedule::kChannelOs,
                           module::schedule::kChannelSilent,
                           module::schedule::kChannelWecom}) {
        DOCTEST_CHECK_MESSAGE(registry.find(id) != nullptr,
                              std::string("标准装配应注册渠道：") + id);
    }
    registry.resetForTest();
    return true;
});

// 防：渠道层反向依赖 app 层（审计 B 维度 1）——toast 默认落点走函数指针桥：
// 未装配 = 投递静默丢弃（无头零 UI 副作用），装配 = 转发到宿主注入的落点
REGISTER_TEST(channelsToastDefaultSinkViaBridge, "schedule toast 渠道：默认落点走 toast 通知桥（未装配零 UI / 装配转发）", {
    // 1) 桥未装配（出厂态）：生产默认渠道 deliver+flush 不触 UI、不崩溃
    {
        auto channel = module::schedule::makeBuiltinChannel(module::schedule::kChannelToast);
        module::schedule::ChannelRegistry registry;
        (void)registry.registerChannel(std::move(channel));
        auto r = registry.deliver({module::schedule::kChannelToast}, makeDelivery());
        DOCTEST_CHECK(r.isOk());
        registry.flushAllToMainThread();
        DOCTEST_CHECK_FALSE(::app::appNoticeVisible());  // 默认桩：零 UI 副作用
        registry.resetForTest();
    }
    // 2) 桥装配：flush 经桥转发到注入的落点（假 sink，不触真 UI）。
    // 桥槽是无捕获函数指针：记录区用静态存储，lambda 零捕获直引它
    static std::vector<std::pair<std::string, std::string>> shown;
    shown.clear();
    ::app::toast_notice::setHandler([](const std::string& t, const std::string& b) {
        shown.emplace_back(t, b);
    });
    {
        auto channel = module::schedule::makeBuiltinChannel(module::schedule::kChannelToast);
        module::schedule::ChannelRegistry registry;
        (void)registry.registerChannel(std::move(channel));
        Delivery d = makeDelivery();
        d.title = "桥转发";
        auto r = registry.deliver({module::schedule::kChannelToast}, d);
        DOCTEST_CHECK(r.isOk());
        registry.flushAllToMainThread();
        DOCTEST_CHECK_EQ(shown.size(), 1u);
        DOCTEST_CHECK_EQ(shown[0].first, std::string("桥转发"));
        DOCTEST_CHECK_EQ(shown[0].second, std::string("提醒正文"));
        registry.resetForTest();
    }
    ::app::toast_notice::setHandler(nullptr);  // 显式复位（防留桩；resetCaseGlobals 兜底）
    return true;
});

REGISTER_TEST(quitSaveGuardBlocksWhileDirty, "退出丢稿 guard（need:291）：未装配/无 dirty 放行；dirty 阻止退出+弹窗开；弹窗开着再触发仍阻止", {
    ::app::quit_save::resetForTest();
    // 桥槽是无捕获函数指针：桩状态用静态存储，lambda 零捕获直引它（channelsToast 同款）
    static bool stubHas = false;
    stubHas = false;
    ::app::quit_save::setHandlers([]() -> bool { return stubHas; },
                                  []() { stubHas = false; });
    // 1) 无未保存修改：放行（退出直通，现行为不变），弹窗不开
    DOCTEST_CHECK(::app::quit_save::guard());
    DOCTEST_CHECK_FALSE(::app::quit_save::dialogOpenForTest());
    // 2) dirty：阻止本次退出（返回 false）+ 确认弹窗置开态
    stubHas = true;
    DOCTEST_CHECK_FALSE(::app::quit_save::guard());
    DOCTEST_CHECK(::app::quit_save::dialogOpenForTest());
    // 3) 弹窗开着再触发退出（连点托盘 Exit）：继续阻止，不重复计数不崩溃
    DOCTEST_CHECK_FALSE(::app::quit_save::guard());
    DOCTEST_CHECK(::app::quit_save::dialogOpenForTest());
    ::app::quit_save::resetForTest();  // 用例间 static 隔离（防留桩；同 toast 显式复位纪律）
    return true;
});

REGISTER_TEST(quitSaveConfirmDiscardThenProceed, "退出丢稿 guard（need:291）：「放弃修改并退出」主路径 → discard 恰调一次+关弹窗+guard 放行真退出", {
    ::app::quit_save::resetForTest();
    static bool stubHas = false;
    static int stubDiscards = 0;
    stubHas = true;
    stubDiscards = 0;
    ::app::quit_save::setHandlers([]() -> bool { return stubHas; },
                                  []() { ++stubDiscards; stubHas = false; });
    // dirty → guard 阻止 + 弹窗开
    DOCTEST_CHECK_FALSE(::app::quit_save::guard());
    DOCTEST_CHECK(::app::quit_save::dialogOpenForTest());
    // 弹窗主钮同路径（confirmDiscardAndExit）：清 dirty → 关弹窗 → requestExit
    ::app::quit_save::confirmDiscardAndExit();
    DOCTEST_CHECK_EQ(stubDiscards, 1);
    DOCTEST_CHECK_FALSE(::app::quit_save::dialogOpenForTest());
    // dirty 已清 → guard 放行（主循环消费退出请求 → 真退出）
    DOCTEST_CHECK(::app::quit_save::guard());
    ::app::quit_save::resetForTest();
    return true;
});

REGISTER_TEST(migrationFailMessageContract, "数据库初始化失败弹窗文案（need:291 / need#386）：含标题语义 + 实际数据根/库路径 + 可操作恢复指引", {
    const std::string msg = ::app::assembly::migrationFailMessage(
        "/tmp/x/DevDesk/devdesk.sqlite3", "/tmp/x/DevDesk");
    DOCTEST_CHECK(msg.find("数据库初始化失败") != std::string::npos);
    DOCTEST_CHECK(msg.find("/tmp/x/DevDesk/devdesk.sqlite3") != std::string::npos);
    DOCTEST_CHECK(msg.find("数据目录：/tmp/x/DevDesk") != std::string::npos);
    DOCTEST_CHECK(msg.find("移走或改名备份") != std::string::npos);
    DOCTEST_CHECK(msg.find("备份目录") != std::string::npos);
    return true;
});

REGISTER_TEST(openFailMessageContract, "启动打开失败弹窗文案（need:300③）：含非损坏语义 + 库路径 + 可操作恢复指引", {
    const std::string msg = ::app::assembly::openFailMessage(
        "/tmp/x/DevDesk/devdesk.sqlite3");
    DOCTEST_CHECK(msg.find("无法打开") != std::string::npos);
    DOCTEST_CHECK(msg.find("不是损坏") != std::string::npos);
    DOCTEST_CHECK(msg.find("/tmp/x/DevDesk/devdesk.sqlite3") != std::string::npos);
    DOCTEST_CHECK(msg.find("权限") != std::string::npos);
    DOCTEST_CHECK(msg.find("移走备份") != std::string::npos);
    return true;
});

// 退出 guard 静态桩（函数指针缝要求无捕获可转换单元）
static bool ns300DirtyTrue() { return true; }
static bool ns300DirtyFalse() { return false; }

REGISTER_TEST(quitSaveGuardOpensDialogWhenBlocked, "退出 guard 阻止分支开独立确认子窗（bug#537）：放行=不开，阻止=置开态", {
    ::app::quit_save::resetForTest();
    ::app::quit_save::setHandlers(&ns300DirtyFalse, nullptr);
    DOCTEST_CHECK(::app::quit_save::guard());  // 无未保存 = 放行，不开弹窗
    DOCTEST_CHECK_FALSE(::app::quit_save::dialogOpenForTest());
    ::app::quit_save::setHandlers(&ns300DirtyTrue, nullptr);
    DOCTEST_CHECK_FALSE(::app::quit_save::guard());  // 有未保存 = 阻止并开独立确认子窗
    DOCTEST_CHECK(::app::quit_save::dialogOpenForTest());
    ::app::quit_save::resetForTest();
    return true;
});

REGISTER_TEST(quitSaveSavesBeforeExit, "退出 guard 保存缝（老板令）：保存成功直接放行，不弹旧确认框", {
    ::app::quit_save::resetForTest();
    static bool stubHas = true;
    static int stubSaves = 0;
    stubHas = true;
    stubSaves = 0;
    ::app::quit_save::setHandlers([]() -> bool { return stubHas; },
                                  []() { stubHas = false; });
    ::app::quit_save::setSaveHandler([]() -> bool {
        ++stubSaves;
        stubHas = false;  // 保存成功即清 dirty
        return true;
    });
    DOCTEST_CHECK(::app::quit_save::guard());
    DOCTEST_CHECK_EQ(stubSaves, 1);
    DOCTEST_CHECK_FALSE(::app::quit_save::dialogOpenForTest());
    ::app::quit_save::resetForTest();
    return true;
});

REGISTER_TEST(quitSaveSaveFailRetry, "退出 guard 保存失败：阻止+弹窗；重试失败保持，重试成功退出", {
    ::app::quit_save::resetForTest();
    static bool stubHas = true;
    static bool stubSaveOk = false;
    static int stubSaves = 0;
    stubHas = true;
    stubSaveOk = false;
    stubSaves = 0;
    ::app::quit_save::setHandlers([]() -> bool { return stubHas; },
                                  []() { stubHas = false; });
    ::app::quit_save::setSaveHandler([]() -> bool {
        ++stubSaves;
        if (stubSaveOk) stubHas = false;
        return stubSaveOk;
    });

    DOCTEST_CHECK_FALSE(::app::quit_save::guard());  // 首次保存失败 → 阻止
    DOCTEST_CHECK(::app::quit_save::dialogOpenForTest());
    DOCTEST_CHECK_EQ(stubSaves, 1);

    DOCTEST_CHECK_FALSE(::app::quit_save::retrySave());  // 重试仍失败
    DOCTEST_CHECK(::app::quit_save::dialogOpenForTest());
    DOCTEST_CHECK_EQ(stubSaves, 2);

    stubSaveOk = true;
    DOCTEST_CHECK(::app::quit_save::retrySave());  // 重试成功 → 关弹窗 + requestExit
    DOCTEST_CHECK_FALSE(::app::quit_save::dialogOpenForTest());
    DOCTEST_CHECK_EQ(stubSaves, 3);
    ::app::quit_save::resetForTest();
    return true;
});
