// no-op 兜底（need:31 Windows 独占能力）：其他 POSIX 不做多显示器显示桌面
// 适配，能力恒 false。
#include "show_desktop.h"

namespace platform::show_desktop {

namespace {

struct NoopOps final : public ShowDesktopOps {
    bool setHook(bool) override { return false; }
    bool hookActive() const override { return false; }
    int takePendingTrigger() override { return 0; }
    std::uintptr_t targetMonitor(TargetMode) override { return 0; }
    std::vector<RecordedWindow> minimizeMonitorWindows(std::uintptr_t) override {
        return {};
    }
    void restoreWindows(const std::vector<RecordedWindow>&) override {}
};

} // namespace

bool supported() { return false; }

std::unique_ptr<ShowDesktopOps> systemOps() {
    return std::make_unique<NoopOps>();
}

} // namespace platform::show_desktop
