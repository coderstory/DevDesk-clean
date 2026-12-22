// 多显示器「显示桌面」（need:31）平台抽象：头文件平台无关——注入缝接口 + 纯逻辑
// 全部 inline 在头里，实现按 *_win/_macos/_posix 拆（业务代码零平台宏）。
// Windows：WH_KEYBOARD_LL 专用线程接管 Win+D（RegisterHotKey 接管不了系统保留
// 组合），按下只最小化「当前显示器」的窗口并记录列表，再按只还原记录列表（toggle）。
// 钩子回调只入队（禁碰 UI/窗口）；主线程每帧 drain 消费执行。
// macOS / 其他 POSIX：能力恒 false，no-op 兜底。
#pragma once

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace platform::show_desktop {

// 当前屏判定方式：0 = 前台窗口所在屏（前台为桌面/无前台退鼠标屏），1 = 始终鼠标屏
enum class TargetMode { ForegroundWindow = 0, MousePosition = 1 };

inline bool isValidTargetMode(int v) {
    return v == static_cast<int>(TargetMode::ForegroundWindow) ||
           v == static_cast<int>(TargetMode::MousePosition);
}

inline TargetMode targetModeFromInt(int v) {
    return v == static_cast<int>(TargetMode::MousePosition)
               ? TargetMode::MousePosition
               : TargetMode::ForegroundWindow;
}

// 窗口过滤纯逻辑：win 层负责采集元数据，是否参与 Win+D 由这里裁定
struct WindowMeta {
    bool visible = false;
    bool minimized = false;
    bool ownProcess = false;  // 本进程（DevDesk 自身）窗口排除
    bool toolWindow = false;  // WS_EX_TOOLWINDOW：无任务栏按钮
    bool owned = false;       // 有 owner 的辅助窗：默认无任务栏按钮
    bool appWindow = false;   // WS_EX_APPWINDOW：强制出现在任务栏
    bool cloaked = false;     // DWM cloak（别的虚拟桌面/系统隐藏）
    bool onTargetMonitor = false;
};

// true = 属于目标屏、应随 Win+D 最小化/还原的顶层窗口（任务栏按钮语义）
inline bool isMinimizableTargetWindow(const WindowMeta& w) {
    if (!w.visible || w.minimized || !w.onTargetMonitor) return false;
    if (w.ownProcess || w.toolWindow || w.cloaked) return false;
    if (w.owned && !w.appWindow) return false;
    return true;
}

// 入账窗口记录：句柄 + 所属进程 PID。还原前用 PID 复核（HWND 可被系统复用，
// 复用给别的进程的窗口不得误还原）。
struct RecordedWindow {
    std::uintptr_t handle = 0;
    std::uint32_t pid = 0;
};

// 还原前复核纯逻辑：窗口仍存活、仍处于最小化、仍属于记录时的进程
inline bool shouldRestoreRecorded(const RecordedWindow& w, bool alive,
                                  bool iconic, std::uint32_t currentPid) {
    return alive && iconic && w.pid == currentPid;
}

// toggle 状态机（纯逻辑，跨平台直测）：首次按下入账本次最小化窗口，再按只还原
// 入账列表（不重新枚举）；接管关闭/外部重置时清账。
class ToggleStateMachine {
public:
    bool active() const { return active_; }
    const std::vector<RecordedWindow>& recorded() const { return recorded_; }

    void beginMinimize(std::vector<RecordedWindow> minimized) {
        recorded_ = std::move(minimized);
        active_ = true;
    }

    std::vector<RecordedWindow> takeRestoreList() {
        std::vector<RecordedWindow> out = std::move(recorded_);
        recorded_.clear();
        active_ = false;
        return out;
    }

    void reset() {
        recorded_.clear();
        active_ = false;
    }

private:
    bool active_ = false;
    std::vector<RecordedWindow> recorded_;
};

// 注入缝：单测注入假实现断言切换流，headless 不碰真钩子/真窗口
struct ShowDesktopOps {
    virtual ~ShowDesktopOps() = default;
    // 接管开关：true = 装低级键盘钩子接管 Win+D，false = 卸钩子恢复系统原生
    virtual bool setHook(bool on) = 0;
    virtual bool hookActive() const = 0;
    // 主线程每帧取钩子线程入队的按下次数（0 = 无事件；累计计数不丢）
    virtual int takePendingTrigger() = 0;
    // 目标显示器（0 = 无法确定）
    virtual std::uintptr_t targetMonitor(TargetMode mode) = 0;
    // 最小化目标屏窗口并返回成功入账的窗口记录（句柄 + PID）
    virtual std::vector<RecordedWindow> minimizeMonitorWindows(
        std::uintptr_t monitor) = 0;
    // 还原入账列表（仅还原记录过且复核仍属原进程的窗口）
    virtual void restoreWindows(const std::vector<RecordedWindow>& windows) = 0;
};

// 平台能力：Windows true；macOS / 其他 POSIX false
bool supported();

// 平台生产 ops
std::unique_ptr<ShowDesktopOps> systemOps();

class Controller {
public:
    explicit Controller(std::unique_ptr<ShowDesktopOps> ops)
        : ops_(std::move(ops)) {}

    // 写接管开关并回读真值；关闭/安装失败时先还原已入账窗口再清账
    bool setTakeover(bool on) {
        if (!ops_) return false;
        ops_->setHook(on);
        const bool truth = ops_->hookActive();
        if (!truth) {
            const std::vector<RecordedWindow> list = machine_.takeRestoreList();
            if (!list.empty()) ops_->restoreWindows(list);
        }
        return truth;
    }

    // 回读接管真值（写成功 ≠ 生效）
    bool takeoverActive() const { return ops_ && ops_->hookActive(); }

    // 当前屏判定方式（运行期配置；写后回读真值）
    TargetMode setTargetMode(TargetMode mode) {
        mode_ = mode;
        return mode_;
    }
    TargetMode targetMode() const { return mode_; }

    // 主线程每帧调用：钩子队列累计了 N 次按下事件就消费 N 次 toggle，不丢计数
    bool drainPending() {
        if (!ops_) return false;
        const int pending = ops_->takePendingTrigger();
        if (pending <= 0) return false;
        for (int i = 0; i < pending; ++i) toggle();
        return true;
    }

    // 手动触发（托盘菜单）：与 Win+D 共用同一状态机与目标屏判定
    bool toggle() {
        if (!ops_) return false;
        if (!machine_.active()) {
            const std::uintptr_t monitor = ops_->targetMonitor(mode_);
            if (monitor == 0) return false;
            machine_.beginMinimize(ops_->minimizeMonitorWindows(monitor));
            return true;
        }
        const std::vector<RecordedWindow> list = machine_.takeRestoreList();
        ops_->restoreWindows(list);
        return true;
    }

    bool active() const { return machine_.active(); }
    void reset() { machine_.reset(); }

private:
    std::unique_ptr<ShowDesktopOps> ops_;
    TargetMode mode_ = TargetMode::ForegroundWindow;
    ToggleStateMachine machine_;
};

// 进程级唯一运行时（设置页/托盘/主循环共用同一状态机）
inline Controller& runtime() {
    static Controller controller(systemOps());
    return controller;
}

} // namespace platform::show_desktop
