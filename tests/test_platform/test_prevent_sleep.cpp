// tests/test_platform/test_prevent_sleep.cpp
// platform::prevent_sleep 覆盖（need575 设置-通用「防止系统休眠」，仅 Windows
// 真实生效）：状态槽请求态断言——setPreventSleep 下发后 requested() 反映最近
// 一次成功值，模块/启动调用链用同一读口断言（全平台可测，mac no-op 同构）。
// Windows 下本用例会真调 SetThreadExecutionState：线程级请求、随测试进程
// 消亡、零持久化（区别于 autostart 的注册表写入），尾步恢复默认态即可，无需
// 注入缝隔离。
// 防的事故：请求态与下发值漂移（幂等判定失效 → 重复下发/漏下发）、首次调用
// 前读到假状态（nullopt 哨兵被破坏）。
#include "doctest.h"

#include "platform/prevent_sleep.h"

REGISTER_TEST(prevent_sleep_requested_starts_unset,
              "prevent_sleep: 首次调用前请求态为 nullopt（哨兵不被破坏）", {
    platform::prevent_sleep::resetForTest();
    DOCTEST_CHECK_FALSE(
        platform::prevent_sleep::preventSleepRequested().has_value());
    platform::prevent_sleep::resetForTest();
    return true;
})

REGISTER_TEST(prevent_sleep_state_follows_set_calls,
              "prevent_sleep: setPreventSleep 下发后请求态跟随（true/false 往返，幂等不漂移）", {
    platform::prevent_sleep::resetForTest();
    platform::prevent_sleep::setPreventSleep(true);
    auto req = platform::prevent_sleep::preventSleepRequested();
    DOCTEST_REQUIRE(req.has_value());
    DOCTEST_CHECK_EQ(*req, true);
    platform::prevent_sleep::setPreventSleep(false);
    req = platform::prevent_sleep::preventSleepRequested();
    DOCTEST_REQUIRE(req.has_value());
    DOCTEST_CHECK_EQ(*req, false);
    // 同值重复下发合法（幂等在实现内判定，状态不漂移）
    platform::prevent_sleep::setPreventSleep(false);
    req = platform::prevent_sleep::preventSleepRequested();
    DOCTEST_REQUIRE(req.has_value());
    DOCTEST_CHECK_EQ(*req, false);
    platform::prevent_sleep::resetForTest();
    return true;
})
