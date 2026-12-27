#include "core/logo_collapse_anim.h"
#include <algorithm>
#include <cmath>
namespace core::logo_collapse {
namespace {
double clamp01(double v) { return std::clamp(v, 0.0, 1.0); }
// 展开类触发（logo 稳态）：用户表达「要回来」；InWindowPress 是拖动/按压
bool isExpandTrigger(Trigger t) {
    return t == Trigger::DoubleClick || t == Trigger::ExternalActivate ||
           t == Trigger::ShowRequest || t == Trigger::MinimizeRequest;
}
// 动画期可挂起的反向「显示」请求：不含双击——F-01/F-04 规定动画期双击一律忽略
//（三连击第三击 / 展开中再双击）；D7 挂起只覆盖外部显示入口
bool isDeferrableShowRequest(Trigger t) {
    return t == Trigger::ExternalActivate || t == Trigger::ShowRequest ||
           t == Trigger::MinimizeRequest;
}
} // namespace
double ease(double t) { const double u = 1.0 - clamp01(t); return 1.0 - u * u * u; }
double lerp(double a, double b, double t) { return a + (b - a) * t; }
Rect lerpRect(const Rect& a, const Rect& b, double e) {
    return Rect{lerp(a.x, b.x, e), lerp(a.y, b.y, e), lerp(a.w, b.w, e), lerp(a.h, b.h, e)};
}
bool contains(const Rect& r, const Point& p) {
    return p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h;
}
Rect squareAround(const Point& c, double side) { return Rect{c.x - side * 0.5, c.y - side * 0.5, side, side}; }
Point collapseAnchor(const Point& liveWindowPos, const Rect& tile, double scale) {
    return Point{liveWindowPos.x + (tile.x + tile.w * 0.5) * scale,
                 liveWindowPos.y + (tile.y + tile.h * 0.5) * scale};
}
Point dragTarget(const Point& windowPosAtPress, const Point& totalDelta) {
    return Point{windowPosAtPress.x + totalDelta.x, windowPosAtPress.y + totalDelta.y};
}

Rect expandStartRect(const Point& p, double w, double h, double u) {
    return Rect{p.x, p.y, w * u, h * u};
}
bool platePress(Animator& animator, DoubleClick& clicks, const Point& physical, double scale,
                double nowMs) {
    if (animator.state() != State::Logo) return false;
    const double s = scale > 0.0 ? scale : 1.0;
    if (!clicks.click(Point{physical.x / s, physical.y / s}, nowMs)) return false;
    return animator.request(Trigger::DoubleClick) == Action::Expand;
}
bool plateDrag(Animator& animator, DoubleClick& clicks, const Point& totalDelta, double scale) {
    if (animator.state() != State::Logo) return false;
    const double s = scale > 0.0 ? scale : 1.0;
    if (std::hypot(totalDelta.x, totalDelta.y) <= kClickSlop * s) return false;
    clicks.cancel();
    return true;
}
double PressScale::press() {
    pressed_ = true;
    return scale();
}
double PressScale::release() {
    if (pressed_) {
        pressed_ = false;
        elapsedMs_ = 0.0;
    }
    return scale();
}
double PressScale::advance(double dtMs) {
    if (!pressed_ && elapsedMs_ < kPressReboundMs)
        elapsedMs_ = std::min(kPressReboundMs, elapsedMs_ + std::max(0.0, dtMs));
    return scale();
}
double PressScale::scale() const {
    return pressed_ ? kPressScale : lerp(kPressScale, 1.0, ease(elapsedMs_ / kPressReboundMs));
}
// 工作区无效时不平移（保全原位）；工作区小于窗口时 pin 左上角
Rect clampInto(const Rect& r, const core::window_layout::WorkArea& a) {
    if (a.width <= 0 || a.height <= 0) return r;
    const double maxX = static_cast<double>(a.x + a.width) - r.w;
    const double maxY = static_cast<double>(a.y + a.height) - r.h;
    Rect out = r;
    out.x = maxX < a.x ? a.x : std::clamp(r.x, static_cast<double>(a.x), maxX);
    out.y = maxY < a.y ? a.y : std::clamp(r.y, static_cast<double>(a.y), maxY);
    return out;
}
// 过渡 logo：中心钉死在收起态窗中心（logoWindow 的屏幕中心），按当前窗矩形换回
// 逻辑坐标后居中摆放；边长恒定、与动画进度无关。契约（含义/前提）见头文件声明。
Rect transitionLogoRect(const Rect& currentWindow, const Rect& logoWindow,
                        double unitsPerLogical) {
    // logoWindow 为空 = 尚未收起过（无锚点）：退回现窗心
    const Point center =
        logoWindow.w > 0.0 && logoWindow.h > 0.0
            ? Point{logoWindow.x + logoWindow.w * 0.5, logoWindow.y + logoWindow.h * 0.5}
            : Point{currentWindow.x + currentWindow.w * 0.5, currentWindow.y + currentWindow.h * 0.5};
    const double lx = (center.x - currentWindow.x) / unitsPerLogical;
    const double ly = (center.y - currentWindow.y) / unitsPerLogical;
    return Rect{lx - kLogoTile * 0.5, ly - kLogoTile * 0.5, kLogoTile, kLogoTile};
}
double contentOpacity(State s, double ms) {
    if (s == State::Logo) return 0.0;
    if (s == State::Collapsing) return 1.0 - clamp01(ms / kFadeMs);
    return s == State::Expanding ? clamp01((ms - kFadeMs) / kFadeMs) : 1.0;
}
LedgerFrame ledgerFrame(State s, const RestoreSnapshot& f, double w, double h, bool maxed) {
    // 坍缩态窗口只有 72，写进账本会毁掉「记住窗体大小」
    if (s != State::Expanded)
        return LedgerFrame{f.frozenLogicalWidth, f.frozenLogicalHeight, f.maximized};
    return LedgerFrame{w, h, maxed};
}
Action classify(State s, Trigger t) {
    if (s == State::Expanded) return t == Trigger::DoubleClick ? Action::Collapse : Action::None;
    if (s == State::Logo) return isExpandTrigger(t) ? Action::Expand : Action::None;
    // D7：反向显示请求挂一条、坍缩落位后接上；同向（双击）与其余忽略
    if (s == State::Collapsing) return isDeferrableShowRequest(t) ? Action::DeferExpand : Action::None;
    // 展开中一切请求忽略，否则抖动回坍缩
    return Action::None;
}
double Animator::progress() const {
    if (state_ == State::Expanded) return 0.0;
    if (state_ == State::Logo) return 1.0;
    const double e = ease(elapsed_ / kAnimMs);
    return state_ == State::Collapsing ? e : 1.0 - e;
}
Action Animator::request(Trigger t) {
    const Action a = classify(state_, t);
    if (a == Action::DeferExpand) {
        pendingExpand_ = true;
    } else if (a != Action::None) {
        pendingExpand_ = false;
        state_ = a == Action::Collapse ? State::Collapsing : State::Expanding;
        elapsed_ = 0.0;
    }
    return a;
}
Step Animator::advance(double dt) {
    if (!animating()) return Step::Idle;
    if (dt > 0.0) elapsed_ += dt;
    if (elapsed_ < kAnimMs) return Step::Running;
    elapsed_ = 0.0;
    if (state_ == State::Expanding) {
        state_ = State::Expanded;
        return Step::EnteredExpanded;
    }
    state_ = State::Logo;
    // 立即反转：窗口已在 R1，progress 从 1 连续降到 0
    if (pendingExpand_) {
        state_ = State::Expanding;
        pendingExpand_ = false;
    }
    return Step::EnteredLogo;
}
bool DoubleClick::click(const Point& at, double now) {
    if (armed_) {
        const double dx = at.x - last_.x, dy = at.y - last_.y, dt = now - lastMs_;
        if (dt >= 0.0 && dt <= intervalMs_ && std::sqrt(dx * dx + dy * dy) <= slopPx_) {
            cancel();
            return true;
        }
    }
    armed_ = true;
    last_ = at;
    lastMs_ = now;
    return false;
}
void DoubleClick::cancel() { armed_ = false; last_ = Point{}; lastMs_ = 0.0; }
} // namespace core::logo_collapse
