// src/core/logo_collapse_anim.h — 主窗 logo 坍缩态纯逻辑（need#541）：状态机 /
// 几何插值 / 双击判定。无窗口与平台依赖，窗口操作由调用方按 Action 执行。
#pragma once
#include "core/window_layout.h"
namespace core::logo_collapse {
// 设计参数：240ms 动画、前 120ms 淡出、48 窗 / 36 logo / 留白 6
inline constexpr double kAnimMs = 240.0, kFadeMs = 120.0, kLogoTile = 36.0, kLogoWindow = 48.0,
                        kClickMs = 500.0, kClickSlop = 4.0, kHitPad = 4.0,  // P-05 瓦热区外扩
                        kPressScale = 0.96, kPressReboundMs = 150.0;  // §5 稳态点按：尺度/回弹时长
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
Rect lerpRect(const Rect& from, const Rect& to, double e);  // 四边共用一条 e（I1 前提）
bool contains(const Rect& r, const Point& p);
Rect squareAround(const Point& center, double side);        // C → 边长 side 的居中 R1
// 坍缩锚点 = 活窗位置 + 瓦中心×scale。不得取快照 rect：最大化快照是工作区，
// 拿它当锚会把 logo 甩到左上角
Point collapseAnchor(const Point& liveWindowPos, const Rect& tile, double scale);
// 拖动移窗目标 = 按下时窗位 + 累计拖动位移（同物理空间；用累计量不用逐帧 delta，
// 免窗随光标移动后相对坐标反馈漂移）
Point dragTarget(const Point& windowPosAtPress, const Point& totalDelta);
// 展开起步矩形 = 当前活窗位置 + 逻辑尺寸×窗口单位比（bug#562：稳态窗被拖走后，
// 仍从收起前原锚起算会先瞬移回原位）。livePos/windowUnitsPerLogical 同口径。
Rect expandStartRect(const Point& livePos, double logicalW, double logicalH,
                      double windowUnitsPerLogical);
Rect clampInto(const Rect& r, const core::window_layout::WorkArea& area);
// 过渡 logo 矩形（返回逻辑坐标，边长恒 kLogoTile、与动画进度无关）：中心钉在收起态
// 窗（logoWindow）的屏幕中心，随当前窗逐帧换算——窗矩形每帧在变，取窗心会让 logo
// 漂移。currentWindow / logoWindow 同「窗口单位」；unitsPerLogical = 窗口单位/逻辑
// 单位（macOS 恒 1 点、Windows 为 DPI 比），**必须 > 0**，函数不做防御。logoWindow
// 为空（未收起过）回退现窗心。
Rect transitionLogoRect(const Rect& currentWindow, const Rect& logoWindow,
                        double unitsPerLogical);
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

// 稳态点按按压尺度：按下恒 kPressScale，松手后 kPressReboundMs ease-out 回 1.0
class PressScale {
public:
    double press();              // 按下：立即 kPressScale（回弹中途再按也即刻落 0.96）
    double release();            // 松手：起 150ms 回弹（非按下态重复调用幂等）
    double advance(double dtMs); // 推进回弹；按下期不回弹
    double scale() const;
    bool animating() const { return !pressed_ && elapsedMs_ < kPressReboundMs; }
private:
    bool pressed_ = false;
    double elapsedMs_ = kPressReboundMs;  // 初值=回弹已完成 → scale()=1.0
};

// plate 按下判定（logo 稳态双击展开）：物理坐标须折逻辑再判位移阈值
//（onPress U1 契约 = 物理像素）；动画期不武装。返回 true = 调用方执行展开。
bool platePress(Animator& animator, DoubleClick& clicks, const Point& physical, double scale,
                double nowMs);

// plate 拖动判定：累计位移超双击 slop（kClickSlop×scale，同物理空间）且 Logo 稳态
// 才判定为拖动并清双击半程；低于 slop 微抖动不判拖不 cancel——否则快速两击间的手抖
// 会吃掉第二击。返回 true = 调用方执行移窗。
bool plateDrag(Animator& animator, DoubleClick& clicks, const Point& totalDelta, double scale);
} // namespace core::logo_collapse
