// tests/test_core/test_ime_anchor_clamp.cpp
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
REGISTER_TEST(ime_anchor_clamp_scrolled_above_viewport,
              "IME 锚点滚出视口上方（trace 实况 y=-1170.9）→ 钳到顶边 0", {
    const core::Rect scrolledOut{490.2f, -1170.9f, 2.0f, 26.0f};
    const core::Rect out = core::dsl::clampImeRectToViewport(scrolledOut, 2166.0f, 1354.0f);
    return closeTo(out.x, 490.2f) && closeTo(out.y, 0.0f);
})

REGISTER_TEST(ime_anchor_clamp_below_and_right_edges,
              "IME 锚点越过底/右缘 → 钳到边缘-尺寸（锚线 y+height 不超底边）", {
    const core::Rect below{100.0f, 2000.0f, 10.0f, 23.0f};
    const core::Rect b = core::dsl::clampImeRectToViewport(below, 2166.0f, 1354.0f);
    if (!closeTo(b.y, 1331.0f) || !closeTo(b.x, 100.0f)) return false;
    const core::Rect right{2500.0f, 100.0f, 10.6f, 23.0f};
    const core::Rect r = core::dsl::clampImeRectToViewport(right, 2166.0f, 1354.0f);
    return closeTo(r.x, 2155.4f) && closeTo(r.y, 100.0f);
})

REGISTER_TEST(ime_anchor_clamp_negative_left_edge,
              "IME 锚点负 x（子窗弹层贴左缘，trace session 201 实况）→ 钳到 0", {
    const core::Rect left{-30.0f, 50.0f, 2.0f, 22.8f};
    const core::Rect out = core::dsl::clampImeRectToViewport(left, 2166.0f, 1354.0f);
    return closeTo(out.x, 0.0f) && closeTo(out.y, 50.0f);
})

// 防的事故：极小窗口（视口 < 锚点尺寸）时 max(0, viewport-size) 若写反
// （先减后判）会产生负上限，std::clamp(负上限) = UB/返回负值 → 锚点仍出窗。
REGISTER_TEST(ime_anchor_clamp_degenerate_tiny_viewport,
              "视口小于锚点尺寸 → 落 0，不出负值", {
    const core::Rect big{-5.0f, -5.0f, 30.0f, 40.0f};
    const core::Rect out = core::dsl::clampImeRectToViewport(big, 10.0f, 10.0f);
    return closeTo(out.x, 0.0f) && closeTo(out.y, 0.0f);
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
