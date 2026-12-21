// bug#570：IME 候选窗画到应用窗体外的根因是 EUI-NEO 把聚焦元素「光标滚出
// 视口」时的原始 frame+imeRect 客户区坐标（实测负到 y=-1170）原样交给 OS IMM
// （CFS_POINT 是客户区坐标，无系统级钳制）。修复 = updateImeCursorRect 下发前
// 钳进本窗口可视区（clampImeRectToViewport）。本文件钉该纯几何函数的契约：
// 任何输入下锚点矩形必须落回 [0,viewport]×[0,viewport]——删掉钳制调用或改坏
// 边界（含极小视口）时以下用例必红。真实 IME 无法无头验证，这是「候选窗永不
// 画出应用窗体」的唯一可测守卫（数值取自用户 ime-trace.log 实况）。
#include "doctest.h"
#include "core/runtime/runtime_geometry.h"  // EUI-NEO：clampImeRectToViewport / imeCursorPixelRect

#include <cmath>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <imm.h>
// ime_bridge.c（EUI-NEO）内的纯逻辑缝：候选窗风格单选值 / SETCONTEXT lParam 过滤
extern "C" DWORD eui_ime_candidate_style(void);
extern "C" LPARAM eui_ime_setcontext_lparam(WPARAM wParam, LPARAM lParam);
#endif

namespace {

bool closeTo(float actual, float expected) {
    return std::fabs(actual - expected) <= 0.01f;
}

} // namespace

REGISTER_TEST(ime_anchor_clamp_inside_viewport_unchanged,
              "IME 锚点在视口内 → 原样保留（钳制不引入位移回归）", {
    const core::Rect in{490.2f, 239.4f, 2.0f, 26.0f};
    const core::Rect out = core::dsl::clampImeRectToViewport(in, 2166.0f, 1354.0f);
    return closeTo(out.x, 490.2f) && closeTo(out.y, 239.4f) &&
           closeTo(out.width, 2.0f) && closeTo(out.height, 26.0f);
})

// 防的事故：bug#570 用户实况（ime-trace session 207）——长文档滚动中持焦输入
// 的锚点 y 一路走到 -1170.9，27 个越界矩形被原样应用给 IMM，候选窗画到窗顶
// 上方 1000+px = 应用窗体外。
// 越界三向（上/左/极小视口）表驱动：每行一条组合断言（与原用例同为单条 return 判据）。
//  * 上：bug#570 用户实况（ime-trace session 207）——长文档滚动中持焦输入的锚点 y 一路
//    走到 -1170.9，27 个越界矩形被原样应用给 IMM，候选窗画到窗顶上方 1000+px；
//  * 左：子窗弹层贴左缘（trace session 201 实况）出负 x；
//  * 极小视口：max(0, viewport-size) 若写反（先减后判）会产生负上限，
//    std::clamp(负上限) = UB/返回负值 → 锚点仍出窗。
REGISTER_TEST(ime_anchor_clamp_out_of_bounds_matrix,
              "IME 锚点越界钳制：上方实况 / 负 x 实况 / 极小视口负上限", {
    struct Case {
        core::Rect in;
        float viewportW;
        float viewportH;
        float expectX;
        float expectY;
    };
    const Case cases[] = {
        {{490.2f, -1170.9f, 2.0f, 26.0f}, 2166.0f, 1354.0f, 490.2f, 0.0f},
        // 越过底缘：钳到 视口-高度（锚线 y+height 不超底边）
        {{100.0f, 2000.0f, 10.0f, 23.0f}, 2166.0f, 1354.0f, 100.0f, 1331.0f},
        // 越过右缘：钳到 视口-宽度
        {{2500.0f, 100.0f, 10.6f, 23.0f}, 2166.0f, 1354.0f, 2155.4f, 100.0f},
        {{-30.0f, 50.0f, 2.0f, 22.8f}, 2166.0f, 1354.0f, 0.0f, 50.0f},
        {{-5.0f, -5.0f, 30.0f, 40.0f}, 10.0f, 10.0f, 0.0f, 0.0f},
    };
    bool ok = true;   // 与原四段各自 `return closeTo && closeTo` 同形态：不引入断言调用
    for (const Case& c : cases) {
        const core::Rect out =
            core::dsl::clampImeRectToViewport(c.in, c.viewportW, c.viewportH);
        ok = ok && closeTo(out.x, c.expectX) && closeTo(out.y, c.expectY);
    }
    return ok;
})

// 全链形态：聚焦元素 frame(200,84)（侧栏偏移+终端工具栏，trace 实况）×DPI 后
// 原样通过；同一元素被滚动变换推出视口 → 钳回。钉「变换后必须再钳」的调用序。
REGISTER_TEST(ime_anchor_chain_transform_then_clamp,
              "imeCursorPixelRect 变换后钳制：视口内通过、滚出视口钳回顶边", {
    core::dsl::Element element;
    element.frame = {200.0f, 84.0f, 1000.0f, 800.0f};
    element.imeRect = {222.6f, 0.0f, 7.8f, 17.0f};
    const float dpi = 1.354f;
    const core::TransformMatrix identity{};
    const core::Rect visible =
        core::dsl::clampImeRectToViewport(
            core::dsl::imeCursorPixelRect(element, dpi, identity), 2166.0f, 1354.0f);
    if (!closeTo(visible.x, 572.2f) || !closeTo(visible.y, 113.74f)) return false;
    core::Transform scroll;
    scroll.translate.y = -1000.0f;  // 内容上滚：光标整体推出视口上方
    const core::TransformMatrix matrix = core::dsl::matrixForTransform(
        core::dsl::toPixelRect(element.frame, dpi),
        core::dsl::scaleTransform(scroll, dpi));
    const core::Rect scrolled =
        core::dsl::clampImeRectToViewport(
            core::dsl::imeCursorPixelRect(element, dpi, matrix), 2166.0f, 1354.0f);
    return closeTo(scrolled.y, 0.0f) && closeTo(scrolled.x, visible.x);
})

#if defined(_WIN32)
// 防的事故：CANDIDATEFORM.dwStyle 被改回 CFS_EXCLUDE|CFS_CANDIDATEPOS 组合
// （0x00C0 文档未定义）——微软拼音 TSF 路径整条丢弃 FORM，窗口化下候选框钉
// 左上角、最大化被客户区原点 (0,0) 掩盖；或被改成 CFS_CANDIDATEPOS 丢掉排除区。
// dwStyle 是互斥单选：改回组合或换值必红。
REGISTER_TEST(ime_candidate_style_single_choice,
              "候选窗风格必须是 CFS_EXCLUDE 单选，禁与 CFS_CANDIDATEPOS 组合", {
    const DWORD style = eui_ime_candidate_style();
    return style == CFS_EXCLUDE && (style & CFS_CANDIDATEPOS) == 0;
})

// 防的事故：WM_IME_SETCONTEXT 原样透传 ISC_SHOWUICOMPOSITIONWINDOW → 系统
// 组合窗与自绘组合串双通道并存；或清过头把 ISC_SHOWUIALLCANDIDATEWINDOW 也
// 清掉 → 传统 IMM32 输入法候选窗直接不显示。激活只清组合窗标志、其余位
// （含候选窗位）必须保留；失活（wParam=0）不得动 lParam。任一违例必红。
REGISTER_TEST(ime_setcontext_clears_showui_flags,
              "SETCONTEXT 激活只清组合窗标志，候选窗位保留；失活原样透传", {
    const LPARAM all = ISC_SHOWUICOMPOSITIONWINDOW | ISC_SHOWUIALLCANDIDATEWINDOW |
                       ISC_SHOWUIGUIDELINE;
    const LPARAM cleared = eui_ime_setcontext_lparam(1, all);
    if (cleared != (ISC_SHOWUIALLCANDIDATEWINDOW | ISC_SHOWUIGUIDELINE)) return false;
    return eui_ime_setcontext_lparam(0, all) == all;
})
#endif
