// tests/test_platform/test_window_visibility.cpp
// bug#228：主窗可见态裁定的纯逻辑单测（visibleFromNativeFlags，全平台无头）。
// 三个原生事实入参（最小化 / 未隐藏 / 被系统 cloak-or-occlusion）→ 可见裁定。
// 真平台查询（Windows IsIconic/IsWindowVisible/DWMWA_CLOAKED、macOS 的 GLFW +
// occlusionState）需真窗口运行态，本机（macOS）无 Windows 合成环境 →
// 平台行为只能 Windows 真机验；这里锁死「三条件任一成立即不可见」的合取契约，
// 防未来把 cloak 位解析错接成「与」等静默回归。
#include "doctest.h"

#include "platform/window_visibility.h"

using platform::window_visibility::visibleFromNativeFlags;

REGISTER_TEST(windowVisibilityAllNormalVisible,
              "主窗可见态：未最小化+已显示+未被系统隐藏 → 可见", {
    DOCTEST_CHECK(visibleFromNativeFlags(false, true, false));
    return true;
});

REGISTER_TEST(windowVisibilityIconifiedHidden,
              "主窗可见态：最小化 → 不可见", {
    DOCTEST_CHECK_FALSE(visibleFromNativeFlags(true, true, false));
    return true;
});

REGISTER_TEST(windowVisibilityTrayHidden,
              "主窗可见态：隐藏到托盘（windowShown=false）→ 不可见", {
    DOCTEST_CHECK_FALSE(visibleFromNativeFlags(false, false, false));
    return true;
});

REGISTER_TEST(windowVisibilitySystemCloaked,
              "主窗可见态：被系统 cloak/occlusion（systemHidden=true）→ 不可见", {
    // bug#228 核心：Windows 的 DWMWA_CLOAKED!=0、macOS 的 occlusion 缺 visible 位
    // 都归一到这个入参，未最小化且 IsWindowVisible 为真也必须判不可见。
    DOCTEST_CHECK_FALSE(visibleFromNativeFlags(false, true, true));
    return true;
});

REGISTER_TEST(windowVisibilityMultipleFlagsStillHidden,
              "主窗可见态：多条件同时成立仍不可见（合取无例外）", {
    DOCTEST_CHECK_FALSE(visibleFromNativeFlags(true, false, true));
    return true;
});
