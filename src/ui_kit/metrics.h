// presentation 能力层：跨模块设计数值具名常量单一来源（kHeaderH / DialogWidth /
// kDialogInsetX / kDialogBodyInsetX / kNavItemH）。本层被 module_* 与 app 层链接，
// core / platform 不得反向依赖。绝大多数是纯常量（零 EUI-NEO 依赖）；仅弹窗三段
// 几何是字号缩放函数（need530，需 core/theme.h 的 scaled()——core 是 ui_kit 的
// 已允许下行依赖，不新增耦合方向）。
// 已 token 化的量（spacing* / radius* / fontSize*）不在本头重复声明。
#pragma once

#include <core/theme.h>  // core::theme::scaled（弹窗几何字号化函数用）

#include <functional>  // dialogAutoHeight 返回 std::function

namespace ui_kit {

// 页头行高：各模块页头一律 40（UAT5 全局顶部收紧：todo 看板顶边 / markdown
// 大纲几何自它推导；settings 页头同档——kSettingsHeaderH 已并入本常量，不再双源）。
inline constexpr float kHeaderH = 40.0f;

// 侧边栏导航项高：命中区 / 图标 / 文字三处高度与逐项步进共用。
inline constexpr float kNavItemH = 40.0f;

// 标准对话框宽度取值集合，避免同一个 460 各写一遍字面量。
enum class DialogWidth {
    Compact,    // 420 —— claude 删除确认
    Standard,   // 460 —— todo 全部 / markdown 全部
    Wide,       // 640 —— todo 详情 / 逾期
    ExtraWide,  // 720 —— 超宽档
    Form,       // 760 — claude Profile 表单
    Custom,     // 0 —— dialogWidthPx 返回 0，由调用方经 shell.widthPx 自定档
};

inline float dialogWidthPx(DialogWidth width) {
    switch (width) {
        case DialogWidth::Compact:
            return 420.0f;
        case DialogWidth::Standard:
            return 460.0f;
        case DialogWidth::Wide:
            return 640.0f;
        case DialogWidth::ExtraWide:
            return 720.0f;
        case DialogWidth::Form:
            return 760.0f;
        case DialogWidth::Custom:
            return 0.0f;
    }
    return 460.0f;  // 兜底：枚举穷举，仅为满足「所有路径有返回」
}

// 对话框内缩：标题 / 正文 / 按钮一律自 x = 24 起；正文行宽 = 弹窗宽 - 48。
inline constexpr float kDialogInsetX = 24.0f;
inline constexpr float kDialogBodyInsetX = 48.0f;

// 标准弹窗壳三段几何（2026-11-07 弹窗规范 need156，docs/design/
// 2026-11-07-dialog-standard-design.md §3）：头区固定 69（16+28+8+1+16）、
// 底区固定 73（1+16+40+16）、内容区 = 高 - 158（唯一内滚区）。
//
// need530（批次 B 步骤 1）：constexpr 常量 → 字号缩放函数。130% 档下原来
// 头/底区恒 69/73（字面量不进 fontScale 通道），而壳内标题字号已 scaled(20)，
// 字号涨而盒不涨 → 标题被裁、按钮行溢出。函数化后三段几何随档位同比放大。
// 调用方签名不变（仍返回 float），下游零改动。
inline float dialogHeaderH() { return core::theme::scaled(69.0f); }
inline float dialogFooterH() { return core::theme::scaled(73.0f); }
// 内容区底至底区细线的呼吸隙 16（规范 §3.2「内容区底 = h−89」）。
// 69 + 73 + 16 = 158 → 内容区高 = h − 158。
inline float dialogContentBottomGap() { return core::theme::scaled(16.0f); }

// 弹窗最小尺寸下限（规范 §3.4）：防内容挤扁；视口极窄时框架 clamp 优先（可低于下限）。
// need531（批次 B 步骤 2）：240 → 200。原来的 240 让确认类弹窗（内容实占
// ≈208）留下 32px 底盘空白（老板验收「观感松散」）；降到 200 后内容驱动成为
// 默认行为，need337 的 compact 档不再是例外档。
inline constexpr float kDialogMinW = 420.0f;
inline float dialogMinH() { return core::theme::scaled(200.0f); }

// 弹窗按钮：高 40、最小宽 96（文字超出自适应加宽）、间距 8、右缘内缩 24（规范 §3.3）。
inline float dialogButtonMinW() { return core::theme::scaled(96.0f); }
inline float dialogButtonGap() { return core::theme::scaled(8.0f); }

// need531：内容驱动高度的一行写法。把「内容实占高（未缩放基准）」换算成
// DialogShellSpec::contentHeightProvider 需要的回调——壳会按
// 头 + provider + 底 + 隙 算请求高，确认/提示类短内容弹窗因此不再留 32px 底盘空白。
//
// 用法：spec.contentHeightProvider = dialogAutoHeight(60.0f);   // 60 = 正文实占
// 也可直接给 lambda（需按内容区宽动态算时用 spec.contentHeightProvider = ...）。
inline std::function<float(float)> dialogAutoHeight(float contentHeight) {
    return [contentHeight](float) { return contentHeight; };
}

} // namespace ui_kit
