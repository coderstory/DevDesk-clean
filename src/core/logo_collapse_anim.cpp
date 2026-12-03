// src/core/logo_collapse_anim.cpp
#include "core/logo_collapse_anim.h"
#include <algorithm>
#include <cmath>
namespace core::logo_collapse {
namespace {
double clamp01(double v) { return std::clamp(v, 0.0, 1.0); }
// 展开类 = 用户表达「要回来」；InWindowPress 是拖动/按压，不构成展开
bool isExpandTrigger(Trigger t) {
    return t == Trigger::DoubleClick || t == Trigger::ExternalActivate ||
           t == Trigger::ShowRequest || t == Trigger::MinimizeRequest;
}
} // namespace
double ease(double t) {
    const double u = 1.0 - clamp01(t);
    return 1.0 - u * u * u;  // 1−(1−t)³
}
double lerp(double a, double b, double t) { return a + (b - a) * t; }
Rect lerpRect(const Rect& a, const Rect& b, double e) {
    return Rect{lerp(a.x, b.x, e), lerp(a.y, b.y, e), lerp(a.w, b.w, e), lerp(a.h, b.h, e)};
}
bool contains(const Rect& r, const Point& p) {
    return p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h;
}
Rect squareAround(const Point& c, double side) {
    return Rect{c.x - side * 0.5, c.y - side * 0.5, side, side};
}
// 工作区无效（平台查询失败）时不平移：保全原位比甩到 (0,0) 更接近用户预期。
// 工作区小于窗口时上界 < 下界（std::clamp 前置条件不成立）→ pin 左上角
Rect clampInto(const Rect& r, const core::window_layout::WorkArea& a) {
    if (a.width <= 0 || a.height <= 0) return r;
    const double maxX = static_cast<double>(a.x + a.width) - r.w;
    const double maxY = static_cast<double>(a.y + a.height) - r.h;
    Rect out = r;
    out.x = maxX < a.x ? a.x : std::clamp(r.x, static_cast<double>(a.x), maxX);
    out.y = maxY < a.y ? a.y : std::clamp(r.y, static_cast<double>(a.y), maxY);
    return out;
}
double contentOpacity(State s, double ms) {
    if (s == State::Logo) return 0.0;
    if (s == State::Collapsing) return 1.0 - clamp01(ms / kFadeMs);
    if (s == State::Expanding) return clamp01((ms - kFadeMs) / kFadeMs);
    return 1.0;
}
LedgerFrame ledgerFrame(State s, const RestoreSnapshot& f, double w, double h, bool maxed) {
    // 坍缩三态（含动画期）窗口只有 72，写进账本会毁掉「记住窗体大小」
    if (s != State::Expanded)
        return LedgerFrame{f.frozenLogicalWidth, f.frozenLogicalHeight, f.maximized};
    return LedgerFrame{w, h, maxed};
}
Action classify(State s, Trigger t) {
    if (s == State::Expanded) return t == Trigger::DoubleClick ? Action::Collapse : Action::None;
    if (s == State::Logo) return isExpandTrigger(t) ? Action::Expand : Action::None;
    // D7 更正：反向请求只挂一条，坍缩落位后接上；同向与其余忽略。终态前不翻转状态，
    // 因为「240ms 内不可中断」要求本段动画跑完
    if (s == State::Collapsing) return isExpandTrigger(t) ? Action::DeferExpand : Action::None;
    // 展开刚落位/进行中，再来双击或显示请求都忽略，否则会抖动回坍缩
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
    // 立即反转：窗口已在 R1，progress 从 1 连续降到 0，无跳变停留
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
