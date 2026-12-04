// window_layout 的 Windows 平台注入：本文件只返回平台事实，零计算逻辑
#include "window_layout.h"

namespace core::window_layout {

FrameInsetsBaseline frameInsetsBaseline() {
    // Windows 标题栏/边框随 DPI 等比放大，按 96 DPI 基准保存（125% 实测 +18 宽/+47 高折算回
    // 96 DPI 得 14.4/37.6）；取浮点基准 + 向上取整，125% 下正好还原实测值
    return FrameInsetsBaseline{14.4f, 37.6f};
}

const char* windowUnitName() {
    // 单位 = 客户区物理像素：Windows GLFW 路径不设 GLFW_SCALE_TO_MONITOR，进程是
    // per-monitor DPI aware，glfwCreateWindow / glfwSetWindowSizeLimits 收物理像素
    return "物理px";
}

float systemTitleBarInset() {
    // Windows 无回退态系统标题栏让位（自绘壳回退同样零占位）
    return 0.0f;
}

float windowCornerRadiusLogical(float contentScale) {
    // DWM 固定 8 物理px → 逻辑值 = 8/contentScale
    const float s = contentScale > 0.0f ? contentScale : 1.0f;
    return 8.0f / s;
}

double dragDeltaToWindowUnits(double contentScale) {
    // framebuffer px = 客户区物理px = 窗位单位，无需折算
    (void)contentScale;
    return 1.0;
}

} // namespace core::window_layout
