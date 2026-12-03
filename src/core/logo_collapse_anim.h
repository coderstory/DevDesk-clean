// src/core/logo_collapse_anim.h — 主窗 logo 坍缩态纯逻辑（need#541）：状态机 /
// 几何插值 / 双击判定。无窗口与平台依赖，窗口操作由调用方按 Action 执行。
#pragma once
#include "core/window_layout.h"
namespace core::logo_collapse {
// 设计参数：240ms 动画、前 120ms 淡出、72 窗 / 48 logo / 留白 12
inline constexpr double kAnimMs = 240.0, kFadeMs = 120.0, kLogoTile = 48.0, kLogoWindow = 72.0,
                        kClickMs = 500.0, kClickSlop = 4.0, kHitPad = 4.0;  // P-05 瓦热区外扩
struct Point { double x = 0.0, y = 0.0; };
struct Rect { double x = 0.0, y = 0.0, w = 0.0, h = 0.0; };  // 屏幕坐标（同 setWindowRect）
struct LedgerFrame { double width = 0.0, height = 0.0; bool maximized = false; };

enum class State { Expanded, Collapsing, Logo, Expanding };
enum class Action { None, Collapse, Expand, DeferExpand };  // DeferExpand=反向请求挂一条，落位后接上
enum class Trigger { DoubleClick, ExternalActivate, InWindowPress, ShowRequest, MinimizeRequest };
enum class Step { Idle, Running, EnteredLogo, EnteredExpanded };

// 还原账本（D2/D3）：冻结值是 logo 态记账与退出落盘的唯一来源
struct RestoreSnapshot {
    Rect rect{};
    bool maximized = false, valid = false;
    double frozenLogicalWidth = 0.0, frozenLogicalHeight = 0.0;
};

double ease(double t);  // 1−(1−t)³，输入钳 [0,1]
double lerp(double from, double to, double t);
Rect lerpRect(const Rect& from, const Rect& to, double e);  // 四边共用一条 e（I1/I2 前提）
bool contains(const Rect& r, const Point& p);
Rect squareAround(const Point& center, double side);        // C → 边长 side 的居中 R1
Rect clampInto(const Rect& r, const core::window_layout::WorkArea& area);
// 内容层不透明度：坍缩前 120ms 1→0、展开后 120ms 0→1
double contentOpacity(State state, double elapsedMs);
// 每帧记账：坍缩态取冻结尺寸，展开态取当帧实况
LedgerFrame ledgerFrame(State state, const RestoreSnapshot& frozen, double liveW, double liveH,
                        bool liveMaximized);
// 状态 × 触发 → 动作的唯一真值
Action classify(State state, Trigger trigger);

class Animator {
public:
    State state() const { return state_; }
    bool animating() const { return state_ == State::Collapsing || state_ == State::Expanding; }
    bool pendingExpand() const { return pendingExpand_; }
    // 收拢量：0=展开、1=logo；反向翻转两端连续
    double progress() const;
    double elapsedMs() const { return elapsed_; }
    const RestoreSnapshot& snapshot() const { return snapshot_; }
    void setSnapshot(const RestoreSnapshot& s) { snapshot_ = s; }
    Action request(Trigger trigger);
    Step advance(double dtMs);
private:
    State state_ = State::Expanded;
    bool pendingExpand_ = false;
    double elapsed_ = 0.0;
    RestoreSnapshot snapshot_{};
};

// 双击判定：间隔 ≤ intervalMs 且位移 ≤ slopPx
class DoubleClick {
public:
    DoubleClick() = default;
    DoubleClick(double intervalMs, double slopPx) : intervalMs_(intervalMs), slopPx_(slopPx) {}
    bool click(const Point& at, double nowMs);
    void cancel();  // 按下后位移超阈值已判拖动：清前半程，免拖完松手再点误判双击
private:
    double intervalMs_ = kClickMs, slopPx_ = kClickSlop, lastMs_ = 0.0;
    bool armed_ = false;
    Point last_{};
};
} // namespace core::logo_collapse
