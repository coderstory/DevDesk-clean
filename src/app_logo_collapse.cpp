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

#include <algorithm>
#include <chrono>
#include <cmath>

namespace app::logo_collapse {
namespace {

using namespace core::logo_collapse;

// 主窗句柄无公开查询口，由首次主窗焦点回调回填；未就绪时不启动坍缩（不留半截态）。
core::window::Handle g_handle = nullptr;
core::window::Handle g_styledHandle = nullptr;  // E4/E6/双击 已挂句柄（幂等守卫）
float g_logicalW = 0.0f, g_logicalH = 0.0f;     // 当帧客户区逻辑尺寸
bool g_maximized = false;
Rect g_brandLogical{};  // 品牌 logo 当帧几何（逻辑单位）
// 坍缩会话目标矩形 + 缩放：进入 Collapsing 时算一次——动画期窗口只有 72，侧栏
// 布局会塌缩，品牌几何与多显示器枚举都不能每帧再取
Rect g_logoRect{};
double g_scale = 1.0;
// 显示入口撞上托盘隐藏：默认恢复路径负责真正显示，焦点回调接上展开
bool g_expandAfterShow = false;

Animator g_animator;
DoubleClick g_doubleClick{kClickMs, kClickSlop};
core::ticker::Handle g_animTick = 0;
core::ticker::Handle g_hoverTick = 0;
std::chrono::steady_clock::time_point g_lastTick{};
std::chrono::steady_clock::time_point g_hoverSince{};
bool g_plateHovered = false;
bool g_brandHovered = false;
bool g_tooltipVisible = false;

double nowMs() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - start)
        .count();
}

double unitScale() {
    int x = 0, y = 0;
    core::window::getWindowPos(g_handle, x, y);
    const float scale = core::window::windowScaleForPoint(static_cast<float>(x) + 1.0f,
                                                          static_cast<float>(y) + 1.0f);
    return scale > 0.0f ? static_cast<double>(scale) : 1.0;
}

int units(double v) { return static_cast<int>(std::lround(v)); }

Rect currentWindowRect() {
    int x = 0, y = 0;
    core::window::getWindowPos(g_handle, x, y);
    return Rect{static_cast<double>(x), static_cast<double>(y),
                static_cast<double>(g_logicalW) * g_scale,
                static_cast<double>(g_logicalH) * g_scale};
}

// 含 (px,py) 的显示器工作区；枚举失败返回 0 宽（clampInto 按「无信息」原样处理）
core::window_layout::WorkArea workAreaAt(const Point& p) {
    for (const auto& monitor : core::window::getMonitorWorkAreas()) {
        if (p.x >= monitor.x && p.x < monitor.x + monitor.width && p.y >= monitor.y &&
            p.y < monitor.y + monitor.height) {
            return core::window_layout::WorkArea{monitor.x, monitor.y, monitor.width,
                                                 monitor.height};
        }
    }
    return core::window_layout::WorkArea{};
}

// 最大化时 glfwGetWindowPos / compose 尺寸都是「还原矩形」或铺满值：R0 与 logo 锚点
// 一律按工作区原点 + 品牌偏移重算（D3：最大化态可坍缩）
Rect workAreaWindowRect() {
    int x = 0, y = 0;
    core::window::getWindowPos(g_handle, x, y);
    const core::window_layout::WorkArea area =
        workAreaAt(Point{static_cast<double>(x) + 1.0, static_cast<double>(y) + 1.0});
    if (area.width <= 0 || area.height <= 0) return currentWindowRect();
    return Rect{static_cast<double>(area.x), static_cast<double>(area.y),
                static_cast<double>(area.width), static_cast<double>(area.height)};
}

Rect logoRectFrom(double originX, double originY) {
    const Point c{originX + (g_brandLogical.x + g_brandLogical.w * 0.5) * g_scale,
                  originY + (g_brandLogical.y + g_brandLogical.h * 0.5) * g_scale};
    return clampInto(squareAround(c, kLogoWindow * g_scale), workAreaAt(c));
}

void stopAnimation() {
    if (g_animTick != 0) {
        core::ticker::unsubscribe(g_animTick);
        g_animTick = 0;
    }
}
void stopHover() {
    if (g_hoverTick != 0) {
        core::ticker::unsubscribe(g_hoverTick);
        g_hoverTick = 0;
    }
}

void applyRect(const Rect& r) {
    if (g_handle != nullptr)
        core::window::setWindowRect(g_handle, units(r.x), units(r.y), units(r.w),
                                    units(r.h));
}

void enterLogoSteadyState();
void finishExpand();
void startAnimation();

void tick(core::ticker::Now, void*) {
    if (g_handle == nullptr) {
        stopAnimation();
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const double dtMs =
        std::chrono::duration<double, std::milli>(now - g_lastTick).count();
    g_lastTick = now;
    const Step step = g_animator.advance(dtMs);
    applyRect(lerpRect(g_animator.snapshot().rect, g_logoRect, g_animator.progress()));
    if (step == Step::Running) {
        app::requestUpdate();
        return;
    }
    stopAnimation();
    if (step == Step::EnteredLogo) {
        if (g_animator.animating()) {  // D7：挂起的展开直接接上，不停留
            g_lastTick = now;
            g_animTick = core::ticker::subscribe(
                core::ticker::Subscription{"logo_collapse.anim", &tick, nullptr, 0, 0, 0});
        } else {
            enterLogoSteadyState();
        }
    } else if (step == Step::EnteredExpanded) {
        finishExpand();
    }
    app::requestUpdate();
}

void startAnimation() {
    if (g_handle == nullptr) {
        LOG_WARN("logo 坍缩：主窗句柄未就绪（尚未收到主窗焦点回调），本次忽略");
        return;
    }
    const bool collapsing = g_animator.state() == State::Collapsing;
    g_scale = unitScale();
    if (collapsing) {
        RestoreSnapshot snap;
        snap.maximized = g_maximized;
        if (g_maximized) {
            // compose 尺寸此时是铺满值：还原尺寸只在账本（ledgerFrame 只写还原值）
            const auto saved = core::window_geometry::current();
            snap.rect = workAreaWindowRect();
            snap.frozenLogicalWidth =
                saved.valid ? static_cast<double>(saved.logicalWidth) : g_logicalW;
            snap.frozenLogicalHeight =
                saved.valid ? static_cast<double>(saved.logicalHeight) : g_logicalH;
            g_logoRect = logoRectFrom(snap.rect.x, snap.rect.y);
        } else {
            snap.rect = currentWindowRect();
            snap.frozenLogicalWidth = g_logicalW;
            snap.frozenLogicalHeight = g_logicalH;
            g_logoRect = logoRectFrom(snap.rect.x, snap.rect.y);
        }
        snap.valid = true;
        g_animator.setSnapshot(snap);
        // 只降下限、不设上限：max=tile 会连逐帧 SetWindowPos 一起钳到 72
        //（Windows WM_GETMINMAXINFO 对程序化改尺寸同样生效），动画就无从展开
        const int tile = units(kLogoWindow * g_scale);
        core::window::setWindowSizeLimits(g_handle, tile, tile, 0, 0);
    } else {
        // 展开前放开 min=max：锁定态下每帧目标尺寸都会被钳回 logo 尺寸
        core::window::setWindowSizeLimits(g_handle, 0, 0, 0, 0);
    }
    if (platform::reduced_motion::systemReducedMotion()) {
        g_animator.advance(kAnimMs);
        if (collapsing) {
            applyRect(g_logoRect);
            enterLogoSteadyState();
        } else {
            applyRect(g_animator.snapshot().rect);
            finishExpand();
        }
        app::requestUpdate();
        return;
    }
    g_lastTick = std::chrono::steady_clock::now();
    stopAnimation();
    g_animTick = core::ticker::subscribe(
        core::ticker::Subscription{"logo_collapse.anim", &tick, nullptr, 0, 0, 0});
    app::requestUpdate();
}

void enterLogoSteadyState() {
    if (g_styledHandle != g_handle) {
        g_styledHandle = g_handle;
        // 稳态锁死尺寸（动画期只锁下限，见 startAnimation）
        const int tile = units(kLogoWindow * g_scale);
        core::window::setWindowSizeLimits(g_handle, tile, tile, tile, tile);
        // 整窗面接管拖动与 hover（E6）：拖拽仍交系统原生，双击接到展开
        core::window::setCustomWindowChromeSurface(
            g_handle, true,
            core::platform::CustomChromeSurfaceCallbacks{
                [](double, double) {
                    g_plateHovered = true;
                    app::requestUpdate();
                },
                [] {
                    g_plateHovered = true;
                    app::requestUpdate();
                },
                [] {
                    if (g_animator.request(Trigger::DoubleClick) == Action::Expand)
                        startAnimation();
                },
                [] {
                    g_plateHovered = false;
                    app::requestUpdate();
                }});
        // 最小化请求否决（E4，Windows 任务栏按钮）：logo 态改展开并吞掉
        core::window::setWindowMinimizeRequestHandler(g_handle, [] {
            if (g_animator.state() != State::Logo) return false;
            if (g_animator.request(Trigger::MinimizeRequest) == Action::Expand)
                startAnimation();
            return true;
        });
        // 72 窗里标题区按钮带比窗还宽，标题区命中恒假（见 titlebarCaptionHit 的
        // logo 态守卫）；双击语义必须由宿主的标题区双击接管，不吃框架默认的
        // 「双击最大化」（Windows 自绘壳窗口过程）
        core::window::setWindowCaptionDoubleClickHandler(g_handle, [] {
            if (g_animator.request(Trigger::DoubleClick) == Action::Expand)
                startAnimation();
            return true;  // logo 态双击恒为展开，不走框架默认最大化/还原
        });
    }
    LOG_INFO("logo 坍缩：进入 logo 态");
}

void finishExpand() {
    if (g_handle != nullptr) {
        core::window::setCustomWindowChromeSurface(
            g_handle, false, core::platform::CustomChromeSurfaceCallbacks{});
        core::window::setWindowMinimizeRequestHandler(g_handle, nullptr);
        core::window::setWindowCaptionDoubleClickHandler(g_handle, nullptr);
        // 展开终帧后才放开下限（提前放开会把仍在 72 的窗口瞬间顶回）
        core::window::setWindowSizeLimits(g_handle, app::minimumWindowWidth(),
                                          app::minimumWindowHeight(), 0, 0);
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
            if (!focused) return;
            const bool afterShow = g_expandAfterShow;
            g_expandAfterShow = false;
            // 外部激活（Dock/Alt+Tab）才展开（D11）；托盘唤起后由 afterShow 接上
            if (!afterShow && source != app::WindowActivationSource::External) return;
            // 坍缩中 request 返回 DeferExpand（只挂一条），不会重启动画
            if (g_animator.request(Trigger::ExternalActivate) == Action::Expand)
                startAnimation();
        });
    // 显示请求接管（E5）：托盘 Show / Dock reopen / requestShow 三路都经这里。
    // 不吞默认恢复——默认路径负责把托盘/最小化/隐藏三态真正显示出来；隐藏态
    // 挂一条展开给焦点回调，已可见态当帧直接起动画
    app::setMainWindowRestoreHandler([] {
        if (g_animator.state() == State::Expanded) return false;
        if (app::isMainWindowHidden()) {
            g_expandAfterShow = true;
            return false;
        }
        if (g_animator.request(Trigger::ShowRequest) == Action::Expand) startAnimation();
        return false;
    });
}

bool isActive() { return g_animator.state() != State::Expanded; }

bool expand() {
    if (g_animator.state() == State::Expanded) return false;
    if (app::isMainWindowHidden()) {
        // 隐藏到托盘时窗口不可见：先走默认恢复显示，焦点回调接上展开
        g_expandAfterShow = true;
        app::requestShow();
        return true;
    }
    if (g_animator.request(Trigger::ShowRequest) == Action::Expand) startAnimation();
    return true;
}

void onBrandPress(double x, double y) {
    if (g_animator.state() != State::Expanded) return;
    if (g_doubleClick.click(Point{x, y}, nowMs()) &&
        g_animator.request(Trigger::DoubleClick) == Action::Collapse)
        startAnimation();
}

void onBrandHover(bool hovered) {
    g_brandHovered = hovered;
    if (!hovered) {
        if (g_tooltipVisible) {
            g_tooltipVisible = false;
            app::requestUpdate();
        }
        stopHover();
        return;
    }
    if (g_animator.state() != State::Expanded) return;  // logo 态不出提示
    g_hoverSince = std::chrono::steady_clock::now();
    stopHover();
    g_hoverTick = core::ticker::subscribe(core::ticker::Subscription{
        "logo_collapse.tooltip",
        [](core::ticker::Now, void*) {
            if (!g_brandHovered) {
                stopHover();
                return;
            }
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - g_hoverSince)
                                  .count();
            if (ms < 500.0) return;
            stopHover();
            g_tooltipVisible = true;
            app::requestUpdate();
        },
        nullptr, 0, 0, 0});
}

void composeOverlay(eui::Ui& ui, const eui::Screen& screen) {
    if (const core::dsl::Element* brand = ui.find("app.sidebar.brand.mark"))
        g_brandLogical = Rect{brand->frame.x, brand->frame.y, brand->frame.width,
                              brand->frame.height};
    const State state = g_animator.state();
    // F-08：logo 态被要求进全屏 = 展开（全屏由系统/用户撤出，EUI 无全屏退出 API）
    if (state == State::Logo && app::mainWindowFullscreen()) {
        if (g_animator.request(Trigger::ShowRequest) == Action::Expand) startAnimation();
        return;
    }
    const core::theme::Tokens& t = core::theme::current();
    if (state == State::Expanded) {
        if (g_tooltipVisible) {
            components::tooltip(ui, "app.logo.tooltip")
                .value("双击收起为 logo")
                .anchor(g_brandLogical.x + g_brandLogical.w * 0.5f,
                        g_brandLogical.y + g_brandLogical.h)
                .bounds(screen.width, screen.height)
                .theme(core::theme::componentTokensWeChat(t))
                .build();
        }
        return;
    }
    // 内容 120ms 淡出/淡入落在根节点：opacity 在渲染时继承整树（POC P3 实证）
    if (core::dsl::Element* root = ui.find("app.root"))
        root->opacity = static_cast<float>(contentOpacity(state, g_animator.elapsedMs()));
    const double p = g_animator.progress();
    const eui::Color plate =
        (state == State::Logo && g_plateHovered) ? t.colors.hover : t.colors.sidebarBg;
    ui.rect("app.logo.plate")
        .size(screen.width, screen.height)
        .color(eui::Color{plate.r, plate.g, plate.b,
                          static_cast<float>(state == State::Expanding ? 1.0 - p : p)})
        .build();
    const double side =
        lerp(g_brandLogical.w > 0.0 ? g_brandLogical.w : kLogoTile, kLogoTile, p);
    ui_kit::drawDevDeskLogo(ui, "app.logo.layer",
                            static_cast<float>(screen.width * 0.5 - side * 0.5),
                            static_cast<float>(screen.height * 0.5 - side * 0.5),
                            static_cast<float>(side), t.colors.primary, t.colors.surface);
}

void noteGeometryFrame(float liveW, float liveH) {
    g_logicalW = liveW;
    g_logicalH = liveH;
    g_maximized = app::mainWindowMaximized();
    const bool collapsed = g_animator.state() != State::Expanded;
    const LedgerFrame frame =
        ledgerFrame(g_animator.state(), g_animator.snapshot(), liveW, liveH, g_maximized);
    if (frame.width <= 0.0 || frame.height <= 0.0) {
        // 最大化帧只刷新标志；坍缩态无冻结值（不可达）时不拿 72 写账本
        if (!collapsed) core::window_geometry::noteFrame(liveW, liveH, frame.maximized);
        return;
    }
    // noteFrame 在最大化帧不写尺寸：冻结值须尺寸与标志一并落，先写尺寸再写标志
    core::window_geometry::noteFrame(static_cast<float>(frame.width),
                                     static_cast<float>(frame.height), false);
    core::window_geometry::noteFrame(static_cast<float>(frame.width),
                                     static_cast<float>(frame.height), frame.maximized);
}

}  // namespace app::logo_collapse
