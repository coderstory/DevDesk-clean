// 多显示器「显示桌面」平台抽象（need:31）：任务栏按屏显示相关配置读写。
// Windows：HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced 的
// MMTaskbarEnabled（DWORD 0/1）+ MMTaskbarMode（DWORD 0/1/2）+
// MMTaskbarGlomLevel（DWORD 0=始终合并隐藏标签 1=满时合并 2=从不合并显示标题），照 autostart.h
// 注入缝模式；写后必须回读真值（写入成功 ≠ 行为生效）。
// 重启 explorer 接口只允许在用户显式确认后由设置页调用（不自动调用）。
// macOS / 其他 POSIX：能力恒 false，no-op 兜底（read/write/restart 诚实报
// NotImplemented）。
#pragma once

#include <memory>
#include <string>

#include "core/result.h"

namespace platform::taskbar {

struct TaskbarSettings {
    bool enabled = false;  // MMTaskbarEnabled
    int mode = 0;          // MMTaskbarMode：0=所有任务栏 1=主+窗口所在屏 2=仅窗口所在屏
    int glomLevel = 0;     // MMTaskbarGlomLevel：0=始终合并隐藏标签 1=满时合并 2=从不合并显示标题
};

inline bool isValidMode(int mode) { return mode >= 0 && mode <= 2; }
inline bool isValidGlomLevel(int level) { return level >= 0 && level <= 2; }

inline const char* glomLevelLabel(int level) {
    switch (level) {
    case 0: return "始终合并隐藏标签";
    case 1: return "任务栏满时合并隐藏标签";
    case 2: return "从不合并显示标题";
    default: return "始终合并隐藏标签";
    }
}

inline const char* modeLabel(int mode) {
    switch (mode) {
    case 0: return "所有任务栏";
    case 1: return "主任务栏 + 窗口所在屏";
    case 2: return "仅窗口所在屏";
    default: return "所有任务栏";
    }
}

// 注入缝：单测注入假 writer 断言读写逻辑，不碰真实注册表
struct TaskbarOps {
    virtual ~TaskbarOps() = default;
    virtual core::Result<TaskbarSettings> read() = 0;
    virtual core::Result<void> write(const TaskbarSettings& settings) = 0;
    virtual core::Result<void> restartExplorer() = 0;
};

// 平台能力：Windows true；macOS / 其他 POSIX false
bool supported();

// 平台生产 ops
std::unique_ptr<TaskbarOps> systemOps();

class Controller {
public:
    explicit Controller(std::unique_ptr<TaskbarOps> ops) : ops_(std::move(ops)) {}

    core::Result<TaskbarSettings> read() const {
        if (!ops_) {
            return core::Result<TaskbarSettings>::fail(
                core::ErrorCode::Internal, "taskbar ops 未装配");
        }
        return ops_->read();
    }

    // 先写平台注册表，再回读真值返回（设置页据此落库，显示与持久化同口径）
    core::Result<TaskbarSettings> apply(bool enabled, int mode, int glomLevel) {
        if (!ops_) {
            return core::Result<TaskbarSettings>::fail(
                core::ErrorCode::Internal, "taskbar ops 未装配");
        }
        if (!isValidMode(mode)) {
            return core::Result<TaskbarSettings>::fail(
                core::ErrorCode::ValidationError,
                "任务栏模式非法：" + std::to_string(mode) + "（合法 0/1/2）");
        }
        if (!isValidGlomLevel(glomLevel)) {
            return core::Result<TaskbarSettings>::fail(
                core::ErrorCode::ValidationError,
                "副屏按钮模式非法：" + std::to_string(glomLevel) +
                    "（合法 0/1/2）");
        }
        const auto wrote = ops_->write(TaskbarSettings{enabled, mode, glomLevel});
        if (wrote.isFail()) {
            return core::Result<TaskbarSettings>::fail(
                wrote.errorCode(), wrote.errorMessage());
        }
        return ops_->read();
    }

    // 重启资源管理器：必须由用户显式确认后调用（开发批不调用）
    core::Result<void> restartExplorer() {
        if (!ops_) {
            return core::Result<void>::fail(
                core::ErrorCode::Internal, "taskbar ops 未装配");
        }
        return ops_->restartExplorer();
    }

private:
    std::unique_ptr<TaskbarOps> ops_;
};

} // namespace platform::taskbar