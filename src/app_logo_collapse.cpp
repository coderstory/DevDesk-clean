#include "app_logo_collapse.h"

#include "core/component_theme.h"
#include "core/logo_collapse_anim.h"
#include "core/logging.h"
#include "core/theme.h"
#include "core/ticker.h"
#include "core/window_effect_state.h"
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
// 稳态 hover 轻底淡变时长（独立常量，不入 kFadeMs 内容淡出）
constexpr double kPlateHoverMs = 120.0;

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
int g_plateHoverInEvents = 0;  // 测试缝：surface onHover 触发计数（探针断言管线用）
// 稳态按压缩放（设计 §5）：按下 ×0.96、松手 150ms ease-out 回弹；独立于 g_scale（DPI）
PressScale g_pressScale;
core::ticker::Handle g_pressTick = 0;
std::chrono::steady_clock::time_point g_pressTickLast{};
// 稳态 hover 轻底淡变（120ms ease-out）：T 当前进度、From 起点值、At 起点时刻
double g_plateHoverT = 0.0, g_plateFadeFrom = 0.0;
std::chrono::steady_clock::time_point g_plateFadeAt{};
core::ticker::Handle g_plateFadeTick = 0;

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
// 轻量 α 写口：只调制主窗专用覆盖（clearColor + 标题栏 colorAlpha），不重跑
// 档位/主题/材质链、不广播子窗（全局 clear 保持当前档 base 给子窗与展开态）。
// 动画每帧走这里；整套 applyWindowVisuals 只在档位/主题/滑杆变化时跑。
void syncLogoClearAlpha() {
    const double fade = core::window_effect_state::logoBgFade();
    if (fade <= 0.0) {
        // 展开态：撤销覆盖，回退全局值（主题/档位变化自动跟随）
        app::clearMainWindowClearColor();
        app::clearMainWindowTitleBarAppearance();
        return;
    }
    const float alpha = core::window_effect_state::logoClearAlpha(
        core::window_effect_state::baseWindowAlpha());
    app::setMainWindowClearColor(core::window_effect_state::themeBackgroundWithAlpha(alpha));
    // mac 窗口背景（NSWindow backgroundColor）由标题栏外观 colorAlpha 决定，宿主显式
    // customColor 不随 clearColor 推导 → 主窗专用外观同步调制 α（不广播子窗）
    core::platform::TitleBarAppearance tb = app::currentTitleBarAppearance();
    tb.customColor = true;
    tb.colorAlpha = alpha;
    app::setMainWindowTitleBarAppearance(tb);
}
void plateFadeTick(core::ticker::Now, void*);
void setPlateHover(bool hovered) {
    if (g_plateHovered == hovered) return;
    g_plateHovered = hovered;
    g_plateFadeFrom = g_plateHoverT;
    g_plateFadeAt = std::chrono::steady_clock::now();
    if (!g_plateFadeTick)
        g_plateFadeTick = core::ticker::subscribe(
            {"logo_collapse.plate", &plateFadeTick, nullptr, 0, 0, 0});
    app::requestUpdate();
}
void plateFadeTick(core::ticker::Now, void*) {
    if (g_handle == nullptr || g_animator.state() != State::Logo) {
        g_plateHoverT = 0.0;
        return stopTick(g_plateFadeTick);
    }
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - g_plateFadeAt).count();
    const double t = ms <= 0.0 ? 0.0 : (ms >= kPlateHoverMs ? 1.0 : ms / kPlateHoverMs);
    g_plateHoverT = lerp(g_plateFadeFrom, g_plateHovered ? 1.0 : 0.0, ease(t));
    if (t >= 1.0) stopTick(g_plateFadeTick);
    app::requestUpdate();
}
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
    // 底色随动画进度淡变（progress：收起 0→1、展开 1→0），与几何同一帧
    core::window_effect_state::setLogoBgFade(g_animator.progress());
    syncLogoClearAlpha();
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

void pressTick(core::ticker::Now, void*) {
    const auto now = std::chrono::steady_clock::now();
    const double dtMs =
        std::chrono::duration<double, std::milli>(now - g_pressTickLast).count();
    g_pressTickLast = now;
    g_pressScale.advance(dtMs);
    if (!g_pressScale.animating()) stopTick(g_pressTick);
    app::requestUpdate();
}
void startPressTick() {
    if (g_pressTick) return;
    g_pressTickLast = std::chrono::steady_clock::now();
    g_pressTick = core::ticker::subscribe({"logo_collapse.press", &pressTick, nullptr, 0, 0, 0});
}
void pressDown() {
    g_pressScale.press();
    setPlateHover(true);
    app::requestUpdate();
}
void pressUp() {
    g_pressScale.release();
    if (g_pressScale.animating()) startPressTick();
    app::requestUpdate();
}
void resetPress() {
    stopTick(g_pressTick);
    g_pressScale = PressScale{};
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
        // 磨砂档材质底（Mica/NSVisualEffectView 不透明度下限约 0.94）不随 clearColor
        // 淡变：材质 α 是全局共享值（动它会牵连子窗），收起点即卸主窗材质，展开
        // finishExpand 还原——动画期由 GL clearColor 淡出提供过渡
        app::setMainWindowEffect(core::platform::WindowEffect::None);
        // 只降下限：max=tile 会连逐帧 SetWindowPos 一起钳到 48（Windows
        // WM_GETMINMAXINFO 对程序化改尺寸同样生效），动画无从展开
        const int tile = units(kLogoWindow * u);
        core::window::setWindowSizeLimits(g_handle, tile, tile, 0, 0);
    } else {
        // 展开起步锚定活窗矩形：稳态窗被拖走后仍从收起前原 g_logoRect 起算会先瞬移
        // 回原位；重锚后第一帧 = 当前活窗，平滑放大回快照还原尺寸（bug#562）
        int wx = 0, wy = 0;
        core::window::getWindowPos(g_handle, wx, wy);
        g_logoRect = expandStartRect(Point{double(wx), double(wy)}, g_logicalW, g_logicalH, u);
        // 展开起步即退整窗面：240ms 展开期若仍留整窗面，恢复后的标题栏/正文
        // 拖动仍走 logo 面（全窗 HTCAPTION/SC_MOVE 锚点）而非标题栏命中路径
        core::window::setCustomWindowChromeSurface(
            g_handle, false, core::platform::CustomChromeSurfaceCallbacks{});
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
    g_plateHovered = false;  // 坍缩入口双击的动画期 hover 残留不带入稳态底色
    g_plateHoverT = 0.0;
    stopTick(g_plateFadeTick);
    resetPress();  // 进入新稳态无残留按压/回弹
    core::window_effect_state::setLogoBgFade(1.0);  // 稳态整窗透明
    syncLogoClearAlpha();
    // 稳态窗无系统 backdrop 材质（上面收起点已卸；此处对直切路径幂等兜底）
    app::setMainWindowEffect(core::platform::WindowEffect::None);
    const int tile = units(kLogoWindow * unitScale());  // 窗口单位：Retina 上仍是 48 点
    core::window::setWindowSizeLimits(g_handle, tile, tile, tile, tile);  // 稳态锁死
    // 悬浮置顶（老板令 2026-12-04）：logo 态是桌面悬浮件，压不住别的窗口就没法
    // 当快速入口用；展开终帧在 finishExpand 对称还原。
    core::window::setWindowAlwaysOnTop(g_handle, true);
    // 整窗面回调：mac = NSView 覆盖层、Windows = chrome proc NC 消息（bug#595
    // 实装）——稳态交互（hover/双击/右键/拖动）全部走平台原生层，EUI 客户区
    // 派发链在 Windows 真机上不可达（合成事件清 hover + 边缘热区吞命中）。
    // 拖动两平台都由系统原生承接（mac performWindowDrag / win SC_MOVE）。
    core::window::setCustomWindowChromeSurface(
        g_handle, true,
        core::platform::CustomChromeSurfaceCallbacks{
            [](double, double) { setPlateHover(true); ++g_plateHoverInEvents; app::requestUpdate(); },
            [] { pressDown(); },
            [] { pressUp(); },
            [] {
                pressUp();  // 双击展开：先起回弹再走 240ms 展开，衔接自然
                if (g_animator.request(Trigger::DoubleClick) == Action::Expand) startAnimation();
            },
            [] { setPlateHover(false); },
            [](double screenX, double screenY) {
                if (g_animator.state() != State::Logo || !g_contextMenu) return;
                // Windows 传屏幕物理像素（托盘菜单锚同口径）
                g_contextMenu(static_cast<int>(std::lround(screenX)),
                              static_cast<int>(std::lround(screenY)));
            }});
    // 最小化请求否决（E4，Windows 任务栏按钮）：logo 态改展开并吞掉
    core::window::setWindowMinimizeRequestHandler(g_handle, [] {
        if (g_animator.state() != State::Logo) return false;
        if (g_animator.request(Trigger::MinimizeRequest) == Action::Expand) startAnimation();
        return true;
    });
    LOG_INFO("logo 坍缩：进入 logo 态");
}

void finishExpand() {
    // 底色还原按当前档 baseα（不硬编 off，磨砂/半透滑杆值原样回来）；主窗材质
    // 回全局档位（windowEffectRequest 已随 applyWindowVisuals 落到全局覆盖）
    core::window_effect_state::setLogoBgFade(0.0);
    syncLogoClearAlpha();
    app::clearMainWindowEffect();
    if (g_handle != nullptr) {
        // 置顶还原（老板令 2026-12-04）：展开回主窗 = 回归普通 z 序
        core::window::setWindowAlwaysOnTop(g_handle, false);
        core::window::setCustomWindowChromeSurface(
            g_handle, false, core::platform::CustomChromeSurfaceCallbacks{});
        core::window::setWindowMinimizeRequestHandler(g_handle, nullptr);
        core::window::setWindowCaptionDoubleClickHandler(g_handle, nullptr);
        // 展开终帧后才放开下限（提前放开会把仍在 48 的窗口瞬间顶回）
        core::window::setWindowSizeLimits(g_handle, app::minimumWindowWidth(), app::minimumWindowHeight(), 0, 0);
        if (g_animator.snapshot().maximized) core::window::maximizeWindow(g_handle);
        // 快照只服务本次坍缩：不清会让同会话第二次坍缩复用首次矩形
        g_animator.setSnapshot(RestoreSnapshot{});
    }
    g_styledHandle = nullptr;
    g_plateHovered = false;
    g_plateHoverT = 0.0;
    stopTick(g_plateFadeTick);
    resetPress();
    LOG_INFO("logo 坍缩：已展开");
}
}  // namespace

bool plateHoveredForTest() { return g_plateHovered; }
int plateHoverInEventsForTest() { return g_plateHoverInEvents; }
double pressScaleForTest() { return g_pressScale.scale(); }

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
    // 稳态全透明、hover 才显底色（hover 态由整窗面回调维护，非 EUI hover）：
    // 稳态交互在平台原生层，动画期保留本 rect 回调兜底（见下方分支）
    // 稳态非悬停 0、悬停 0.20 轻底（120ms 淡变由 g_plateHoverT 驱动）
    const eui::Color plate = steady ? t.colors.hover : t.colors.sidebarBg;
    const double plateAlpha =
        steady ? 0.20 * g_plateHoverT : (state == State::Expanding ? 1.0 - p : p);
    auto plateBuilder = ui.rect("app.logo.plate")
        .size(screen.width, screen.height)
        .color(eui::Color{plate.r, plate.g, plate.b, static_cast<float>(plateAlpha)});
    if (steady) plateBuilder.radius(12.0f);
    if (steady) {
        // bug#595：稳态交互面 = 平台原生层（mac NSView 覆盖层 / Windows chrome
        // proc NC 消息，见 enterLogoSteadyState）——plate 退化为纯视觉底色。
        // Windows 真机上 EUI 客户区派发链不可达（空队列合成事件反复清 hover
        // 目标 + 边缘 resize 热区吞 45% 命中），保留本组回调只会互相打架。
        plateBuilder.build();
    } else {
        // 动画期（Collapsing/Expanding）：整窗面未启用、消息仍走客户区，保留
        // 入口回调兜底半程手势（坍缩触发点击的余波 release 等）。
        plateBuilder
            .onHover([](bool hovered) { g_plateHovered = hovered; app::requestUpdate(); })
            .onPress([](const eui::PointerEvent& e, const eui::Rect&) {
                if (g_animator.state() == State::Logo) {
                    int wx = 0, wy = 0;
                    core::window::getWindowPos(g_handle, wx, wy);
                    g_plateDragOrigin = Point{double(wx), double(wy)};
                }
                if (platePress(g_animator, g_plateClick, Point{e.x, e.y}, e.scale, nowMs()))
                    startAnimation();
            })
            .onDrag([](const core::dsl::DragEvent& e) {
                // slop 守卫：低于双击位移阈值的微抖动不 cancel 不移窗（EUI onDrag
                // 派发无 slop，dragThreshold 不参与，守卫必须在本侧）
                if (!plateDrag(g_animator, g_plateClick, Point{e.totalX, e.totalY}, e.scale)) return;
                // 动画期兜底移窗。totalX/Y = framebuffer 物理px：mac 窗位单位是
                // 点（÷contentScale），win 同物理px
                const double k = core::window_layout::dragDeltaToWindowUnits(e.scale);
                const Point t = dragTarget(g_plateDragOrigin, Point{e.totalX * k, e.totalY * k});
                core::window::setWindowPos(g_handle, units(t.x), units(t.y));
            })
            .onContextMenu([](const eui::PointerEvent& e, const eui::Rect&) {
                if (g_animator.state() == State::Logo || !g_contextMenu) return;
                // onContextMenu 坐标=逻辑（U1 契约）；菜单锚=物理屏幕坐标（窗位+点击偏移）
                int wx = 0, wy = 0;
                core::window::getWindowPos(g_handle, wx, wy);
                const double s = e.scale > 0.0f ? e.scale : 1.0;
                g_contextMenu(wx + static_cast<int>(std::lround(e.x * s)),
                              wy + static_cast<int>(std::lround(e.y * s)));
            })
            .build();
    }
    // 过渡 logo：缩放只给窗体，logo 恒 36 且钉在 logo 屏幕位置；几何口径见
    // transitionLogoRect 头文件契约，不透明度与主界面淡入/淡出互补。
    const double u = unitScale();
    const Rect current = windowRect(false);
    const Rect anchor = state == State::Logo ? current : g_logoRect;
    const Rect lr = transitionLogoRect(current, anchor, u);
    // 按压缩放只作用于 glyph（中心不变），独立于 g_scale（DPI/窗口单位比）
    const float glyph = static_cast<float>(lr.w) * static_cast<float>(g_pressScale.scale());
    const float logoOpacity =
        1.0f - static_cast<float>(contentOpacity(state, g_animator.elapsedMs()));
    ui_kit::drawDevDeskLogo(ui, "app.logo.layer",
                            static_cast<float>(lr.x) + (static_cast<float>(lr.w) - glyph) * 0.5f,
                            static_cast<float>(lr.y) + (static_cast<float>(lr.h) - glyph) * 0.5f,
                            glyph, t.colors.primary, t.colors.surface, logoOpacity);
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
