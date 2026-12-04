// 启动期主窗口尺寸决策（纯策略，无平台依赖，可无头单测）。windowSize 是客户区窗口单位：
// Windows=物理像素、macOS=点（windowScaleForPoint 在 macOS 恒 1.0，Retina 的 2.0 是
// contentScale，别乘）；放不下工作区则收缩适配（UAT6 起永不默认最大化）。工作区/缩放
// 取值由 app 层传入，平台差异只经「平台注入」进入，实现在 _macos/_win/_posix.cpp，
// 头文件零平台宏
#pragma once

namespace core::window_layout {

// 显示器工作区（窗口单位，不含任务栏/Dock，屏幕坐标）；独立定义只为让本头零依赖
struct WorkArea {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

// 窗口非客户区外框开销（窗口单位）：width = 左右边框合计，height = 标题栏 + 上下边框
struct FrameInsets {
    int width = 0;
    int height = 0;
};

// 窗口尺寸（窗口单位）。0 = 该方向不约束——注意下游 all-or-nothing：任一轴 0 → 两轴最小
// 尺寸一起失效（cocoa/win32 均如此），不是「只放开这一轴」
struct WindowSize {
    int width = 0;
    int height = 0;
};

// 请求的窗口尺寸与最小尺寸（逻辑单位，与 .windowSize()/.minWindowSize() 同源，scale=1.0 时相等）；min 0 = 不约束
struct InitialWindowRequest {
    int logicalWidth = 0;
    int logicalHeight = 0;
    int minLogicalWidth = 0;
    int minLogicalHeight = 0;
};

struct InitialWindowDecision {
    // true = 启动即最大化，落成 GLFW_MAXIMIZED 创建期 hint。decideInitialWindow 自 UAT6
    // 收缩适配策略起恒 false（超出工作区改为钳小、不再默认全屏）；「记住最大化」类
    // 需求经 restoreInitialWindow 从记忆标志透传置位（UAT6 窗体记忆），true 语义不变
    bool maximize = false;
    // 实际创建用的客户区窗口单位；超出工作区的轴已收缩适配（仍不低于最小窗尺寸下限）
    int width = 0;
    int height = 0;
};

// 非客户区外框的平台基准值（窗口单位，可含小数）。Windows 是 96 DPI 下物理像素（随缩放
// 等比放大，本机基准 14.4/37.6），macOS 是点（缩放不生效）
struct FrameInsetsBaseline {
    float width = 0.0f;
    float height = 0.0f;
};

// ---- 窗体记忆（UAT6：记住窗体大小，下次启动还是这么大）----

// 上次会话持久化的还原态客户区尺寸（逻辑单位）+ 最大化标志。0/负尺寸 = 无记录
//（首次启动 / 异常退出未落盘），调用方回退默认值
struct SavedWindowGeometry {
    int logicalWidth = 0;
    int logicalHeight = 0;
    bool maximized = false;  // 上次退出时是否最大化（与尺寸记录独立透传）
};

// 无记录时回退的默认请求口径：尺寸 + 最小窗下限（逻辑单位）
struct InitialWindowDefaults {
    int logicalWidth = 0;
    int logicalHeight = 0;
    int minLogicalWidth = 0;
    int minLogicalHeight = 0;
};

// 恢复决策结果：initial 供窗口创建；requestUsed 是实际采用的请求（记忆值或默认），
// minWindowSizeForWorkArea 须用它同口径换算（不能另建一份请求，否则最小窗与初始窗分叉）
struct RestoredWindowPlan {
    InitialWindowDecision initial;
    InitialWindowRequest requestUsed = {};
    bool fromSavedRecord = false;  // 命中记忆记录（日志用；false = 走默认）
};

// 窗体记忆恢复决策（纯函数）：记忆尺寸仍走 decideInitialWindow 同一条收缩钳制链——
// 换屏后巨屏记忆值自适应收缩回工作区、过小记忆值提到最小窗下限，无记录回退默认尺寸；
// 最大化标志独立于尺寸链透传（InitialWindowDecision::maximize 即为此预留的字段：
// 恢复为最大化时 windowSize 即还原态尺寸，退出最大化回到它）
RestoredWindowPlan restoreInitialWindow(const SavedWindowGeometry& saved,
                                        const InitialWindowDefaults& defaults,
                                        const WorkArea& workArea,
                                        float scale,
                                        const FrameInsets& frameInsets);

// 本平台窗口单位下的非客户区外框基准：macOS {0,28}（仅标题栏）；Windows {14.4,37.6}（96 DPI）
FrameInsetsBaseline frameInsetsBaseline();

// 平台窗口尺寸单位名（诊断日志用）：Windows="物理px"，macOS="pt"；单位名是平台事实
const char* windowUnitName();

// 决策启动期主窗口尺寸：放得下用请求尺寸（换算成窗口单位）；严格超出的轴收缩适配——
// 钳到「工作区−外框−呼吸边距(32)」，钳完低于最小窗时以 minWindowSizeForWorkArea 同口径
// 钳制值为准（极端小屏宁可贴边也不产出不可用小窗），永不默认最大化（UAT6：旧「严格超出
// 即最大化」在 1080p@125% 下每次启动全屏）。规则：scale 非法按 1.0；逻辑尺寸与最小
// 尺寸取大；工作区无效 → 原样用请求尺寸
InitialWindowDecision decideInitialWindow(const InitialWindowRequest& request,
                                          const WorkArea& workArea,
                                          float scale,
                                          const FrameInsets& frameInsets);

// 非客户区外框（窗口单位）：平台基准 × scale 向上取整（基准来自 frameInsetsBaseline()）
FrameInsets frameInsetsForScale(float scale);

// 同上但基准显式传入（纯计算，供单测覆盖两平台档）。向上取整：高估最多让收缩适配多收
// 一点（用户可自行放大窗口），低估则窗口被任务栏/Dock 吃掉
FrameInsets frameInsetsForScale(float scale, const FrameInsetsBaseline& baselineAt96Dpi);

// 最小窗口尺寸（窗口单位）：逻辑最小尺寸 → 与 windowSize 同一条换算 → 与「工作区−外框」取 min。
// 规则：scale 非法按 1.0；min<=0 保持 0 透传；换算=逻辑×scale 四舍五入；工作区无效不钳制；
// 钳到「工作区−外框」，可用<=0 返回 0（all-or-nothing：任一轴 0 两轴最小尺寸一起失效）
WindowSize minWindowSizeForWorkArea(const InitialWindowRequest& request,
                                    const WorkArea& workArea,
                                    float scale,
                                    const FrameInsets& frameInsets);

// ---- 布局期平台事实（need:296 D4：app 层 #ifdef 上收三平台族）----

// 回退态（自绘壳 override 关闭）系统标题栏让位 inset（逻辑 pt）：macOS 30
//（红绿灯原生钮带高，need:140 F-03 回退缝）；Windows/posix 0。chrome 启用时的
// 自绘标题条高 40 走 app 侧 titlebarHeight()，与本值无关
float systemTitleBarInset();

// 窗口外缘装饰圆角（逻辑单位）：macOS = AppKit 原生 16 逻辑pt（2026-11-07 内省
// 实证标准 titled 窗 _cornerRadius==16.0 系统自报值；12/10/9 三轮误测史见
// bug145、池197——16 使描边弧 r=15 与窗口裁剪弧同心、四角弧带完整）；Windows =
// DWM 固定 8 物理px 按 contentScale 折算逻辑值；posix 无 DWM，取 Windows 同口径。
// scale<=0 按 1.0
float windowCornerRadiusLogical(float contentScale);

// DragEvent 位移（framebuffer 物理px）→ 窗位单位的乘数：Windows/posix = 1
//（framebuffer px 即客户区物理px，与 setWindowPos 同单位）；macOS = 1/contentScale
//（Retina framebuffer = 点×contentScale，setWindowPos 收点，不除回会 2× 过冲）。
// contentScale<=0 按 1.0
double dragDeltaToWindowUnits(double contentScale);

} // namespace core::window_layout
