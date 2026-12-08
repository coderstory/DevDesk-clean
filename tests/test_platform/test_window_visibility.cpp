// bug#228：主窗可见态裁定的纯逻辑单测（visibleFromNativeFlags，全平台无头）。
// 三个原生事实入参（最小化 / 未隐藏 / 被系统 cloak-or-occlusion）→ 可见裁定。
// 真平台查询（Windows IsIconic/IsWindowVisible/DWMWA_CLOAKED、macOS 的 GLFW +
// occlusionState）需真窗口运行态，本机（macOS）无 Windows 合成环境 →
// 平台行为只能 Windows 真机验；这里锁死「三条件任一成立即不可见」的合取契约，
// 防未来把 cloak 位解析错接成「与」等静默回归。
#include "doctest.h"

#include "platform/window_visibility.h"

using platform::window_visibility::visibleFromNativeFlags;

// 「三条件任一成立即不可见」的合取契约，表驱动逐行覆盖（每行 1 条断言，与拆分前一致）：
// 最小化 / windowShown=false（隐藏到托盘）/ systemHidden（bug#228 核心：Windows 的
// DWMWA_CLOAKED!=0、macOS occlusion 缺 visible 位都归一到它，未最小化且
// IsWindowVisible 为真也必须判不可见）/ 多条件同时成立，一律不可见。
REGISTER_TEST(windowVisibilityMatrix,
              "主窗可见态：三原生事实 → 可见裁定（合取契约逐行）", {
    struct Case {
        bool iconified;
        bool shown;
        bool systemHidden;
        bool expectVisible;
    };
    const Case cases[] = {
        {false, true, false, true},
        {true, true, false, false},
        {false, false, false, false},
        {false, true, true, false},
        {true, false, true, false},
    };
    for (const Case& c : cases) {
        DOCTEST_CHECK_EQ(visibleFromNativeFlags(c.iconified, c.shown, c.systemHidden),
                         c.expectVisible);
    }
    return true;
});
