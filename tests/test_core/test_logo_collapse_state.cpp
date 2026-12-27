// need#541 logo 坍缩态纯逻辑契约：触发×状态矩阵（含 D7 更正「反向请求挂起一条、
// 同向忽略」）、I1 几何不变量、过渡 logo 恒定尺寸/钉位、双击阈值与超时、激活归类、
// R1 clamp、退出账本取冻结尺寸。删掉任一分支或写坏边界时以下用例必红。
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

bool nearEq(double a, double b) { return std::fabs(a - b) <= 1e-6; }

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
    DOCTEST_CHECK(nearEq(a.progress(), core::logo_collapse::ease(239.0 / 240.0)));
    DOCTEST_CHECK(a.advance(1.0) == Step::EnteredLogo);
    // 末帧不停留 Logo：直接进 Expanding 且进度连续为 1
    DOCTEST_CHECK(a.state() == State::Expanding);
    DOCTEST_CHECK(!a.pendingExpand());
    DOCTEST_CHECK(nearEq(a.progress(), 1.0));
    DOCTEST_CHECK(a.advance(120.0) == Step::Running);
    DOCTEST_CHECK(nearEq(a.progress(), 1.0 - core::logo_collapse::ease(0.5)));
    DOCTEST_CHECK(a.advance(120.0) == Step::EnteredExpanded);
    return a.state() == State::Expanded && !a.animating();
})

REGISTER_TEST(logo_progress_endpoints, "progress：Expanded=0 / Logo=1 / 反向两端连续", {
    Animator a;
    DOCTEST_CHECK(nearEq(a.progress(), 0.0));
    a.request(Trigger::DoubleClick);
    DOCTEST_CHECK(nearEq(a.progress(), 0.0));
    a.advance(240.0);
    DOCTEST_CHECK(nearEq(a.progress(), 1.0));
    a.request(Trigger::DoubleClick);
    a.advance(240.0);
    return nearEq(a.progress(), 0.0);
})

REGISTER_TEST(logo_ease_shape, "ease：1−(1−t)³，端点 0/1，输入钳制", {
    DOCTEST_CHECK(nearEq(core::logo_collapse::ease(0.0), 0.0));
    DOCTEST_CHECK(nearEq(core::logo_collapse::ease(1.0), 1.0));
    DOCTEST_CHECK(nearEq(core::logo_collapse::ease(0.5), 0.875));
    DOCTEST_CHECK(nearEq(core::logo_collapse::ease(-3.0), 0.0));
    return nearEq(core::logo_collapse::ease(4.0), 1.0);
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

REGISTER_TEST(logo_transition_size_constant, "过渡 logo：边长恒 36，与动画进度/窗矩形无关", {
    const Rect logo{500.0, 400.0, 72.0, 72.0};
    const Rect start{120.0, 80.0, 1000.0, 640.0};
    for (int i = 0; i <= 4; ++i) {
        const Rect cur = core::logo_collapse::lerpRect(start, logo, i / 4.0);
        const Rect r = core::logo_collapse::transitionLogoRect(cur, logo, 1.0);
        DOCTEST_CHECK(nearEq(r.w, core::logo_collapse::kLogoTile));
        DOCTEST_CHECK(nearEq(r.h, core::logo_collapse::kLogoTile));
    }
    return true;
})

REGISTER_TEST(logo_transition_center_pinned, "过渡 logo：中心钉在收起态窗中心，展开各进度点不漂移", {
    // logo 态窗 48×48（kLogoWindow）→ 中心 = 窗位 + 24
    const Rect logo{500.0, 400.0, core::logo_collapse::kLogoWindow, core::logo_collapse::kLogoWindow};
    const Rect start{120.0, 80.0, 1000.0, 640.0};
    const double centerX = logo.x + logo.w * 0.5, centerY = logo.y + logo.h * 0.5;
    for (int i = 0; i <= 4; ++i) {
        const Rect cur = core::logo_collapse::lerpRect(start, logo, i / 4.0);
        const Rect r = core::logo_collapse::transitionLogoRect(cur, logo, 1.0);
        DOCTEST_CHECK(nearEq(cur.x + r.x + r.w * 0.5, centerX));
        DOCTEST_CHECK(nearEq(cur.y + r.y + r.h * 0.5, centerY));
    }
    // 收起态与 48 窗窗心重合：36 居中 = 6 留白（双钉：规格 6 与常量差）
    const Rect s0 = core::logo_collapse::transitionLogoRect(logo, logo, 1.0);
    const double pad = (core::logo_collapse::kLogoWindow - core::logo_collapse::kLogoTile) * 0.5;
    DOCTEST_CHECK(nearEq(pad, 6.0));
    DOCTEST_CHECK(nearEq(s0.x, pad));
    DOCTEST_CHECK(nearEq(s0.y, pad));
    DOCTEST_CHECK(s0.x + s0.w <= logo.w && s0.y + s0.h <= logo.h);
    return true;
})

REGISTER_TEST(logo_transition_units_scale, "过渡 logo：单位比 u=2 时窗内偏移折回逻辑", {
    const Rect win2{100.0, 50.0, 2048.0, 1280.0};
    const Rect logo2{300.0, 200.0, 144.0, 144.0};  // 中心 (372,272)
    const Rect r2 = core::logo_collapse::transitionLogoRect(win2, logo2, 2.0);
    DOCTEST_CHECK(nearEq(r2.x, (372.0 - 100.0) / 2.0 - core::logo_collapse::kLogoTile * 0.5));
    DOCTEST_CHECK(nearEq(r2.y, (272.0 - 50.0) / 2.0 - core::logo_collapse::kLogoTile * 0.5));
    return nearEq(r2.w, core::logo_collapse::kLogoTile);
})

REGISTER_TEST(logo_transition_no_anchor_fallback, "过渡 logo：未收起过（无锚）回退现窗心", {
    const Rect start{120.0, 80.0, 1000.0, 640.0};
    const Rect r = core::logo_collapse::transitionLogoRect(start, {}, 1.0);
    DOCTEST_CHECK(nearEq(start.x + r.x + r.w * 0.5, start.x + start.w * 0.5));
    return nearEq(start.y + r.y + r.h * 0.5, start.y + start.h * 0.5);
})

REGISTER_TEST(logo_clamp_into_workarea, "clamp：越界整体平移入工作区，未越界不动", {
    using core::window_layout::WorkArea;
    const WorkArea wa{0, 0, 1920, 1080};
    const Rect right = core::logo_collapse::squareAround({1910.0, 100.0}, 72.0);
    const Rect c = core::logo_collapse::clampInto(right, wa);
    DOCTEST_CHECK(nearEq(c.x, 1920.0 - 72.0));
    DOCTEST_CHECK(nearEq(c.y, right.y));
    DOCTEST_CHECK(nearEq(c.w, 72.0));
    const Rect inside{500.0, 500.0, 72.0, 72.0};
    DOCTEST_CHECK(nearEq(core::logo_collapse::clampInto(inside, wa).x, 500.0));
    const Rect above = core::logo_collapse::squareAround({300.0, -40.0}, 72.0);
    DOCTEST_CHECK(nearEq(core::logo_collapse::clampInto(above, wa).y, 0.0));
    // 工作区无效 → 原样返回（fail-open，不把窗甩到原点）
    const WorkArea none{0, 0, 0, 0};
    return nearEq(core::logo_collapse::clampInto(right, none).x, right.x);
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
    DOCTEST_CHECK(nearEq(contentOpacity(State::Expanded, 0.0), 1.0));
    DOCTEST_CHECK(nearEq(contentOpacity(State::Collapsing, 0.0), 1.0));
    DOCTEST_CHECK(nearEq(contentOpacity(State::Collapsing, 60.0), 0.5));
    DOCTEST_CHECK(nearEq(contentOpacity(State::Collapsing, 200.0), 0.0));
    DOCTEST_CHECK(nearEq(contentOpacity(State::Logo, 0.0), 0.0));
    DOCTEST_CHECK(nearEq(contentOpacity(State::Expanding, 100.0), 0.0));
    DOCTEST_CHECK(nearEq(contentOpacity(State::Expanding, 180.0), 0.5));
    return nearEq(contentOpacity(State::Expanding, 240.0), 1.0);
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
        DOCTEST_CHECK(nearEq(f.width, 1200.0));
        DOCTEST_CHECK(nearEq(f.height, 800.0));
        DOCTEST_CHECK(f.maximized);
    }
    const auto live = core::logo_collapse::ledgerFrame(State::Expanded, frozen, 1100.0, 700.0, false);
    return nearEq(live.width, 1100.0) && nearEq(live.height, 700.0) && !live.maximized;
})

REGISTER_TEST(logo_plate_press_double_click_expands, "plate 按下：物理折逻辑双击计数，Logo 稳态成立→Expand，动画期不武装", {
    using core::logo_collapse::DoubleClick;
    using core::logo_collapse::platePress;
    Animator a = atState(State::Logo);
    DoubleClick dc(500.0, 4.0);
    // 135% 缩放：物理位移 4.05px 折逻辑 3.16 ≤ 4 → 第二击成立并展开
    DOCTEST_CHECK_FALSE(platePress(a, dc, Point{135.0, 135.0}, 1.35, 0.0));
    DOCTEST_CHECK(a.state() == State::Logo);
    DOCTEST_CHECK(platePress(a, dc, Point{139.05, 136.35}, 1.35, 300.0));
    DOCTEST_CHECK(a.state() == State::Expanding);
    // 动画期不武装：Collapsing 结束后首击不得与残留半程凑成双击
    Animator b = atState(State::Collapsing);
    DoubleClick dc2(500.0, 4.0);
    DOCTEST_CHECK_FALSE(platePress(b, dc2, Point{100.0, 100.0}, 1.0, 0.0));
    b.advance(core::logo_collapse::kAnimMs);
    DOCTEST_CHECK_FALSE(platePress(b, dc2, Point{100.0, 100.0}, 1.0, 100.0));
    DOCTEST_CHECK(b.state() == State::Logo);
    // scale 非法兜底 1.0：同点第二击仍成立
    Animator c = atState(State::Logo);
    DoubleClick dc3(500.0, 4.0);
    DOCTEST_CHECK_FALSE(platePress(c, dc3, Point{10.0, 10.0}, 0.0, 0.0));
    return platePress(c, dc3, Point{10.0, 10.0}, 0.0, 100.0);
})

// call-site 守卫 gap：startAnimation 取活窗位置（非快照 rect）无头不可达（需真窗
// 句柄），由 SendInput 真窗脚本 D 落点断言钉；本用例只钉锚点纯计算，勿当 call-site 覆盖。
REGISTER_TEST(logo_collapse_anchor_live_not_snapshot, "坍缩锚点=活窗位置+瓦中心×scale（最大化不得拿工作区快照当锚）", {
    const Rect tile{16.0, 48.0, 48.0, 48.0};
    const Point c = core::logo_collapse::collapseAnchor(Point{300.0, 200.0}, tile, 1.25);
    DOCTEST_CHECK(nearEq(c.x, 350.0));  // 300 + (16+24)×1.25
    DOCTEST_CHECK(nearEq(c.y, 290.0));  // 200 + (48+24)×1.25
    // 工作区原点作锚是另一结果：活位置与快照原点不得混淆
    const Point atOrigin = core::logo_collapse::collapseAnchor(Point{0.0, 0.0}, tile, 1.25);
    DOCTEST_CHECK(nearEq(atOrigin.x, 50.0));
    const Rect logo = core::logo_collapse::squareAround(c, core::logo_collapse::kLogoWindow * 1.25);
    return core::logo_collapse::contains(logo, c);
})

REGISTER_TEST(logo_drag_target_total_delta, "拖动移窗：目标=按下时窗位+累计位移（零位移窗不动，符号错必红）", {
    const Point t = core::logo_collapse::dragTarget(Point{200.0, 100.0}, Point{40.0, -30.0});
    DOCTEST_CHECK(nearEq(t.x, 240.0));
    DOCTEST_CHECK(nearEq(t.y, 70.0));
    // 手未动（累计位移 0）→ 窗不得抖动
    const Point still = core::logo_collapse::dragTarget(Point{200.0, 100.0}, Point{0.0, 0.0});
    return nearEq(still.x, 200.0) && nearEq(still.y, 100.0);
})

REGISTER_TEST(logo_plate_drag_slop_guard, "plate 拖动：微抖动≤slop 不 cancel 双击半程，超 slop 才 cancel+移窗（仅 Logo 态）", {
    using core::logo_collapse::DoubleClick;
    using core::logo_collapse::plateDrag;
    using core::logo_collapse::platePress;
    Animator a = atState(State::Logo);
    DoubleClick dc(500.0, 4.0);
    DOCTEST_CHECK_FALSE(platePress(a, dc, Point{100.0, 100.0}, 1.0, 0.0));  // 首击武装
    // 微抖动（hypot 2.24 ≤ 4）：不 engage，半程保留 → 第二击仍成双击
    DOCTEST_CHECK_FALSE(plateDrag(a, dc, Point{2.0, 1.0}, 1.0));
    DOCTEST_CHECK(platePress(a, dc, Point{101.0, 100.0}, 1.0, 300.0));
    DOCTEST_CHECK(a.state() == State::Expanding);
    // 超 slop（5 > 4）：engage 并清半程 → 下一击重新武装而非立即双击
    Animator b = atState(State::Logo);
    DoubleClick dc2(500.0, 4.0);
    DOCTEST_CHECK_FALSE(platePress(b, dc2, Point{50.0, 50.0}, 1.0, 0.0));
    DOCTEST_CHECK(plateDrag(b, dc2, Point{5.0, 0.0}, 1.0));
    DOCTEST_CHECK_FALSE(platePress(b, dc2, Point{50.0, 50.0}, 1.0, 100.0));
    DOCTEST_CHECK(b.state() == State::Logo);
    // 135% 缩放阈值随 scale：物理 5 ≤ 4×1.35=5.4 不 engage，5.5 才 engage
    Animator c = atState(State::Logo);
    DoubleClick dc3(500.0, 4.0);
    DOCTEST_CHECK_FALSE(plateDrag(c, dc3, Point{5.0, 0.0}, 1.35));
    DOCTEST_CHECK(plateDrag(c, dc3, Point{5.5, 0.0}, 1.35));
    // 动画期不 engage
    Animator d = atState(State::Collapsing);
    DoubleClick dc4(500.0, 4.0);
    return !plateDrag(d, dc4, Point{100.0, 100.0}, 1.0);
})

// bug#562：展开目标 = 活窗位置 + 逻辑尺寸×单位比；稳态窗被拖走后不得沿用收起前原锚。
// 覆盖「拖动后展开起步矩形 = 当前窗矩形」——旧实现直接用 g_logoRect（收起前原值）必红。
REGISTER_TEST(logo_expand_target_anchors_live_window, "展开目标：重锚到活窗位置+逻辑尺寸×单位比", {
    const Point live{400.0, 120.0};
    const Rect t = core::logo_collapse::expandStartRect(live, 1200.0, 800.0, 1.0);
    DOCTEST_CHECK(nearEq(t.x, 400.0));
    DOCTEST_CHECK(nearEq(t.y, 120.0));
    DOCTEST_CHECK(nearEq(t.w, 1200.0));
    DOCTEST_CHECK(nearEq(t.h, 800.0));
    // 125% DPI：尺寸按单位比放大，位置不缩放
    const Rect d = core::logo_collapse::expandStartRect(live, 1200.0, 800.0, 1.25);
    DOCTEST_CHECK(nearEq(d.x, 400.0));
    DOCTEST_CHECK(nearEq(d.w, 1500.0));
    DOCTEST_CHECK(nearEq(d.h, 1000.0));
    return true;
})

// bug#10：坍缩→Logo→「显示主窗口」(ShowRequest) 恢复→展开完，状态必须回 Expanded；
// 标题栏显隐唯一开关 = logoSteady()（app_titlebar/drawTitlebar 用 state==Logo 判退场），
// 恢复后（含 Expanding 期）恒不得回 Logo，否则标题栏行整行消失。
REGISTER_TEST(logo_restore_show_request_keeps_titlebar_visible, "恢复：ShowRequest 展开完状态 Expanded，标题栏恒显示", {
    Animator a = atState(State::Logo);
    DOCTEST_CHECK(a.request(Trigger::ShowRequest) == Action::Expand);
    DOCTEST_CHECK(a.state() == State::Expanding);
    DOCTEST_CHECK(a.state() != State::Logo);   // Expanding 期标题栏即恢复显示
    DOCTEST_CHECK(a.advance(120.0) == Step::Running);
    DOCTEST_CHECK(a.advance(120.0) == Step::EnteredExpanded);
    DOCTEST_CHECK(a.state() == State::Expanded);
    DOCTEST_CHECK_FALSE(a.animating());
    // 恢复后拖动期的 ExternalActivate 不得触发再次收起/丢失标题栏
    DOCTEST_CHECK(a.request(Trigger::ExternalActivate) == Action::None);
    return a.state() == State::Expanded;
})

// 设计 §5 稳态·按压：按住 ×0.96，松手 150ms ease-out 回弹，终值 1.0。
REGISTER_TEST(logo_press_scale_rebound, "按压尺度：按下×0.96，松手 150ms ease-out 回 1.0", {
    using core::logo_collapse::PressScale;
    PressScale p;
    DOCTEST_CHECK(nearEq(p.scale(), 1.0));
    DOCTEST_CHECK(!p.animating());
    DOCTEST_CHECK(nearEq(p.press(), core::logo_collapse::kPressScale));
    // 按住不放：advance 不回弹，尺度恒 0.96
    DOCTEST_CHECK(nearEq(p.advance(500.0), 0.96));
    DOCTEST_CHECK(!p.animating());
    DOCTEST_CHECK(nearEq(p.release(), 0.96));
    DOCTEST_CHECK(p.animating());
    // 回弹中点 t=0.5：ease(0.5)=0.875 → 0.96 + 0.04×0.875
    DOCTEST_CHECK(nearEq(p.advance(75.0), 0.96 + 0.04 * 0.875));
    DOCTEST_CHECK(p.animating());
    DOCTEST_CHECK(nearEq(p.advance(75.0), 1.0));
    DOCTEST_CHECK(!p.animating());
    DOCTEST_CHECK(nearEq(p.advance(999.0), 1.0));  // 终值钳死 1.0
    // 非按下态重复释放幂等：不得重启回弹
    DOCTEST_CHECK(nearEq(p.release(), 1.0));
    // 回弹中途再按下：立即回 0.96，松手重新走 150ms
    PressScale q;
    q.press();
    q.release();
    DOCTEST_CHECK(nearEq(q.advance(75.0), 0.96 + 0.04 * 0.875));
    DOCTEST_CHECK(nearEq(q.press(), 0.96));
    DOCTEST_CHECK(nearEq(q.release(), 0.96));
    return nearEq(q.advance(150.0), 1.0);
})

// 按压回弹→展开衔接：双击展开始终走既有 240ms 链路，回弹独立 150ms 回 1.0。
REGISTER_TEST(logo_press_scale_expand_chain, "按压回弹衔接展开：双击展开 240ms 不回归，回弹 150ms 先归 1.0", {
    using core::logo_collapse::DoubleClick;
    using core::logo_collapse::PressScale;
    using core::logo_collapse::platePress;
    Animator a = atState(State::Logo);
    DoubleClick dc(500.0, 4.0);
    PressScale p;
    // 第一击按下/抬起（0ms 武装双击半程），回弹完成
    p.press();
    DOCTEST_CHECK_FALSE(platePress(a, dc, Point{100.0, 100.0}, 1.0, 0.0));
    p.release();
    p.advance(300.0);
    // 第二击：按下 0.96 → 双击成立展开；松手起回弹，两条动画并行
    p.press();
    DOCTEST_CHECK(platePress(a, dc, Point{100.0, 100.0}, 1.0, 300.0));
    DOCTEST_CHECK(a.state() == State::Expanding);
    p.release();
    DOCTEST_CHECK(p.animating());
    DOCTEST_CHECK(nearEq(p.advance(150.0), 1.0));      // 回弹先完成
    DOCTEST_CHECK(a.advance(150.0) == Step::Running);  // 展开仍在进行（未提前结束）
    DOCTEST_CHECK(a.state() == State::Expanding);
    DOCTEST_CHECK(a.advance(90.0) == Step::EnteredExpanded);  // 240ms 终点不回归
    return a.state() == State::Expanded;
})
