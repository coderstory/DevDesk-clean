#pragma once

#include "eui/dsl.h"
#include "eui/types.h"
#include "eui/window.h"
#include "core/platform/platform.h"
#include "core/platform/window_effect.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace app {

using DslWindowCompose = std::function<void(eui::Ui&, const eui::Screen&)>;

/** @brief 窗口激活来源：区分「外部激活」与「窗内指针点击激活」。 */
enum class WindowActivationSource {
    External,     /**< 非窗内指针点击（Dock / Alt+Tab / 程序抢焦点等）。 */
    PointerPress  /**< 窗口内鼠标按下引起的激活。 */
};

struct DslWindowRequest {
    std::string title = "Window";
    std::string pageId = "window";
    eui::Color clearColor = {0.16f, 0.18f, 0.20f, 1.0f};
    int width = 640;
    int height = 420;
    // true 时 width/height 按 compose 逻辑单位解释、创建期折算原生像素
    // （dsl_app_impl 从 DslWindowConfig.logicalWindowSizeValue 透传）。
    bool logicalSize = false;
    // 尺寸约束（0 = 不约束）：透传到 WindowCreateRequest.minWidth/minHeight/
    // maxWidth/maxHeight → 后端 glfwSetWindowSizeLimits。记事本窗 need263
    // 需要 720×480 下限，否则用户可拖到任意小、断点布局失效。
    int minWidth = 0;
    int minHeight = 0;
    int maxWidth = 0;
    int maxHeight = 0;
    bool modal = false;
    // ---- 子窗口配置透传（桌宠设计 §2.6 G1/G2）----
    // 全部落到 WindowCreateRequest（后端已支持；此前子窗口必然带标题栏/
    // 不置顶/可缩放，是纯接线缺口）。默认值与 WindowCreateRequest 一致，
    // 既有调用零改动兼容。
    int x = 0;
    int y = 0;
    bool positionSet = false;
    bool decorated = true;
    bool alwaysOnTop = false;
    bool resizable = true;
    // 显示时不抢前台焦点（GLFW_FOCUS_ON_SHOW；SDL2 后端忽略）
    bool focusOnShow = true;
    // 创建期整窗鼠标穿透（GLFW_MOUSE_PASSTHROUGH，仅无边框窗口生效；
    // 运行时切换走 core::window::setWindowMousePassthrough）
    bool mousePassthrough = false;
    // 任务栏/Alt+Tab 隐藏（Windows WS_EX_TOOLWINDOW；其他平台静默降级）
    bool hideFromTaskbar = false;
    // 逐像素透明帧缓冲（GLFW_TRANSPARENT_FRAMEBUFFER，创建期属性）：桌宠
    // sprite 窗这类自管背景（clearColor alpha=0）的覆盖窗应设 true——与
    // 全局窗口效果档位（app::setWindowEffect 回落 None）解耦，否则透明底
    // 落在不透明帧缓冲上 = 黑底。磨砂档位 != None 时隐含透明
    bool transparentFramebuffer = false;
    // 是否跟随 app::setClearColor 的全局广播（桌宠这类自管背景色的
    // 覆盖窗口——如 clearColor alpha=0 的 sprite 窗——应设 false）
    bool followClearColorOverride = true;
    // 子窗口的窗口效果档位覆盖：nullopt = 跟随 app::currentWindowEffect()
    //（既有行为）；显式档位（如桌宠 sprite 窗的 None——透明像素直出桌面，
    // 不叠系统 backdrop 材质）优先于全局广播
    std::optional<core::platform::WindowEffect> windowEffectOverride;
    // 子窗口标题栏外观覆盖（bug282）：nullopt = 跟随全局 TitleBarAppearance
    //（既有行为，含宿主主窗自绘壳的 extendContentIntoTitleBar）；显式 false =
    // 独立普通窗保住原生标题栏条（内容不延伸进标题栏，标题文字/交通灯归位条内）
    std::optional<bool> titlebarExtendContent;
    // 子窗口创建成功后回调（core::window::Handle，可用来做运行时
    // setWindowPos / setWindowMousePassthrough 等）
    std::function<void(core::window::Handle)> onWindowCreated;
    // 窗口焦点变化回调（DslWindowConfig::onWindowFocusChanged 透传；
    // focused=false = 失焦当拍同步触发，语义见该处注释）
    std::function<void(core::window::Handle, bool focused)> onWindowFocusChanged;
    // 子窗口销毁前回调（与 onWindowCreated 对称，覆盖所有销毁路径：
    // requestWindowClose / Alt+F4 等窗口关闭事件 / 应用退出 destroyAll）。
    // 触发时机：窗口真正 glfwDestroyWindow/SDL 销毁之前，传入句柄此刻仍
    // 有效（可比较/读取，但宿主不得在回调返回后继续持有）。典型用途：
    // 宿主清空缓存的窗口句柄，避免销毁后悬垂引用（DevDesk 桌宠 UAF 修复）
    std::function<void(core::window::Handle)> onWindowDestroyed;
    // 子窗口关闭裁决回调（DslWindowConfig::onCloseRequested 透传）：关闭请求
    //（点 X / Alt+F4 / requestWindowClose）到达时先问它——返回 true = 允许
    // 关闭（继续原 prune/destroy 逻辑），false = 拦截本次关闭（窗口保留）。
    // 仅子窗路径生效；主窗的托盘隐藏语义不经过此回调。
    std::function<bool(core::window::Handle)> closeRequestedHandler;
    std::function<void(const eui::KeyEvent&)> onKeyEvent;
    DslWindowCompose compose;
};

/** @brief 借用应用窗口标题的 UTF-8 字符串。 */
const char* windowTitle();
/** @brief 查询是否把调试统计附加到窗口标题。 */
bool showDebugStatsInTitle();
/** @brief 取得标题统计的刷新间隔，单位为秒。 */
double debugTitleUpdateInterval();
/** @brief 查询是否启用调试叠层。 */
bool showDebugOverlay();
/** @brief 读取配置的帧率上限，0 表示不限帧。 */
double frameRateLimit();
/** @brief 读取初始客户区宽度。 */
int initialWindowWidth();
/** @brief 读取初始客户区高度。 */
int initialWindowHeight();
/** @brief 读取初始窗口横坐标。 */
int initialWindowX();
/** @brief 读取初始窗口纵坐标。 */
int initialWindowY();
/** @brief 查询是否显式设置了初始窗口位置。 */
bool initialWindowPositionSet();
/** @brief 窗口效果启动快照（DslAppConfig::windowEffect）。 */
core::platform::WindowEffect windowEffect();
/** @brief 读取原生窗口单位的最小宽度。 */
int minimumWindowWidth();
/** @brief 读取原生窗口单位的最小高度。 */
int minimumWindowHeight();
/** @brief 读取原生窗口单位的最大宽度。 */
int maximumWindowWidth();
/** @brief 读取原生窗口单位的最大高度。 */
int maximumWindowHeight();
/** @brief 查询配置是否允许调整窗口尺寸。 */
bool windowResizable();
/** @brief 主窗 show 时是否夺取前台焦点（need376；DslAppConfig::focusOnShow）。 */
bool windowFocusOnShow();
/** @brief 查询高 DPI 请求。 */
bool windowHighDpi();
/** @brief 查询系统窗口装饰请求。 */
bool windowDecorated();
/** @brief 查询透明 framebuffer 请求。 */
bool windowTransparent();
/** @brief 查询窗口置顶请求。 */
bool windowAlwaysOnTop();
/** @brief 查询启动最大化请求。 */
bool windowMaximized();
/** @brief 读取配置的额外 UI 缩放比例，不包含窗口 DPI 缩放。 */
float uiScale();
/**
 * @brief 当前主窗口内容缩放系数（U1 尺度契约第一版，纯增量 API）。
 *
 * 定义：**物理像素 = 逻辑像素 * contentScale**，取值为主循环传给 app::update 的
 * dpiScale * uiScale()；与 compose 收到的 Screen::scale、指针事件的
 * PointerEvent::scale / DragEvent::scale 同源同值。首次 update 之前返回 1.0f。
 *
 * 子窗口请用自己 compose 拿到的 Screen::scale（各窗口可能落在缩放不同的显示器上）。
 * 典型用法：把 windowToCompose 这类换算的 dpiScale 入参直接换成它；或在指针回调里
 * 用 (event.space == PointerSpace::Logical) ? v : v / event.scale 求逻辑像素值。
 */
float contentScale();
/** @brief 查询是否请求启用系统托盘。 */
bool trayEnabled();
/** @brief 借用系统托盘的 UTF-8 提示标题。 */
const char* trayTitle();
/** @brief 借用托盘图标资源路径。 */
const char* trayIconPath();
/** @brief 自定义托盘菜单项（DslAppConfig::trayMenu 注册），可能为空。 */
const std::vector<core::platform::TrayMenuItem>& trayMenuItems();
/** @brief 是否在内置 Show/Exit 之外保留默认项（见 DslAppConfig::trayMenu）。 */
bool trayKeepDefaultMenuItems();
/** @brief 托盘菜单接管回调（DslAppConfig::onTrayMenu 注册），可能为空。 */
const core::platform::TrayMenuRequestedHandler& trayMenuRequestedHandler();
/** @brief 唤醒 UI 循环并请求重新组合与绘制；后台结果需要显示时调用。 */
void requestUpdate();
/**
 * @brief 请求退出应用：下一帧主循环退出（等同托盘 Exit，走同一清理路径）。
 *
 * 可在任意窗口（含子窗口）的回调里调用（主线程）；用于子窗口自带的
 * 「退出」菜单等没有主窗口句柄的场景。
 */
void requestExit();
/**
 * @brief 注册退出裁决 guard（need272）：托盘 Exit / requestExit 在主循环消费
 * 点先问它——返回 true（或未设 guard）= 正常退出；false = 阻止本次退出
 * （如存在未保存文档），主循环继续跑、子窗口不销毁。
 *
 * 每次退出请求都问一次（请求标志被取走即清，再次请求会再次进 guard，无
 * 缓存）。传空函数 = 清除 guard。可在任意回调里调用（主线程）。
 */
void setQuitGuard(std::function<bool()> guard);
/**
 * @brief 请求显示/还原主窗口：处理隐藏到托盘态（托盘 Show 同款恢复路径）
 * 与最小化态（还原 + 聚焦），下一帧主循环生效。
 *
 * 与 requestExit 对称：可在任意窗口（含子窗口）的回调里调用（主线程），
 * 用于自定义托盘菜单的「显示主窗口」项等没有主窗口句柄的场景。
 */
void requestShow();

// 显示/还原请求接管（托盘 Show / Dock reopen / requestShow 三路）：true = 宿主
// 已处理，跳过默认恢复。未设 handler = 行为不变；主线程同步调用，须快速返回。

void setMainWindowRestoreHandler(std::function<bool()> handler);
// 主窗焦点回调（含激活来源：PointerPress = 窗内按下，External = 其它）。
// 焦点事件当拍同步触发，须快速返回、不得销毁窗口；未设 handler = 行为不变。

void setMainWindowFocusChangedHandler(
    std::function<void(core::window::Handle, bool focused, WindowActivationSource source)> handler);

/**
 * @brief 请求隐藏主窗口到托盘（need556 全局热键 F2 显隐孪生）：主循环下一帧
 * 消费后走 hideWindowToTray 同一路径（托盘不可用时静默忽略，与 close callback
 * 的降级语义一致）。与 requestShow 对称：任意线程回调均可调用（主线程惯例）。
 */
void requestHide();
/**
 * @brief Dock 可见性（macOS 菜单栏常驻 app 的「工具态 ↔ 普通态」切换）。
 *
 * macOS：映射到 NSApplicationActivationPolicy——true = .regular（显示 Dock
 * 图标、可 Cmd+Tab 切换、可激活），false = .accessory（只留菜单栏/托盘）。
 * accessory 态 AppKit 不激活本 app，弹出的窗口拿不到焦点：托盘常驻型宿主
 * （关窗 ≠ 退出）须在「主窗显示时 true / 隐藏到托盘时 false」之间切换。
 * 其他平台为空操作——Windows/Linux 没有等价概念。
 *
 * 可任意回调里调用（主线程）。同态幂等；切换带 Dock 图标增删动画，只该挂在
 * 低频跃迁上（窗口显隐），不要逐帧刷。
 */
void setDockVisible(bool visible);
/**
 * @brief 运行时切换标题栏（非客户区）外观，即时生效，无需重启。
 *
 * 覆盖主窗口 + 全部存活子窗口，此后新开的子窗口同样跟随；优先于
 * DslAppConfig::darkTitleBar 的启动快照。仅 Windows 生效（其他平台静默
 * 忽略）。可在任意回调里调用（主线程），实际应用发生在下一帧主循环。
 */
void setTitleBarAppearance(const core::platform::TitleBarAppearance& appearance);
/** @brief 当前生效的标题栏外观：运行时覆盖优先，否则取 dslAppConfig 启动快照。 */
core::platform::TitleBarAppearance currentTitleBarAppearance();
/**
 * @brief 运行时覆盖 clearColor（主窗口 + 全部存活子窗口），下一帧生效。
 *
 * 优先于 DslAppConfig / DslWindowConfig 的启动快照；此后新开的子窗口同样
 * 跟随。传 alpha=1 即回到不透明视觉。内部触发 requestFullPaint，可在任意
 * 回调里调用（主线程）。根治 DevDesk KNOWN_LIMITATIONS UI-2（主题切换底色
 * 不跟随，需重启）。
 */
void setClearColor(const eui::Color& color);
/** @brief 当前生效的 clearColor：运行时覆盖优先，否则取 dslAppConfig 启动快照。 */
eui::Color currentClearColor();
/**
 * @brief 主窗口专用 clearColor 覆盖：只作用主窗口，不广播子窗口（子窗口仍
 * 跟随 app::setClearColor / 自身配置）。用于只动主窗的逐帧视觉（logo 坍缩
 * 稳态/动画的逐帧底色淡变）——全局广播会把这层 α 同步到跟随的子窗。
 * 与 app::setClearColor 同样触发主窗口全量重绘。clearMainWindowClearColor()
 * 撤销覆盖、回退全局 currentClearColor()。
 */
void setMainWindowClearColor(const eui::Color& color);
void clearMainWindowClearColor();
eui::Color currentMainWindowClearColor();
/**
 * @brief 主窗口专用标题栏外观覆盖（同 setMainWindowClearColor 的隔离语义，
 * 不广播子窗口）。macOS 上窗口背景色（NSWindow backgroundColor）由该外观的
 * colorAlpha 决定，需随主窗 clearColor 同步调制才能让稳态透明生效。
 */
void setMainWindowTitleBarAppearance(const core::platform::TitleBarAppearance& appearance);
void clearMainWindowTitleBarAppearance();
core::platform::TitleBarAppearance currentMainWindowTitleBarAppearance();
/**
 * @brief 主窗口专用窗口效果覆盖（不广播子窗口；子窗口仍跟随全局
 * currentWindowEffect / 逐窗配置）。用于主窗 logo 稳态临时去材质、展开还原。
 */
void setMainWindowEffect(core::platform::WindowEffect effect);
void clearMainWindowEffect();
core::platform::WindowEffect currentMainWindowEffect();
/**
 * @brief 运行时切换窗口效果（DWM backdrop 档位），下一帧生效。
 *
 * 覆盖主窗口 + 全部存活子窗口，此后新开的子窗口同样跟随；优先于
 * DslAppConfig::windowEffect 的启动快照。仅 Windows GLFW 后端生效（SDL2
 * 窗口无逐像素透明，按 None 降级）。透明帧缓冲 hint 是创建期属性：从 None
 * 切到其他档需要窗口带透明 hint 创建才可见（应用侧常开 hint + clearColor
 * alpha=1 实现「关」档视觉等价，见磨砂设计 §3.1.5）。可在任意回调里调用
 *（主线程）。不返回 bool：backdrop 是否真正生效取决于系统版本，真值以
 * activeWindowEffect() 的回查为准（应用发生在下一帧）。
 */
void setWindowEffect(core::platform::WindowEffect effect);
/** @brief 期望的窗口效果：运行时覆盖优先，否则取 dslAppConfig 启动快照。 */
core::platform::WindowEffect currentWindowEffect();
/**
 * @brief 实际生效的窗口效果（能力降级后的真值）。
 *
 * 由主循环在每次应用后回写：请求 Acrylic/Mica 而系统 < Win11 22621 时，
 * 按透明帧缓冲是否实际开启降级为 Transparent/None。主循环首次应用前返回
 * currentWindowEffect()（最佳已知值）。设置页用它回查降级并提示。
 */
core::platform::WindowEffect activeWindowEffect();
// ---- 自绘窗口壳（undecorated 主窗口的自绘标题栏）----
// 命中查询（onCaptionHitTest 回调入参）：客户区**逻辑坐标**（与 compose 的
// Screen 同一坐标空间，物理=逻辑×contentScale；由 app 层从物理像素换算），
// 原点=窗口左上，width/height=窗口客户区逻辑尺寸，maximized=当前是否最大化。
struct CaptionHitQuery {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    bool maximized = false;
};
// 平台是否支持自绘窗口壳（core::window::customWindowChromeSupported 的 app 层
// 透传）：Windows(GLFW)=true，macOS/Linux/SDL2=false。宿主据此决定
// .decorated(false) 与自绘标题栏是否参与布局——**不支持平台必须保系统标题栏**，
// 否则窗口不可拖拽/不可 resize（GLFW borderless 原生三无）。纯平台查询。
bool customWindowChromeSupported();
// 自绘窗口钮是否由平台层渲染与交互（macOS NSView 覆盖层，need:140）：true 时宿主
// DSL 标题条不画窗口钮（热区让位给系统层，DSL 只画品牌文本等宿主元素），
// Windows = false 维持 DSL 画钮。纯平台查询。
bool customWindowChromeButtonsNative();
// 注入 macOS 自绘窗口钮皮肤（主题 token 换算后的色值；主窗口句柄内部解析）。
// 仅 macOS 生效，其他平台无操作。主题切换后重复调用幂等。
void setCustomTitlebarSkin(core::platform::CustomTitlebarSkin skin);
// 主窗口控制（自绘标题栏按钮消费；等价系统标题栏三键语义，全部主线程调用）。
// closeMainWindow 与用户点系统 X 完全同路（托盘模式 = 隐藏到托盘）。
// maximizeMainWindow / restoreMainWindow 不做「已最大化再点」的翻转——按钮的
// 图标翻转由宿主读 mainWindowMaximized() 自行决定。
void maximizeMainWindow();
void restoreMainWindow();
void iconifyMainWindow();
void closeMainWindow();
bool mainWindowMaximized();
// 主窗是否处于原生全屏（need:140：全屏态宿主让出标题条占位、内容铺满）。
bool mainWindowFullscreen();
/** @brief 在当前窗口上下文初始化所需资源；失败返回 false。 */
bool initialize(eui::window::Handle window);
/** @brief 按帧时间和窗口度量更新 Runtime；宽高为 framebuffer 像素，返回界面是否发生变化。 */
bool update(eui::window::Handle window, float deltaSeconds, int windowWidth, int windowHeight, float dpiScale, float pointerScale);
/** @brief 按帧时间和窗口度量更新 Runtime；宽高为 framebuffer 像素，返回界面是否发生变化。 */
bool update(eui::window::Handle window, float deltaSeconds, int windowWidth, int windowHeight, float dpiScale, float pointerScale, bool updateRequested);
/** @brief 按帧时间和窗口度量更新 Runtime；宽高为 framebuffer 像素，返回界面是否发生变化。 */
bool update(eui::window::Handle window, float deltaSeconds, int windowWidth, int windowHeight, float dpiScale, float pointerScale, bool updateRequested, bool inputEnabled);
/** @brief 查询是否仍存在需要后续帧推进的动画或动态内容。 */
bool isAnimating();
/** @brief 在当前窗口渲染上下文绘制；窗口宽高使用 framebuffer 像素。 */
void render(int windowWidth, int windowHeight, float dpiScale);
/** @brief 在窗口 GPU 上下文销毁前释放 Runtime 绘制资源。 */
void releaseGraphicsResources();
/** @brief 停止服务并释放所持资源；应在所属运行环境退出前调用。 */
void shutdown();
/** @brief 取出并清空排队的子窗口请求，由窗口入口执行创建。 */
std::vector<DslWindowRequest> consumeWindowRequests();

namespace detail {
void requestFullPaint();
/** @brief 主循环回写实际生效的窗口效果（glfw_app_main 专用）。 */
void setActiveWindowEffect(core::platform::WindowEffect effect);
/** @brief 取走 requestExit 的退出请求（主循环每帧轮询，true 只返回一次）。 */
bool consumeExitRequest();
/** @brief 取走 requestShow 的显示请求（主循环每帧轮询，true 只返回一次）。 */
bool consumeShowRequest();
/** @brief 取走 requestHide 的隐藏请求（主循环每帧轮询，true 只返回一次）。 */
bool consumeHideRequest();
/** @brief 主循环回写隐藏态（hideWindowToTray / restore 路径调用，宿主勿调）。 */
void setMainWindowHidden(bool hidden);
}

/** @brief 主窗当前是否隐藏到托盘（need556 全局热键 F2 显隐判向；主线程查询，
 *  主循环 hide/restore 路径回写）。 */
bool isMainWindowHidden();

} // namespace app
