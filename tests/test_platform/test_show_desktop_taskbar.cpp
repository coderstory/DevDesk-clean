// platform::show_desktop / platform::taskbar 覆盖（need:31 多显示器）：
//   1. toggle 状态机纯逻辑：首次入账、再按只还原入账列表、重置清账。
//   2. 窗口过滤纯逻辑：可见/未最小化/非本进程/任务栏按钮语义/目标屏。
//   3. Controller 注入缝假 ops：切换流/goal 屏判定/接管开关清账、drain 队列。
//   4. 任务栏 Controller 注入假 writer：先写后回读、非法模式拒绝、写失败上抛、
//      apply 不触发重启（重启只在用户确认路径显式调用）。
// headless 零系统写入/零真钩子。
#include "doctest.h"

#include "core/result.h"
#include "platform/show_desktop.h"
#include "platform/taskbar.h"

#include <cstdint>
#include <vector>

namespace {

using platform::show_desktop::Controller;
using platform::show_desktop::RecordedWindow;
using platform::show_desktop::ShowDesktopOps;
using platform::show_desktop::TargetMode;
using platform::show_desktop::ToggleStateMachine;
using platform::show_desktop::WindowMeta;
using platform::show_desktop::isMinimizableTargetWindow;
using platform::show_desktop::shouldRestoreRecorded;

struct FakeShowDesktopOps final : public ShowDesktopOps {
    bool hook = false;
    bool hookInstallFails = false;
    int pending = 0;
    std::uintptr_t monitor = 0x100;
    std::vector<RecordedWindow> toMinimize{
        RecordedWindow{0x11, 101}, RecordedWindow{0x22, 202}};
    std::vector<RecordedWindow> restored;
    int minimizeCalls = 0;

    bool setHook(bool on) override {
        if (on && hookInstallFails) {
            hook = false;
            return false;
        }
        hook = on;
        return hook;
    }
    bool hookActive() const override { return hook; }
    int takePendingTrigger() override {
        const int n = pending;
        pending = 0;
        return n;
    }
    std::uintptr_t targetMonitor(TargetMode) override { return monitor; }
    std::vector<RecordedWindow> minimizeMonitorWindows(
        std::uintptr_t target) override {
        ++minimizeCalls;
        if (target != monitor) return {};
        return toMinimize;
    }
    void restoreWindows(const std::vector<RecordedWindow>& windows) override {
        restored = windows;
    }
};

struct FakeTaskbarOps final : public platform::taskbar::TaskbarOps {
    platform::taskbar::TaskbarSettings stored;
    bool failWrite = false;
    int writeCalls = 0;
    int restartCalls = 0;

    core::Result<platform::taskbar::TaskbarSettings> read() override {
        return core::Result<platform::taskbar::TaskbarSettings>::ok(stored);
    }
    core::Result<void> write(
        const platform::taskbar::TaskbarSettings& settings) override {
        ++writeCalls;
        if (failWrite) {
            return core::Result<void>::fail(core::ErrorCode::Internal,
                                            "注入的写入失败");
        }
        stored = settings;
        return core::Result<void>::ok();
    }
    core::Result<void> restartExplorer() override {
        ++restartCalls;
        return core::Result<void>::ok();
    }
};

} // namespace

REGISTER_TEST(show_desktop_toggle_state_machine_pure,
              "show_desktop: toggle 状态机（首次入账/再按只还原入账/重置清账）", {
    ToggleStateMachine machine;
    DOCTEST_CHECK_FALSE(machine.active());
    DOCTEST_CHECK(machine.recorded().empty());

    machine.beginMinimize({RecordedWindow{0x11, 101}, RecordedWindow{0x22, 202}});
    DOCTEST_CHECK(machine.active());
    DOCTEST_CHECK_EQ(machine.recorded().size(), std::size_t{2});

    const auto restore = machine.takeRestoreList();
    DOCTEST_CHECK_EQ(restore.size(), std::size_t{2});
    DOCTEST_CHECK_EQ(restore[0].handle, std::uintptr_t{0x11});
    DOCTEST_CHECK_EQ(restore[1].handle, std::uintptr_t{0x22});
    DOCTEST_CHECK_FALSE(machine.active());
    DOCTEST_CHECK(machine.recorded().empty());

    // 再次按下（列表已清）→ 空还原列表，状态不残留
    machine.beginMinimize({RecordedWindow{0x33, 303}});
    machine.reset();
    DOCTEST_CHECK_FALSE(machine.active());
    DOCTEST_CHECK(machine.takeRestoreList().empty());
    return true;
})

REGISTER_TEST(show_desktop_window_filter_pure,
              "show_desktop: 窗口过滤规则（可见/未最小化/非本进程/任务栏语义/目标屏）", {
    WindowMeta ok;
    ok.visible = true;
    ok.onTargetMonitor = true;
    DOCTEST_CHECK(isMinimizableTargetWindow(ok));

    WindowMeta hidden = ok;
    hidden.visible = false;
    DOCTEST_CHECK_FALSE(isMinimizableTargetWindow(hidden));

    WindowMeta minimized = ok;
    minimized.minimized = true;
    DOCTEST_CHECK_FALSE(isMinimizableTargetWindow(minimized));

    WindowMeta own = ok;
    own.ownProcess = true;
    DOCTEST_CHECK_FALSE(isMinimizableTargetWindow(own));

    WindowMeta tool = ok;
    tool.toolWindow = true;
    DOCTEST_CHECK_FALSE(isMinimizableTargetWindow(tool));

    WindowMeta cloaked = ok;
    cloaked.cloaked = true;
    DOCTEST_CHECK_FALSE(isMinimizableTargetWindow(cloaked));

    WindowMeta otherMonitor = ok;
    otherMonitor.onTargetMonitor = false;
    DOCTEST_CHECK_FALSE(isMinimizableTargetWindow(otherMonitor));

    // 有 owner 默认无任务栏按钮；WS_EX_APPWINDOW 强制有 → 参与
    WindowMeta owned = ok;
    owned.owned = true;
    DOCTEST_CHECK_FALSE(isMinimizableTargetWindow(owned));
    owned.appWindow = true;
    DOCTEST_CHECK(isMinimizableTargetWindow(owned));
    return true;
})

REGISTER_TEST(show_desktop_controller_toggle_flow,
              "show_desktop: 注入假 ops 断言切换流/接管开关清账/钩子队列消费", {
    auto ops = std::make_unique<FakeShowDesktopOps>();
    FakeShowDesktopOps* raw = ops.get();
    Controller controller(std::move(ops));

    // 首次手动触发 → 枚举目标屏并最小化入账
    DOCTEST_CHECK(controller.toggle());
    DOCTEST_CHECK(controller.active());
    DOCTEST_CHECK_EQ(raw->minimizeCalls, 1);

    // 再按 → 只还原入账列表，不重新枚举
    DOCTEST_CHECK(controller.toggle());
    DOCTEST_CHECK_FALSE(controller.active());
    DOCTEST_CHECK_EQ(raw->minimizeCalls, 1);
    DOCTEST_CHECK_EQ(raw->restored.size(), std::size_t{2});
    DOCTEST_CHECK_EQ(raw->restored[0].handle, std::uintptr_t{0x11});
    DOCTEST_CHECK_EQ(raw->restored[0].pid, std::uint32_t{101});

    // 钩子队列：无事件零动作；有事件消费一次
    DOCTEST_CHECK_FALSE(controller.drainPending());
    raw->pending = 1;
    DOCTEST_CHECK(controller.drainPending());
    DOCTEST_CHECK(controller.active());
    DOCTEST_CHECK_EQ(raw->minimizeCalls, 2);

    // 接管开 → 回读真值 true；接管关 → 先还原入账窗口再清账（P1-1）
    DOCTEST_CHECK(controller.setTakeover(true));
    DOCTEST_CHECK(controller.takeoverActive());
    raw->restored.clear();
    DOCTEST_CHECK_FALSE(controller.setTakeover(false));
    DOCTEST_CHECK_FALSE(controller.takeoverActive());
    DOCTEST_CHECK_FALSE(controller.active());
    DOCTEST_CHECK_EQ(raw->restored.size(), std::size_t{2});
    DOCTEST_CHECK_EQ(raw->restored[0].handle, std::uintptr_t{0x11});

    // 安装失败：回读 false（不回显假开）；清失败后可重试成功（P1-2 注入缝覆盖）
    raw->hookInstallFails = true;
    DOCTEST_CHECK_FALSE(controller.setTakeover(true));
    DOCTEST_CHECK_FALSE(controller.takeoverActive());
    raw->hookInstallFails = false;
    DOCTEST_CHECK(controller.setTakeover(true));
    DOCTEST_CHECK(controller.takeoverActive());
    DOCTEST_CHECK_FALSE(controller.setTakeover(false));

    // 目标屏判定方式写后回读
    controller.setTargetMode(TargetMode::MousePosition);
    DOCTEST_CHECK(controller.targetMode() == TargetMode::MousePosition);
    return true;
})

REGISTER_TEST(show_desktop_restore_recheck_pure,
              "show_desktop: 还原复核（窗口已销毁/句柄复用进程不符/非最小化/正常）", {
    const RecordedWindow rec{0x11, 4242};
    DOCTEST_CHECK(shouldRestoreRecorded(rec, true, true, 4242));
    DOCTEST_CHECK_FALSE(shouldRestoreRecorded(rec, false, false, 0));
    DOCTEST_CHECK_FALSE(shouldRestoreRecorded(rec, true, true, 9999));
    DOCTEST_CHECK_FALSE(shouldRestoreRecorded(rec, true, false, 4242));
    return true;
})

REGISTER_TEST(show_desktop_empty_list_and_burst_pending,
              "show_desktop: 空列表 toggle 与多次 pending 按计数消费", {
    auto ops = std::make_unique<FakeShowDesktopOps>();
    FakeShowDesktopOps* raw = ops.get();
    Controller controller(std::move(ops));

    // 空列表 toggle：状态机正常进退，不崩
    raw->toMinimize.clear();
    DOCTEST_CHECK(controller.toggle());
    DOCTEST_CHECK(controller.active());
    DOCTEST_CHECK(controller.toggle());
    DOCTEST_CHECK_FALSE(controller.active());
    DOCTEST_CHECK(raw->restored.empty());

    // 一次取到 3 次按下 → 全部消费（最小化/还原/最小化），不丢计数
    raw->toMinimize = {RecordedWindow{0x11, 101}};
    raw->minimizeCalls = 0;
    raw->pending = 3;
    DOCTEST_CHECK(controller.drainPending());
    DOCTEST_CHECK_EQ(raw->minimizeCalls, 2);
    DOCTEST_CHECK(controller.active());
    DOCTEST_CHECK_EQ(raw->restored.size(), std::size_t{1});
    DOCTEST_CHECK_EQ(raw->restored[0].handle, std::uintptr_t{0x11});
    return true;
})

REGISTER_TEST(taskbar_controller_apply_and_restart,
              "taskbar: 注入假 writer 断言先写后回读/非法模式拒绝/重启仅显式调用", {
    auto ops = std::make_unique<FakeTaskbarOps>();
    FakeTaskbarOps* raw = ops.get();
    platform::taskbar::Controller controller(std::move(ops));

    // 非法模式/非法副屏按钮模式：写之前拒绝
    DOCTEST_CHECK(controller.apply(true, 7, 0).isFail());
    DOCTEST_CHECK(controller.apply(true, 0, 3).isFail());
    DOCTEST_CHECK_EQ(raw->writeCalls, 0);

    // 正常应用：写 MMTaskbarEnabled=1 + mode=2 + glomLevel=1，再回读真值
    const auto applied = controller.apply(true, 2, 1);
    DOCTEST_REQUIRE(applied.isOk());
    DOCTEST_CHECK_EQ(raw->writeCalls, 1);
    DOCTEST_CHECK(applied.value().enabled);
    DOCTEST_CHECK_EQ(applied.value().mode, 2);
    DOCTEST_CHECK_EQ(applied.value().glomLevel, 1);
    DOCTEST_CHECK_EQ(raw->restartCalls, 0);  // apply 不触发重启

    // 写失败：如实上抛，不假装回读成功
    raw->failWrite = true;
    const auto failed = controller.apply(true, 1, 0);
    DOCTEST_CHECK(failed.isFail());
    DOCTEST_CHECK_EQ(raw->stored.mode, 2);
    DOCTEST_CHECK_EQ(raw->stored.glomLevel, 1);

    // 重启接口只在显式调用时触发（用户确认路径）
    DOCTEST_CHECK(controller.restartExplorer().isOk());
    DOCTEST_CHECK_EQ(raw->restartCalls, 1);

    DOCTEST_CHECK(platform::taskbar::isValidMode(0));
    DOCTEST_CHECK(platform::taskbar::isValidMode(2));
    DOCTEST_CHECK_FALSE(platform::taskbar::isValidMode(3));
    DOCTEST_CHECK(platform::taskbar::isValidGlomLevel(0));
    DOCTEST_CHECK(platform::taskbar::isValidGlomLevel(2));
    DOCTEST_CHECK_FALSE(platform::taskbar::isValidGlomLevel(3));
    return true;
})
