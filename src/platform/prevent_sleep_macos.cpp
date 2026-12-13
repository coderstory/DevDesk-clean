// macOS / POSIX 实现：no-op——需求仅 Windows 生效（need575）；macOS 电源管理
// 交给系统与用户（不做 caffeinate 类干预）。请求态照记：调用链状态断言全平台
// 同构；且本文件无 objc 依赖 → POSIX 构建链路直接复用（同 reduced_motion 布局，
// CMake else() 分支挂本文件）。
#include "prevent_sleep.h"

namespace platform::prevent_sleep {

void setPreventSleep(bool enabled) { detail::stateSlot() = enabled; }

bool supported() {
    if (detail::supportedOverrideSlot().has_value()) {
        return *detail::supportedOverrideSlot();
    }
    return false;
}

}  // namespace platform::prevent_sleep
