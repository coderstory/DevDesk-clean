// src/platform/prevent_sleep.h
// 防系统休眠开关（平台无关接口）：实现按平台拆文件
// （_win = SetThreadExecutionState(ES_CONTINUOUS|ES_SYSTEM_REQUIRED)，防休眠
//  不阻息屏，关闭 = ES_CONTINUOUS 恢复默认；_macos = no-op，电源管理留给系统
//  与用户——需求仅 Windows 生效）。
// 消费方：设置-通用「防止系统休眠」开关（need575，拨动即时生效）+
// main.cpp 启动按 cfg 应用一次。
#pragma once

#include <optional>

namespace platform::prevent_sleep {

// true = 应用运行期间请求系统不自动休眠（仅 Windows 真实生效；macOS/POSIX 恒
// no-op，状态照记）。幂等：与当前已下发值相同则跳过平台调用。线程：仅主线程
//（SetThreadExecutionState 是线程级连续请求）。失败不记状态——同值下次仍会
// 真下发，不自欺已生效。
void setPreventSleep(bool enabled);

// 当前已下发的请求态（nullopt = 从未成功下发）。生产代码不读；单测经它断言
//「设置 apply 回调 / 启动应用 → 本接口」调用链（状态断言，全平台可测）。
inline std::optional<bool> preventSleepRequested();

// 测试隔离：清空请求态。只供测试 setup，生产禁调。
inline void resetForTest();

namespace detail {
// 状态槽：头内 inline 单例（同 reduced_motion::overrideSlot 手法；inline 函数
// 局部 static 跨 TU 唯一），平台实现与测试共用同一实例。
inline std::optional<bool>& stateSlot() {
    static std::optional<bool> slot;
    return slot;
}
}  // namespace detail

inline std::optional<bool> preventSleepRequested() {
    return detail::stateSlot();
}
inline void resetForTest() { detail::stateSlot().reset(); }

}  // namespace platform::prevent_sleep
