// Windows 实现：SetThreadExecutionState——开 = ES_CONTINUOUS|ES_SYSTEM_REQUIRED
//（防休眠不阻息屏：ES_DISPLAY_REQUIRED 刻意不加，息屏时间表交给系统）；关 =
// ES_CONTINUOUS 单独下发恢复线程默认。线程级请求：main 与设置页均在主线程
// 调用，请求随进程消亡，退出前无需显式还原。GLFW 切视频模式会重置同线程请求
//（EUI-NEO 3rd/glfw win32_window.c 同款调用）——本应用无全屏视频模式切换，
// 不做防覆盖处理。
#include "prevent_sleep.h"

#include "core/logging.h"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace platform::prevent_sleep {

void setPreventSleep(bool enabled) {
    auto& state = detail::stateSlot();
    if (state.has_value() && *state == enabled) return;  // 幂等：同值不重复下发
    // 返回值 EXECUTION_STATE(DWORD)：失败为 NULL（MSDN）；比较用 0——C++ 下
    // NULL 可能展开为 nullptr，DWORD 与 nullptr 比较编不过。
    if (SetThreadExecutionState(ES_CONTINUOUS |
                                (enabled ? ES_SYSTEM_REQUIRED : 0u)) == 0) {
        // 失败不记状态 → 同值重试仍会真下发（不吞错也不自欺已生效）
        LOG_ERROR("prevent_sleep: SetThreadExecutionState 下发失败（请求 " +
                  std::string(enabled ? "on" : "off") + "），本次未生效");
        return;
    }
    state = enabled;
}

bool supported() {
    if (detail::supportedOverrideSlot().has_value()) {
        return *detail::supportedOverrideSlot();
    }
    return true;
}

}  // namespace platform::prevent_sleep
