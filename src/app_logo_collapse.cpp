// src/app_logo_collapse.cpp
#include "app_logo_collapse.h"

#include "core/component_theme.h"
#include "core/logo_collapse_anim.h"
#include "core/logging.h"
#include "core/theme.h"
#include "core/ticker.h"
#include "core/window_geometry.h"
#include "core/window_layout.h"
#include "platform/reduced_motion.h"
#include "ui_kit/logo.h"

#include <components/tooltip.h>
#include <core/window/window_backend.h>
#include <eui/app.h>

#include <chrono>
#include <cmath>
#include <ratio>
#include <utility>

namespace app::logo_collapse {
namespace {
using namespace core::logo_collapse;

// 主窗句柄无公开查询口，由首次主窗焦点回调回填；未就绪不启动坍缩（不留半截态）
core::window::Handle g_handle = nullptr, g_styledHandle = nullptr;
float g_logicalW = 0.0f, g_logicalH = 0.0f;
bool g_maximized = false;
// 品牌瓦：absolute=窗口逻辑坐标（绘制/锚点），local=brand 行内坐标（onPress 口径）
Rect g_tileAbsolute{}, g_tileLocal{}, g_logoRect{};
double g_scale = 1.0;
bool g_expandAfterShow = false;  // 显示入口撞上托盘隐藏：恢复显示后接上展开

Animator g_animator;
DoubleClick g_doubleClick{kClickMs, kClickSlop}, g_plateClick{kClickMs, kClickSlop};
// 右击菜单由宿主注入（托盘同款在 main.cpp；probe/测试最小链接面无该 TU）
std::function<bool(int, int)> g_contextMenu;
Point g_plateDragOrigin{};  // 按下时窗位（物理屏幕坐标）：拖动移窗原点
core::ticker::Handle g_animTick = 0, g_hoverTick = 0;
std::chrono::steady_clock::time_point g_lastTick{}, g_hoverSince{};
bool g_plateHovered = false, g_brandHovered = false, g_tooltipVisible = false;

double nowMs() {
    static const auto origin = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - origin).count();
}
double unitScale() {
    int x = 0, y = 0;
    core::window::getWindowPos(g_handle, x, y);
    const float s = core::window::windowScaleForPoint(x + 1.0f, y + 1.0f);
    return s > 0.0f ? s : 1.0;
}
int units(double v) { return static_cast<int>(std::lround(v)); }

// 含 p 的显示器工作区；枚举失败返回 0 宽（clampInto 按「无信息」原样处理）
core::window_layout::WorkArea workAreaAt(const Point& p) {
    for (const auto& m : core::window::getMonitorWorkAreas())
        if (p.x >= m.x && p.x < m.x + m.width && p.y >= m.y && p.y < m.y + m.height)
            return {m.x, m.y, m.width, m.height};
    return {};
}
// 最大化时 getWindowPos / compose 尺寸均为还原矩形或铺满值：窗口矩形按工作区算（D3）
// 几何用窗口单位比，见 transitionLogoRect 头文件契约（g_scale 是 contentScale，只供
// 指针物理坐标换算，不当窗口单位比）。
Rect windowRect(bool maximized) {
    int x = 0, y = 0;
    core::window::getWindowPos(g_handle, x, y);
    const double u = unitScale();
    const Rect live{double(x), double(y), g_logicalW * u, g_logicalH * u};
    if (!maximized) return live;
    const auto a = workAreaAt(Point{live.x + 1.0, live.y + 1.0});
    return a.width > 0 && a.height > 0 ? Rect{double(a.x), double(a.y), double(a.width), double(a.height)} : live;
}
// P-05：命中区 = logo 瓦外扩 kHitPad。事件/光标坐标空间可能是行内逻辑、窗口逻辑
// 或窗口物理，逐个试，命中任一即算。
bool insideTile(double x, double y) {
    const double s = g_scale > 0.0 ? g_scale : 1.0;
    const auto hit = [](const Rect& r, double px, double py) {
        return px >= r.x - kHitPad && px <= r.x + r.w + kHitPad &&
               py >= r.y - kHitPad && py <= r.y + r.h + kHitPad;
    };
    return hit(g_tileLocal, x, y) || hit(g_tileAbsolute, x, y) || hit(g_tileAbsolute, x / s, y / s);
}

void stopTick(core::ticker::Handle& h) { if (h) core::ticker::unsubscribe(h), h = 0; }
void stopAnimation() { stopTick(g_animTick); }
void stopHover() { stopTick(g_hoverTick); }
void applyRect(const Rect& r) {
    if (g_handle) core::window::setWindowRect(g_handle, units(r.x), units(r.y), units(r.w), units(r.h));
}
void enterLogoSteadyState();
void finishExpand();
void tick(core::ticker::Now, void*);
void subscribeAnim() {
    stopAnimation();
    g_animTick = core::ticker::subscribe({"logo_collapse.anim", &tick, nullptr, 0, 0, 0});
}

void tick(core::ticker::Now, void*) {
    if (g_handle == nullptr) return stopAnimation();
    const auto now = std::chrono::steady_clock::now();
    const double dtMs = std::chrono::duration<double, std::milli>(now - g_lastTick).count();
    g_lastTick = now;
    const Step step = g_animator.advance(dtMs);
    applyRect(lerpRect(g_animator.snapshot().rect, g_logoRect, g_animator.progress()));
    if (step == Step::Running) return app::requestUpdate();
    stopAnimation();
    if (step == Step::EnteredLogo && g_animator.animating()) {  // D7：挂起展开直接接上
        g_lastTick = now;
        subscribeAnim();
    } else if (step == Step::EnteredLogo) {
        enterLogoSteadyState();
    } else if (step == Step::EnteredExpanded) {
        finishExpand();
    }
    app::requestUpdate();
}

void startAnimation() {
    if (g_handle == nullptr) return LOG_WARN("logo 坍缩：主窗句柄未就绪，本次忽略");
    const bool collapsing = g_animator.state() == State::Collapsing;
    const double u = unitScale();  // 窗口单位/逻辑比：几何一律用它（mac 恒 1、win DPI 比）
    g_scale = u;
    if (collapsing) {
        RestoreSnapshot snap;
        snap.maximized = g_maximized;
        snap.rect = windowRect(g_maximized);
        const auto saved = core::window_geometry::current();
        // 最大化帧 compose 尺寸是铺满值：还原尺寸只在账本
        const bool frozen = g_maximized && saved.valid;
        snap.frozenLogicalWidth = frozen ? double(saved.logicalWidth) : g_logicalW;
        snap.frozenLogicalHeight = frozen ? double(saved.logicalHeight) : g_logicalH;
        snap.valid = true;
        g_animator.setSnapshot(snap);
        // 落点取活窗位置：最大化时 snap.rect 是工作区，拿它当锚会把 logo 甩到
        // 左上角；活位置在最大化时为还原矩形，落原 logo 位是用户接受口径
        int wx = 0, wy = 0;
        core::window::getWindowPos(g_handle, wx, wy);
        const Point c = collapseAnchor(Point{double(wx), double(wy)}, g_tileAbsolute, u);
        g_logoRect = clampInto(squareAround(c, kLogoWindow * u), workAreaAt(c));
        // 只降下限：max=tile 会连逐帧 SetWindowPos 一起钳到 72（Windows
        // WM_GETMINMAXINFO 对程序化改尺寸同样生效），动画无从展开
        const int tile = units(kLogoWindow * u);
        core::window::setWindowSizeLimits(g_handle, tile, tile, 0, 0);
    } else {
        // 展开前放开 min=max：锁定态下每帧目标尺寸都会被钳回 logo 尺寸
        core::window::setWindowSizeLimits(g_handle, 0, 0, 0, 0);
    }
    if (platform::reduced_motion::systemReducedMotion()) {  // D5：0ms 直切
        g_animator.advance(kAnimMs);
        applyRect(collapsing ? g_logoRect : g_animator.snapshot().rect);
        collapsing ? enterLogoSteadyState() : finishExpand();
        return app::requestUpdate();
    }
    g_lastTick = std::chrono::steady_clock::now();
    subscribeAnim();
    app::requestUpdate();
}

void enterLogoSteadyState() {
    if (g_styledHandle == g_handle) return;
    g_styledHandle = g_handle;
    g_plateClick.cancel();  // 清上一 logo 期残留半程，免与本期首击凑成双击
    const int tile = units(kLogoWindow * unitScale());  // 窗口单位：Retina 上仍是 72 点
    core::window::setWindowSizeLimits(g_handle, tile, tile, tile, tile);  // 稳态锁死
    // 悬浮置顶（老板令 2026-12-04）：logo 态是桌面悬浮件，压不住别的窗口就没法
    // 当快速入口用；展开终帧在 finishExpand 对称还原。
    core::window::setWindowAlwaysOnTop(g_handle, true);
    // 整窗面回调仅 macOS NSView 覆盖层消费（Windows 实现为 no-op）：hover 态。
    // Windows 拖动/双击由 plate onDrag/onPress 承接（caption 已让位客户区）
    core::window::setCustomWindowChromeSurface(
        g_handle, true,
        core::platform::CustomChromeSurfaceCallbacks{
            [](double, double) { g_plateHovered = true; app::requestUpdate(); },
            [] { g_plateHovered = true; app::requestUpdate(); },
            [] { if (g_animator.request(Trigger::DoubleClick) == Action::Expand) startAnimation(); },
            [] { g_plateHovered = false; app::requestUpdate(); }});
    // 最小化请求否决（E4，Windows 任务栏按钮）：logo 态改展开并吞掉
    core::window::setWindowMinimizeRequestHandler(g_handle, [] {
        if (g_animator.state() != State::Logo) return false;
        if (g_animator.request(Trigger::MinimizeRequest) == Action::Expand) startAnimation();
        return true;
    });
    // 稳态标题区双击改判展开；动画期不注册，期间双击落空而非最大化（D7）
    core::window::setWindowCaptionDoubleClickHandler(g_handle, [] {
        if (g_animator.request(Trigger::DoubleClick) == Action::Expand) startAnimation();
        return true;
    });
    LOG_INFO("logo 坍缩：进入 logo 态");
}

void finishExpand() {
    if (g_handle != nullptr) {
        // 置顶还原（老板令 2026-12-04）：展开回主窗 = 回归普通 z 序
        core::window::setWindowAlwaysOnTop(g_handle, false);
        core::window::setCustomWindowChromeSurface(
            g_handle, false, core::platform::CustomChromeSurfaceCallbacks{});
        core::window::setWindowMinimizeRequestHandler(g_handle, nullptr);
        core::window::setWindowCaptionDoubleClickHandler(g_handle, nullptr);
        // 展开终帧后才放开下限（提前放开会把仍在 72 的窗口瞬间顶回）
        core::window::setWindowSizeLimits(g_handle, app::minimumWindowWidth(), app::minimumWindowHeight(), 0, 0);
        if (g_animator.snapshot().maximized) core::window::maximizeWindow(g_handle);
        // 快照只服务本次坍缩：不清会让同会话第二次坍缩复用首次矩形
        g_animator.setSnapshot(RestoreSnapshot{});
    }
    g_styledHandle = nullptr;
    g_plateHovered = false;
    LOG_INFO("logo 坍缩：已展开");
}
}  // namespace

void install() {
    app::setMainWindowFocusChangedHandler(
        [](core::window::Handle handle, bool focused, app::WindowActivationSource source) {
            if (handle != nullptr) g_handle = handle;
            // 挂起标志见到任一焦点事件即清：滞留会让下一次窗内点击误展开（D11）
            const bool pending = std::exchange(g_expandAfterShow, false);
            if (!focused) return;
            if (!pending && source != app::WindowActivationSource::External) return;
            // 坍缩中 request 只挂起一条（DeferExpand），不会重启动画
            if (g_animator.request(Trigger::ExternalActivate) == Action::Expand) startAnimation();
        });
    // 显示请求接管（E5）：托盘 Show / Dock reopen / requestShow 三路都经这里。不吞
    // 默认恢复——默认路径负责把托盘/最小化/隐藏三态真正显示出来；隐藏态挂一条展
    // 开给焦点回调，已可见态当帧直接起动画
    app::setMainWindowRestoreHandler([] {
        if (g_animator.state() == State::Expanded) return false;
        if (app::isMainWindowHidden()) return g_expandAfterShow = true, false;
        if (g_animator.request(Trigger::ShowRequest) == Action::Expand) startAnimation();
        return false;
    });
}

bool logoSteady() { return g_animator.state() == State::Logo; }
bool bodyCollapsed() { return g_animator.state() != State::Expanded; }

void setContextMenuHandler(std::function<bool(int, int)> handler) {
    g_contextMenu = std::move(handler);
}

void setWindowHandleForTest(core::window::Handle handle) {
    g_handle = handle;
    g_styledHandle = nullptr;  // 同进程二次使用：清「已稳态」守卫，免静默跳过
}

bool expand() {
    if (g_animator.state() == State::Expanded) return false;
    if (app::isMainWindowHidden()) {  // 不可见：默认恢复显示，焦点回调接上展开
        g_expandAfterShow = true;
        app::requestShow();
        return true;
    }
    if (g_animator.request(Trigger::ShowRequest) == Action::Expand) startAnimation();
    return true;
}

void onBrandPress(double x, double y) {
    if (g_animator.state() != State::Expanded) return;
    if (!insideTile(x, y)) {
        g_doubleClick.cancel();  // 瓦外：清前半程，免行内他处连点凑成双击
        return;
    }
    if (g_doubleClick.click(Point{x, y}, nowMs()) &&
        g_animator.request(Trigger::DoubleClick) == Action::Collapse)
        startAnimation();
}

void onBrandHover(bool hovered) {
    // 行级 hover 收窄到 logo 瓦（P-05）：用光标实测位置，瓦外不算悬停
    bool inside = false;
    if (hovered) {
        double cx = 0.0, cy = 0.0;
        core::window::getCursorPosition(g_handle, cx, cy);
        inside = insideTile(cx, cy);
    }
    g_brandHovered = inside;
    if (!inside) {
        if (g_tooltipVisible) g_tooltipVisible = false, app::requestUpdate();
        return stopHover();
    }
    if (g_animator.state() != State::Expanded) return;  // logo 态不出提示
    g_hoverSince = std::chrono::steady_clock::now();
    stopHover();
    // 500ms 自计（TooltipBuilder 无延时能力）
    g_hoverTick = core::ticker::subscribe({
        "logo_collapse.tooltip",
        [](core::ticker::Now, void*) {
            if (!g_brandHovered) return stopHover();
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - g_hoverSince).count();
            if (ms < 500.0) return;
            stopHover();
            g_tooltipVisible = true;
            app::requestUpdate();
        },
        nullptr, 0, 0, 0});
}

void noteBrandTile(float localX, float localY, float absX, float absY, float w, float h) {
    g_tileLocal = Rect{localX, localY, w, h};
    g_tileAbsolute = Rect{absX, absY, w, h};
}

void composeOverlay(eui::Ui& ui, const eui::Screen& screen) {
    // need541 修复（线索#355）：瓦几何改由 noteBrandTile 在 drawSidebar 绘制处
    // 直报——此前这里 ui.find("app.sidebar.brand.mark") 读 mark->frame，compose
    // 期 EUI 布局未跑、frame 恒为零，热区全零 = 双击/悬停全部按「瓦外」静默丢弃
    //（真机实测 tileAbs 恒 0,0,0,0，见 evidence/20261204-need541-win-diag/）。
    const State state = g_animator.state();
    // F-08：logo 态被要求进全屏 = 展开（EUI 无全屏退出 API，交由用户撤出）
    if (state == State::Logo && app::mainWindowFullscreen()) {
        if (g_animator.request(Trigger::ShowRequest) == Action::Expand) startAnimation();
        return;
    }
    const core::theme::Tokens& t = core::theme::current();
    if (state == State::Expanded) {
        if (g_tooltipVisible)
            components::tooltip(ui, "app.logo.tooltip")
                .value("双击收起为 logo")
                .anchor(g_tileAbsolute.x + g_tileAbsolute.w * 0.5f,
                        g_tileAbsolute.y + g_tileAbsolute.h)
                .bounds(screen.width, screen.height)
                .theme(core::theme::componentTokensWeChat(t))
                .build();
        return;
    }
    // 内容 120ms 淡出/淡入：opacity 渲染时继承整树（POC P3 实证）
    if (core::dsl::Element* root = ui.find("app.root"))
        root->opacity = static_cast<float>(contentOpacity(state, g_animator.elapsedMs()));
    const double p = g_animator.progress();
    const bool steady = state == State::Logo;
    // 稳态全透明、hover 才显底色：alpha=0 仍参与命中，整窗双击/右击由本 rect
    // 承接（caption 命中已让位客户区）
    const eui::Color plate = (steady && g_plateHovered) ? t.colors.hover : t.colors.sidebarBg;
    const double plateAlpha =
        steady ? (g_plateHovered ? 1.0 : 0.0) : (state == State::Expanding ? 1.0 - p : p);
    ui.rect("app.logo.plate")
        .size(screen.width, screen.height)
        .color(eui::Color{plate.r, plate.g, plate.b, static_cast<float>(plateAlpha)})
        .onHover([](bool hovered) { g_plateHovered = hovered; app::requestUpdate(); })
        .onPress([](const eui::PointerEvent& e, const eui::Rect&) {
            // 仅 logo 稳态记拖动原点：动画期陈旧 origin 会让落定后首次拖动窗跳
            if (g_animator.state() == State::Logo) {
                int wx = 0, wy = 0;
                core::window::getWindowPos(g_handle, wx, wy);
                g_plateDragOrigin = Point{double(wx), double(wy)};
            }
            if (platePress(g_animator, g_plateClick, Point{e.x, e.y}, e.scale, nowMs()))
                startAnimation();
        })
        .onDrag([](const core::dsl::DragEvent& e) {
            // slop 守卫：低于双击位移阈值的微抖动不 cancel 不移窗（EUI onDrag 派发
            // 无 slop，dragThreshold 不参与，守卫必须在本侧）
            if (!plateDrag(g_animator, g_plateClick, Point{e.totalX, e.totalY}, e.scale)) return;
            // caption 让位客户区后系统原生拖动不存在，整窗拖动由此承接。
            // totalX/Y = framebuffer 物理px：mac 窗位单位是点（÷contentScale），win 同物理px
            const double k = core::window_layout::dragDeltaToWindowUnits(e.scale);
            const Point t = dragTarget(g_plateDragOrigin, Point{e.totalX * k, e.totalY * k});
            core::window::setWindowPos(g_handle, units(t.x), units(t.y));
        })
        .onContextMenu([](const eui::PointerEvent& e, const eui::Rect&) {
            if (g_animator.state() != State::Logo || !g_contextMenu) return;
            // onContextMenu 坐标=逻辑（U1 契约）；菜单锚=物理屏幕坐标（窗位+点击偏移）
            int wx = 0, wy = 0;
            core::window::getWindowPos(g_handle, wx, wy);
            const double s = e.scale > 0.0f ? e.scale : 1.0;
            g_contextMenu(wx + static_cast<int>(std::lround(e.x * s)),
                          wy + static_cast<int>(std::lround(e.y * s)));
        })
        .build();
    // 过渡 logo：缩放只给窗体，logo 恒 48 且钉在 logo 屏幕位置；几何口径见
    // transitionLogoRect 头文件契约，不透明度与主界面淡入/淡出互补。
    const double u = unitScale();
    const Rect current = windowRect(false);
    const Rect anchor = state == State::Logo ? current : g_logoRect;
    const Rect lr = transitionLogoRect(current, anchor, u);
    const float logoOpacity =
        1.0f - static_cast<float>(contentOpacity(state, g_animator.elapsedMs()));
    ui_kit::drawDevDeskLogo(ui, "app.logo.layer", static_cast<float>(lr.x),
                            static_cast<float>(lr.y), static_cast<float>(lr.w),
                            t.colors.primary, t.colors.surface, logoOpacity);
}

void noteGeometryFrame(float liveW, float liveH) {
    g_logicalW = liveW;
    g_logicalH = liveH;
    g_maximized = app::mainWindowMaximized();
    // need541 修复：insideTile 的物理→逻辑换算（press/光标 / g_scale）此前只在
    // startAnimation 里取值（unitScale）——首次双击发生时 g_scale 还是初值 1.0，
    // 135% 缩放机器上首次点击必判瓦外。每帧与几何同步取 app::contentScale()
    //（与 PointerEvent::scale / Screen::scale 同源同值，EUI U1 尺度契约）。
    g_scale = app::contentScale() > 0.0f ? app::contentScale() : 1.0;
    const LedgerFrame frame =
        ledgerFrame(g_animator.state(), g_animator.snapshot(), liveW, liveH, g_maximized);
    // 最大化/坍缩态一律不写实时尺寸（铺满值或 72 冒充还原尺寸会毁掉「记住窗体
    // 大小」）：先按账本已存还原值补尺寸，再只刷标志
    if (frame.maximized || frame.width <= 0.0f || frame.height <= 0.0f) {
        const auto saved = core::window_geometry::current();
        if (saved.valid && saved.logicalWidth > 0 && saved.logicalHeight > 0)
            core::window_geometry::noteFrame(static_cast<float>(saved.logicalWidth),
                                             static_cast<float>(saved.logicalHeight), false);
        core::window_geometry::noteFrame(0.0f, 0.0f, frame.maximized);  // 仅刷标志
        return;
    }
    core::window_geometry::noteFrame(static_cast<float>(frame.width), static_cast<float>(frame.height), frame.maximized);
}
}  // namespace app::logo_collapse
