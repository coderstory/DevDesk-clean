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
// 几何全部换算到窗口单位再进状态机——setWindowRect/尺寸限制同口径，逻辑值只在读
// 侧栏元素时出现。
core::window::Handle g_handle = nullptr;
core::window::Handle g_styledHandle = nullptr;  // E6/E4 已挂句柄（幂等守卫）
float g_logicalW = 0.0f, g_logicalH = 0.0f;     // 当帧客户区逻辑尺寸
bool g_maximized = false;
Rect g_brandLogical{};  // 品牌 logo 当帧几何（逻辑单位）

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
    const double s = unitScale();
    return Rect{static_cast<double>(x), static_cast<double>(y),
                static_cast<double>(g_logicalW) * s, static_cast<double>(g_logicalH) * s};
}

// logo 屏幕中心：窗口原点 + 品牌元素中心（逻辑 → 窗口单位）
Point logoScreenCenter() {
    int x = 0, y = 0;
    core::window::getWindowPos(g_handle, x, y);
    const double s = unitScale();
    return Point{static_cast<double>(x) + (g_brandLogical.x + g_brandLogical.w * 0.5) * s,
                 static_cast<double>(y) + (g_brandLogical.y + g_brandLogical.h * 0.5) * s};
}

// logo 态目标矩形：以 C 为心的 72 方，越界整体平移入所在显示器工作区
Rect logoWindowRect() {
    const Point c = logoScreenCenter();
    core::window_layout::WorkArea area;
    for (const auto& monitor : core::window::getMonitorWorkAreas()) {
        if (c.x >= monitor.x && c.x < monitor.x + monitor.width && c.y >= monitor.y &&
            c.y < monitor.y + monitor.height) {
            area.x = monitor.x;
            area.y = monitor.y;
            area.width = monitor.width;
            area.height = monitor.height;
            break;
        }
    }
    return clampInto(squareAround(c, kLogoWindow * unitScale()), area);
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

// 逐帧：先推进再落矩形——终帧 progress 恰为 1（Logo）/ 0（Expanded），不会漏落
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
    applyRect(lerpRect(g_animator.snapshot().rect, logoWindowRect(), g_animator.progress()));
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
    if (collapsing && !g_animator.snapshot().valid) {
        RestoreSnapshot snap;
        snap.rect = currentWindowRect();
        snap.maximized = g_maximized;
        snap.frozenLogicalWidth = g_logicalW;
        snap.frozenLogicalHeight = g_logicalH;
        snap.valid = true;
        g_animator.setSnapshot(snap);
    }
    // Windows 的 WM_GETMINMAXINFO 会钳一切改尺寸：先降下限再发第一帧
    const int tile = units(kLogoWindow * unitScale());
    core::window::setWindowSizeLimits(g_handle, tile, tile, tile, tile);
    if (platform::reduced_motion::systemReducedMotion()) {
        g_animator.advance(kAnimMs);
        applyRect(collapsing ? logoWindowRect() : g_animator.snapshot().rect);
        if (collapsing) {
            enterLogoSteadyState();
        } else {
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
        // 整窗面接管拖动/双击（E6）：拖拽仍交系统原生，只把双击接到展开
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
                }});
        // 最小化请求否决（E4，Windows 任务栏按钮）：logo 态改展开并吞掉
        core::window::setWindowMinimizeRequestHandler(g_handle, [] {
            if (g_animator.state() != State::Logo) return false;
            if (g_animator.request(Trigger::MinimizeRequest) == Action::Expand)
                startAnimation();
            return true;
        });
    }
    LOG_INFO("logo 坍缩：进入 logo 态");
}

void finishExpand() {
    if (g_handle != nullptr) {
        core::window::setCustomWindowChromeSurface(
            g_handle, false, core::platform::CustomChromeSurfaceCallbacks{});
        core::window::setWindowMinimizeRequestHandler(g_handle, nullptr);
        // 展开终帧后才放开下限（提前放开会把仍在 72 的窗口瞬间顶回）
        core::window::setWindowSizeLimits(g_handle, app::minimumWindowWidth(),
                                          app::minimumWindowHeight(), 0, 0);
        if (g_animator.snapshot().maximized) core::window::maximizeWindow(g_handle);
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
            // 只在 logo 态、且是外部激活（Dock/Alt+Tab）时展开；窗内点击激活不算
            if (!focused || source != app::WindowActivationSource::External) return;
            if (g_animator.state() == State::Logo &&
                g_animator.request(Trigger::ExternalActivate) == Action::Expand)
                startAnimation();
        });
    // 显示请求接管（E5）：托盘 Show / Dock reopen / requestShow 三路都经这里
    app::setMainWindowRestoreHandler([] {
        if (g_animator.state() == State::Expanded) return false;  // 走默认恢复
        if (g_animator.request(Trigger::ShowRequest) == Action::Expand) startAnimation();
        return true;
    });
}

bool isActive() { return g_animator.state() != State::Expanded; }

bool expand() {
    if (g_animator.state() == State::Expanded) return false;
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
    // 500ms 自计（TooltipBuilder 无延时能力）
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
    // 品牌几何每帧自取（运行时值；不往侧栏加查询函数）
    if (const core::dsl::Element* brand = ui.find("app.sidebar.brand.mark"))
        g_brandLogical = Rect{brand->frame.x, brand->frame.y, brand->frame.width,
                              brand->frame.height};
    const core::theme::Tokens& t = core::theme::current();
    const State state = g_animator.state();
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
    // 过渡/logo 态：面层随收拢进度淡入盖住内容；logo 恒在窗口中心（R1 以 C 为心）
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
    const LedgerFrame frame = core::logo_collapse::ledgerFrame(
        g_animator.state(), g_animator.snapshot(), liveW, liveH, g_maximized);
    if (frame.width <= 0.0 || frame.height <= 0.0) {
        core::window_geometry::noteFrame(liveW, liveH, g_maximized);  // 无冻结值：原样
        return;
    }
    // noteFrame 在 maximized 帧不写尺寸：冻结值须尺寸与标志一并落，先写尺寸再写标志
    core::window_geometry::noteFrame(static_cast<float>(frame.width),
                                     static_cast<float>(frame.height), false);
    if (frame.maximized)
        core::window_geometry::noteFrame(static_cast<float>(frame.width),
                                         static_cast<float>(frame.height), true);
}

}  // namespace app::logo_collapse
