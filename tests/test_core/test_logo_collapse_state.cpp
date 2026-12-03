// tests/test_core/test_logo_collapse_state.cpp
// need#541 logo 坍缩态纯逻辑契约：触发×状态矩阵（含 D7 更正「反向请求挂起一条、
// 同向忽略」）、I1/I2 几何不变量、双击阈值与超时、激活归类、R1 clamp、退出账本取
// 冻结尺寸。删掉任一分支或写坏边界时以下用例必红。
#include "doctest.h"
#include "core/logo_collapse_anim.h"

#include <cmath>

namespace {

using core::logo_collapse::Action;
using core::logo_collapse::Animator;
using core::logo_collapse::Point;
using core::logo_collapse::Rect;
using core::logo_collapse::State;
using core::logo_collapse::Step;
using core::logo_collapse::Trigger;

bool near(double a, double b) { return std::fabs(a - b) <= 1e-6; }

// 驱动到指定状态；Logo 态由无挂起的收拢路径产生
Animator atState(State want) {
    Animator a;
    if (want == State::Expanded) return a;
    a.request(Trigger::DoubleClick);
    if (want == State::Collapsing) return a;
    a.advance(core::logo_collapse::kAnimMs);
    if (want == State::Logo) return a;
    a.request(Trigger::DoubleClick);
    return a;
}

} // namespace

REGISTER_TEST(logo_matrix_expanded, "Expanded：仅双击坍缩，其余触发忽略", {
    Animator a;
    DOCTEST_CHECK(a.request(Trigger::DoubleClick) == Action::Collapse);
    DOCTEST_CHECK(a.state() == State::Collapsing);
    for (Trigger t : {Trigger::ExternalActivate, Trigger::InWindowPress,
                      Trigger::ShowRequest, Trigger::MinimizeRequest}) {
        Animator fresh;
        DOCTEST_CHECK(fresh.request(t) == Action::None);
        DOCTEST_CHECK(fresh.state() == State::Expanded);
    }
    return true;
})

REGISTER_TEST(logo_matrix_logo, "Logo：四类展开触发均展开，窗内按下忽略", {
    for (Trigger t : {Trigger::DoubleClick, Trigger::ExternalActivate, Trigger::ShowRequest,
                      Trigger::MinimizeRequest}) {
        Animator a = atState(State::Logo);
        DOCTEST_CHECK(a.request(t) == Action::Expand);
        DOCTEST_CHECK(a.state() == State::Expanding);
        DOCTEST_CHECK(a.animating());
    }
    Animator p = atState(State::Logo);
    DOCTEST_CHECK(p.request(Trigger::InWindowPress) == Action::None);
    return p.state() == State::Logo;
})

REGISTER_TEST(logo_matrix_collapsing_d7, "Collapsing：反向请求挂起一条，同向/重复忽略", {
    Animator a = atState(State::Collapsing);
    DOCTEST_CHECK(a.request(Trigger::ShowRequest) == Action::DeferExpand);
    DOCTEST_CHECK(a.pendingExpand());
    DOCTEST_CHECK(a.request(Trigger::ExternalActivate) == Action::DeferExpand);
    DOCTEST_CHECK(a.request(Trigger::MinimizeRequest) == Action::DeferExpand);
    // 同向（再次双击 = 继续收起）忽略，且不得清掉挂起槽
    DOCTEST_CHECK(a.request(Trigger::DoubleClick) == Action::None);
    DOCTEST_CHECK(a.pendingExpand());
    DOCTEST_CHECK(a.state() == State::Collapsing);
    return a.request(Trigger::InWindowPress) == Action::None;
})

REGISTER_TEST(logo_matrix_expanding_ignores_all, "Expanding：一切触发忽略（不回抖）", {
    Animator a = atState(State::Expanding);
    for (Trigger t : {Trigger::DoubleClick, Trigger::ExternalActivate, Trigger::InWindowPress,
                      Trigger::ShowRequest, Trigger::MinimizeRequest}) {
        DOCTEST_CHECK(a.request(t) == Action::None);
        DOCTEST_CHECK(a.state() == State::Expanding);
    }
    return true;
})

REGISTER_TEST(logo_d7_pending_runs_after_collapse, "D7：挂起的展开在坍缩末帧立刻接上，无停顿", {
    Animator a;
    a.request(Trigger::DoubleClick);
    a.request(Trigger::ShowRequest);
    DOCTEST_CHECK(a.advance(239.0) == Step::Running);
    DOCTEST_CHECK(near(a.progress(), core::logo_collapse::ease(239.0 / 240.0)));
    DOCTEST_CHECK(a.advance(1.0) == Step::EnteredLogo);
    // 末帧不停留 Logo：直接进 Expanding 且进度连续为 1
    DOCTEST_CHECK(a.state() == State::Expanding);
    DOCTEST_CHECK(!a.pendingExpand());
    DOCTEST_CHECK(near(a.progress(), 1.0));
    DOCTEST_CHECK(a.advance(120.0) == Step::Running);
    DOCTEST_CHECK(near(a.progress(), 1.0 - core::logo_collapse::ease(0.5)));
    DOCTEST_CHECK(a.advance(120.0) == Step::EnteredExpanded);
    return a.state() == State::Expanded && !a.animating();
})

REGISTER_TEST(logo_progress_endpoints, "progress：Expanded=0 / Logo=1 / 反向两端连续", {
    Animator a;
    DOCTEST_CHECK(near(a.progress(), 0.0));
    a.request(Trigger::DoubleClick);
    DOCTEST_CHECK(near(a.progress(), 0.0));
    a.advance(240.0);
    DOCTEST_CHECK(near(a.progress(), 1.0));
    a.request(Trigger::DoubleClick);
    a.advance(240.0);
    return near(a.progress(), 0.0);
})

REGISTER_TEST(logo_ease_shape, "ease：1−(1−t)³，端点 0/1，输入钳制", {
    DOCTEST_CHECK(near(core::logo_collapse::ease(0.0), 0.0));
    DOCTEST_CHECK(near(core::logo_collapse::ease(1.0), 1.0));
    DOCTEST_CHECK(near(core::logo_collapse::ease(0.5), 0.875));
    DOCTEST_CHECK(near(core::logo_collapse::ease(-3.0), 0.0));
    return near(core::logo_collapse::ease(4.0), 1.0);
})

REGISTER_TEST(logo_i1_center_always_inside, "I1：任意 t 下 logo 中心都在窗口矩形内", {
    const Rect r0{120.0, 80.0, 1000.0, 640.0};
    const Point c{236.0, 164.0};  // 折叠态侧栏瓦中心（x=窗口左缘+36）
    const Rect r1 = core::logo_collapse::squareAround(c, core::logo_collapse::kLogoWindow);
    for (int i = 0; i <= 20; ++i) {
        const double e = core::logo_collapse::ease(i / 20.0);
        const Rect cur = core::logo_collapse::lerpRect(r0, r1, e);
        DOCTEST_CHECK(core::logo_collapse::contains(cur, c));
        DOCTEST_CHECK(cur.w > 0.0 && cur.h > 0.0);
    }
    return true;
})

REGISTER_TEST(logo_i2_margin_always_positive, "I2：logo 边长与窗口同用一条 e，边距恒正", {
    for (int i = 0; i <= 40; ++i) {
        const double e = i / 40.0;
        const double w = core::logo_collapse::lerp(1000.0, core::logo_collapse::kLogoWindow, e);
        const double h = core::logo_collapse::lerp(640.0, core::logo_collapse::kLogoWindow, e);
        const double s = core::logo_collapse::lerp(92.4, core::logo_collapse::kLogoTile, e);
        DOCTEST_CHECK((w - s) / 2.0 > 0.0);
        DOCTEST_CHECK((h - s) / 2.0 > 0.0);
    }
    return near((core::logo_collapse::kLogoWindow - core::logo_collapse::kLogoTile) / 2.0, 12.0);
})

REGISTER_TEST(logo_clamp_into_workarea, "clamp：越界整体平移入工作区，未越界不动", {
    using core::window_layout::WorkArea;
    const WorkArea wa{0, 0, 1920, 1080};
    const Rect right = core::logo_collapse::squareAround({1910.0, 100.0}, 72.0);
    const Rect c = core::logo_collapse::clampInto(right, wa);
    DOCTEST_CHECK(near(c.x, 1920.0 - 72.0));
    DOCTEST_CHECK(near(c.y, right.y));
    DOCTEST_CHECK(near(c.w, 72.0));
    const Rect inside{500.0, 500.0, 72.0, 72.0};
    DOCTEST_CHECK(near(core::logo_collapse::clampInto(inside, wa).x, 500.0));
    const Rect above = core::logo_collapse::squareAround({300.0, -40.0}, 72.0);
    DOCTEST_CHECK(near(core::logo_collapse::clampInto(above, wa).y, 0.0));
    // 工作区无效 → 原样返回（fail-open，不把窗甩到原点）
    const WorkArea none{0, 0, 0, 0};
    return near(core::logo_collapse::clampInto(right, none).x, right.x);
})

REGISTER_TEST(logo_double_click_thresholds, "双击：间隔与位移阈值内成立，超限重新计数", {
    core::logo_collapse::DoubleClick dc(500.0, 4.0);
    DOCTEST_CHECK_FALSE(dc.click(Point{100.0, 100.0}, 0.0));
    DOCTEST_CHECK(dc.click(Point{103.0, 101.0}, 400.0));        // 位移 3.16 ≤ 4、间隔 400
    DOCTEST_CHECK_FALSE(dc.click(Point{100.0, 100.0}, 450.0));  // 成立后重新计数
    DOCTEST_CHECK(dc.click(Point{100.0, 100.0}, 900.0));        // 间隔 450 内同点成立
    core::logo_collapse::DoubleClick slop(500.0, 4.0);
    DOCTEST_CHECK_FALSE(slop.click(Point{0.0, 0.0}, 0.0));
    DOCTEST_CHECK_FALSE(slop.click(Point{5.0, 0.0}, 10.0));  // 位移 5 > 4
    DOCTEST_CHECK(slop.click(Point{5.0, 0.0}, 100.0));       // 以新点重新武装
    core::logo_collapse::DoubleClick timeout(500.0, 4.0);
    DOCTEST_CHECK_FALSE(timeout.click(Point{0.0, 0.0}, 0.0));
    DOCTEST_CHECK_FALSE(timeout.click(Point{0.0, 0.0}, 501.0));  // 501 > 500 超时
    return timeout.click(Point{0.0, 0.0}, 600.0);                // 重新武装后成立
})

REGISTER_TEST(logo_double_click_cancel_on_drag, "双击：判为拖动后 cancel 清前半程", {
    core::logo_collapse::DoubleClick dc(500.0, 4.0);
    DOCTEST_CHECK_FALSE(dc.click(Point{10.0, 10.0}, 0.0));
    dc.cancel();
    return !dc.click(Point{10.0, 10.0}, 100.0);
})

REGISTER_TEST(logo_content_opacity_timeline, "内容淡出/淡入：坍缩 120ms 归零，展开 120ms 后起亮", {
    using core::logo_collapse::contentOpacity;
    DOCTEST_CHECK(near(contentOpacity(State::Expanded, 0.0), 1.0));
    DOCTEST_CHECK(near(contentOpacity(State::Collapsing, 0.0), 1.0));
    DOCTEST_CHECK(near(contentOpacity(State::Collapsing, 60.0), 0.5));
    DOCTEST_CHECK(near(contentOpacity(State::Collapsing, 200.0), 0.0));
    DOCTEST_CHECK(near(contentOpacity(State::Logo, 0.0), 0.0));
    DOCTEST_CHECK(near(contentOpacity(State::Expanding, 100.0), 0.0));
    DOCTEST_CHECK(near(contentOpacity(State::Expanding, 180.0), 0.5));
    return near(contentOpacity(State::Expanding, 240.0), 1.0);
})

REGISTER_TEST(logo_ledger_uses_frozen, "账本：logo 态与动画期取冻结尺寸，展开态取实况", {
    core::logo_collapse::RestoreSnapshot frozen{};
    frozen.rect = Rect{100.0, 100.0, 1200.0, 800.0};
    frozen.maximized = true;
    frozen.frozenLogicalWidth = 1200.0;
    frozen.frozenLogicalHeight = 800.0;
    frozen.valid = true;
    for (State s : {State::Collapsing, State::Logo, State::Expanding}) {
        const auto f = core::logo_collapse::ledgerFrame(s, frozen, 72.0, 72.0, false);
        DOCTEST_CHECK(near(f.width, 1200.0));
        DOCTEST_CHECK(near(f.height, 800.0));
        DOCTEST_CHECK(f.maximized);
    }
    const auto live = core::logo_collapse::ledgerFrame(State::Expanded, frozen, 1100.0, 700.0, false);
    return near(live.width, 1100.0) && near(live.height, 700.0) && !live.maximized;
})
