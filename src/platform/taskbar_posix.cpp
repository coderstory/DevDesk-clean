// no-op 兜底（need:31 Windows 独占能力）：其他 POSIX 任务栏按屏显示能力恒 false。
#include "taskbar.h"

namespace platform::taskbar {

namespace {

struct NoopOps final : public TaskbarOps {
    core::Result<TaskbarSettings> read() override {
        return core::Result<TaskbarSettings>::fail(
            core::ErrorCode::NotImplemented, "本平台不支持任务栏按屏显示设置");
    }
    core::Result<void> write(const TaskbarSettings&) override {
        return core::Result<void>::fail(
            core::ErrorCode::NotImplemented, "本平台不支持任务栏按屏显示设置");
    }
    core::Result<void> restartExplorer() override {
        return core::Result<void>::fail(
            core::ErrorCode::NotImplemented, "本平台不支持重启资源管理器");
    }
};

} // namespace

bool supported() { return false; }

std::unique_ptr<TaskbarOps> systemOps() { return std::make_unique<NoopOps>(); }

} // namespace platform::taskbar